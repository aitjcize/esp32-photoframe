"""Tests for boards.py's per-chip flash details and ci_boards.py (python3 -m unittest)."""

import contextlib
import io
import re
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


class BluetoothWake(unittest.TestCase):
    def test_boards_say_whether_it_can_be_configured(self):
        include = Path(boards.__file__).resolve().parent.parent / (
            "components/board_hal/include"
        )
        fixed, builtin, configurable = set(), set(), set()
        for board in (b["id"] for b in boards.BOARDS):
            header = (include / f"board_{board}.h").read_text()
            if "#define BOARD_HAL_BT_WAKE_FIXED" in header:
                fixed.add(board)
                self.assertNotIn("#define BOARD_HAL_BT_WAKE_PINS", header)
            if "#define BOARD_HAL_BT_WAKE_BUILTIN" in header:
                builtin.add(board)
                self.assertIn("#define BOARD_HAL_BT_WAKE_PINS", header)
            if "#define BOARD_HAL_BT_WAKE_PINS" in header:
                configurable.add(board)
        # Other ready-made frames have no radio that could wake them
        self.assertEqual(
            configurable - builtin,
            {
                "generic_esp32s3",
                "seeedstudio_xiao_ee02",
                "seeedstudio_xiao_ee03",
                "seeedstudio_xiao_ee04",
                "seeedstudio_xiao_ee05",
            },
        )
        self.assertEqual(fixed, {"bloomin8_133_gen2"})
        self.assertEqual(builtin, {"bloomin8_133_gen1"})


class Tailscale(unittest.TestCase):
    def test_c5_boards_with_room_have_the_same_client_settings(self):
        root = Path(boards.__file__).resolve().parent.parent
        include = root / "components/board_hal/include"
        opted_in = {
            b["id"]
            for b in boards.BOARDS
            if "#define BOARD_HAL_TAILSCALE\n"
            in (include / f"board_{b['id']}.h").read_text()
        }
        # The XIAO ESP32-C5's 2.5 MiB app slots are too small for it
        self.assertEqual(opted_in, {"bloomin8_133_gen2"})

        def settings(chip):
            lines = (root / f"sdkconfig.defaults.{chip}").read_text().splitlines()
            prefixes = ("CONFIG_ML_", "CONFIG_ESP_NETIF_", "CONFIG_LWIP_HOOK_")
            return {line for line in lines if line.startswith(prefixes)}

        # Without it the frame crashes when the tunnel comes up
        self.assertIn("CONFIG_ESP_NETIF_BRIDGE_EN=y", settings("esp32s3"))
        self.assertEqual(settings("esp32c5"), settings("esp32s3"))

    def test_tls_uses_psram_on_every_board(self):
        """Internal RAM can't hold TLS next to the Tailscale client."""
        root = Path(boards.__file__).resolve().parent.parent
        setting = "CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y"
        self.assertIn(setting, (root / "sdkconfig.defaults").read_text().splitlines())
        overrides = [
            *root.glob("sdkconfig.defaults.*"),
            *(root / "boards").glob("sdkconfig.defaults.*"),
        ]
        self.assertGreater(len(overrides), len(boards.BOARDS))
        for path in overrides:
            self.assertNotRegex(path.read_text(), r"MBEDTLS_\w+_MEM_ALLOC", path.name)


class Storage(unittest.TestCase):
    def test_boards_list_the_sd_card_their_driver_mounts(self):
        root = Path(boards.__file__).resolve().parent.parent
        kconfig = (root / "components/board_hal/Kconfig").read_text()
        for board in boards.BOARDS:
            entry = re.search(
                rf"config BOARD_DRIVER_{board['id'].upper()}\n(.*?)\n\s*help",
                kconfig,
                re.S,
            )
            self.assertIsNotNone(entry, board["id"])
            self.assertEqual(
                "select SDCARD_DRIVER_" in entry[1],
                "SD" in board["storage"],
                board["id"],
            )


class DefaultOrientation(unittest.TestCase):
    def test_boards_hang_the_way_they_say(self):
        include = (
            Path(__file__).resolve().parent.parent / "components/board_hal/include"
        )
        portrait = set()
        for board in boards.BOARD_TARGET:
            header = (include / f"board_{board}.h").read_text()
            found = re.findall(
                r"^#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_(\w+)$",
                header,
                re.M,
            )
            self.assertEqual(len(found), 1, board)
            if found == ["PORTRAIT"]:
                portrait.add(board)
        self.assertEqual(
            portrait,
            {
                "bloomin8_133_gen1",
                "bloomin8_133_gen2",
                "seeedstudio_xiao_ee02",
                "seeedstudio_reterminal_e1004",
                "waveshare_epaper_133e6",
            },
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

    def test_canvas_gen2_is_released(self):
        board = "bloomin8_133_gen2"
        self.assertEqual(boards.BOARD_DIMENSIONS[board], (1200, 1600))
        self.assertEqual(boards.BOARD_TARGET[board], "esp32c5")
        self.assertEqual(boards.board_flash_size(board), "16MB")
        self.assertEqual(boards.board_flash_args(board), ("esp32c5", "0x2000"))
        self.assertIn(board, self.listed("esp32c5"))

    def test_openpaper7_is_released_for_the_esp32c6(self):
        board = "paperlesspaper_openpaper7"
        self.assertEqual(boards.BOARD_DIMENSIONS[board], (800, 480))
        self.assertEqual(boards.board_flash_size(board), "4MB")
        self.assertEqual(boards.board_flash_args(board), ("esp32c6", "0x0"))
        self.assertEqual(boards.board_chip_family(board), "ESP32-C6")
        self.assertEqual(self.listed("esp32c6"), [board])

    def test_waveshare_133e6_is_released(self):
        board = "waveshare_epaper_133e6"
        self.assertEqual(boards.BOARD_DIMENSIONS[board], (1200, 1600))
        self.assertEqual(boards.BOARD_DISPLAY_TYPE[board], "spectra6")
        self.assertEqual(boards.board_flash_size(board), "32MB")
        self.assertEqual(boards.board_flash_args(board), ("esp32s3", "0x0"))
        self.assertIn(board, self.listed("esp32s3"))

    def test_picpak_is_released_for_the_esp32c3(self):
        board = "picpak"
        self.assertEqual(boards.BOARD_DIMENSIONS[board], (400, 300))
        self.assertEqual(boards.BOARD_DISPLAY_TYPE[board], "bwry")
        self.assertEqual(boards.board_flash_size(board), "16MB")
        self.assertEqual(boards.board_flash_args(board), ("esp32c3", "0x0"))
        self.assertEqual(boards.board_chip_family(board), "ESP32-C3")
        self.assertEqual(self.listed("esp32c3"), [board])

    def test_every_released_board_is_built_for_its_target(self):
        built = []
        for target in set(boards.BOARD_TARGET.values()):
            built += self.listed(target)
        released = [b["id"] for b in boards.BOARDS if not b.get("unlisted")]
        self.assertEqual(sorted(built), sorted(released))

    def test_the_pull_request_subset_builds_every_target(self):
        for target in set(boards.BOARD_TARGET.values()):
            self.assertTrue(self.listed(target, subset=True), target)
        self.assertEqual(
            sorted(self.listed("esp32c5", subset=True)), ["bloomin8_133_gen2", C5]
        )

    def test_the_site_serves_every_released_board(self):
        workflow = (
            Path(__file__).resolve().parent.parent / ".github/workflows/build.yml"
        ).read_text()
        served = workflow.split('BOARDS="', 1)[1].split('"', 1)[0].split()
        released = [b["id"] for b in boards.BOARDS if not b.get("unlisted")]
        self.assertEqual(sorted(served), sorted(released))

    def test_a_release_carries_every_released_board(self):
        workflow = (
            Path(__file__).resolve().parent.parent / ".github/workflows/build.yml"
        ).read_text()
        files, body = workflow.split("name: Create Release", 1)[1].split("body: |", 1)
        for board in (b["id"] for b in boards.BOARDS if not b.get("unlisted")):
            for name in (
                f"/photoframe-firmware-{board}-merged.bin\n",
                f"/esp32-photoframe-{board}.bin\n",
                f"/{board}-${{{{ github.ref_name }}}}.elf\n",
            ):
                self.assertIn(name, files)
            self.assertIn(f"`photoframe-firmware-{board}-merged.bin`", body)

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
