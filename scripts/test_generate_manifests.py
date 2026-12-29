"""Tests for generate_manifests.py's per-panel manifests (python3 -m unittest)."""

import json
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import generate_manifests as gm  # noqa: E402

from boards import BOARDS  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


def entry(name, type_, subtype, offset, size):
    """One 32-byte entry of a binary partition table."""
    return (
        b"\xaa\x50"
        + bytes([type_, subtype])
        + offset.to_bytes(4, "little")
        + size.to_bytes(4, "little")
        + name.encode().ljust(16, b"\0")
        + b"\0" * 4
    )


OLD_TABLE = (
    entry("nvs", 1, 2, 0x9000, 0x6000)
    + entry("coredump", 1, 3, 0x12000, 0xE000)
    + entry("ota_0", 0, 0x10, 0x20000, 0x380000)
    + b"\xff" * 32
)
NEW_TABLE = (
    entry("nvs", 1, 2, 0x9000, 0x6000)
    + entry("coredump", 1, 3, 0x12000, 0xD000)
    + entry("panel", 1, 0x40, 0x1F000, 0x1000)
    + entry("ota_0", 0, 0x10, 0x20000, 0x380000)
    + b"\xff" * 32
)


class PanelPartition(unittest.TestCase):
    def test_finds_the_panel_partition(self):
        self.assertEqual(gm.panel_partition_offset(NEW_TABLE), 0x1F000)

    def test_firmware_from_before_the_panel_choice_has_none(self):
        self.assertIsNone(gm.panel_partition_offset(OLD_TABLE))
        self.assertIsNone(gm.panel_partition_offset(b"\xff" * 64))

    def test_the_partition_generator_makes_one(self):
        import generate_partitions as gp

        csv = gp.generate_csv(True, False, 16)
        self.assertIn("panel,    data, 0x40,    0x1f000, 0x1000,", csv)
        self.assertEqual(gp.PANEL_PARTITION_OFFSET, 0x1F000)

    def test_storage_on_external_flash_leaves_the_chip_to_the_app(self):
        import generate_partitions as gp

        csv = gp.generate_csv(True, True, 4)
        apps = [
            [int(v, 16) for v in line.split(",")[3:5]]
            for line in csv.splitlines()
            if line.startswith("ota_")
        ]
        self.assertEqual(apps, [[0x20000, 0x1F0000], [0x210000, 0x1F0000]])
        self.assertNotIn("storage", csv)


class PanelImage(unittest.TestCase):
    def test_the_image_main_panel_hint_reads(self):
        image = gm.panel_hint_image("7in5_gray4")
        self.assertEqual(len(image), 0x1000)
        self.assertEqual(image[:19], b"PFPANEL17in5_gray4\0")
        self.assertEqual(set(image[19:]), {0xFF})


class PanelManifests(unittest.TestCase):
    PARTS = [
        {"path": "fw-bootloader.bin", "offset": 0x0},
        {"path": "fw-partition-table.bin", "offset": 0x8000},
        {"path": "fw-otadata.bin", "offset": 0xF000},
        {"path": "fw-app.bin", "offset": 0x20000},
    ]

    def manifests(self, board, table, is_dev=False, app=b""):
        with tempfile.TemporaryDirectory() as d:
            demo = Path(d)
            (demo / "fw-partition-table.bin").write_bytes(table)
            (demo / "fw-app.bin").write_bytes(app)
            written = gm.generate_panel_manifests(
                demo, self.PARTS, "v9.9.9", board, is_dev
            )
            out = {p.name: json.loads(p.read_text()) for p in written}
            images = {p.name: p.read_bytes() for p in demo.glob("panel-*.bin")}
            return out, images

    def test_ee02_only_offers_panels_with_a_matching_driver(self):
        board = "seeedstudio_xiao_ee02"
        old = b"13in3_spectra6\0"
        self.assertEqual(self.manifests(board, NEW_TABLE, app=old), ({}, {}))
        for dev in (False, True):
            out, images = self.manifests(
                board, NEW_TABLE, dev, old + b"7in09_spectra6\0"
            )
            suffix = "-dev" if dev else ""
            for panel in ("13in3_spectra6", "7in09_spectra6"):
                self.assertIn(f"manifest{suffix}-{panel}.json", out)
                self.assertEqual(
                    images[f"panel-{panel}.bin"], gm.panel_hint_image(panel)
                )

    def test_ee02_downgrade_removes_only_the_affected_manifests(self):
        board = "seeedstudio_xiao_ee02"
        with tempfile.TemporaryDirectory() as d:
            demo = Path(d)
            (demo / "fw-partition-table.bin").write_bytes(NEW_TABLE)
            (demo / "fw-app.bin").write_bytes(b"7in09_spectra6\0")
            stable = gm.generate_panel_manifests(demo, self.PARTS, "v3", board)
            dev = gm.generate_panel_manifests(demo, self.PARTS, "dev", board, True)
            (demo / "fw-app.bin").write_bytes(b"13in3_spectra6\0")
            gm.generate_panel_manifests(demo, self.PARTS, "v2", board)
            self.assertFalse(any(p.exists() for p in stable))
            self.assertTrue(all(p.exists() for p in dev))
            gm.generate_panel_manifests(demo, self.PARTS, "older-dev", board, True)
            self.assertFalse(any(p.exists() for p in dev))

    def test_ee05_panel_hints(self):
        out, images = self.manifests("seeedstudio_xiao_ee05", NEW_TABLE)
        for panel in ("4in26_bw", "7in5_gray4", "7in5_bw"):
            build = out[f"manifest-{panel}.json"]["builds"][0]
            self.assertEqual(build["chipFamily"], "ESP32-S3")
            self.assertEqual(images[f"panel-{panel}.bin"], gm.panel_hint_image(panel))
        self.assertNotIn("manifest-7in3_spectra6.json", out)

    def test_one_manifest_per_panel_writing_its_image(self):
        out, images = self.manifests("seeedstudio_xiao_ee04", NEW_TABLE)
        self.assertEqual(
            sorted(out),
            [
                "manifest-7in3_spectra6.json",
                "manifest-7in5_bw.json",
                "manifest-7in5_gray4.json",
            ],
        )
        parts = out["manifest-7in5_bw.json"]["builds"][0]["parts"]
        self.assertEqual(parts[:4], self.PARTS)
        self.assertEqual(parts[4], {"path": "panel-7in5_bw.bin", "offset": 0x1F000})
        self.assertEqual(images["panel-7in5_bw.bin"], gm.panel_hint_image("7in5_bw"))

    def test_dev_manifests_are_named_apart(self):
        out, _ = self.manifests("seeedstudio_xiao_ee03", NEW_TABLE, is_dev=True)
        self.assertEqual(
            sorted(out),
            ["manifest-dev-10in3_ed103tc2.json", "manifest-dev-10in3_es103tc1.json"],
        )

    def test_none_for_a_board_built_around_one_panel(self):
        out, images = self.manifests("seeedstudio_reterminal_e1002", NEW_TABLE)
        self.assertEqual(out, {})
        self.assertEqual(images, {})

    def test_none_for_firmware_without_the_panel_partition(self):
        out, _ = self.manifests("seeedstudio_xiao_ee04", OLD_TABLE)
        self.assertEqual(out, {})


class ChipLayouts(unittest.TestCase):
    """Each chip's bootloader offset, in the merged image and the manifest."""

    def merged(self, bootloader_offset):
        image = bytearray(b"\xff" * (gm.APP_OFFSET + 16))
        image[bootloader_offset] = 0xE9
        image[
            gm.PARTITION_TABLE_OFFSET : gm.PARTITION_TABLE_OFFSET + len(NEW_TABLE)
        ] = NEW_TABLE
        image[gm.APP_OFFSET] = 0xE9
        return bytes(image)

    def split(self, board, image):
        with tempfile.TemporaryDirectory() as d:
            demo = Path(d)
            (demo / "fw-merged.bin").write_bytes(image)
            parts = gm.split_merged_firmware(demo, "fw-merged.bin", board)
            sizes = {p["path"]: (demo / p["path"]).stat().st_size for p in parts}
            return parts, sizes

    def test_the_c5_bootloader_starts_at_0x2000(self):
        parts, sizes = self.split("seeedstudio_xiao_esp32c5", self.merged(0x2000))
        self.assertEqual(parts[0], {"path": "fw-bootloader.bin", "offset": 0x2000})
        self.assertEqual(sizes["fw-bootloader.bin"], gm.PARTITION_TABLE_OFFSET - 0x2000)

    def test_a_c5_image_is_not_split_at_another_chips_offset(self):
        with self.assertRaises(ValueError):
            self.split("seeedstudio_xiao_ee04", self.merged(0x2000))

    def test_dev_manifest_reports_the_embedded_version_even_on_a_tag(self):
        board = "seeedstudio_xiao_esp32c5"
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            for version in ("dev-0123abc", "v2.27.0"):
                app = bytearray(112)
                app[0] = 0xE9
                app[32:36] = bytes.fromhex("3254cdab")
                app[48:80] = version.encode().ljust(32, b"\0")
                app[80:112] = b"esp32-photoframe".ljust(32, b"\0")
                (dest / f"photoframe-firmware-{board}-dev.bin").write_bytes(
                    self.merged(0x2000)[: gm.APP_OFFSET] + app
                )
                with mock.patch.object(
                    gm.version_module, "get_dev_version", return_value="dev-fffffff"
                ):
                    self.assertTrue(
                        gm.generate_manifests(
                            dest, board, dev_mode=True, stable_version="v2.26.0"
                        )
                    )
                self.assertEqual(
                    json.loads((dest / "manifest-dev.json").read_text())["version"],
                    version,
                )

    def test_the_c5_manifest_names_its_chip(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "manifest.json"
            gm.generate_manifest(path, "v9.9.9", [], "seeedstudio_xiao_esp32c5")
            build = json.loads(path.read_text())["builds"][0]
        self.assertEqual(build["chipFamily"], "ESP32-C5")

    def test_a_local_c5_merge(self):
        self.assertEqual(
            LocalMerge.merge_args("seeedstudio_xiao_esp32c5"),
            ("esp32c5", "8MB", "0x2000"),
        )


class LocalMerge(unittest.TestCase):
    """copy_firmware_to_demo merges a local build the way CI's ci_boards.py does."""

    @staticmethod
    def merge_args(board):
        """(chip, flash size, bootloader offset) esptool merges the build at."""
        with tempfile.TemporaryDirectory() as d:
            build = Path(d) / "build"
            for f in [
                "bootloader/bootloader.bin",
                "partition_table/partition-table.bin",
                "esp32-photoframe.bin",
            ]:
                (build / f).parent.mkdir(parents=True, exist_ok=True)
                (build / f).write_bytes(b"\xe9")
            with mock.patch.object(gm.subprocess, "run") as run:
                assert gm.copy_firmware_to_demo(build, d, board)
        cmd = run.call_args.args[0]
        size = cmd.index("--flash-size")
        return cmd[cmd.index("--chip") + 1], cmd[size + 1], cmd[size + 2]

    def test_at_the_boards_flash_size(self):
        self.assertEqual(
            self.merge_args("seeedstudio_reterminal_e1002"), ("esp32s3", "32MB", "0x0")
        )
        self.assertEqual(
            self.merge_args("m5stack_m5paper_v11"), ("esp32", "16MB", "0x1000")
        )


class BoardPanelsMatchTheFirmware(unittest.TestCase):
    """boards.json's panels are the firmware's board_hal_get_panels(), in order."""

    def test_each_listed_board(self):
        listed = [b for b in BOARDS if "panels" in b]
        self.assertEqual(
            sorted(b["id"] for b in listed),
            [
                "generic_esp32s3",
                "seeedstudio_xiao_ee02",
                "seeedstudio_xiao_ee03",
                "seeedstudio_xiao_ee04",
                "seeedstudio_xiao_ee05",
            ],
        )
        for board in listed:
            source = (
                ROOT / "components/board_hal/src" / f"driver_{board['id']}.c"
            ).read_text()
            block = re.search(r"s_panels\[\] = \{(.*?)\};", source, re.S).group(1)
            firmware = re.findall(r"&epaper_panel_(\w+),", block)
            self.assertEqual([p["id"] for p in board["panels"]], firmware, board["id"])


if __name__ == "__main__":
    unittest.main()
