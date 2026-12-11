"""Tests for generate_splash.py's screens (python3 -m unittest)."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import generate_splash as gs  # noqa: E402

from boards import BOARD_DIMENSIONS, BOARD_WAKE_KEY  # noqa: E402


class WakeKeyPhraseTest(unittest.TestCase):
    def test_named_keys_take_the(self):
        self.assertEqual(gs.wake_key_phrase("Green Button"), "the Green Button")
        self.assertEqual(gs.wake_key_phrase("BOOT button"), "the BOOT button")

    def test_numbered_buttons_do_not(self):
        self.assertEqual(gs.wake_key_phrase("Button 3"), "Button 3")


class SetupSplashTest(unittest.TestCase):
    def test_every_board_says_which_key_wakes_it(self):
        # The frame may sleep with its setup QR still showing
        for board, (w, h) in BOARD_DIMENSIONS.items():
            svg = gs.generate_splash_svg(w, h, BOARD_WAKE_KEY[board])[0]
            self.assertIn(
                f"Press {gs.wake_key_phrase(BOARD_WAKE_KEY[board])} to wake the frame",
                svg,
                board,
            )


if __name__ == "__main__":
    unittest.main()
