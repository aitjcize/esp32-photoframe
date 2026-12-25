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
protocol to sleep and wake on schedule. The `bloomin8_133_gen2`
target does; the N32 keeps its factory firmware. `main/wake_scheduler.h` is the
interface: `wake_scheduler_companion.c` uses the N32's alarm, and other boards
use the ESP32's RTC through `wake_scheduler_rtc.c`.

### C5 pin map [from firmware]

From the 133C5 v1.1.13 app.

| Function | GPIO |
| --- | --- |
| Panel and SD clock / MOSI / MISO | 10 / 9 / 8 (SPI2, 20 MHz, mode 0) |
| Panel CS left / right | 13 / 2 |
| Panel reset / BUSY (low = busy) / supply enable | 3 / 14 / 25 |
| SD CS / enable (active low) / detect (low = inserted) | 24 / 0 / 1 |
| N32 UART TX / RX | 4 / 5 (UART1, 921600 8N1) |
| I²C SDA / SCL | 7 / 6 (100 kHz) |
| Status output / power self-hold | 23 / 27 |

The panel has no D/C pin: the first byte of each CS window is the command.
GPIO13 and 14 are also the C5's native USB pins, so USB-Serial-JTAG must stay
disabled.

The I²C bus carries an ETA9002 fuel gauge (`0x24`) and an ETA69631 charger
(`0x6B`, BQ25601 register layout). The N32 reads them while the C5 is off, so
release both pins before powering off.

The N32 never writes to the charger. The vendor's C5 app sets it at every
start, and so does PhotoFrame: full at 4.35 V, 2 A, done below 100 mA, charging
on, watchdog off. Without that, a charger that lost power with the battery
would go back to its own defaults. `REG04` counts 10 mV steps from 4.07 V and
`REG02` 20 mA steps, unlike the BQ25601.

### Panel sequence [from firmware]

The init commands match Gen 1 except that `0xA5` goes to the left controller
only. The reset is a single 20 ms pulse. Before the pixel data, the left
controller gets command `0x40` with no data, a BUSY wait and 30 ms. Both CS
lines stay low until BUSY clears after power-on, refresh and power-off.

### N32 protocol [from firmware]

The N32 sends `AT=...`, the C5 sends `AT+...#` and a newline. Some N32 replies
omit the `#`.

| C5 sends | N32 answers | |
| --- | --- | --- |
| `AT+GETBOOT?#` | `AT=GETBOOT,<reason>#` | `cold`, `reset`, `cron`, `powerkey`, `phone`, `lowpower`, `lowbatt`, `lowbatt_recover`, `factory`, `colorcycle`, `unknown` |
| `AT+SETCRON,<seconds>#` | `AT=SETCRON=OK` | alarm that many seconds from now, 0 clears it |
| `AT+GETCRON?#` | `AT=GETCRON,<seconds>#` | seconds left, 0 once fired |
| `AT+POWEROFF#` | `AT=POWEROFF=OK` | cuts the C5's power about 1.5 s later |
| `AT+SHUTDOWN#` | `AT=POWEROFF=OK` | the same, then wakes it with `lowbatt_recover` once the battery is above 5% |

- `AT+BTMAC?#` answers `AT=BTMAC,<12 hex digits>#`, the address of the N32's
  radio. While the C5 is off, writing `01` then `00` to characteristic `F001`
  of its service `F000` powers it on with reason `phone`, the same pulse as
  Gen 1. Service `FFF0` is the vendor app's channel.
- `AT=BATT?#` asks for `AT+BATT,<percent>#`.
- `AT=POWERSHORT#` is a press while the C5 runs. `AT=RESTORE#` is the second of
  two 10 s holds; the C5 decides what to do about it.
- An alarm that fires before the power is cut only sends `AT=CRON_FIRED#`. The
  frame would then stay off, so never set one for the next few seconds.
- `AT+SETNAME,<name>#` renames that radio and answers `AT=SETNAME=OK`. It
  takes 18 characters, but advertises only the first 11. The N32 keeps the
  name, writing flash only when it changes. PhotoFrame uses `PF-1A2B3` until
  WiFi is set up, so the app can offer and wake a frame that fell asleep
  during setup, then `Frame 1A2B3`.
- `AT+SETTIME` is acknowledged but stores nothing. The N32 has no wall clock.
- The N32 wakes the C5 once at 10% (`lowpower`) and once at 5% (`lowbatt`), and
  not again until the battery is above 10% or on external power.
- After `AT+SHUTDOWN#` the N32 ignores its alarm until something else wakes
  the C5; the button and Bluetooth still do. At 5% on battery the vendor's app
  clears the alarm and sends it, and so does PhotoFrame.
- The vendor's app has nothing to switch off before `AT+POWEROFF#`: the N32
  cuts the power of everything the C5 runs.
- GETBOOT keeps its answer across a C5 software restart.
- No timeout was found that powers off a C5 that stays silent.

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

With the USB bridge enabled (4-press), esptool v5.x (v5.7.0 used here)
connects with its normal reset, both from the vendor app and from PhotoFrame.
Early attempts failed with `No serial data received`, most likely because the
C5 was off: press the power button once and run the command again.

```sh
PORT=/dev/cu.wchusbserial5CDA1155621   # your bridge device
ESPTOOL="esptool --port $PORT --chip esp32c5 --connect-attempts 15"

# Chip, revision, MAC, security state:
$ESPTOOL get-security-info

# Partition table (then decode it):
$ESPTOOL read-flash 0x8000 0x1000 ptable.bin
python3 $IDF_PATH/components/partition_table/gen_esp32part.py ptable.bin

# FULL flash backup (do this before any write):
$ESPTOOL read-flash 0 ALL backup.bin
```

On this bridge the stub read is only reliable at the default **115200 baud**
(~11 kB/s, so a full 16 MB dump takes ~25 min); `-b 460800` and `921600` both
corrupt mid-read ("Invalid head of packet" / "Serial data stream stopped").
`read-flash 0 ALL` reads the whole physical chip including the bootloader at
**0x2000** (offset 0x0 reads blank `0xff`, which is normal on the C5).

## What the frame reported [verified]

Example unit (one physical Gen 2):

- Chip: **ESP32-C5HR8 rev v1.0**, 240 MHz, embedded **8 MB PSRAM**, external
  flash (no embedded flash), 48 MHz crystal.
- **Secure Boot: Disabled. Flash Encryption: Disabled.** `SPI_BOOT_CRYPT_CNT`
  = 0, no secure-boot key programmed. → the bootloader accepts **unsigned**
  images (both esptool and the vendor OTA path work).

The flash is **16 MB**. The vendor partition table uses only the first 8 MB:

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
   rewrite the whole flash), but needs a backup.
2. **Vendor Wi-Fi OTA** (no cable). The C5 app serves `/update` (a raw app
   image → "OTA(raw)… reboot") and `/ota/upload` (the `133C5` zip:
   `c5_app.bin` + `n32_bank{1,2}.bin` + `manifest.json`). It uses standard
   `esp_ota_*` with two slots and is **rollback-aware**, so a bad image that
   never marks itself valid should roll back to the vendor app. **Constraint:
   the OTA slots are 3 MB**, and this route keeps the vendor's partition
   table, which PhotoFrame does not support. Use it for a small probe only.

## Before you write anything

- Take **two full flash backups** (`read-flash 0 ALL`) and compare them. They
  will **not** be byte-identical: the C5 rewrites `nvs` whenever it runs
  between the reads, so only `nvs` should differ — every other region
  (bootloader, partition table, phy_init, otadata, both app slots, storage,
  the blank tail) must match, which is what proves the read is complete and
  uncorrupted. Store them **outside** the repo and never commit them: they are
  Bloomin8's proprietary firmware and `nvs` carries per-unit identity and
  calibration. Flash encryption is off, so a raw image fully restores the unit.
- Re-confirm **secure boot / flash encryption are still disabled** on the
  specific unit (`get-security-info`).
- The Gen 2 build has been flashed to one frame: it boots, refreshes the panel
  and opens Wi-Fi setup. Sleep, scheduled wakes and battery readings are not
  proven yet, so keep the backup at hand.
- **Never** feed a PhotoFrame image to the vendor updater, and keep the
  factory SD card with the backup: PhotoFrame writes to the card it finds.

## Back up, install and restore (Gen 2)

The [website](https://aitjcize.github.io/esp32-photoframe/#bloomin8) has these
steps for owners.

The backup is not optional. Bloomin8's downloads carry only the C5 app (plus
the N32 banks), not the bootloader, partition table, `phy_init` or `nvs`, and
a PhotoFrame install replaces the partition layout. The downloads alone can't
bring a frame back.

1. Press the power button 4 times to turn on USB, then once more to wake the
   frame: it plays a start-up sound. The port is there without that, but nothing
   answers on it.
2. Back up, either with **Back up my frame** on the website (around 5 to 10
   minutes) or with `read-flash 0 ALL backup.bin` (around 25). The website asks the chip for the
   MD5 of each 128 KB, skips the blank ones and saves a full 16 MB image.
3. Build, then flash from `build/` (around 4 minutes):

   ```sh
   $ESPTOOL write-flash @flash_args
   ```

4. To go back, use **Restore my frame** on the website (it also takes the shorter
   file), or:

   ```sh
   $ESPTOOL write-flash 0 backup.bin
   ```

Flashing with esptool and restoring a backup from the website (under 5 minutes) are
verified on a Gen 2. Not yet tried: backing up and installing from the browser. Each owner restores their
own backup; the vendor's firmware is not ours to distribute.

## Open items

- Decode the N32's remaining GPIO channels (C5 reset / boot-strap) and the
  factory-flash sequence, to document the vendor's intended production path.
- Test the `bloomin8_133_gen2` target on a frame: panel, power-off current,
  key and alarm wakes, and how far the N32's alarm drifts.
- Check on a frame that it stays off at 5% and comes back once charged.
