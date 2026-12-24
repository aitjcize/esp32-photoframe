# Bloomin8 Canvas — hardware notes and firmware access

Working notes for porting PhotoFrame firmware to Bloomin8 Canvas frames.
Two different products share the "13.3-inch" name; they do **not** share a
main SoC. Everything here is either verified on a physical unit (marked
**[verified]**) or inferred from the public vendor firmware (marked
**[from firmware]**, i.e. not yet confirmed on hardware).

Vendor OTA images (used for the analysis) live in a public Firebase bucket:
`https://firebasestorage.googleapis.com/v0/b/bloomin8-release.appspot.com/o?prefix=eink_frame_ota/`.
LAN API docs: <https://bloomin8.readme.io/>.

> **Do not flash a PhotoFrame build onto a Bloomin8 before reading
> [Before you write anything](#before-you-write-anything).** Take a full
> flash backup first, and never feed a PhotoFrame image to the vendor's
> own updater.

## Generations

| | 13.3" **Gen 1** | 13.3" **Gen 2** | 10" |
| --- | --- | --- | --- |
| Main SoC | ESP32-S3 (N16R8) | **ESP32-C5** + Nations N32 companion | ESP32-C5 + N32 |
| `board_model` | `sps_s3_v6_n16r8_el133uf1` | `bloomin8_c5_v2` | — |
| Panel id | `EL133UF1` | `HT133A01` / `EL133UF3` | `EL100UF1` |
| Resolution | 1200×1600 Spectra 6 | 1200×1600 Spectra 6 | 1200×1600 |
| Vendor FW stack | Arduino, ESP-IDF 5.5.1 | ESP-IDF 6.0.3 | ESP-IDF 6.0.3 |
| Vendor OTA track | `133` (one `.bin`) | `133C5` (zip) | `100` (zip) |

Identify a unit from its LAN API: `curl http://<FRAME_IP>/deviceInfo` and read
`board_model` / `screen_model`. On Gen 2 this returns `bloomin8_c5_v2` and
`HT133A01`.

The rest of this document is about **Gen 2 (ESP32-C5)**, the generation we
have in hand. For the S3 Gen 1 pin map and panel sequence see the
experimental `bloomin8_133_gen1` board target and its notes.

## Gen 2 board architecture [from firmware]

Gen 2 is a two-processor design:

- **ESP32-C5** runs the application: Wi-Fi download, image decode/dither,
  panel refresh, HTTP server. It is **powered on demand** and spends most of
  its life off.
- **Nations N32** (STM32F1-compatible, Cortex-M) is the always-on supervisor.
  It owns power, the buttons, the buzzer, the battery gauge (I²C), the BLE
  radio, the RTC/alarm, and the USB enable. It talks to the C5 over a UART
  using an `AT=...` command/URC protocol (`dri_n32_uart.c`, `app_at_bridge.c`
  on the C5 side). The N32 ships as two flash banks (`n32_bank1.bin`,
  `n32_bank2.bin`) and is itself updatable over that UART (`AT=N32OTA_...`).

Because the N32 controls power and wake, a PhotoFrame port must speak this AT
protocol to sleep, wake on schedule, drive display power and read the
battery. A PhotoFrame build that ignores the N32 will boot to a dark screen
and will not sleep or wake correctly.

### N32 power-button gestures [from firmware]

The N32 counts power-button clicks and dispatches an action. Confirmed
strings/handlers:

| Clicks | Action | Notes |
| --- | --- | --- |
| 1 | `sleep_wake` | wake if asleep; graceful shutdown if awake |
| 4 | `usb_toggle` | **toggles USB enable** (`key_pow: 4-press -> USB_EN %u -> %u`) |
| 5 | `factory_mode` | powers the C5 for factory/aging test |
| 6 | aging / `color_cycle` | |

Super-long-press (two 10 s holds) is a factory reset that **formats the SD
card and clears NVS** — avoid it.

## USB access [verified]

The USB-C port does **not** expose the C5's native USB-Serial-JTAG (no
`303a` device appears). Instead the data lines go to a **WCH CH343
USB-to-UART bridge** (VID `0x1A86`, PID `0x55D3`, "USB Single Serial"),
which is wired to the **C5's UART0 console at 115200**.

The bridge is **off by default**. To bring it up:

1. Plug in USB-C.
2. **Press the power button 4 times** (the N32 `usb_toggle`).
3. A serial device appears, e.g. `/dev/cu.wchusbserial*` on macOS,
   `/dev/ttyACM*` or `/dev/ttyUSB*` on Linux.

Caveats learned on the bench:

- Pressing the **reset button powers the bridge down** — the serial device
  disappears and you must 4-press again to get it back.
- The C5 is normally **unpowered**; you only see console output (or can
  flash) when the C5 is actually on. A single press wakes it.

### Confirming the console

With the C5 awake, reading the port at 115200 shows app logs such as
`dri_n32_uart.c RX <- AT=BATT?#`, `app_scheduler armed sleep-refresh`, etc.
That confirms the bridge is on C5 UART0.

## Entering download mode and dumping firmware [verified]

esptool's **own** reset (DTR/RTS) does **not** work here — those lines are
not wired to the C5's EN/boot-strap, so a plain `esptool ... read-flash`
reports `Failed to connect ... No serial data received`.

The trick that works: let esptool retry the connection while a **separate
`idf.py reset`** drives the chip into the ROM download stub, which esptool
then latches onto.

Prerequisites: ESP-IDF with esptool v5.x (esptool v5.7.0 used here), the USB
bridge enabled (4-press), and an IDF project configured for `esp32c5` in the
other terminal.

```sh
PORT=/dev/cu.wchusbserial5CDA1155621   # your bridge device
ESPTOOL=~/.espressif/python_env/idf6.0_py3.15_env/bin/esptool.py

# Terminal A — start the reader (it retries for a while):
$ESPTOOL --port $PORT --chip esp32c5 --connect-attempts 15 read-flash 0x8000 0x1000 ptable.bin

# Terminal B — immediately kick the chip into download mode:
idf.py -p $PORT reset
```

Useful read-only commands (each needs the concurrent `idf.py reset`):

```sh
# Chip, revision, MAC, security state:
$ESPTOOL --port $PORT --chip esp32c5 --connect-attempts 15 get-security-info

# Partition table (then decode it):
$ESPTOOL --port $PORT --chip esp32c5 --connect-attempts 15 read-flash 0x8000 0x1000 ptable.bin
python3 $IDF_PATH/components/partition_table/gen_esp32part.py ptable.bin

# FULL flash backup (do this before any write):
$ESPTOOL --port $PORT --chip esp32c5 --connect-attempts 15 read-flash 0 ALL backup.bin
```

## What the frame reported [verified]

Example unit (one physical Gen 2):

- Chip: **ESP32-C5HR8 rev v1.0**, 240 MHz, embedded **8 MB PSRAM**, external
  flash (no embedded flash), 48 MHz crystal.
- **Secure Boot: Disabled. Flash Encryption: Disabled.** `SPI_BOOT_CRYPT_CNT`
  = 0, no secure-boot key programmed. → the bootloader accepts **unsigned**
  images (both esptool and the vendor OTA path work).

Partition table (8 MB flash):

```
# Name,   Type, SubType, Offset,   Size
nvs       data  nvs      0x9000    24K
phy_init  data  phy      0xf000    4K
otadata   data  ota      0x10000   8K
ota_0     app   ota_0    0x20000   3M
ota_1     app   ota_1    0x320000  3M
storage   data  spiffs   0x620000  1M
```

Security state and the partition layout can differ between units and
firmware versions — re-check both on each frame before writing.

## Installing a custom image — the two routes

1. **esptool over the UART bridge.** Not bound by the OTA slot size (can
   rewrite the whole flash), but needs the `idf.py reset` dance and a backup.
2. **Vendor Wi-Fi OTA** (no cable). The C5 app serves `/update` (a raw app
   image → "OTA(raw)… reboot") and `/ota/upload` (the `133C5` zip:
   `c5_app.bin` + `n32_bank{1,2}.bin` + `manifest.json`). It uses standard
   `esp_ota_*` with two slots and is **rollback-aware**, so a bad image that
   never marks itself valid should roll back to the vendor app. **Constraint:
   the OTA slots are 3 MB**, so a full PhotoFrame build (~3.15 MB in an early
   C5 proxy build) must be slimmed to use this route; a small probe fits.

## Before you write anything

- Take **two full flash backups** (`read-flash 0 ALL`), verify they match
  (`shasum -a 256`), and store them **outside** the repo. Flash encryption is
  off, so a raw backup fully restores the unit.
- Re-confirm **secure boot / flash encryption are still disabled** on the
  specific unit (`get-security-info`).
- **Do not push a full PhotoFrame build blind.** It cannot yet drive the
  Gen 2 N32/panel and will boot dark. Push a tiny probe first — join Wi-Fi,
  print the partition table and eFuse/secure-boot state, reboot — to confirm
  slot size and recovery before trusting a real image.
- **Never** feed a PhotoFrame image to the vendor updater, and keep the
  factory SD card out during bring-up.

## Open items

- Decode the N32's remaining GPIO channels (C5 reset / boot-strap) and the
  factory-flash sequence, to document the vendor's intended production path.
- Gen 2 PhotoFrame port: N32 AT bridge (power, wake, battery, display power,
  RTC/alarm), C5 pin map, panel transport (HT133A01, dual-controller
  Spectra 6), and a slimmed app that fits a 3 MB OTA slot.
