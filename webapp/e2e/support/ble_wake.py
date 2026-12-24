"""Sleeps the frame at FRAME_HOST and wakes it over Bluetooth, as the app does."""

import asyncio
import json
import os
import time
from urllib.request import ProxyHandler, Request, build_opener

SERVICE = "0000f000-0000-1000-8000-00805f9b34fb"
OUTPUT = "0000f001-0000-1000-8000-00805f9b34fb"
FIND_TIME = 20
BOOT_TIME = 45


class Failed(Exception):
    pass


class Frame:
    def __init__(self, host):
        self.url = host if "://" in host else f"http://{host}"
        self.opener = build_opener(ProxyHandler({}))

    def info(self):
        """Its system info, None while it doesn't answer."""
        try:
            with self.opener.open(f"{self.url}/api/system-info", timeout=3) as r:
                return json.load(r)
        except OSError:
            return None

    def sleep(self):
        request = Request(f"{self.url}/api/sleep", data=b"", method="POST")
        with self.opener.open(request, timeout=10):
            pass


class Radio:
    async def find(self, name, seconds):
        """The device that advertises exactly `name`, and the names seen."""
        from bleak import BleakScanner

        seen = set()

        # Not the name the computer remembers: phones match the advertised one
        def matches(_, advertisement):
            if advertisement.local_name:
                seen.add(advertisement.local_name)
            return advertisement.local_name == name

        device = await BleakScanner.find_device_by_filter(matches, timeout=seconds)
        return device, seen

    async def pulse(self, device):
        from bleak import BleakClient

        async with BleakClient(device, timeout=15) as client:
            output = client.services.get_service(SERVICE).get_characteristic(OUTPUT)
            ack = "write" in output.properties
            await client.write_gatt_char(output, b"\x01", response=ack)
            await asyncio.sleep(0.1)
            await client.write_gatt_char(output, b"\x00", response=ack)


async def until(check, seconds, clock=time.monotonic, pause=asyncio.sleep):
    deadline = clock() + seconds
    while True:
        result = await asyncio.to_thread(check)
        if result:
            return result
        if clock() >= deadline:
            return None
        await pause(1)


async def run(frame, radio, wait=until):
    before = frame.info()
    if not before:
        raise Failed("The frame doesn't answer. Wake it first.")
    wake = before.get("bt_wake") or {}
    if wake.get("mode") != "pulse" or not wake.get("name"):
        raise Failed("This frame has no built-in radio to wake it")

    frame.sleep()
    # Two misses: one may be the request before the network went down
    misses = 0

    def asleep():
        nonlocal misses
        misses = 0 if frame.info() else misses + 1
        return misses >= 2

    if not await wait(asleep, 60):
        raise Failed("The frame did not go to sleep")

    device, seen = await radio.find(wake["name"], FIND_TIME)
    if not device:
        raise Failed(f"No radio advertises {wake['name']!r}. Seen: {sorted(seen)}")
    if frame.info():
        raise Failed("The frame woke before the signal was sent")
    started = time.monotonic()
    await radio.pulse(device)
    after = await wait(frame.info, BOOT_TIME)
    if not after:
        raise Failed(f"The frame did not come online within {BOOT_TIME} s")
    if after.get("device_id") != before.get("device_id"):
        raise Failed("Another frame answered")
    if after.get("last_crash") != before.get("last_crash"):
        raise Failed("The frame crashed")
    return time.monotonic() - started


if __name__ == "__main__":
    try:
        took = asyncio.run(run(Frame(os.environ["FRAME_HOST"]), Radio()))
    except Failed as e:
        raise SystemExit(str(e))
    print(f"Online {took:.1f} s after the wake signal")
