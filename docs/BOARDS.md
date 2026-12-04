# Board Notes

Hardware details and known issues for each supported board. The list of boards
is in the [README](../README.md#supported-hardware).

## Sensors and clocks

| Board | Temperature / humidity | Real-time clock | Battery monitoring |
|-------|------------------------|-----------------|--------------------|
| Waveshare PhotoPainter | SHTC3 | PCF85063 | AXP2101 PMIC |
| Seeed Studio XIAO EE02 / EE04 | — | — | ADC |
| Seeed Studio XIAO EE03 | SHT40 | — | ADC |
| Seeed Studio reTerminal E1001 / E1002 / E1003 / E1004 | SHT40 | PCF8563 | ADC, SY6974B charger |
| M5Stack M5Paper v1.1 | SHT30 | BM8563 | ADC |

## Choosing the panel

The XIAO EE03 and EE04 are driver boards: the same firmware drives any of the
panels below, and you say which one is attached:

- **When you install the firmware**: the [web flasher](https://aitjcize.github.io/esp32-photoframe/#flash)
  asks for the panel. Pick it there for a new frame with a panel other than
  the board's default, so it can show its setup screen from the first boot.
  "Keep the panel it has" leaves an installed frame's choice alone.
- **When you connect it to WiFi**: the setup page asks.
- **Later**: **Settings > General > Panel** (the frame restarts to drive the
  new one).

A factory reset keeps the choice.

| Board | Panels |
|-------|--------|
| XIAO EE03 | 10.3" ED103TC2 (Seeed's, the default), 10.3" ES103TC1 |
| XIAO EE04 | 7.3" Spectra 6 (50-pin, the default), 7.5" 4-level gray (24-pin), 7.5" black and white (24-pin) |

- **EE04**: set the board's jumper to the panel's connector (24-pin or 50-pin)
  before it restarts. The 7.5" panel (800x480, the one on the reTerminal
  E1001) shows 4 gray levels, or black and white with a faster, cleaner
  refresh. Neither 7.5" mode has been tested on an EE04 yet: please
  [open an issue](https://github.com/aitjcize/esp32-photoframe/issues) with
  what you see ([#169](https://github.com/aitjcize/esp32-photoframe/issues/169)).
- **EE03**: some kits come with an ES103TC1, which scans its rows the other
  way from Seeed's ED103TC2: with the wrong one picked, text reads backwards
  ([#161](https://github.com/aitjcize/esp32-photoframe/issues/161)). This
  replaces the "Mirror the picture" setting of earlier firmware; a frame that
  had it on drives the ES103TC1 after the update.

## Storage

Every board except the Waveshare PhotoPainter and the M5Paper keeps photos in
its internal flash. On the reTerminal an inserted SD card takes priority, with
internal flash as the fallback. The PhotoPainter and the M5Paper use their whole
16 MB flash for the two firmware slots, so they store photos on their SD card.

## M5Stack M5Paper

This is the only supported board built on the original **ESP32** rather than an
ESP32-S3; when flashing by hand, pass `--chip esp32` to esptool (see
[DEV.md](DEV.md#flashing-a-release-binary-by-hand)). The **v1.0** and **v1.1**
revisions are electrically identical (v1.1 only swapped the rigid panel for a
flexible one), so the same firmware runs on both. The touchscreen is not used.

## Known issues

- **PhotoPainter v1 restarts on USB and battery together**: the v1
  PhotoPainter board, with an AXP2101 power management IC, can restart at
  random when it is on USB power with its battery connected. **Workaround:**
  use either USB power or the battery, not both. Waveshare's v2 board replaces
  the AXP2101 with a TG28; see
  [waveshareteam/ESP32-S3-PhotoPainter#5](https://github.com/waveshareteam/ESP32-S3-PhotoPainter/issues/5)
  for the discussion and for owners who had their board replaced.
- **Staying awake on USB power**: a frame on deep sleep stays awake while it
  knows it is on external power. How it knows depends on the board:
  - The **reTerminal E1001 and E1002 (V1.2 and later), E1003 and E1004** read
    their SY6974B charger, and the **PhotoPainter** its power management IC, so
    any USB input keeps them awake: a computer, a charger or a power bank.
  - The **XIAO EE02, EE03 and EE04**, and **reTerminal E1001 and E1002 boards
    older than V1.2** (with the ETA6003 charger), can only detect a USB
    connection to a **computer**. A charger or power bank does not keep them
    awake.
  - The **M5Paper** cannot detect USB power at all.

  **Workaround** (for the last two groups): to keep the frame reachable on a
  charger, turn off deep sleep in **Settings > General**.
- **M5Paper Clear button**: the original ESP32 can only tell two buttons apart
  when waking from deep sleep, so the right-hand **Clear** button works only
  while the frame is awake. Press the centre button first to wake it.
