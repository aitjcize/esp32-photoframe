"""Release-only QR-authenticated provisioning on the USB-connected E1002."""

import asyncio
import hashlib
import io
import json
import os
import re
import secrets
import signal
import struct
import tempfile
from contextlib import contextmanager
from pathlib import Path
from urllib.parse import urlencode
from urllib.request import ProxyHandler, build_opener

import esptool
from bleak import BleakClient, BleakScanner
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from esp_idf_nvs_partition_gen import nvs_partition_gen as nvs

SERVICE = "94df3000-3bdb-479b-a07c-64a420e18c1b"
CHALLENGE = "94df3001" + SERVICE[8:]
DATA = "94df3002" + SERVICE[8:]
OFFSET, SIZE = 0x9000, 0x6000
ZONE = "NST3:30NDT,M3.2.0,M11.1.0"


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def setup_image(password):
    # Simulate reopening setup with the wake key. Never import wifi.txt.
    output = io.BytesIO()
    with nvs.nvs_open(output, nvs.check_size(hex(SIZE))[0], nvs.Page.VERSION2) as db:
        nvs.write_entry(db, "photoframe", "namespace", "", "")
        nvs.write_entry(db, "wifi_skip_sd", "data", "u8", "1")
        nvs.write_entry(db, "setup_pass", "data", "string", password)
    return output.getvalue()


@contextmanager
def flash(port, device_id):
    with esptool.detect_chip(port) as chip:
        try:
            require(
                chip.CHIP_NAME == "ESP32-S3"
                and bytes(chip.read_mac()).hex() == device_id,
                "USB device does not match FRAME_HOST",
            )
            require(not chip.get_flash_encryption_enabled(), "Encrypted flash")
            esp = esptool.run_stub(chip)
            esptool.attach_flash(esp)
            # E1002's first partition must be the expected unencrypted NVS.
            entry = esptool.read_flash(esp, 0x8000, 32)
            require(
                entry
                == struct.pack("<HBBII16sI", 0x50AA, 1, 2, OFFSET, SIZE, b"nvs", 0),
                "Unexpected NVS layout",
            )
            yield esp
        finally:
            chip.hard_reset()


def write_verified(esp, image):
    require(len(image) == SIZE, "Wrong NVS size")
    esptool.write_flash(esp, [(OFFSET, image)])
    require(esptool.read_flash(esp, OFFSET, SIZE) == image, "NVS readback mismatch")


@contextmanager
def temporary_setup(port, device_id, image):
    backup = None
    try:
        with flash(port, device_id) as esp:
            original = esptool.read_flash(esp, OFFSET, SIZE)
            require(
                len(original) == SIZE
                and original == esptool.read_flash(esp, OFFSET, SIZE),
                "Inconsistent NVS backup",
            )
            with tempfile.NamedTemporaryFile(
                prefix=f"nvs-{device_id}-", suffix=".bin", delete=False
            ) as f:
                f.write(original)
                f.flush()
                os.fsync(f.fileno())
            path = Path(f.name)
            print("Private recovery backup:", path)
            require(path.read_bytes() == original, "Invalid backup file")
            backup = original
            write_verified(esp, image)
        yield
    finally:
        if backup is not None:
            with flash(port, device_id) as esp:
                write_verified(esp, backup)
            path.unlink()
            print("Original NVS restored and verified")


def cipher(ssid, password):
    material = f"ESP Frame setup v1\n{ssid}\n{password}".encode()
    return AESGCM(hashlib.sha256(material).digest())


async def exchange(client, key, command):
    async with asyncio.timeout(40):
        challenge = bytes(await client.read_gatt_char(CHALLENGE))
        require(len(challenge) == 16, "Invalid challenge")
        nonce = bytes([secrets.randbelow(128)]) + secrets.token_bytes(11)
        packet = nonce + key.encrypt(nonce, command.encode(), challenge)
        for i in range(0, len(packet), 19):
            op = 2 if i + 19 >= len(packet) else 1
            await client.write_gatt_char(
                DATA, bytes([op]) + packet[i : i + 19], response=True
            )

        reply = bytearray()
        while True:
            page = await client.read_gatt_char(DATA)
            if not reply and page == b"\x00":
                await asyncio.sleep(0.2)
                continue
            if not reply and page == b"\x03":
                return None  # Unauthenticated command
            require(
                len(page) >= 2 and page[0] in (1, 2) and len(reply) + len(page) <= 6145,
                "Invalid setup reply",
            )
            reply.extend(page[1:])
            if page[0] == 2:
                response_nonce = bytes([nonce[0] | 128]) + nonce[1:]
                return key.decrypt(response_nonce, bytes(reply), challenge).decode()
            await client.write_gatt_char(DATA, b"\x03", response=True)


async def find_frame(suffix, seconds):
    return await BleakScanner.find_device_by_filter(
        lambda _, adv: (
            adv.local_name == f"PF-{suffix}" and SERVICE in adv.service_uuids
        ),
        service_uuids=[SERVICE],
        timeout=seconds,
    )


async def provision(suffix, password, wifi, name):
    device = await find_frame(suffix, 90)
    require(device, "No setup advertisement")
    ssid = f"PhotoFrame - {suffix}"
    key = cipher(ssid, password)
    async with BleakClient(device, timeout=15) as client:
        wrong = cipher(ssid, "!" + password[1:])
        require(await exchange(client, wrong, "info") is None, "Wrong QR accepted")
        info = json.loads(await exchange(client, key, "info"))
        require(info["hotspot_ssid"] == ssid, "Unexpected setup SSID")
        networks = json.loads(await exchange(client, key, "scan"))
        require(
            any(ap["ssid"] == wifi["ssid"] for ap in networks), "Test WiFi not found"
        )
        print("QR authentication and WiFi scan passed")
        for token, expected in [
            (secrets.token_hex(12), "failed"),
            (wifi["password"], "ok"),
        ]:
            form = urlencode(
                dict(ssid=wifi["ssid"], password=token, deviceName=name, timezone=ZONE)
            )
            require(
                await exchange(client, key, "save:" + form) == expected,
                f"Expected WiFi save result {expected}",
            )


def get(url, path):
    with build_opener(ProxyHandler({})).open(url + path, timeout=4) as response:
        return json.load(response)


def system_info(url):
    return get(url, "/api/system-info")


def timezone(url):
    return get(url, "/api/config")["timezone"]


async def wait_online(url, device_id, name):
    async with asyncio.timeout(120):
        while True:
            try:
                info = system_info(url)
                if (
                    info.get("device_id") == device_id
                    and info.get("device_name") == name
                ):
                    return
            except (OSError, ValueError):
                pass
            await asyncio.sleep(2)


def credentials():
    path = os.getenv("FRAME_WIFI_FILE")
    require(path, "Set FRAME_WIFI_FILE to a private test network JSON file")
    with open(path) as f:
        require(
            os.fstat(f.fileno()).st_mode & 0o077 == 0,
            "Use chmod 600 on FRAME_WIFI_FILE",
        )
        wifi = json.load(f)
    for field, low, high in [("ssid", 1, 32), ("password", 8, 63)]:
        value = wifi[field]
        require(
            isinstance(value, str)
            and "\x00" not in value
            and low <= len(value.encode()) <= high,
            f"Invalid {field}",
        )
    return wifi


async def main():
    require(
        os.environ.get("E2E_MODE") == "device" and os.environ.get("E2E_RELEASE") == "1",
        "Use npm run test:e2e:release",
    )
    wifi = credentials()
    port = os.environ["FRAME_SERIAL"]
    host = os.environ["FRAME_HOST"]
    url = host if host.startswith("http://") else "http://" + host
    before = system_info(url)
    device_id = before["device_id"]
    require(
        before["board_name"] == "seeedstudio_reterminal_e1002"
        and re.fullmatch("[0-9a-f]{12}", device_id),
        "Expected an E1002",
    )
    # The temporary device name changes the mDNS hostname.
    station_url = "http://" + before["ip"]
    suffix = device_id[-5:].upper()
    require(not await find_frame(suffix, 4), "Setup already advertising")
    password = secrets.token_urlsafe(9)
    name = "BLE-Test-" + secrets.token_hex(4)
    with temporary_setup(port, device_id, setup_image(password)):
        async with asyncio.timeout(270):
            await provision(suffix, password, wifi, name)
        await wait_online(station_url, device_id, name)
        require(timezone(station_url) == ZONE, "The time zone was not saved")
        require(not await find_frame(suffix, 10), "Still advertising after setup")
    await wait_online(url, device_id, before["device_name"])


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    asyncio.run(main())
