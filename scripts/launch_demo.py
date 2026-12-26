#!/usr/bin/env python3
"""
Launch the ESP32 PhotoFrame demo page locally.

This script:
1. Builds firmware with idf.py build (optional)
2. Downloads latest stable release from GitHub
3. Builds the Vue demo webapp (npm run build:demo)
4. Copies sample.jpg to demo/
5. Generates manifests for both stable and dev versions
6. Starts a local web server

Usage:
    python launch_demo.py              # Build, download, and serve
    python launch_demo.py --port 8080  # Custom port
    python launch_demo.py --skip-build # Skip building firmware
    python launch_demo.py --dev        # Use Vite dev server instead of static
"""

import argparse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import urllib.request
from http.server import HTTPServer, SimpleHTTPRequestHandler
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_manifests as manifests

from boards import SUPPORTED_BOARDS

ALL_BOARDS = list(SUPPORTED_BOARDS.keys())


class CORSRequestHandler(SimpleHTTPRequestHandler):
    """HTTP request handler with CORS headers."""

    def end_headers(self):
        # Add CORS headers
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "*")
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate")
        super().end_headers()

    def do_OPTIONS(self):
        self.send_response(200)
        self.end_headers()


def find_available_port(start_port=8000, max_attempts=10):
    """Find an available port starting from start_port."""
    for port in range(start_port, start_port + max_attempts):
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
            try:
                s.bind(("localhost", port))
                return port
            except socket.error:
                continue
    return None


def build_firmware(project_root, board="waveshare_photopainter_73"):
    """Build and package one target without touching the local IDF configuration."""
    dest = project_root / "demo" / board
    dest.mkdir(parents=True, exist_ok=True)
    print(f"Building firmware for {board}...")
    try:
        # CMake reads sdkconfig and writes partitions.csv in the source tree.
        # Stage sources under the checkout so git version detection still works.
        with tempfile.TemporaryDirectory(dir=dest) as tmp:
            stage = Path(tmp)
            for name in (
                "CMakeLists.txt",
                "sdkconfig.defaults",
                "sdkconfig.defaults.esp32s3",
                "sdkconfig.defaults.esp32c5",
            ):
                shutil.copy2(project_root / name, stage)
            for name in ("boards", "components", "main", "scripts"):
                shutil.copytree(
                    project_root / name,
                    stage / name,
                    ignore=shutil.ignore_patterns("splash_data", "__pycache__"),
                )
            subprocess.run(
                [
                    sys.executable,
                    str(project_root / "scripts/generate_splash.py"),
                    "--board",
                    board,
                    "--output-dir",
                    "main/splash_data",
                ],
                cwd=stage,
                check=True,
            )
            subprocess.run(
                [
                    sys.executable,
                    str(project_root / "build.py"),
                    "--board",
                    board,
                    "--step",
                    "firmware",
                ],
                cwd=stage,
                check=True,
            )
            # Keep the stable download intact even when the dev build fails.
            if not manifests.copy_firmware_to_demo(stage / "build", stage, board):
                return False
            (stage / f"photoframe-firmware-{board}-merged.bin").replace(
                dest / f"photoframe-firmware-{board}-dev.bin"
            )
        return True
    except (OSError, subprocess.CalledProcessError) as err:
        print(f"  ✗ Error building firmware: {err}")
        return False


def download_stable_firmware(demo_dir, project_root):
    """Download latest stable release firmware from GitHub for all boards."""

    print("\nDownloading stable release firmware...")

    BOARDS = ALL_BOARDS
    success_count = 0

    try:
        # Get latest tag
        result = subprocess.run(
            ["git", "describe", "--tags", "--abbrev=0"],
            cwd=project_root,
            capture_output=True,
            text=True,
            check=False,
        )

        if result.returncode != 0:
            print("  ⚠ Warning: No git tags found, skipping stable firmware download")
            return False

        latest_tag = result.stdout.strip()
        print(f"  Latest release: {latest_tag}")

        # Get repository info (always aitjcize/esp32-photoframe)
        repo_path = "aitjcize/esp32-photoframe"

        for board in BOARDS:
            board_dir = demo_dir / board
            board_dir.mkdir(parents=True, exist_ok=True)

            download_url = f"https://github.com/{repo_path}/releases/download/{latest_tag}/photoframe-firmware-{board}-merged.bin"
            output_file = board_dir / f"photoframe-firmware-{board}-merged.bin"

            print(f"  Downloading {board} from: {download_url}")

            try:
                urllib.request.urlretrieve(download_url, output_file)
                print(f"  ✓ Downloaded stable firmware for {board} ({latest_tag})")
                success_count += 1
            except Exception as e:
                # Fallback for waveshare backward compatibility (before board names were in filename)
                if board == "waveshare_photopainter_73":
                    try:
                        print(
                            f"  ⚠ Warning: Could not download board-specific firmware, trying legacy filename..."
                        )
                        legacy_url = f"https://github.com/{repo_path}/releases/download/{latest_tag}/photoframe-firmware-merged.bin"
                        urllib.request.urlretrieve(legacy_url, output_file)
                        print(
                            f"  ✓ Downloaded legacy stable firmware for {board} ({latest_tag})"
                        )
                        success_count += 1
                        continue
                    except Exception as e2:
                        pass

                # Don't leave a partial/failed download in the stable slot; a
                # missing merged.bin just omits the stable option for this board
                # (better than serving a corrupt or wrong "stable" firmware).
                output_file.unlink(missing_ok=True)
                print(
                    f"  ⚠ Warning: Could not download stable firmware for {board}: {e}"
                )

        return success_count == len(BOARDS)

    except Exception as e:
        print(f"  ⚠ Warning: Error downloading stable firmware: {e}")
        return False


def build_demo_webapp(project_root):
    """Build the Vue demo webapp."""

    print("\nBuilding demo webapp...")

    webapp_dir = project_root / "webapp"

    if not webapp_dir.exists():
        print(f"  ✗ Error: {webapp_dir} not found")
        return False

    try:
        # Install dependencies
        print("  Installing dependencies...")
        subprocess.run(
            ["npm", "i"],
            cwd=webapp_dir,
            capture_output=True,
            text=True,
            check=True,
        )

        # Build demo
        print("  Building demo...")
        subprocess.run(
            ["npm", "run", "build:demo"],
            cwd=webapp_dir,
            capture_output=True,
            text=True,
            check=True,
        )

        print("  ✓ Demo webapp built successfully")
        return True
    except subprocess.CalledProcessError as e:
        print(f"  ✗ Error building demo webapp: {e}")
        if e.stderr:
            for line in e.stderr.strip().split("\n")[-10:]:
                print(f"    {line}")
        return False


def copy_required_files(demo_dir, project_root):
    """Copy required files for the demo page."""

    print("\nCopying required files...")

    # Static assets that the landing page references at the demo base URL.
    # (image source path, output filename in demo/)
    assets = [
        (project_root / ".img" / "sample.jpg", "sample.jpg"),
        (project_root / ".img" / "taipei101.jpg", "taipei101.jpg"),
        (project_root / ".img" / "stock_algorithm.bmp", "stock_algorithm.bmp"),
        (project_root / ".img" / "our_algorithm.png", "our_algorithm.png"),
        *((f, f.name) for f in sorted((project_root / ".img").glob("app_*.jpg"))),
        (project_root / ".img" / "social_preview.png", "social_preview.png"),
        (project_root / "webapp" / "public" / "icon.svg", "icon.svg"),
    ]

    for src, dst_name in assets:
        dst = demo_dir / dst_name
        if src.exists():
            shutil.copy2(src, dst)
            print(f"  ✓ Copied {src.name}")
        else:
            print(f"  ⚠ Warning: {src} not found")

    # Generate the dithered hero image (preview-mode PNG) from taipei101.jpg.
    src_hero = project_root / ".img" / "taipei101.jpg"
    dst_hero = demo_dir / "taipei101_dithered.png"
    cli = (
        project_root
        / "webapp"
        / "node_modules"
        / "@aitjcize"
        / "epaper-image-convert"
        / "src"
        / "cli.js"
    )
    if src_hero.exists() and cli.exists():
        try:
            subprocess.run(
                [
                    "node",
                    str(cli),
                    "-d",
                    "800x480",
                    "-f",
                    "png",
                    "-p",
                    "balanced",
                    "--orientation",
                    "landscape",
                    "--scale-mode",
                    "cover",
                    "--use-perceived-output",
                    "--dither-algorithm",
                    "stucki",
                    str(src_hero),
                    str(dst_hero),
                ],
                cwd=project_root,
                check=True,
                capture_output=True,
                text=True,
            )
            print(f"  ✓ Generated {dst_hero.name}")
        except subprocess.CalledProcessError as e:
            print(f"  ⚠ Warning: Could not generate {dst_hero.name}: {e}")
            if e.stderr:
                print(f"    {e.stderr.strip()}")
    else:
        if not cli.exists():
            print(f"  ⚠ Warning: epaper-image-convert CLI not found at {cli}")


def generate_manifests(project_root, boards=None):
    """Run the manifest generation script for all boards."""

    if boards is None:
        boards = ALL_BOARDS

    print("\nGenerating manifests...")
    demo_dir = project_root / "demo"
    manifest_script = project_root / "scripts" / "generate_manifests.py"

    if not manifest_script.exists():
        print(f"  ✗ Error: {manifest_script} not found")
        return False

    success = True
    for board in boards:
        board_dir = demo_dir / board
        # A newly supported board may have no stable release or local build.
        if not any(
            (board_dir / f"photoframe-firmware-{board}-{variant}.bin").is_file()
            for variant in ("dev", "merged")
        ):
            print(f"  Skipping {board} (no firmware available)")
            continue

        try:
            # Run manifest generation with --dev and --no-copy flags
            result = subprocess.run(
                [
                    "python3",
                    str(manifest_script),
                    "--dev",
                    "--no-copy",
                    "--demo-dir",
                    f"demo/{board}",
                    "--board",
                    board,
                ],
                cwd=project_root,
                capture_output=True,
                text=True,
                check=True,
            )

            # Print output
            if result.stdout:
                for line in result.stdout.strip().split("\n"):
                    print(f"  [{board}] {line}")

        except subprocess.CalledProcessError as e:
            print(f"  ✗ Error generating manifests for {board}: {e}")
            if e.stderr:
                print(e.stderr)
            success = False

    # Link first requested board as default at root
    default_board = boards[0]
    if (demo_dir / default_board / "manifest.json").exists():
        shutil.copy2(
            demo_dir / default_board / "manifest.json", demo_dir / "manifest.json"
        )
        shutil.copy2(
            demo_dir / default_board / "manifest-dev.json",
            demo_dir / "manifest-dev.json",
        )

    return success


def serve_demo(demo_dir, port=8000):
    """Start local web server to serve the demo page.

    The demo is built with base="/esp32-photoframe/" for GitHub Pages.
    To serve locally, we serve from the parent directory and create
    a symlink so /esp32-photoframe/ maps to the demo folder.
    """

    project_root = demo_dir.parent
    symlink_path = project_root / "esp32-photoframe"

    # Create symlink: project_root/esp32-photoframe -> demo/
    # This allows /esp32-photoframe/assets/* to resolve correctly
    if not symlink_path.exists():
        symlink_path.symlink_to(demo_dir.name)
        print(f"  Created symlink: esp32-photoframe -> {demo_dir.name}")
    elif symlink_path.is_symlink():
        # Symlink exists, verify it points to demo
        pass
    else:
        print(f"  ⚠ Warning: {symlink_path} exists but is not a symlink")

    os.chdir(project_root)

    actual_port = find_available_port(port)
    if not actual_port:
        print(f"  ✗ Error: Could not find an available port starting from {port}")
        return

    server = HTTPServer(("localhost", actual_port), CORSRequestHandler)

    print("\n" + "=" * 60)
    print("ESP32 PhotoFrame Demo Page")
    print("=" * 60)
    print(f"\nDemo page available at:")
    print(f"  http://localhost:{actual_port}/esp32-photoframe/#demo")
    print(f"\nWeb flasher available at:")
    print(f"  http://localhost:{actual_port}/esp32-photoframe/#flash")
    print(f"\nPress Ctrl+C to stop the server")
    print("=" * 60 + "\n")

    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down server...")
        server.shutdown()


def main():
    parser = argparse.ArgumentParser(
        description="Launch ESP32 PhotoFrame demo page locally"
    )
    parser.add_argument(
        "--port",
        type=int,
        default=8000,
        help="Port for local web server (default: 8000)",
    )
    parser.add_argument(
        "--skip-build", action="store_true", help="Skip building firmware"
    )
    parser.add_argument(
        "--skip-download", action="store_true", help="Skip downloading stable firmware"
    )
    parser.add_argument(
        "--skip-copy", action="store_true", help="Skip copying required files"
    )
    parser.add_argument(
        "--skip-manifests", action="store_true", help="Skip generating manifests"
    )
    parser.add_argument(
        "--skip-webapp", action="store_true", help="Skip building demo webapp"
    )
    parser.add_argument(
        "--dev",
        action="store_true",
        help="Use Vite dev server instead of building and serving static files",
    )
    parser.add_argument(
        "--board",
        default="waveshare_photopainter_73",
        choices=ALL_BOARDS + ["all"],
        help="Board type to build (default: waveshare_photopainter_73)",
    )

    args = parser.parse_args()

    # Get paths
    script_dir = Path(__file__).resolve().parent
    project_root = script_dir.parent
    demo_dir = project_root / "demo"

    print("=" * 60)
    print("ESP32 PhotoFrame Demo Launcher")
    print("=" * 60)

    # Determine boards to handle
    selected_boards = [args.board] if args.board != "all" else ALL_BOARDS

    if not args.skip_build:
        # The embedded UI is shared. Each board needs its own splash images.
        subprocess.run(
            [sys.executable, "build.py", "--step", "webapp"],
            cwd=project_root,
            check=True,
        )
        if not (project_root / "process-cli/node_modules").is_dir():
            subprocess.run(["npm", "ci"], cwd=project_root / "process-cli", check=True)
        for board in selected_boards:
            if not build_firmware(project_root, board):
                print(f"Firmware build for {board} failed")
                if input("Continue anyway? (y/n): ").lower() != "y":
                    sys.exit(1)

    # Download stable firmware (process ALL boards so demo works)
    if not args.skip_download:
        download_stable_firmware(demo_dir, project_root)

    # Copy required files
    if not args.skip_copy:
        copy_required_files(demo_dir, project_root)

    # Generate manifests (process ALL boards so demo works)
    if not args.skip_manifests:
        if not generate_manifests(project_root, boards=ALL_BOARDS):
            print("\n⚠ Warning: Manifest generation failed, but continuing...")

    # Handle --dev mode: use Vite dev server
    if args.dev:
        print("\n" + "=" * 60)
        print("Starting Vite dev server...")
        print("=" * 60)
        webapp_dir = project_root / "webapp"
        try:
            subprocess.run(
                ["npm", "run", "dev:demo"],
                cwd=webapp_dir,
                check=True,
            )
        except KeyboardInterrupt:
            print("\nShutting down dev server...")
        return

    # Build demo webapp (for static serving)
    if not args.skip_webapp:
        if not build_demo_webapp(project_root):
            print("\n⚠ Warning: Demo webapp build failed")
            response = input("Continue anyway? (y/n): ")
            if response.lower() != "y":
                sys.exit(1)

    # Serve the demo
    serve_demo(demo_dir, args.port)


if __name__ == "__main__":
    main()
