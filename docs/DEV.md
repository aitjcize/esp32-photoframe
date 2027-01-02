# Developer Guide

This guide covers building the firmware from source and advanced configuration options.

## Software Requirements

- [ESP-IDF v6.0.3](https://github.com/espressif/esp-idf/releases/tag/v6.0.3) to match CI and release builds
- Python 3.10 or later
- npm, vite (note: this excludes use under Wayland)
- ESP Component Manager (comes with ESP-IDF)

## Building from Source

### 1. Set up ESP-IDF

```bash
# Source the ESP-IDF environment
cd <path to esp-idf>
. ./export.sh
```

### 2. Build the Project

Use `build.py` to configure and build each board. After switching ESP-IDF versions,
back up any custom `sdkconfig` settings and pass `--fullclean` to regenerate the file.

```bash
cd <path to photoframe-api>

# install npm dependencies
cd webapp
npm install
cd ..

# Build for Waveshare PhotoPainter (7.3" 6-color e-paper)
./build.py --board waveshare_photopainter_73

# Build for Waveshare ESP32-S3-ePaper-13.3E6 (13.3" 6-color e-paper)
./build.py --board waveshare_epaper_133e6

# Build for Seeed Studio XIAO EE02 (13.3" or 7.09" 6-color e-paper)
./build.py --board seeedstudio_xiao_ee02

# Build for Seeed Studio XIAO EE03 (10.3" 16-level grayscale e-paper)
./build.py --board seeedstudio_xiao_ee03

# Build for Seeed Studio XIAO EE04 (7.3" 6-color or 7.5" grayscale e-paper)
./build.py --board seeedstudio_xiao_ee04

# Build for Seeed Studio XIAO EE05 (4.26" black and white or 7.5" grayscale)
./build.py --board seeedstudio_xiao_ee05

# Build for Seeed Studio reTerminal E1001 (7.5" 4-level grayscale e-paper)
./build.py --board seeedstudio_reterminal_e1001

# Build for Seeed Studio reTerminal E1002 (7.3" 6-color e-paper)
./build.py --board seeedstudio_reterminal_e1002

# Build for Seeed Studio reTerminal E1003 (10.3" 16-level grayscale e-paper)
./build.py --board seeedstudio_reterminal_e1003

# Build for Seeed Studio reTerminal E1004 (13.3" 6-color e-paper)
./build.py --board seeedstudio_reterminal_e1004

# Seeed Studio reTerminal Sticky (3.97" 4-level grayscale, experimental)
./build.py --board seeedstudio_reterminal_sticky

# M5Stack M5Paper v1.0/v1.1 (4.7" 16-level grayscale, ESP32 — not S3)
./build.py --board m5stack_m5paper_v11

# Generic ESP32-S3 (N16R8) + Waveshare e-Paper HAT (7.3" 6-color or 7.5" grayscale)
./build.py --board generic_esp32s3

# Seeed Studio XIAO ESP32-C5 + Waveshare 7.3" e-Paper HAT (E) (ESP32-C5, RISC-V)
./build.py --board seeedstudio_xiao_esp32c5

# Bloomin8 Canvas 13.3" Gen 2 (13.3" 6-color, ESP32-C5, RISC-V)
./build.py --board bloomin8_133_gen2
# paperlesspaper OpenPaper 7 (7.3" 6-color, ESP32-C6 — no PSRAM, 4MB flash)
./build.py --board paperlesspaper_openpaper7

# PicPak (4.2" black, white, red and yellow, ESP32-C3 — no PSRAM)
./build.py --board picpak

# Clean build (optional)
./build.py --board waveshare_photopainter_73 --fullclean
```

The script automatically:
1. Builds the frontend webapp (`webapp/`)
2. Sets the correct `sdkconfig.defaults` for the selected board
3. Passes the board's target chip via `-DIDF_TARGET` (`esp32s3` for every board
   except the M5Paper, which is a plain `esp32`, the XIAO ESP32-C5 and
   Bloomin8 Gen 2, which are `esp32c5`, the OpenPaper 7, an `esp32c6`, and the
   PicPak, an `esp32c3`)
4. Runs `idf.py build` OR `idf.py build` with correct options

### 3. Flash and Monitor

The project uses ESP Component Manager to automatically download the `esp_jpeg` component during the first build.

```bash
# Flash to device (replace PORT with your serial port, e.g., /dev/cu.usbserial-*)
idf.py -p PORT flash

# Monitor output
idf.py -p PORT monitor

# Flash and monitor in one go
idf.py -p PORT flash monitor
```

**Note:** On the first build, ESP-IDF will automatically download the `esp_jpeg` component from the component registry. This requires an internet connection.

### Flashing a release binary by hand

The [web flasher](https://aitjcize.github.io/esp32-photoframe/#flash) is the
easy way, and keeps the frame's settings. To flash from the command line
instead, download the merged binary for your board from
[Releases](https://github.com/aitjcize/esp32-photoframe/releases). Writing it at
0x0 resets every setting, WiFi included (stored photos are kept):

```bash
# ESP32-S3 boards (everything except the M5Paper, the XIAO ESP32-C5, the Bloomin8 Gen 2, the OpenPaper 7 and the PicPak)
esptool.py --chip esp32s3 --port /dev/ttyUSB0 --baud 921600 write_flash 0x0 photoframe-firmware-<board>-merged.bin

# M5Stack M5Paper (ESP32)
esptool.py --chip esp32 --port /dev/ttyUSB0 --baud 921600 write_flash 0x0 photoframe-firmware-m5stack_m5paper_v11-merged.bin

# Seeed XIAO ESP32-C5
esptool.py --chip esp32c5 --port /dev/ttyACM0 --baud 921600 write_flash 0x0 photoframe-firmware-seeedstudio_xiao_esp32c5-merged.bin

# paperlesspaper OpenPaper 7 (ESP32-C6)
esptool.py --chip esp32c6 --port /dev/ttyUSB0 --baud 921600 write_flash 0x0 photoframe-firmware-paperlesspaper_openpaper7-merged.bin

# PicPak (ESP32-C3)
esptool.py --chip esp32c3 --port /dev/ttyACM0 --baud 921600 write_flash 0x0 photoframe-firmware-picpak-merged.bin
```

If the board isn't detected, put it in download mode first (on the
PhotoPainter: hold BOOT and press PWR; on the XIAO ESP32-C5: hold BOOT and
tap RESET; on the OpenPaper 7: hold the small button and press the large one; on the
PicPak: hold the button while you plug in USB).

## Configuration Options

Edit `main/config.h` to customize firmware behavior:

```c
#define AUTO_SLEEP_TIMEOUT_SEC      120          // Auto-sleep timeout (2 minutes)
#define DEFAULT_ROTATE_CRON         "0 */12 *"       // Default rotation schedule (every 12h)
#define DISPLAY_WIDTH               800           // E-paper width
#define DISPLAY_HEIGHT              480    // E-paper height
```

### Key Configuration Parameters

- **AUTO_SLEEP_TIMEOUT_SEC**: Time in seconds before the device enters deep sleep when idle
- **DEFAULT_ROTATE_CRON**: Default rotation schedule (cron) for fresh devices, configurable via the web interface
- **DISPLAY_WIDTH/HEIGHT**: E-paper display dimensions (800×480 for landscape)

## Development Workflow

### Serial Monitor

Monitor device logs in real-time:

```bash
idf.py -p PORT monitor
```

Press `Ctrl+]` to exit the monitor.

### Erase Flash

To completely reset the device (including WiFi credentials):

```bash
idf.py erase-flash
```

### Finding Serial Port

**macOS:**
```bash
ls /dev/cu.*
```

**Linux:**
```bash
ls /dev/ttyUSB*
```

**Windows:**
Check Device Manager for COM ports.

## Project Structure

```
esp32-photoframe/
├── main/
│   ├── main.c                 # Entry point
│   ├── config.h               # Configuration
│   ├── display_manager.c      # E-paper display control
│   ├── http_server.c          # Web server and API
│   ├── image_processor.c      # Image processing (dithering, tone mapping)
│   ├── power_manager.c        # Sleep/wake management
│   └── webapp/                # Web interface files
├── components/
│   └── epaper_src/            # E-paper driver
├── process-cli/               # Node.js CLI tool
└── docs/                      # Demo page
```

## Debugging

### Enable Verbose Logging

In `idf.py menuconfig`:
1. Navigate to `Component config` → `Log output`
2. Set default log level to `Debug` or `Verbose`

### Checking the low battery badge on a frame on USB

The badge is never drawn on USB power, so to look at it on the desk build
with a forced charge level:

```bash
EXTRA_CPPFLAGS=-DLOW_BATTERY_BADGE_DEMO_PERCENT=12 python3 build.py --board <board> --fullclean
```

Every picture then carries the badge. Rebuild without the flag
before flashing a frame for real use.

### Decoding a crash report

When the firmware panics it saves a core dump to the `coredump` partition. The
next boot turns it into a one-line record, logs it (`COREDUMP: ...`, also in the
debug log when that is on) and keeps it until cleared: the web UI shows it
under **Settings → Maintenance → Last Crash** (Copy Report copies the line),
and `GET /api/system-info` returns it as `last_crash`. For example:

```
LoadProhibited, vaddr 0x00000000 | task httpd, pc 0x4201a2b3, bt 0x4201a2b3 0x4201c3d4 0x4037a1b2 | fw v2.20.1, elf 1a2b3c4d, board seeedstudio_xiao_ee02 | found 2026-09-21T14:13:20Z | dump 23456 B
```

After a panic reset the reason may include `last failed alloc 32 B caps=0x804`.
That example is a request for byte-addressable internal RAM. The hook saves
only the last request size and capability mask plus a counter in internal
RAM. A matching firmware can add the note when that RAM survives the reset
and the reason has space. A failure may have been recovered earlier in the
boot. Check the backtrace before drawing a conclusion about the cause.

For URL rotations, enable debug logging to see internal RAM, largest block,
low water mark, PSRAM and failures around the download, after configuration
and at sleep. The scheduled HTTPS test in [the device suite](../webapp/e2e/README.md#scheduled-wake-and-debug-logging-186)
checks these readings on one timer wake. The optional stress test runs three in a row.

On boards with Tailscale, blocks over 1 KB go to PSRAM first
(`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`). Memory for DMA must be asked for with
`heap_caps_malloc(..., MALLOC_CAP_DMA)`; a plain `malloc` may return PSRAM.

To turn the addresses into source lines:

1. Download `<board>-<version>.elf` for the reported `board` and `fw` from the
   [release](https://github.com/aitjcize/esp32-photoframe/releases) (for a
   local build, use `build/esp32-photoframe.elf` of that build).
2. Check that it is the build that crashed: its SHA-256 must start with the
   `elf` value. `fw unknown` means the frame was running a different build when
   it found the dump (e.g. it was reflashed after crash-looping); find the
   release ELF whose SHA-256 matches.
   ```bash
   shasum -a 256 seeedstudio_xiao_ee02-v2.20.1.elf
   ```
3. Resolve the PC and backtrace with the ESP-IDF toolchain (after
   `. $IDF_PATH/export.sh`). The example uses an ESP32-S3. Use
   `xtensa-esp32-elf-addr2line` for the M5Paper and
   `riscv32-esp-elf-addr2line` for the ESP32-C5 and ESP32-C6 boards. Their
   records contain the program counter and return address (PC and RA) only.
   ```bash
   xtensa-esp32s3-elf-addr2line -pfiaC -e seeedstudio_xiao_ee02-v2.20.1.elf 0x4201a2b3 0x4201c3d4 0x4037a1b2
   ```

The dump is erased once its record is saved, so it can't be pulled over USB
afterwards; a dump the firmware can't summarise stays in flash for
`idf.py coredump-info`.

### Common Issues

**Build fails with component errors:**
- Ensure ESP Component Manager is up to date
- Delete `managed_components/` and rebuild

**Flash fails:**
- Check USB cable connection
- Try a different USB port
- Reduce baud rate: `idf.py -p PORT -b 115200 flash`

**Device not responding:**
- Press and hold BOOT button while connecting USB
- Try erasing flash: `idf.py erase-flash`
