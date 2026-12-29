"""Tests for generate_splash.py's screens (python3 -m unittest)."""

import gzip
import random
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

    def test_the_only_button_takes_it_too(self):
        self.assertEqual(gs.wake_key_phrase("button"), "the button")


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


class BackgroundTest(unittest.TestCase):
    WIDTH, HEIGHT = 400, 400

    def screen(self):
        """Random red and green dots around a white box, and where they are."""
        rng = random.Random(7)
        size = self.WIDTH * self.HEIGHT
        pixels = bytearray(rng.choice([3, 3, 3, 6]) for _ in range(size))
        plain = bytearray([1]) * size
        for y in range(40, 80):
            for x in range(50, 90):
                pixels[y * self.WIDTH + x] = 1
                plain[y * self.WIDTH + x] = 0
        return pixels, plain

    def test_the_tile_fills_evenly(self):
        ranks = gs.blue_noise_ranks()
        self.assertEqual(sorted(ranks), list(range(gs.TILE_SIZE**2)))
        # A quarter full, no 8x8 patch is empty or crowded, across the seams too
        n = gs.TILE_SIZE
        for y in range(n):
            for x in range(n):
                dots = sum(
                    ranks[(y + a) % n * n + (x + b) % n] < n * n // 4
                    for a in range(8)
                    for b in range(8)
                )
                self.assertIn(dots, range(12, 21))

    def test_keeps_the_colour_and_everything_drawn_on_it(self):
        pixels, plain = self.screen()
        out = gs.tile_background(pixels, plain, self.WIDTH, False)
        for before, after, background in zip(pixels, out, plain):
            if not background:
                self.assertEqual(before, after)
        for ink in (3, 6):
            self.assertAlmostEqual(
                out.count(ink) / len(out), pixels.count(ink) / len(out), delta=0.01
            )

    def test_repeats_so_that_it_compresses(self):
        pixels, plain = self.screen()
        out = gs.tile_background(pixels, plain, self.WIDTH, False)
        n = gs.TILE_SIZE
        self.assertEqual(out[: self.WIDTH], out[n * self.WIDTH : (n + 1) * self.WIDTH])
        self.assertLess(len(gzip.compress(out)) * 4, len(gzip.compress(pixels)))

    def test_gray_panels_keep_their_levels(self):
        pixels = bytearray([4, 5] * 5000)
        out = gs.tile_background(pixels, bytes([1]) * 10000, 100, True)
        self.assertEqual(set(out), {4, 5})

    def test_every_screen_has_the_plain_background(self):
        w, h = 1200, 1600
        for svg in (
            gs.generate_splash_svg(w, h, "Key")[0],
            gs.generate_setup_complete_svg(w, h)[0],
            gs.generate_wifi_rejected_svg(w, h, "Key")[0],
            gs.generate_hotspot_complete_svg(w, h, "Key")[0],
        ):
            self.assertIn(f'width="{w}" height="{h}" fill="{gs.BACKGROUND}"/>', svg)


class FourColorPanelTest(unittest.TestCase):
    def test_codes_have_whole_pixels_and_fit(self):
        w, h = BOARD_DIMENSIONS["picpak"]
        modules = gs.generate_qr_svg_path(gs.APP_URL, 1)[1]
        svg, x, y, size = gs.generate_splash_svg(w, h, "button")
        self.assertEqual(size, 3 * modules)
        self.assertIn(") scale(0.75)", svg)  # 4 units per module
        x, y, size = gs.generate_setup_complete_svg(w, h)[1:]
        self.assertGreaterEqual(size, 125)
        self.assertLess(y + size, h - 20)

    def test_dithering_leaves_no_dots_in_black_and_white(self):
        pixels = bytearray([3, 0, 3, 1, 2])
        out = gs.clean_flat(pixels, bytes([1, 1, 0, 0, 0]), bytes([0, 0, 1, 1, 0]))
        self.assertEqual(out, bytearray([0, 0, 1, 1, 2]))

    def test_screens_are_plain_black_with_white_text(self):
        svg = gs.flat_svg(gs.generate_splash_svg(400, 300, "button")[0])
        self.assertIn('width="400" height="300" fill="black"/>', svg)
        for text in svg.split("<text")[1:]:
            tag = text.split(">", 1)[0]
            self.assertNotIn("fill-opacity", tag)
            self.assertIn('fill="white"', tag)

    def test_uses_the_palette_the_firmware_reports(self):
        palette = gs.PALETTES[boards.BOARD_DISPLAY_TYPE["picpak"]]
        self.assertEqual(palette["blue"], palette["black"])
        self.assertEqual(palette["green"], palette["black"])
        source = (SCRIPTS.parent / "main/color_palette.c").read_text()
        source = source.split('"bwry"', 1)[1].split("}\n", 1)[0]
        for name in ("black", "white", "yellow", "red"):
            rgb = "{%(r)d, %(g)d, %(b)d}" % palette[name]
            self.assertIn(f"palette->{name} = (color_rgb_t){rgb};", source)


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
            ("paperlesspaper_openpaper7", "hold the Small Button for 5 seconds."),
        ):
            w, h = BOARD_DIMENSIONS[board]
            svg = gs.generate_wifi_rejected_svg(
                w,
                h,
                boards.BOARD_WIFI_SETUP_KEY[board],
                boards.BOARD_WIFI_SETUP_HOLD[board],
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
