import json
from pathlib import Path

_BOARDS_JSON = Path(__file__).resolve().parent.parent / "boards" / "boards.json"

with open(_BOARDS_JSON, encoding="utf-8") as _f:
    BOARDS = json.load(_f)

BOARDS_BY_ID = {b["id"]: b for b in BOARDS}

SUPPORTED_BOARDS = {b["id"]: f'{b["label"]} ({b["display"]})' for b in BOARDS}

BOARD_DIMENSIONS = {b["id"]: tuple(b["resolution"]) for b in BOARDS}

# The key that wakes the frame (BOARD_HAL_WAKEUP_KEY_NAME in its board header),
# named on screens that tell the user to press or hold it.
BOARD_WAKE_KEY = {b["id"]: b["wake_key"] for b in BOARDS}

# The key held to set up WiFi again (BOARD_HAL_WIFI_SETUP_KEY_NAME), the wake key
# on most boards
BOARD_WIFI_SETUP_KEY = {b["id"]: b.get("wifi_setup_key", b["wake_key"]) for b in BOARDS}

# How long to hold that key to set up WiFi again (WIFI_SETUP_HOLD_MS, or the
# gesture of a companion MCU that owns the key)
BOARD_WIFI_SETUP_HOLD = {
    b["id"]: b.get("wifi_setup_hold", "for 5 seconds") for b in BOARDS
}

# Display color model per board: "gc16" / "gc4" / "bw" (16 / 4 / 2 grays), "bwry"
# (black, white, red, yellow), "spectra6" (6-color, the default). Used to pick the
# dithering palette for splash generation, etc.
BOARD_DISPLAY_TYPE = {b["id"]: b.get("display_type", "spectra6") for b in BOARDS}

# ESP-IDF target chip per board: ESP32-S3 unless boards.json says otherwise
# (the M5Paper is a plain ESP32, the OpenPaper 7 an ESP32-C6). Used to
# pass -DIDF_TARGET to idf.py and to pick the esptool --chip / bootloader offset.
BOARD_TARGET = {b["id"]: b.get("target", "esp32s3") for b in BOARDS}

# Flash offset of the 2nd-stage bootloader, which differs per chip family.
_BOOTLOADER_OFFSET = {"esp32": "0x1000", "esp32c5": "0x2000"}

# ESP Web Tools chipFamily string per IDF target.
_CHIP_FAMILY = {
    "esp32": "ESP32",
    "esp32s3": "ESP32-S3",
    "esp32c5": "ESP32-C5",
    "esp32c6": "ESP32-C6",
    "esp32c3": "ESP32-C3",
}


def board_chip_family(board):
    """ESP Web Tools chipFamily name for a board's target chip."""
    return _CHIP_FAMILY.get(BOARD_TARGET.get(board, "esp32s3"), "ESP32-S3")


def board_flash_size(board):
    """Flash size (e.g. "16MB") from the board's sdkconfig defaults."""
    defaults = _BOARDS_JSON.parent / f"sdkconfig.defaults.{board}"
    for line in defaults.read_text(encoding="utf-8").splitlines():
        if line.startswith("CONFIG_ESPTOOLPY_FLASHSIZE="):
            return line.split("=", 1)[1].strip().strip('"')
    raise ValueError(f"{defaults} sets no CONFIG_ESPTOOLPY_FLASHSIZE")


def board_flash_args(board):
    """(esptool chip name, bootloader flash offset) for a board."""
    target = BOARD_TARGET.get(board, "esp32s3")
    return target, _BOOTLOADER_OFFSET.get(target, "0x0")
