"""Tests for generate_splash.py's screens (python3 -m unittest)."""

import sys
import tempfile
import unittest
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS))

import generate_splash as gs  # noqa: E402

import boards  # noqa: E402
from boards import BOARD_DIMENSIONS, BOARD_WAKE_KEY  # noqa: E402


class WakeKeyPhraseTest(unittest.TestCase):
    def test_named_keys_take_the(self):
        self.assertEqual(gs.wake_key_phrase("Green Button"), "the Green Button")
        self.assertEqual(gs.wake_key_phrase("BOOT button"), "the BOOT button")

    def test_numbered_buttons_do_not(self):
        self.assertEqual(gs.wake_key_phrase("Button 3"), "Button 3")


class SetupSplashTest(unittest.TestCase):
    def test_ee05_uses_black_and_white_splash(self):
        board = "seeedstudio_xiao_ee05"
        self.assertEqual(BOARD_DIMENSIONS[board], (800, 480))
        self.assertEqual(gs.GRAY_LEVELS[gs.BOARD_DISPLAY_TYPE[board]], 2)

    def test_every_board_says_which_key_wakes_it(self):
        # The frame may sleep with its setup QR still showing
        for board, (w, h) in BOARD_DIMENSIONS.items():
            svg = gs.generate_splash_svg(w, h, BOARD_WAKE_KEY[board])[0]
            self.assertIn(
                f"Press {gs.wake_key_phrase(BOARD_WAKE_KEY[board])} to wake the frame",
                svg,
                board,
            )
            # The code sets the frame up over WiFi and over Bluetooth
            self.assertIn(">Scan to connect<", svg)
            self.assertNotIn("WiFi", svg.split("<svg", 1)[1].split("QR code -->")[-1])


class MetaHeaderTest(unittest.TestCase):
    def test_names_the_board_the_screens_are_for(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "splash_meta.h"
            gs.generate_meta_header(
                1, 2, 3, 4, 5, 6, "spectra6", "bloomin8_133_gen2", path
            )
            self.assertIn(
                '#define SPLASH_BOARD "bloomin8_133_gen2"\n', path.read_text()
            )

    def test_every_board_header_uses_that_name(self):
        # The firmware compares the two
        include = SCRIPTS.parent / "components/board_hal/include"
        for board in BOARD_DIMENSIONS:
            header = (include / f"board_{board}.h").read_text()
            self.assertIn(f'#define BOARD_HAL_NAME "{board}"', header)


class WifiRejectedTest(unittest.TestCase):
    def test_says_how_to_hold_the_key(self):
        for board, hold in (
            ("seeedstudio_xiao_ee02", "hold Button 3 for 5 seconds."),
            ("bloomin8_133_gen2", "hold the Power button for 10 seconds, twice."),
        ):
            w, h = BOARD_DIMENSIONS[board]
            svg = gs.generate_wifi_rejected_svg(
                w, h, BOARD_WAKE_KEY[board], boards.BOARD_WIFI_SETUP_HOLD[board]
            )[0]
            self.assertIn(hold, svg)


class HotspotCompleteTest(unittest.TestCase):
    def test_every_board_says_how_to_reach_its_hotspot(self):
        # The phone already knows the hotspot, so no QR code (#90)
        for board, (w, h) in BOARD_DIMENSIONS.items():
            svg, qr_x, qr_y, qr_size = gs.generate_hotspot_complete_svg(
                w, h, BOARD_WAKE_KEY[board]
            )
            self.assertIn("Setup Complete!", svg, board)
            self.assertIn(
                f"press {gs.wake_key_phrase(BOARD_WAKE_KEY[board])} to wake the frame",
                svg,
                board,
            )
            self.assertIn("http://192.168.4.1", svg, board)
            self.assertEqual((qr_x, qr_y, qr_size), (0, 0, 0), board)


if __name__ == "__main__":
    unittest.main()
