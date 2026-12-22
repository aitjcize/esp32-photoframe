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

        csv = gp.generate_csv(True, 16)
        self.assertIn("panel,    data, 0x40,    0x1f000, 0x1000,", csv)
        self.assertEqual(gp.PANEL_PARTITION_OFFSET, 0x1F000)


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

    def manifests(self, board, table, is_dev=False):
        with tempfile.TemporaryDirectory() as d:
            demo = Path(d)
            (demo / "fw-partition-table.bin").write_bytes(table)
            written = gm.generate_panel_manifests(
                demo, self.PARTS, "v9.9.9", board, is_dev
            )
            out = {p.name: json.loads(p.read_text()) for p in written}
            images = {p.name: p.read_bytes() for p in demo.glob("panel-*.bin")}
            return out, images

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
            ["generic_esp32s3", "seeedstudio_xiao_ee03", "seeedstudio_xiao_ee04"],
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
