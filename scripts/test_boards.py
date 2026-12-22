"""Tests for boards.py's per-chip flash details and ci_boards.py (python3 -m unittest)."""

import contextlib
import io
import subprocess
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import ci_boards  # noqa: E402

import boards  # noqa: E402

C5 = "seeedstudio_xiao_esp32c5"


class ChipDetails(unittest.TestCase):
    def test_each_chip_family(self):
        self.assertEqual(
            boards.board_flash_args("seeedstudio_xiao_ee04"), ("esp32s3", "0x0")
        )
        self.assertEqual(
            boards.board_flash_args("m5stack_m5paper_v11"), ("esp32", "0x1000")
        )
        self.assertEqual(boards.board_flash_args(C5), ("esp32c5", "0x2000"))

    def test_web_flasher_chip_family(self):
        self.assertEqual(boards.board_chip_family("seeedstudio_xiao_ee04"), "ESP32-S3")
        self.assertEqual(boards.board_chip_family("m5stack_m5paper_v11"), "ESP32")
        self.assertEqual(boards.board_chip_family(C5), "ESP32-C5")

    def test_every_board_target_is_known(self):
        for board, target in boards.BOARD_TARGET.items():
            self.assertIn(target, boards._CHIP_FAMILY, board)

    def test_flash_size_from_the_board_defaults(self):
        self.assertEqual(boards.board_flash_size(C5), "8MB")
        self.assertEqual(boards.board_flash_size("seeedstudio_xiao_ee04"), "16MB")
        self.assertEqual(
            boards.board_flash_size("seeedstudio_reterminal_e1002"), "32MB"
        )


class CiBoards(unittest.TestCase):
    def listed(self, target, subset=False):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ci_boards.cmd_list(SimpleNamespace(target=target, subset=subset))
        return out.getvalue().split()

    def test_every_board_is_built_for_its_target(self):
        built = []
        for target in set(boards.BOARD_TARGET.values()):
            built += self.listed(target)
        self.assertEqual(sorted(built), sorted(boards.BOARD_TARGET))

    def test_the_pull_request_subset_builds_every_target(self):
        for target in set(boards.BOARD_TARGET.values()):
            self.assertTrue(self.listed(target, subset=True), target)
        self.assertEqual(self.listed("esp32c5", subset=True), [C5])

    def test_workflow_matrix_has_every_target(self):
        workflow = (
            Path(__file__).resolve().parent.parent / ".github/workflows/build.yml"
        ).read_text()
        for target in set(boards.BOARD_TARGET.values()):
            self.assertRegex(workflow, rf"target: \[[^\]]*\b{target}\b")

    def test_package_merges_at_the_chips_offsets(self):
        with mock.patch.object(subprocess, "run") as run, mock.patch(
            "shutil.copy"
        ), mock.patch("os.makedirs"):
            ci_boards.cmd_package(
                SimpleNamespace(board=C5, build_dir="out", version="v1.0.0")
            )
        cmd = run.call_args.args[0]
        self.assertEqual(cmd[cmd.index("--chip") + 1], "esp32c5")
        self.assertEqual(cmd[cmd.index("--flash_size") + 1], "8MB")
        self.assertEqual(cmd[cmd.index("8MB") + 1], "0x2000")


if __name__ == "__main__":
    unittest.main()
