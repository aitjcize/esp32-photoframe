#!/usr/bin/env python3
"""Board lists and release packaging for CI (.github/workflows/build.yml).

ci_boards.py list --target esp32s3 [--subset]
    Boards built for one chip, space separated. --subset keeps one board
    per panel driver (pull requests build these; main and tags build all).

ci_boards.py package --board B --build-dir out/B --version V
    Merge the board's bootloader, partition table and app into the
    firmware/ and elf/ files the release, web flasher and OTA use.
"""

import argparse
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import boards  # noqa: E402

# One board per panel driver and chip: enough to compile every driver and
# board HAL path on a pull request.
PR_SUBSET = {
    "waveshare_photopainter_73",  # ED2208-GCA, AXP2101, SDIO card
    "seeedstudio_xiao_ee02",  # ED2208-NCA (13.3")
    "seeedstudio_xiao_ee03",  # IT8951 on a XIAO
    "seeedstudio_xiao_ee05",  # SSD1677 and the shared EE04/EE05 HAL
    "seeedstudio_reterminal_e1001",  # UC8179
    "seeedstudio_reterminal_sticky",  # SSD1677 / SSD2677, BQ27220
    "seeedstudio_reterminal_e1003",  # IT8951, SY6974B
    "m5stack_m5paper_v11",  # the ESP32 build
    "generic_esp32s3",  # RMT (the RGB LED)
    "seeedstudio_xiao_esp32c5",  # the ESP32-C5 (RISC-V) build
    "paperlesspaper_openpaper7",  # the ESP32-C6 build, without PSRAM
    "picpak",  # the ESP32-C3 build, HX8717
    "bloomin8_133_gen2",  # power, keys and alarm on a companion MCU
}


def cmd_list(args):
    ids = [
        b["id"]
        for b in boards.BOARDS
        if not b.get("unlisted") and boards.BOARD_TARGET[b["id"]] == args.target
    ]
    if args.subset:
        ids = [b for b in ids if b in PR_SUBSET]
    print(" ".join(ids))


def cmd_package(args):
    chip, bootloader_offset = boards.board_flash_args(args.board)
    build = args.build_dir
    os.makedirs("firmware", exist_ok=True)
    os.makedirs("elf", exist_ok=True)
    subprocess.run(
        [
            "esptool.py",
            "--chip",
            chip,
            "merge-bin",
            "-o",
            f"firmware/photoframe-firmware-{args.board}-merged.bin",
            "--flash_mode",
            "dio",
            "--flash_freq",
            "80m",
            "--flash_size",
            boards.board_flash_size(args.board),
            bootloader_offset,
            os.path.join(build, "bootloader", "bootloader.bin"),
            "0x8000",
            os.path.join(build, "partition_table", "partition-table.bin"),
            "0x20000",
            os.path.join(build, "esp32-photoframe.bin"),
        ],
        check=True,
    )
    shutil.copy(
        os.path.join(build, "esp32-photoframe.bin"),
        f"firmware/esp32-photoframe-{args.board}.bin",
    )
    # Symbols for decoding crash reports (docs/DEV.md)
    shutil.copy(
        os.path.join(build, "esp32-photoframe.elf"),
        f"elf/{args.board}-{args.version}.elf",
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("list")
    p.add_argument("--target", required=True)
    p.add_argument("--subset", action="store_true")
    p.set_defaults(func=cmd_list)
    p = sub.add_parser("package")
    p.add_argument("--board", required=True, choices=sorted(boards.BOARD_TARGET))
    p.add_argument("--build-dir", required=True)
    p.add_argument("--version", required=True)
    p.set_defaults(func=cmd_package)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
