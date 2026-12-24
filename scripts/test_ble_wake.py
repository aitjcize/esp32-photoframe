"""The Bluetooth wake device test (webapp/e2e/support/ble_wake.py), simulated."""

import asyncio
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "webapp/e2e/support"))

import ble_wake


class FakeFrame:
    def __init__(self, advertised="Frame DAFC8", boots=True, **info):
        self.advertised, self.boots, self.awake = advertised, boots, True
        self.reply = {
            "device_id": "a",
            "last_crash": None,
            "bt_wake": {"mode": "pulse", "name": "Frame DAFC8"},
            **info,
        }
        self.pulses = 0

    def info(self):
        return dict(self.reply) if self.awake else None

    def sleep(self):
        self.awake = False

    async def find(self, name, _):
        return (self if name == self.advertised else None), {self.advertised}

    async def pulse(self, _):
        self.pulses += 1
        self.awake = self.boots


async def wait(check, _):
    for _ in range(5):
        if result := check():
            return result


def run(frame):
    return asyncio.run(ble_wake.run(frame, frame, wait=wait))


class BleWake(unittest.TestCase):
    def test_a_sleeping_frame_wakes(self):
        frame = FakeFrame()
        run(frame)
        self.assertEqual((frame.pulses, frame.awake), (1, True))

    def fails(self, message, frame, pulses=0):
        with self.assertRaisesRegex(ble_wake.Failed, message):
            run(frame)
        self.assertEqual(frame.pulses, pulses)

    def test_a_name_cut_short_fails(self):
        # As the N32 did to "PhotoFrame DAFC8", which no phone then found
        self.fails("No radio advertises", FakeFrame(advertised="Frame DAF"))

    def test_a_frame_that_stays_off_fails(self):
        self.fails("did not come online", FakeFrame(boots=False), pulses=1)

    def test_a_frame_that_stays_awake_fails(self):
        frame = FakeFrame()
        frame.sleep = lambda: None
        self.fails("did not go to sleep", frame)

    def test_a_frame_without_a_radio_of_its_own_is_left_alone(self):
        for wake in (None, {"mode": "pulse", "mac": "AA:BB:CC:DD:EE:FF"}):
            frame = FakeFrame(bt_wake=wake)
            self.fails("no built-in radio", frame)
            self.assertTrue(frame.awake)


if __name__ == "__main__":
    unittest.main()
