#!/usr/bin/env python3
"""Generate OOBE splash screen EPDGZ files for embedding in firmware.

Creates an SVG splash screen at the target board's display resolution (looked
up from boards.json via boards.py), converts to PNG via rsvg-convert, then uses
process-cli to dither and produce EPDGZ. Layout adapts to landscape/portrait.

Dependencies:
  pip install qrcode
  rsvg-convert (librsvg2-bin on Ubuntu, librsvg on macOS)
  node + process-cli (npm ci in process-cli/)
"""

import argparse
import gzip
import html
import json
import math
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile

try:
    import qrcode
except ImportError:
    print("Install qrcode: pip install qrcode")
    sys.exit(1)

# boards.py lives alongside this script (scripts/ is sys.path[0] when run directly).
import boards
from boards import BOARD_DIMENSIONS, BOARD_DISPLAY_TYPE, BOARD_WAKE_KEY

# App download URL
APP_URL = "https://aitjcize.github.io/esp32-photoframe/#companion-app"

BACKGROUND = "#5a3a20"

# QR code module size in SVG units
QR_MODULE_SIZE = 4

# Layout parameters per orientation (all values are fractions of width or height)
LAYOUT = {
    "landscape": {
        "icon_y": 0.25,  # icon vertical center (fraction of height)
        "icon_size": 0.28,  # icon size (fraction of min(width, height))
        "title_size": 0.06,  # title font size (fraction of height)
        "subtitle_size": 0.035,  # subtitle font size (fraction of height)
        "qr_y": 0.62,  # QR code top edge (fraction of height)
        "qr_size": 0.15,  # QR code size (fraction of width, capped by height)
        "qr_spacing": 0.30,  # distance between QR centers (fraction of width)
    },
    "portrait": {
        "icon_y": 0.30,  # icon vertical center (fraction of height)
        "icon_size": 0.25,  # icon size (fraction of min(width, height))
        "title_size": 0.035,  # title font size (fraction of height)
        "subtitle_size": 0.016,  # subtitle font size (fraction of height)
        "qr_y": 0.55,  # QR code top edge (fraction of height)
        "qr_size": 0.15,  # QR code size (fraction of width, capped by height)
        "qr_spacing": 0.20,  # gap between QR codes (fraction of width)
    },
    # A 4.2" panel: less icon, so that the app's code gets 3 pixels per module
    "small": {
        "icon_y": 0.12,
        "icon_size": 0.24,
        "title_size": 0.06,
        "subtitle_size": 0.035,
        "qr_y": 0.46,
        "qr_size": 0.33,
        "qr_spacing": 0.45,
        "qr_margin": 8,  # white border in pixels, 4 elsewhere
    },
}


def qr_layout(width: int, height: int) -> dict:
    """The layout of a screen with a QR code."""
    if width > height:
        return LAYOUT["small" if height < 400 else "landscape"]
    return LAYOUT["portrait"]


def flat_svg(svg: str) -> str:
    """The same screen on plain black with white text, for a small panel where
    a dithered background would swallow the text."""
    svg = svg.replace(BACKGROUND, "black")

    def solid_text(match):
        tag = re.sub(r' fill-opacity="[^"]*"', "", match.group(0))
        return re.sub(r'fill="[^"]*"', 'fill="white"', tag)

    return re.sub(r"<text[^>]*>", solid_text, svg)


# Path to process-cli
PROCESS_CLI = os.path.join(os.path.dirname(__file__), "..", "process-cli", "cli.js")


def generate_qr_svg_path(data: str, module_size: int = QR_MODULE_SIZE) -> tuple:
    """Generate QR code as SVG path data. Returns (path_d, qr_pixel_size)."""
    qr = qrcode.QRCode(
        version=None,
        error_correction=qrcode.constants.ERROR_CORRECT_M,
        box_size=1,
        border=0,
    )
    qr.add_data(data)
    qr.make(fit=True)
    matrix = qr.get_matrix()
    size = len(matrix)

    path_parts = []
    for y, row in enumerate(matrix):
        for x, cell in enumerate(row):
            if cell:
                px = x * module_size
                py = y * module_size
                path_parts.append(
                    f"M{px},{py}h{module_size}v{module_size}h-{module_size}z"
                )

    return " ".join(path_parts), size * module_size


def wake_key_phrase(wake_key: str) -> str:
    """The board's wake key as a sentence names it: "the Green Button", "Button 3"."""
    key = html.escape(wake_key)
    return key if wake_key.lower().startswith("button ") else f"the {key}"


def generate_splash_svg(width: int, height: int, wake_key: str) -> tuple:
    """Generate splash screen SVG. Returns (svg_content, wifi_qr_x, wifi_qr_y, wifi_qr_size)."""
    is_landscape = width > height

    # Generate app QR code
    app_qr_path, app_qr_size = generate_qr_svg_path(APP_URL)

    L = qr_layout(width, height)
    margin = L.get("qr_margin", 4)

    icon_scale = min(width, height) * L["icon_size"]
    icon_x = width / 2
    icon_y = height * L["icon_y"]

    qr_scale = min(width * L["qr_size"], height * L["qr_size"]) / app_qr_size
    qr_y = height * L["qr_y"]

    if is_landscape:
        # QR codes positioned symmetrically around center
        half_spacing = width * L["qr_spacing"] / 2
        wifi_qr_x = width / 2 - half_spacing - (app_qr_size * qr_scale) / 2
        app_qr_x = width / 2 + half_spacing - (app_qr_size * qr_scale) / 2
    else:
        # QR codes with explicit gap between them
        gap = width * L["qr_spacing"]
        total_qr_width = 2 * app_qr_size * qr_scale + gap
        wifi_qr_x = (width - total_qr_width) / 2
        app_qr_x = wifi_qr_x + app_qr_size * qr_scale + gap

    label_y = qr_y + app_qr_size * qr_scale + height * (0.06 if is_landscape else 0.03)
    label_size = max(12, height * (0.030 if is_landscape else 0.018))
    # The frame may have gone to sleep with this screen still showing
    hint_y = label_y + label_size * 2
    hint_size = max(10, label_size * 0.85)
    title_y = icon_y + icon_scale * 0.55
    title_size = max(18, height * L["title_size"])
    subtitle_size = max(10, height * L["subtitle_size"])

    # WiFi QR placeholder dimensions
    wifi_placeholder_size = int(app_qr_size * qr_scale)
    wifi_placeholder_x = int(wifi_qr_x)
    wifi_placeholder_y = int(qr_y)

    # Build SVG
    svg = f"""<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}">
  <defs>
    <linearGradient id="pic-bg" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#f4c896"/>
      <stop offset="100%" stop-color="#e9b584"/>
    </linearGradient>
    <linearGradient id="frame-body" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#faf5eb"/>
      <stop offset="100%" stop-color="#f0e4d0"/>
    </linearGradient>
  </defs>

  <!-- Background -->
  <rect x="0" y="0" width="{width}" height="{height}" fill="{BACKGROUND}"/>

  <!-- PhotoFrame icon -->
  <g transform="translate({icon_x - icon_scale * 0.5}, {icon_y - icon_scale * 0.5}) scale({icon_scale / 512})">
    <rect x="96" y="112" width="320" height="288" rx="20" fill="url(#frame-body)"/>
    <rect x="120" y="136" width="272" height="240" rx="8" fill="url(#pic-bg)"/>
    <circle cx="328" cy="200" r="28" fill="#fef3c7" fill-opacity="0.95"/>
    <path d="M 120 320 Q 200 260 280 300 Q 340 320 392 306 L 392 376 L 120 376 Z"
          fill="#8b5a3c" fill-opacity="0.7"/>
    <path d="M 120 350 Q 180 320 240 336 Q 320 360 392 344 L 392 376 L 120 376 Z"
          fill="#4a3423" fill-opacity="0.85"/>
    <rect x="236" y="400" width="40" height="12" rx="4" fill="#faf5eb" fill-opacity="0.9"/>
  </g>

  <!-- Title -->
  <text x="{width / 2}" y="{title_y + title_size * 1.2}" text-anchor="middle"
        font-family="sans-serif" font-size="{title_size}" font-weight="600"
        fill="#f0e4d0">ESP Frame</text>
  <text x="{width / 2}" y="{title_y + title_size * 1.5 + subtitle_size * 1.8}" text-anchor="middle"
        font-family="sans-serif" font-size="{subtitle_size}"
        fill="#f0e4d0" fill-opacity="0.6">Free and open source ecosystem for ESP32-based e-paper photo frames</text>

  <!-- WiFi QR code placeholder (white background) -->
  <rect x="{wifi_placeholder_x - margin}" y="{wifi_placeholder_y - margin}"
        width="{wifi_placeholder_size + 2 * margin}" height="{wifi_placeholder_size + 2 * margin}"
        rx="4" fill="white"/>
  <text x="{wifi_placeholder_x + wifi_placeholder_size / 2}" y="{label_y}"
        text-anchor="middle" font-family="sans-serif" font-size="{label_size}"
        fill="#f0e4d0" fill-opacity="0.8">Scan to connect</text>

  <!-- App download QR code -->
  <rect x="{int(app_qr_x) - margin}" y="{int(qr_y) - margin}"
        width="{wifi_placeholder_size + 2 * margin}" height="{wifi_placeholder_size + 2 * margin}"
        rx="4" fill="white"/>
  <g transform="translate({int(app_qr_x)}, {int(qr_y)}) scale({qr_scale})">
    <path d="{app_qr_path}" fill="black"/>
  </g>
  <text x="{int(app_qr_x) + wifi_placeholder_size / 2}" y="{label_y}"
        text-anchor="middle" font-family="sans-serif" font-size="{label_size}"
        fill="#f0e4d0" fill-opacity="0.8">Scan to download app</text>

  <text x="{width / 2}" y="{hint_y}" text-anchor="middle" font-family="sans-serif"
        font-size="{hint_size}" fill="#f4c896">Frame not found? Press {wake_key_phrase(wake_key)} to wake the frame.</text>

</svg>"""
    return svg, wifi_placeholder_x, wifi_placeholder_y, wifi_placeholder_size


def svg_to_png(svg_path: str, png_path: str, width: int, height: int) -> bool:
    """Convert SVG to PNG using rsvg-convert."""
    rsvg = shutil.which("rsvg-convert")
    if not rsvg:
        print("ERROR: rsvg-convert not found.")
        print("  Ubuntu: sudo apt-get install librsvg2-bin")
        print("  macOS:  brew install librsvg")
        return False

    try:
        subprocess.run(
            [rsvg, "-w", str(width), "-h", str(height), svg_path, "-o", png_path],
            check=True,
            capture_output=True,
        )
        return True
    except subprocess.CalledProcessError as e:
        print(f"ERROR: rsvg-convert failed: {e.stderr.decode()}")
        return False


GRAY_LEVELS = {"gc16": 16, "gc4": 4, "bw": 2}

# What a panel without blue and green ink reports (main/color_palette.c): the
# two look like black, so the converter never picks them
_BLACK = {"r": 18, "g": 20, "b": 18}
PALETTES = {
    "bwry": {
        "black": _BLACK,
        "white": {"r": 205, "g": 206, "b": 198},
        "yellow": {"r": 202, "g": 174, "b": 62},
        "red": {"r": 164, "g": 63, "b": 55},
        "blue": _BLACK,
        "green": _BLACK,
    }
}


def _get_process_cli_base(width: int, height: int, gray_levels: int = 0) -> list:
    """Return base process-cli command args with orientation detection.

    gray_levels is 0 for a colour panel, else the gray levels it shows (16, 4 or 2).
    """
    node = shutil.which("node")
    if not node:
        raise RuntimeError("node not found")

    if not os.path.exists(PROCESS_CLI):
        raise RuntimeError(
            f"process-cli not found at {PROCESS_CLI}\n  Run: cd process-cli && npm ci"
        )

    orientation = "portrait" if height > width else "landscape"
    cmd = [
        node,
        PROCESS_CLI,
        "--placeholder--",  # input path placeholder
        "-d",
        f"{width}x{height}",
        "--orientation",
        orientation,
        "--scale-mode",
        "cover",
    ]
    if gray_levels:
        cmd.extend(["--grayscale", "--gray-levels", str(gray_levels)])
    return cmd


def png_to_epdgz(
    png_path: str,
    output_dir: str,
    width: int,
    height: int,
    gray_levels: int = 0,
    palette: dict = None,
) -> bool:
    """Convert PNG to EPDGZ using process-cli."""
    try:
        cmd = _get_process_cli_base(width, height, gray_levels)
        cmd[2] = png_path  # replace placeholder
        cmd.extend(["-o", output_dir, "--format", "epdgz"])
        with tempfile.TemporaryDirectory() as tmp:
            if palette:
                config = os.path.join(tmp, "palette.json")
                with open(config, "w") as f:
                    json.dump({"palette": palette}, f)
                cmd.extend(["--device-config", config])
            subprocess.run(cmd, check=True)
        return True
    except RuntimeError as e:
        print(f"ERROR: {e}")
        return False
    except subprocess.CalledProcessError as e:
        print(f"ERROR: process-cli failed: {e}")
        return False


# Side of the background's repeating dot pattern. Its rows must repeat within
# gzip's 32 KB window, on panels up to 1872 pixels wide.
TILE_SIZE = 32

# Panel ink values, dark to light. On grayscale panels the values are in order.
COLOR_INKS_BY_LIGHTNESS = [0, 5, 3, 6, 2, 1]


def blue_noise_ranks(n: int = TILE_SIZE) -> list:
    """The order in which to fill an n x n tile that repeats without seams, so
    that the dots are spread evenly at any density (void-and-cluster)."""
    count = n * n
    kernel = [
        math.exp(-(min(x, n - x) ** 2 + min(y, n - y) ** 2) / (2 * 1.5**2))
        for y in range(n)
        for x in range(n)
    ]
    energy = [0.0] * count
    on = set()

    def switch(cell, state):
        (on.add if state else on.remove)(cell)
        cy, cx = divmod(cell, n)
        sign = 1 if state else -1
        for y in range(n):
            row = ((y - cy) % n) * n
            for x in range(n):
                energy[y * n + x] += sign * kernel[row + (x - cx) % n]

    def tightest():
        return max(sorted(on), key=energy.__getitem__)

    def emptiest():
        return min((c for c in range(count) if c not in on), key=energy.__getitem__)

    # Seeded: every build makes the same screens
    for cell in random.Random(1).sample(range(count), count // 10):
        switch(cell, True)
    while True:
        moved = tightest()
        switch(moved, False)
        to = emptiest()
        switch(to, True)
        if to == moved:
            break

    ranks = [0] * count
    start, start_energy = sorted(on), energy[:]
    for rank in range(len(start) - 1, -1, -1):
        cell = tightest()
        switch(cell, False)
        ranks[cell] = rank
    on.update(start)
    energy[:] = start_energy
    for rank in range(len(start), count):
        cell = emptiest()
        switch(cell, True)
        ranks[cell] = rank
    return ranks


def tile_background(
    pixels: bytearray, background: bytes, width: int, gray: bool
) -> bytearray:
    """Redraw the background of a dithered screen as a repeating pattern of the
    same inks in the same amounts. The dithering's own dots are random, so gzip
    can't shrink them: four screens took over 1 MB of a 3.5 MB firmware.

    pixels has one ink per byte. background is non-zero where the screen shows
    nothing else."""
    counts = [0] * 16
    for ink, plain in zip(pixels, background):
        if plain:
            counts[ink] += 1
    total = sum(counts)
    if not total:
        return pixels

    inks = range(16) if gray else COLOR_INKS_BY_LIGHTNESS
    order = [*inks, *(i for i in range(16) if i not in inks)]
    cells = TILE_SIZE * TILE_SIZE
    by_rank, seen = [], 0
    for ink in order:
        seen += counts[ink]
        by_rank += [ink] * (round(seen * cells / total) - len(by_rank))
    tile = [by_rank[rank] for rank in blue_noise_ranks()]

    out = bytearray(pixels)
    for start in range(0, len(out), width):
        row = (start // width) % TILE_SIZE * TILE_SIZE
        for x in range(width):
            if background[start + x]:
                out[start + x] = tile[row + x % TILE_SIZE]
    return out


# Prints 1 for each pixel of the PNG that is exactly the colour, else 0
FIND_COLOR_JS = """
const [png, color] = process.argv.slice(1);
import("canvas").then(async ({ createCanvas, loadImage }) => {
  const image = await loadImage(png);
  const context = createCanvas(image.width, image.height).getContext("2d");
  context.drawImage(image, 0, 0);
  const { data } = context.getImageData(0, 0, image.width, image.height);
  const want = parseInt(color.slice(1), 16);
  const out = Buffer.alloc(data.length / 4);
  for (let i = 0; i < out.length; i++) {
    const p = i * 4;
    out[i] = ((data[p] << 16) | (data[p + 1] << 8) | data[p + 2]) === want ? 1 : 0;
  }
  process.stdout.write(out);
});
"""


def find_color(png_path: str, color: str) -> bytes:
    """One byte per pixel of the PNG, non-zero where it is exactly the color."""
    return subprocess.run(
        [shutil.which("node"), "-e", FIND_COLOR_JS, png_path, color],
        check=True,
        capture_output=True,
        cwd=os.path.dirname(PROCESS_CLI),
    ).stdout


def redraw_epdgz(epdgz_path: str, redraw):
    """Pass a screen through redraw(), one ink per byte."""
    with open(epdgz_path, "rb") as f:
        packed = gzip.decompress(f.read())
    pixels = bytearray(len(packed) * 2)
    pixels[0::2] = bytes(b >> 4 for b in packed)
    pixels[1::2] = bytes(b & 0x0F for b in packed)
    pixels = redraw(pixels)
    packed = bytes(a << 4 | b for a, b in zip(pixels[0::2], pixels[1::2]))
    with open(epdgz_path, "wb") as f:
        f.write(gzip.compress(packed, 9, mtime=0))


def compact_epdgz(png_path: str, epdgz_path: str, width: int, gray: bool):
    """Make the background of a generated screen compress well."""
    background = find_color(png_path, BACKGROUND)

    def redraw(pixels):
        if len(background) != len(pixels):
            raise RuntimeError(f"{png_path} and {epdgz_path} differ in size")
        return tile_background(pixels, background, width, gray)

    redraw_epdgz(epdgz_path, redraw)


def clean_flat(pixels: bytearray, black: bytes, white: bytes) -> bytearray:
    """Black and white without the dots that dithering leaves in them."""
    return bytearray(
        0 if is_black else 1 if is_white else ink
        for ink, is_black, is_white in zip(pixels, black, white)
    )


def generate_setup_complete_svg(width: int, height: int) -> tuple:
    """Generate setup-complete screen SVG with a single centered QR placeholder.
    Returns (svg_content, qr_x, qr_y, qr_size)."""
    is_landscape = width > height
    L = qr_layout(width, height)
    margin = L.get("qr_margin", 4)

    icon_scale = min(width, height) * L["icon_size"]
    icon_x = width / 2
    icon_y = height * L["icon_y"]

    title_y = icon_y + icon_scale * 0.55
    title_size = max(18, height * L["title_size"])
    subtitle_size = max(10, height * L["subtitle_size"])

    # Single centered QR code, slightly larger than the OOBE ones
    qr_target = min(width, height) * L["qr_size"] * 1.3
    qr_x = int((width - qr_target) / 2)
    qr_y_pos = int(height * L["qr_y"])
    qr_size = int(qr_target)

    label_y = qr_y_pos + qr_size + height * (0.06 if is_landscape else 0.03)
    label_size = max(12, height * (0.030 if is_landscape else 0.018))

    svg = f"""<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}">
  <defs>
    <linearGradient id="pic-bg" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#f4c896"/>
      <stop offset="100%" stop-color="#e9b584"/>
    </linearGradient>
    <linearGradient id="frame-body" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#faf5eb"/>
      <stop offset="100%" stop-color="#f0e4d0"/>
    </linearGradient>
  </defs>

  <!-- Background -->
  <rect x="0" y="0" width="{width}" height="{height}" fill="{BACKGROUND}"/>

  <!-- PhotoFrame icon -->
  <g transform="translate({icon_x - icon_scale * 0.5}, {icon_y - icon_scale * 0.5}) scale({icon_scale / 512})">
    <rect x="96" y="112" width="320" height="288" rx="20" fill="url(#frame-body)"/>
    <rect x="120" y="136" width="272" height="240" rx="8" fill="url(#pic-bg)"/>
    <circle cx="328" cy="200" r="28" fill="#fef3c7" fill-opacity="0.95"/>
    <path d="M 120 320 Q 200 260 280 300 Q 340 320 392 306 L 392 376 L 120 376 Z"
          fill="#8b5a3c" fill-opacity="0.7"/>
    <path d="M 120 350 Q 180 320 240 336 Q 320 360 392 344 L 392 376 L 120 376 Z"
          fill="#4a3423" fill-opacity="0.85"/>
    <rect x="236" y="400" width="40" height="12" rx="4" fill="#faf5eb" fill-opacity="0.9"/>
  </g>

  <!-- Title -->
  <text x="{width / 2}" y="{title_y + title_size * 1.2}" text-anchor="middle"
        font-family="sans-serif" font-size="{title_size}" font-weight="600"
        fill="#f0e4d0">Setup Complete!</text>
  <text x="{width / 2}" y="{title_y + title_size * 1.5 + subtitle_size * 1.8}" text-anchor="middle"
        font-family="sans-serif" font-size="{subtitle_size}"
        fill="#f0e4d0" fill-opacity="0.6">Scan the QR code or use the app to get started</text>

  <!-- QR code placeholder (white background, firmware fills at runtime) -->
  <rect x="{qr_x - margin}" y="{qr_y_pos - margin}"
        width="{qr_size + 2 * margin}" height="{qr_size + 2 * margin}"
        rx="4" fill="white"/>
  <text x="{width / 2}" y="{label_y}"
        text-anchor="middle" font-family="sans-serif" font-size="{label_size}"
        fill="#f0e4d0" fill-opacity="0.8">Scan to open web interface</text>

</svg>"""
    return svg, qr_x, qr_y_pos, qr_size


def generate_wifi_rejected_svg(
    width: int, height: int, wake_key: str, setup_hold: str = "for 5 seconds"
) -> tuple:
    """Generate the screen shown when the Wi-Fi network keeps rejecting the saved
    password: the frame keeps the password and keeps trying, and holding the
    wake key opens Wi-Fi setup. No QR code. Returns (svg_content, 0, 0, 0)."""
    is_landscape = width > height
    L = LAYOUT["landscape" if is_landscape else "portrait"]

    icon_scale = min(width, height) * L["icon_size"]
    icon_x = width / 2
    icon_y = height * L["icon_y"]

    title_y = icon_y + icon_scale * 0.55 + height * L["title_size"] * 1.2
    title_size = max(18, height * L["title_size"])
    line_size = max(12, height * L["subtitle_size"] * 1.15)
    line_gap = line_size * 1.6
    key = wake_key_phrase(wake_key)
    lines = [
        "The frame keeps your Wi-Fi password and tries again every minute.",
        f"To set up Wi-Fi again, hold {key} {setup_hold}.",
    ]
    text = "\n".join(
        f'  <text x="{width / 2}" y="{title_y + line_gap * (i + 1.4)}" text-anchor="middle"\n'
        f'        font-family="sans-serif" font-size="{line_size}" fill="#f0e4d0">{line}</text>'
        for i, line in enumerate(lines)
    )

    svg = f"""<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}">
  <!-- Background -->
  <rect x="0" y="0" width="{width}" height="{height}" fill="{BACKGROUND}"/>

  <!-- Wi-Fi icon with a cross -->
  <g transform="translate({icon_x - icon_scale * 0.5}, {icon_y - icon_scale * 0.5}) scale({icon_scale / 512})"
     fill="none" stroke="#f0e4d0" stroke-width="36" stroke-linecap="round">
    <path d="M 76 210 A 260 260 0 0 1 436 210"/>
    <path d="M 146 280 A 160 160 0 0 1 366 280"/>
    <path d="M 214 350 A 64 64 0 0 1 298 350"/>
    <circle cx="256" cy="420" r="10" fill="#f0e4d0"/>
    <path d="M 340 330 L 440 430 M 440 330 L 340 430" stroke="#f4c896"/>
  </g>

  <!-- Title -->
  <text x="{width / 2}" y="{title_y}" text-anchor="middle"
        font-family="sans-serif" font-size="{title_size}" font-weight="600"
        fill="#f0e4d0">Wi-Fi password rejected</text>
{text}
</svg>"""
    return svg, 0, 0, 0


def generate_hotspot_complete_svg(width: int, height: int, wake_key: str) -> tuple:
    """Generate the screen shown once setup chose the standalone hotspot (#90):
    how to reach the frame from then on. No QR code, since the phone that set
    it up already knows the hotspot. Returns (svg_content, 0, 0, 0)."""
    is_landscape = width > height
    L = LAYOUT["landscape" if is_landscape else "portrait"]

    icon_scale = min(width, height) * L["icon_size"]
    icon_x = width / 2
    icon_y = height * L["icon_y"]

    title_y = icon_y + icon_scale * 0.55 + height * L["title_size"] * 1.2
    title_size = max(18, height * L["title_size"])
    line_size = max(12, height * L["subtitle_size"] * 1.15)
    line_gap = line_size * 1.6
    key = wake_key_phrase(wake_key)
    lines = [
        "The frame now makes its own WiFi hotspot.",
        f"To manage it, press {key} to wake the frame,",
        "join its \u201cPhotoFrame\u201d WiFi, then open the app or http://192.168.4.1.",
    ]
    text = "\n".join(
        f'  <text x="{width / 2}" y="{title_y + line_gap * (i + 1.4)}" text-anchor="middle"\n'
        f'        font-family="sans-serif" font-size="{line_size}" fill="#f0e4d0">{line}</text>'
        for i, line in enumerate(lines)
    )

    svg = f"""<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}">
  <!-- Background -->
  <rect x="0" y="0" width="{width}" height="{height}" fill="{BACKGROUND}"/>

  <!-- Wi-Fi icon -->
  <g transform="translate({icon_x - icon_scale * 0.5}, {icon_y - icon_scale * 0.5}) scale({icon_scale / 512})"
     fill="none" stroke="#f0e4d0" stroke-width="36" stroke-linecap="round">
    <path d="M 76 210 A 260 260 0 0 1 436 210"/>
    <path d="M 146 280 A 160 160 0 0 1 366 280"/>
    <path d="M 214 350 A 64 64 0 0 1 298 350"/>
    <circle cx="256" cy="420" r="10" fill="#f0e4d0"/>
  </g>

  <!-- Title -->
  <text x="{width / 2}" y="{title_y}" text-anchor="middle"
        font-family="sans-serif" font-size="{title_size}" font-weight="600"
        fill="#f0e4d0">Setup Complete!</text>
{text}
</svg>"""
    return svg, 0, 0, 0


def generate_meta_header(
    qr_x: int,
    qr_y: int,
    qr_size: int,
    setup_qr_x: int,
    setup_qr_y: int,
    setup_qr_size: int,
    display_type: str,
    board: str,
    output_path: str,
):
    """Generate C header with QR position metadata for both screens."""
    content = (
        "// Auto-generated splash screen metadata\n"
        "// Do not edit manually\n"
        "\n"
        "// OOBE splash screen - WiFi QR code position\n"
        f"#define SPLASH_WIFI_QR_X {qr_x}\n"
        f"#define SPLASH_WIFI_QR_Y {qr_y}\n"
        f"#define SPLASH_WIFI_QR_SIZE {qr_size}\n"
        "\n"
        "// Setup complete screen - web UI QR code position\n"
        f"#define SETUP_COMPLETE_QR_X {setup_qr_x}\n"
        f"#define SETUP_COMPLETE_QR_Y {setup_qr_y}\n"
        f"#define SETUP_COMPLETE_QR_SIZE {setup_qr_size}\n"
        "\n"
        "// What the screens were dithered for: on a board whose owner picks\n"
        "// the panel, the firmware adapts them to a grayscale one\n"
        f'#define SPLASH_DISPLAY_TYPE "{display_type}"\n'
        "\n// The build refuses another board's screens\n"
        f'#define SPLASH_BOARD "{board}"\n'
    )
    with open(output_path, "w") as f:
        f.write(content)


def main():
    parser = argparse.ArgumentParser(description="Generate OOBE splash screen EPDGZ")
    parser.add_argument(
        "--board",
        required=True,
        choices=BOARD_DIMENSIONS.keys(),
        help="Board name (looks up display resolution from boards.py)",
    )
    parser.add_argument(
        "--output-dir",
        default=os.path.join(os.path.dirname(__file__), "..", "main", "splash_data"),
        help="Output directory for EPDGZ, PNG preview, and metadata",
    )
    parser.add_argument(
        "--svg-only",
        action="store_true",
        help="Only generate SVG (skip EPDGZ conversion)",
    )
    args = parser.parse_args()

    w, h = BOARD_DIMENSIONS[args.board]
    # Grayscale ("gc16", "gc4", "bw") boards pack the splash as gray levels so
    # white stays white on the panel (Spectra packing would render it near-black).
    # A board whose owner picks the panel is packed for its default one; the
    # firmware adapts the screens to a grayscale panel (SPLASH_DISPLAY_TYPE).
    display_type = BOARD_DISPLAY_TYPE[args.board]
    gray_levels = GRAY_LEVELS.get(display_type, 0)

    os.makedirs(args.output_dir, exist_ok=True)

    # Generate both splash screens
    wake_key = BOARD_WAKE_KEY[args.board]
    screens = [
        ("splash", lambda w, h: generate_splash_svg(w, h, wake_key)),
        ("setup_complete", generate_setup_complete_svg),
        (
            "wifi_rejected",
            lambda w, h: generate_wifi_rejected_svg(
                w,
                h,
                boards.BOARD_WIFI_SETUP_KEY[args.board],
                boards.BOARD_WIFI_SETUP_HOLD[args.board],
            ),
        ),
        (
            "hotspot_complete",
            lambda w, h: generate_hotspot_complete_svg(w, h, wake_key),
        ),
    ]

    all_meta = {}

    for name, gen_func in screens:
        print(f"\n=== {name} ({w}x{h}) ===")

        svg_content, qr_x, qr_y, qr_size = gen_func(w, h)
        all_meta[name] = (qr_x, qr_y, qr_size)
        flat = display_type == "bwry"
        if flat:
            svg_content = flat_svg(svg_content)
        print(f"  QR placeholder: x={qr_x} y={qr_y} size={qr_size}")

        if args.svg_only:
            svg_path = os.path.join(args.output_dir, f"{name}.svg")
            with open(svg_path, "w") as f:
                f.write(svg_content)
            print(f"  SVG: {svg_path}")
            continue

        with tempfile.NamedTemporaryFile(suffix=".svg", delete=False) as tmp_svg:
            tmp_svg.write(svg_content.encode())
            tmp_svg_path = tmp_svg.name

        png_path = os.path.join(args.output_dir, f"{name}.png")

        try:
            if not svg_to_png(tmp_svg_path, png_path, w, h):
                sys.exit(1)
            print(f"  PNG: {png_path}")

            print(f"  Converting to EPDGZ via process-cli...")
            palette = PALETTES.get(display_type)
            if not png_to_epdgz(png_path, args.output_dir, w, h, gray_levels, palette):
                print(f"  ERROR: Failed to generate EPDGZ")
                sys.exit(1)

            epdgz_path = os.path.join(args.output_dir, f"{name}.epdgz")
            if flat:
                black = find_color(os.path.abspath(png_path), "#000000")
                white = find_color(os.path.abspath(png_path), "#ffffff")
                redraw_epdgz(epdgz_path, lambda px: clean_flat(px, black, white))
            else:
                compact_epdgz(os.path.abspath(png_path), epdgz_path, w, gray_levels > 0)
            print(f"  EPDGZ: {epdgz_path} ({os.path.getsize(epdgz_path)} bytes)")

            # Clean up thumbnail generated by process-cli
            thumb_path = os.path.join(args.output_dir, f"{name}.jpg")
            if os.path.exists(thumb_path):
                os.unlink(thumb_path)

        finally:
            os.unlink(tmp_svg_path)

    # Write metadata header
    splash_meta = all_meta["splash"]
    setup_meta = all_meta["setup_complete"]
    meta_path = os.path.join(args.output_dir, "splash_meta.h")
    generate_meta_header(
        splash_meta[0],
        splash_meta[1],
        splash_meta[2],
        setup_meta[0],
        setup_meta[1],
        setup_meta[2],
        display_type,
        args.board,
        meta_path,
    )
    print(f"\n  Metadata: {meta_path}")


if __name__ == "__main__":
    main()
