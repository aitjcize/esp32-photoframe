"""Tests for boards.py's per-chip flash details and ci_boards.py (python3 -m unittest)."""

import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import ci_boards  # noqa: E402
import launch_demo  # noqa: E402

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


class DemoFirmware(unittest.TestCase):
    def test_local_demo_skips_a_board_with_no_stable_or_dev_image(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "scripts").mkdir()
            (root / "scripts/generate_manifests.py").touch()
            available = "seeedstudio_xiao_ee04"
            dest = root / "demo" / available
            dest.mkdir(parents=True)
            (dest / f"photoframe-firmware-{available}-dev.bin").touch()
            with mock.patch.object(subprocess, "run") as run:
                run.return_value.stdout = ""
                self.assertTrue(launch_demo.generate_manifests(root, [C5, available]))
                run.assert_called_once()
                self.assertIn(available, run.call_args.args[0])

    def test_each_target_is_built_and_packaged_in_isolation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("main", "boards", "components", "scripts"):
                (root / name).mkdir()
            for name in (
                "CMakeLists.txt",
                "sdkconfig.defaults",
                "sdkconfig.defaults.esp32s3",
                "sdkconfig.defaults.esp32c5",
                "sdkconfig",
            ):
                (root / name).touch()
            (root / "main/splash_data").mkdir()
            (root / "main/splash_data/stale").touch()

            def run(cmd, *, cwd, check, **kwargs):
                self.assertNotEqual(cwd, root)
                self.assertFalse((cwd / "sdkconfig").exists())
                self.assertTrue((cwd / "sdkconfig.defaults.esp32s3").exists())
                self.assertTrue((cwd / "sdkconfig.defaults.esp32c5").exists())
                self.assertFalse((cwd / "main/splash_data/stale").exists())
                self.assertEqual(cmd[cmd.index("--board") + 1], board)
                if "firmware" in cmd:
                    self.assertEqual(Path(cmd[1]).name, "build.py")
                    (cwd / "build").mkdir()
                    (cwd / "build/target").write_text(board)

            def package(build_dir, out_dir, target):
                self.assertEqual((build_dir / "target").read_text(), target)
                (out_dir / f"photoframe-firmware-{target}-merged.bin").write_text(
                    target
                )
                return True

            for board in (C5, "seeedstudio_xiao_ee04"):
                dest = root / "demo" / board
                dest.mkdir(parents=True)
                stable = dest / f"photoframe-firmware-{board}-merged.bin"
                stable.write_text("stable")
                with mock.patch.object(subprocess, "run", side_effect=run), mock.patch(
                    "generate_manifests.copy_firmware_to_demo", side_effect=package
                ):
                    self.assertTrue(launch_demo.build_firmware(root, board))
                self.assertEqual(stable.read_text(), "stable")
                self.assertEqual(
                    (dest / f"photoframe-firmware-{board}-dev.bin").read_text(), board
                )


class CiBoards(unittest.TestCase):
    def listed(self, target, subset=False):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ci_boards.cmd_list(SimpleNamespace(target=target, subset=subset))
        return out.getvalue().split()

    def test_canvas_gen1_is_local_only(self):
        board = "bloomin8_133_gen1"
        self.assertEqual(boards.BOARD_DIMENSIONS[board], (1200, 1600))
        self.assertEqual(boards.BOARD_TARGET[board], "esp32s3")
        self.assertEqual(boards.board_flash_size(board), "16MB")
        self.assertNotIn(board, self.listed("esp32s3"))

    def test_every_released_board_is_built_for_its_target(self):
        built = []
        for target in set(boards.BOARD_TARGET.values()):
            built += self.listed(target)
        released = [b["id"] for b in boards.BOARDS if not b.get("experimental")]
        self.assertEqual(sorted(built), sorted(released))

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
