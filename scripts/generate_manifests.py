#!/usr/bin/env python3
"""
Generate ESP Web Tools manifests for firmware flashing.

Usage:
    python generate_manifests.py                    # Generate manifests
    python generate_manifests.py --dev              # Generate both stable and dev
    python generate_manifests.py --no-copy          # Skip copying firmware
"""

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

# Import version detection functions from get_version module
import get_version as version_module

import boards
from boards import SUPPORTED_BOARDS, board_chip_family, board_flash_args

# Flash layout shared by every board (scripts/generate_partitions.py). The web
# flasher writes the image in parts so it never touches nvs (0x9000-0xf000):
# the merged binary pads the gaps between its parts with 0xFF, so flashing it
# at 0x0 erases every setting, WiFi included, even with "erase" unchecked.
PARTITION_TABLE_OFFSET = 0x8000
PARTITION_TABLE_SIZE = 0x1000
OTADATA_OFFSET = 0xF000
OTADATA_SIZE = 0x2000
APP_OFFSET = 0x20000

# The panel image (main/panel_hint.h): the magic, the panel id and a NUL, the
# rest of the 4 KiB sector erased
PANEL_HINT_MAGIC = b"PFPANEL1"
PANEL_HINT_SIZE = 0x1000


def check_firmware_exists(firmware_path):
    """Check if firmware file exists."""
    if not os.path.exists(firmware_path):
        print(f"Warning: Firmware file not found: {firmware_path}")
        print("Please build the firmware first with: idf.py build")
        return False
    return True


def copy_firmware_to_demo(build_dir, demo_dir, board):
    """Copy firmware files from build directory to demo."""
    import shutil

    # Source files
    bootloader = os.path.join(build_dir, "bootloader", "bootloader.bin")
    partition_table = os.path.join(build_dir, "partition_table", "partition-table.bin")
    app_bin = os.path.join(build_dir, "esp32-photoframe.bin")

    # Check if files exist
    if not all(os.path.exists(f) for f in [bootloader, partition_table, app_bin]):
        print("Error: Firmware files not found. Please build first with: idf.py build")
        return False

    # Create merged firmware using esptool
    merged_bin = os.path.join(demo_dir, f"photoframe-firmware-{board}-merged.bin")

    # The target chip decides both the esptool chip name and where the
    # 2nd-stage bootloader lives (0x1000 on the ESP32, 0x2000 on the C5, 0x0
    # on the S3).
    chip, bootloader_offset = board_flash_args(board)

    try:
        subprocess.run(
            [
                "esptool",
                "--chip",
                chip,
                "merge-bin",
                "-o",
                merged_bin,
                "--flash-mode",
                "dio",
                "--flash-freq",
                "80m",
                "--flash-size",
                boards.board_flash_size(board),
                bootloader_offset,
                bootloader,
                "0x8000",
                partition_table,
                "0x20000",
                app_bin,
            ],
            check=True,
        )

        print(f"Created merged firmware: {merged_bin}")
        return True
    except subprocess.CalledProcessError as e:
        print(f"Error creating merged firmware: {e}")
        return False


def split_merged_firmware(demo_path, merged_file, board):
    """Split a merged binary into the parts the web flasher writes.

    Returns the manifest's parts list. The merged binary is the only per-board
    image a release carries, so the stable firmware is split from it too.
    """
    data = (demo_path / merged_file).read_bytes()
    bootloader_offset = int(board_flash_args(board)[1], 16)
    stem = Path(merged_file).stem.removesuffix("-merged")

    bootloader = data[bootloader_offset:PARTITION_TABLE_OFFSET]
    partition_table = data[
        PARTITION_TABLE_OFFSET : PARTITION_TABLE_OFFSET + PARTITION_TABLE_SIZE
    ]
    app = data[APP_OFFSET:]
    if (
        bootloader[:1] != b"\xe9"
        or partition_table[:2] != b"\xaa\x50"
        or app[:1] != b"\xe9"
    ):
        raise ValueError(f"{merged_file} does not look like a merged firmware image")

    # A blank otadata boots ota_0, where the app is written; left alone, a
    # frame that last updated over the air would keep booting ota_1.
    parts = [
        (f"{stem}-bootloader.bin", bootloader_offset, bootloader),
        (f"{stem}-partition-table.bin", PARTITION_TABLE_OFFSET, partition_table),
        (f"{stem}-otadata.bin", OTADATA_OFFSET, b"\xff" * OTADATA_SIZE),
        (f"{stem}-app.bin", APP_OFFSET, app),
    ]
    for name, _, content in parts:
        (demo_path / name).write_bytes(content)
    return [{"path": name, "offset": offset} for name, offset, _ in parts]


def panel_partition_offset(partition_table):
    """Offset of the "panel" partition in a binary partition table, or None.

    Each entry is 32 bytes: the magic AA 50, type, subtype, offset and size
    (little-endian), then a 16-byte name. Firmware from before the panel
    choice has no such partition, so no per-panel manifest is made for it.
    """
    for i in range(0, len(partition_table) - 31, 32):
        entry = partition_table[i : i + 32]
        if entry[:2] != b"\xaa\x50":
            break
        name = entry[12:28].split(b"\0", 1)[0]
        if name == b"panel":
            return int.from_bytes(entry[4:8], "little")
    return None


def panel_hint_image(panel_id):
    """The panel image the firmware reads at boot (main/panel_hint.c)."""
    data = PANEL_HINT_MAGIC + panel_id.encode("ascii") + b"\0"
    return data + b"\xff" * (PANEL_HINT_SIZE - len(data))


def generate_panel_manifests(demo_path, parts, version, board, is_dev=False):
    """One manifest per panel, for a board that drives more than one.

    Each writes the firmware plus the panel image, so a new frame drives the
    panel fitted from its first boot (a 7.5" panel on a XIAO EE04 can't show
    the setup screen on the board's default driver). Nothing is made for
    firmware without the "panel" partition.
    """
    panels = boards.BOARDS_BY_ID[board].get("panels", [])
    if len(panels) < 2:
        return []
    # A local demo can reuse this directory after a downgrade. Never keep
    # offering the previous build's panels on the replaced channel.
    suffix = "-dev" if is_dev else ""
    for panel in panels:
        (demo_path / f"manifest{suffix}-{panel['id']}.json").unlink(missing_ok=True)
    table_part = next(p for p in parts if p["offset"] == PARTITION_TABLE_OFFSET)
    offset = panel_partition_offset((demo_path / table_part["path"]).read_bytes())
    if offset is None:
        print(f"  No panel partition in this {board} firmware: no per-panel manifests")
        return []
    # Older EE02 releases have the partition but only the 13.3" driver.
    # Check the panel id embedded in the app, including for hash-only builds.
    if board == "seeedstudio_xiao_ee02":
        app = next(p for p in parts if p["offset"] == APP_OFFSET)
        if b"7in09_spectra6\0" not in (demo_path / app["path"]).read_bytes():
            return []
    written = []
    for panel in panels:
        image = f"panel-{panel['id']}.bin"
        (demo_path / image).write_bytes(panel_hint_image(panel["id"]))
        path = demo_path / f"manifest{suffix}-{panel['id']}.json"
        generate_manifest(
            path, version, parts + [{"path": image, "offset": offset}], board, is_dev
        )
        written.append(path)
    return written


def generate_manifest(output_path, version, parts, board, is_dev=False):
    """Generate a manifest.json file."""

    board_display = SUPPORTED_BOARDS.get(board, board)

    manifest = {
        "name": f"ESP32 PhotoFrame {board_display}{' (Development)' if is_dev else ''}",
        "version": version,
        "home_assistant_domain": "esphome",
        "new_install_prompt_erase": True,
        "new_install_improv_wait_time": 15,
        "builds": [
            {
                "chipFamily": board_chip_family(board),
                "parts": parts,
            }
        ],
    }

    with open(output_path, "w") as f:
        json.dump(manifest, f, indent=2)

    print(f"Generated manifest: {output_path}")
    print(f"  Version: {version}")
    for part in parts:
        print(f"  {part['offset']:#07x}: {part['path']}")


def generate_manifests(
    demo_dir, board, build_dir=None, dev_mode=False, stable_version=None
):
    """Generate manifest files for web flasher."""

    demo_path = Path(demo_dir)
    demo_path.mkdir(exist_ok=True)

    # Get stable version (use provided version or auto-detect)
    if not stable_version:
        stable_version = version_module.get_stable_version()

    # Copy firmware if build_dir provided
    if build_dir:
        if not copy_firmware_to_demo(build_dir, demo_dir, board):
            return False

    # Check if firmware exists
    firmware_file = f"photoframe-firmware-{board}-merged.bin"
    firmware_path = demo_path / firmware_file

    # Generate stable manifest
    manifest_path = demo_path / "manifest.json"
    if check_firmware_exists(firmware_path):
        parts = split_merged_firmware(demo_path, firmware_file, board)
        generate_manifest(manifest_path, stable_version, parts, board, is_dev=False)
        generate_panel_manifests(demo_path, parts, stable_version, board, is_dev=False)
    else:
        print(
            f"  Warning: Stable firmware {firmware_file} not found, skipping stable manifest generation"
        )

    # Generate dev manifest if in dev mode
    if dev_mode:
        dev_manifest_path = demo_path / "manifest-dev.json"
        # Dev manifest points to dev firmware file
        dev_firmware_file = f"photoframe-firmware-{board}-dev.bin"
        # Check if dev firmware exists, fallback to merged if not
        if not (demo_path / dev_firmware_file).exists():
            print(
                f"  Warning: Dev firmware {dev_firmware_file} not found, using stable firmware instead"
            )
            dev_firmware_file = firmware_file
        parts = split_merged_firmware(demo_path, dev_firmware_file, board)
        # On a tag deployment both channels carry the release image. OTA
        # compares the manifest with esp_app_desc_t.version before installing.
        with (demo_path / dev_firmware_file).open("rb") as image:
            image.seek(APP_OFFSET + 32)  # image and first segment headers
            desc = image.read(48)
        if len(desc) != 48 or desc[:4] != bytes.fromhex("3254cdab"):
            raise ValueError(f"{dev_firmware_file} has no ESP-IDF app descriptor")
        dev_version = desc[16:48].split(b"\0", 1)[0].decode("ascii")
        if not dev_version:
            raise ValueError(f"{dev_firmware_file} has no firmware version")
        generate_manifest(dev_manifest_path, dev_version, parts, board, is_dev=True)
        generate_panel_manifests(demo_path, parts, dev_version, board, is_dev=True)

    return True


def main():
    parser = argparse.ArgumentParser(
        description="Generate ESP Web Tools manifests for firmware flashing"
    )
    parser.add_argument(
        "--demo-dir", default="demo", help="Demo directory (default: demo)"
    )
    parser.add_argument(
        "--build-dir",
        default="build",
        help="Build directory with firmware files (default: build)",
    )
    parser.add_argument(
        "--dev",
        action="store_true",
        help="Generate development manifest in addition to stable",
    )
    parser.add_argument(
        "--no-copy",
        action="store_true",
        help="Skip copying firmware from build directory",
    )
    parser.add_argument(
        "--board",
        required=True,
        choices=list(SUPPORTED_BOARDS.keys()),
        help="Board type to build",
    )
    parser.add_argument(
        "--stable-version",
        help="Override stable version (default: auto-detect from git/GitHub)",
    )

    args = parser.parse_args()

    # Get absolute paths - resolve relative to project root (parent of scripts dir)
    script_dir = Path(__file__).parent
    project_root = script_dir.parent
    demo_dir = project_root / args.demo_dir
    build_dir = project_root / args.build_dir if not args.no_copy else None

    # Generate manifests
    print(f"Generating manifests for {args.board}...")
    if not generate_manifests(
        demo_dir, args.board, build_dir, args.dev, args.stable_version
    ):
        sys.exit(1)

    print("\nManifests generated successfully!")


if __name__ == "__main__":
    main()
