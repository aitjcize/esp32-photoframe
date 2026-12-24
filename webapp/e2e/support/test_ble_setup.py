"""Run with npm run test:ble. No hardware, WiFi credentials or BLE access."""

import hashlib
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from urllib.parse import parse_qs

import ble_setup as setup
from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

DEVICE = "00112230abcd"
WIFI = {"ssid": "Test + café", "password": "abc+ %&="}


class Frame:
    def __init__(self, image):
        offset = image.index(b"setup_pass\0") + 24
        password = image[offset : offset + 12]
        self.ssid = "PhotoFrame - 0ABCD"
        self.key = AESGCM(
            hashlib.sha256(
                b"ESP Frame setup v1\nPhotoFrame - 0ABCD\n" + password
            ).digest()
        )
        self.writes = []
        self.challenge = 0
        self.name = "original"

    async def __aenter__(self):
        return self

    async def __aexit__(self, *args):
        pass

    async def read_gatt_char(self, uuid):
        if uuid == setup.CHALLENGE:
            self.request = bytearray()
            self.challenge += 1
            return self.challenge.to_bytes(16)
        assert uuid == setup.DATA
        if not self.reply:
            return b"\x03"
        return (b"\x01" if len(self.reply) > 19 else b"\x02") + self.reply[:19]

    async def write_gatt_char(self, uuid, packet, response):
        assert uuid == setup.DATA and response and len(packet) <= 20
        if packet == b"\x03":
            self.reply = self.reply[19:]
            return
        self.request.extend(packet[1:])
        if packet[0] == 1:
            return
        assert packet[0] == 2
        nonce = self.request[:12]
        challenge = self.challenge.to_bytes(16)
        try:
            cmd = self.key.decrypt(
                bytes(nonce), bytes(self.request[12:]), challenge
            ).decode()
        except InvalidTag:
            self.reply = b""
            return
        if cmd == "info":
            result = json.dumps({"hotspot_ssid": self.ssid})
        elif cmd == "scan":
            result = json.dumps([{"ssid": WIFI["ssid"]}])
        else:
            assert cmd.startswith("save:")
            form = parse_qs(cmd[5:])
            assert form["ssid"] == [WIFI["ssid"]]
            self.writes.append(form["password"][0])
            result = "failed"
            if form["password"] == [WIFI["password"]]:
                result = "ok"
                self.name = form["deviceName"][0]
                self.zone = form["timezone"][0]
        nonce[0] |= 128
        self.reply = self.key.encrypt(bytes(nonce), result.encode(), challenge)


class ReleaseTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        directory = self.enterContext(tempfile.TemporaryDirectory())
        self.enterContext(patch.object(tempfile, "tempdir", directory))
        wifi = Path(directory) / "network.json"
        wifi.write_text(json.dumps(WIFI))
        wifi.chmod(0o600)
        self.enterContext(
            patch.dict(
                os.environ,
                E2E_MODE="device",
                E2E_RELEASE="1",
                FRAME_WIFI_FILE=str(wifi),
                FRAME_SERIAL="fake",
                FRAME_HOST="frame",
            )
        )
        self.original = b"x" * setup.SIZE
        self.image = self.original
        self.frame = None
        self.tool = self.enterContext(patch.object(setup, "esptool"))
        chip = self.tool.detect_chip.return_value.__enter__.return_value
        chip.CHIP_NAME = "ESP32-S3"
        chip.read_mac.return_value = bytes.fromhex(DEVICE)
        chip.get_flash_encryption_enabled.return_value = False
        self.chip = chip
        self.entry = bytes.fromhex("aa50010200900000006000006e7673").ljust(32, b"\0")
        self.tool.read_flash.side_effect = lambda esp, addr, size: (
            self.entry if addr == 0x8000 else self.image
        )
        self.tool.write_flash.side_effect = self.write
        self.scan = self.enterContext(
            patch.object(setup, "find_frame", side_effect=[None, "frame", None])
        )
        self.enterContext(
            patch.object(setup, "BleakClient", side_effect=lambda *a, **kw: self.frame)
        )
        self.enterContext(
            patch.object(setup, "timezone", side_effect=lambda _: self.frame.zone)
        )
        self.enterContext(
            patch.object(
                setup,
                "system_info",
                side_effect=lambda _: {
                    "device_id": DEVICE,
                    "ip": "192.0.2.12",
                    "board_name": "seeedstudio_reterminal_e1002",
                    "device_name": (
                        self.frame.name if self.image != self.original else "original"
                    ),
                },
            )
        )

    def write(self, esp, images):
        [(offset, self.image)] = images
        self.assertEqual(offset, 0x9000)
        self.assertEqual(len(self.image), 0x6000)
        if self.image != self.original:
            self.assertIn(b"wifi_skip_sd\0", self.image)
            self.frame = Frame(self.image)

    async def test_release(self):
        await setup.main()
        self.assertEqual(self.frame.challenge, 5)
        self.assertEqual(len(self.frame.writes), 2)
        self.assertNotEqual(self.frame.writes[0], WIFI["password"])
        self.assertEqual(self.frame.writes[1], WIFI["password"])
        self.assertEqual(self.image, self.original)
        self.assertEqual(self.scan.await_count, 3)
        self.assertEqual(self.chip.hard_reset.call_count, 2)

    async def test_time_zone_not_saved(self):
        with patch.object(setup, "timezone", return_value="UTC0"):
            with self.assertRaisesRegex(RuntimeError, "time zone"):
                await setup.main()
        self.assertEqual(self.image, self.original)

    async def test_wrong_frame(self):
        self.chip.read_mac.return_value = bytes(6)
        with self.assertRaisesRegex(RuntimeError, "USB"):
            await setup.main()
        self.tool.write_flash.assert_not_called()

    async def test_wrong_partition(self):
        self.entry = bytes(32)
        with self.assertRaisesRegex(RuntimeError, "layout"):
            await setup.main()
        self.tool.write_flash.assert_not_called()

    async def test_failed_initial_write_still_restores(self):
        def interrupt(esp, images):
            self.write(esp, images)
            if self.image != self.original:
                raise OSError("USB interrupted")

        self.tool.write_flash.side_effect = interrupt
        with self.assertRaisesRegex(OSError, "interrupted"):
            await setup.main()
        self.assertEqual(self.image, self.original)

    async def test_restore_failure_retains_private_backup(self):
        def broken(esp, images):
            self.write(esp, images)
            if self.image == self.original:
                self.image = bytes(setup.SIZE)

        self.tool.write_flash.side_effect = broken
        with self.assertRaisesRegex(RuntimeError, "readback"):
            await setup.main()
        [path] = Path(tempfile.tempdir).glob("nvs-*.bin")
        self.assertEqual(path.read_bytes(), self.original)
        self.assertEqual(path.stat().st_mode & 0o077, 0)

    async def test_still_advertising(self):
        self.scan.side_effect = [None, "frame", "frame"]
        with self.assertRaisesRegex(RuntimeError, "Still advertising"):
            await setup.main()
        self.assertEqual(self.image, self.original)

    async def test_missing_credentials(self):
        os.environ.pop("FRAME_WIFI_FILE")
        with self.assertRaisesRegex(RuntimeError, "FRAME_WIFI_FILE"):
            await setup.main()
        self.scan.assert_not_awaited()
        self.tool.detect_chip.assert_not_called()

    async def test_usb_swapped_during_setup(self):
        self.chip.read_mac.side_effect = [bytes.fromhex(DEVICE), bytes(6)]
        with self.assertRaisesRegex(RuntimeError, "USB"):
            await setup.main()
        self.tool.write_flash.assert_called_once()
        [path] = Path(tempfile.tempdir).glob("nvs-*.bin")
        self.assertEqual(path.read_bytes(), self.original)
