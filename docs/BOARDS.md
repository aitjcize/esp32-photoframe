# Board Notes

Hardware details and known issues for each supported board. The list of boards
is in the [README](../README.md#supported-hardware).

## Sensors and clocks

| Board | Temperature / humidity | Real-time clock | Battery monitoring |
|-------|------------------------|-----------------|--------------------|
| Waveshare PhotoPainter | SHTC3 | PCF85063 | AXP2101 PMIC |
| Waveshare ESP32-S3-ePaper-13.3E6 | — | — | ADC, ETA6098 charger |
| Seeed Studio XIAO EE02 / EE04 / EE05 | — | — | ADC |
| Seeed Studio XIAO EE03 | SHT40 | — | ADC |
| Seeed Studio reTerminal E1001 / E1002 / E1003 / E1004 | SHT40 | PCF8563 | ADC, SY6974B charger |
| Seeed Studio reTerminal Sticky | SHT40 | PCF8563 | BQ27220 fuel gauge |
| M5Stack M5Paper v1.1 | SHT30 | BM8563 | ADC |
| paperlesspaper OpenPaper 7 | — | — | ADC |
| PicPak | — | — | ADC |
| Generic ESP32-S3 + Waveshare HAT | — | — | — (always on external power) |
| Seeed Studio XIAO ESP32-C5 + Waveshare HAT | — | — | ADC |

## Choosing the panel

The XIAO EE02, EE03, EE04, EE05 and generic ESP32-S3 each have a firmware image
that supports several panels. Choose the attached panel when you install the
firmware or change it later.

- **When you install the firmware**: the [web flasher](https://aitjcize.github.io/esp32-photoframe/#flash)
  asks for the panel. Pick it there for a new frame with a panel other than
  the board's default, so it can show its setup screen from the first boot.
  "Keep the panel it has" leaves an installed frame's choice alone.
- **Later**: **Settings > General > Panel** (the frame restarts to drive the
  new one).

A factory reset keeps the choice.

| Board | Panels |
|-------|--------|
| XIAO EE02 | 13.3" Spectra 6 (the default), 7.09" Spectra 6 (GDEB0709E01) |
| XIAO EE03 | 10.3" ED103TC2 (Seeed's, the default), 10.3" ES103TC1 |
| XIAO EE04 | 7.3" Spectra 6 (50-pin, the default), 7.5" 4-level gray (24-pin), 7.5" black and white (24-pin) |
| XIAO EE05 | 4.26" black and white (SSD1677, the default), 7.5" 4-level gray, 7.5" black and white |
| Generic ESP32-S3 | 7.3" Spectra 6 (the default), 7.5" 4-level gray, 7.5" black and white |

- **EE02** owners with the [7.09" kit](https://wiki.seeedstudio.com/7inch09_epaper_kit_with_esp_idf/)
  should select **7.09"** before installing. It uses the same 1200×1600
  image as the 13.3" panel with different panel timing and booster settings.
  Older builds only drive the 13.3" panel.
- **TRMNL 7.5" OG DIY Kit** owners can select the kit directly in the
  installer. It writes the EE04 firmware and selects 7.5" black and white.
  Check the 24-pin jumper setting if fitted. This matches [Seeed's S3 Plus
  kit](https://wiki.seeedstudio.com/ogdiy_kit_works_with_arduino/). The
  integrated ESP32-C3 panel and black/white/red glass are unsupported.
- **EE05** has a single 24-pin connector. Select the 4.26" SSD1677 or the
  7.5" UC8179 panel before flashing. Both are 800×480 and need different
  controller commands. Other panel sizes listed by [Seeed](https://wiki.seeedstudio.com/epaper_ee05/)
  are unsupported. Hardware reports are welcome on [#184](https://github.com/aitjcize/esp32-photoframe/issues/184).
- **EE04**: set the board's jumper to the panel's connector (24-pin or 50-pin)
  before it restarts. The 7.5" panel (800x480, the one on the reTerminal
  E1001) shows 4 gray levels, or black and white with a faster, cleaner
  refresh. The 4-level gray mode still needs hardware testing. Please
  [open an issue](https://github.com/aitjcize/esp32-photoframe/issues) with
  what you see ([#169](https://github.com/aitjcize/esp32-photoframe/issues/169)).
- **EE03**: some kits come with an ES103TC1, which scans its rows the other
  way from Seeed's ED103TC2: with the wrong one picked, text reads backwards
  ([#161](https://github.com/aitjcize/esp32-photoframe/issues/161)). This
  replaces the "Mirror the picture" setting of earlier firmware, which isn't
  carried over: pick the ES103TC1 once after the update.

## Storage

Every board except the Waveshare PhotoPainter and the M5Paper keeps photos in
its internal flash. On the reTerminal, the Waveshare 13.3E6 and the Bloomin8
Gen 2 an inserted SD card takes priority, with internal flash as the fallback. The PhotoPainter and the M5Paper use their whole
16 MB flash for the two firmware slots, so they store photos on their SD card.
The XIAO ESP32-C5 has 8 MB of flash, which leaves about 2.9 MB for photos.
The OpenPaper 7 keeps them in a separate 16 MB flash chip.
The PicPak has 32 MB of flash, of which the firmware uses 16.

## Waveshare ESP32-S3-ePaper-13.3E6

Waveshare's [13.3" kit](https://www.waveshare.com/esp32-s3-epaper-13.3e6.htm):
a driver board with a bare Spectra 6 panel, without a case or a battery. Support
was built from Waveshare's
[schematic and examples](https://github.com/waveshareteam/ESP32-S3-ePaper-13.3E6)
and hasn't been tried on the board yet. If you have one, please
[open an issue](https://github.com/aitjcize/esp32-photoframe/issues) with what
you see.

- **SPI switches**: leave both BS switches at 0 (4-wire SPI), as Waveshare's
  examples need them.
- **Button**: BOOT wakes the frame. While it is awake, hold BOOT for 5 seconds
  to set up WiFi again. RESET restarts it.
- **Battery**: check that the + and - of your cell's plug match the marks on the
  board. The board charges it at 0.2 A, so a large cell takes a long time.
- **Battery life**: expect less than from other frames. The board's main power
  converter is wired to run at full power while the frame sleeps, and the
  firmware can't change that.
- **Clock**: from the network. The board has none that runs without the ESP32.
- **Speaker and microphones** aren't used.

## Seeed Studio reTerminal Sticky

Experimental. The [Sticky](https://www.seeedstudio.com/sticky/docs/en/device-guide/hardware-overview/)
uses its own ESP32-S3 firmware. The driver reads the display ID over MOSI
and selects SSD1677 or SSD2677 for 800×480 four-level grayscale. The
button marked AI / Power wakes the frame. Up rotates pictures and Down
acts as Clear. Touch, microphone and motion shortcuts are unused.

Before replacing the factory firmware, save a full flash backup.
To verify a unit, check that all four gray bands appear in order and text
reads correctly. Check a second refresh, SD and internal storage, battery
and USB readings, then scheduled and button wakes on battery. Include the
controller ID from the serial log in any report.

The pin mapping, power sequence and display register settings follow
[Seeed's ESP-IDF examples](https://github.com/Seeed-Projects/OSHW-reTerminal-Sticky/tree/7b47ebec7148d90cd5e2374e9a30e41ecc1e879d/examples/esp-idf)
([MIT notice](Seeed-Sticky-LICENSE.txt)).

## M5Stack M5Paper

This is the only supported board built on the original **ESP32** rather than an
ESP32-S3; when flashing by hand, pass `--chip esp32` to esptool (see
[DEV.md](DEV.md#flashing-a-release-binary-by-hand)). The **v1.0** and **v1.1**
revisions are electrically identical (v1.1 only swapped the rigid panel for a
flexible one), so the same firmware runs on both. The touchscreen is not used.

## Generic ESP32-S3 + Waveshare e-Paper HAT

For a frame you build yourself: an ESP32-S3 dev board wired to a Waveshare
e-Paper HAT ([#93](https://github.com/aitjcize/esp32-photoframe/issues/93)).
It hasn't been tested on hardware yet; please
[open an issue](https://github.com/aitjcize/esp32-photoframe/issues) with
what you see.

- **Board**: an ESP32-S3 with **16 MB flash and 8 MB octal PSRAM**, such as
  the ESP32-S3-DevKitC-1 N16R8 or a clone. A board with less flash or PSRAM,
  or the original ESP32 (Waveshare's "e-Paper ESP32 Driver Board"), can't run
  this firmware.
- **Panels**: the 7.3" Spectra 6, or a 7.5" 800x480 panel in 4-level gray or
  black and white. Pick yours in the web flasher or under
  **Settings > General > Panel**.
- **Wiring** (the same pins as the Waveshare PhotoPainter):

  | HAT | ESP32-S3 |
  |-----|----------|
  | VCC | 3V3 |
  | GND | GND |
  | DIN | GPIO11 |
  | CLK | GPIO10 |
  | CS | GPIO9 |
  | DC | GPIO8 |
  | RST | GPIO12 |
  | BUSY | GPIO13 |

  If your HAT has a **PWR** pin, connect it to 3V3 as well.
- **Buttons**: **BOOT** is the wake button; held for 5 seconds, it sets up
  WiFi again. There are no Rotate or Clear buttons. Holding BOOT while you
  press **RESET** puts the board in download mode for flashing.
- **Power**: there is no battery, so the frame stays awake on its USB power
  and rotates on schedule with the web interface always reachable.
- **Storage**: photos are kept in internal flash.
- **RGB LED**: the WS2812 that many of these boards have (GPIO48, or GPIO38
  on the DevKitC-1 v1.1) lights up white at power-on; the firmware turns it
  off. Don't wire anything else to those two pins.

## Seeed Studio XIAO ESP32-C5 + Waveshare e-Paper HAT

For a frame you build yourself: a Seeed Studio
[XIAO ESP32-C5](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started/)
wired to a Waveshare 7.3" e-Paper HAT (E), with a LiPo on the XIAO's battery
pads. This is the only supported board built on an **ESP32-C5** (RISC-V);
when flashing by hand, pass `--chip esp32c5` to esptool (see
[DEV.md](DEV.md#flashing-a-release-binary-by-hand)). It has been tested on
one frame; deep sleep on battery, the D0 wake button and OTA updates haven't
been tested yet: please
[open an issue](https://github.com/aitjcize/esp32-photoframe/issues) with
what you see.

- **Board**: the XIAO ESP32-C5 (ESP32-C5HR8: 8 MB flash, 8 MB quad PSRAM).
- **Panel**: the 7.3" Spectra 6 (800x480) only.
- **WiFi**: joins 2.4 GHz or 5 GHz networks.
- **Wiring**:

  | HAT | XIAO ESP32-C5 |
  |-----|---------------|
  | VCC | 3V3 |
  | GND | GND |
  | DIN | D10 (GPIO10) |
  | CLK | D8 (GPIO8) |
  | CS | D1 (GPIO0) |
  | DC | D6 (GPIO11) |
  | RST | D4 (GPIO23) |
  | BUSY | D7 (GPIO12) |

  D9 (MISO) and D5 stay free; the strapping pins (D2, D3, BOOT) are not used.
- **Buttons**: the wake button is optional: a push button from **D0**
  (GPIO1) to GND. Only GPIO0-6 can wake the ESP32-C5 from deep sleep, so
  **BOOT** can't. See [WiFi setup without a button](WIFI_SETUP.md#changing-the-wifi-network).
  There are no Rotate or Clear buttons.
- **Battery**: read on GPIO6 through the board's 100k/100k divider, which
  GPIO26 switches on only for the reading.
- **Console**: the log is on the USB port (USB-Serial-JTAG). UART0's pins
  are D6 and D7, which drive the panel.
- **Download mode**: hold **BOOT** and tap **RESET**.
- **Storage**: photos are kept in internal flash.

## Bloomin8 Canvas 13.3 Gen 1 (experimental)

Build locally with `./build.py --board bloomin8_133_gen1 --fullclean` in
the [development environment](DEV.md). This target is excluded from
release packages and the web installer. It assumes the **133 ESP32-S3
N16R8** board. The **133C5 Gen 2** uses different hardware.

**Before writing anything**, verify the chip, flash size, security state
and a working recovery connection. Save two matching full 16 MiB factory
flash reads privately, including bootloader, partitions, calibration and
NVS. Confirm that the original image can be restored. Stop if the security
state or recovery path is unclear. The partition layout changes. Never
feed this build to the vendor updater.

The provisional pin map and panel sequence come from
[133 v1.8.46 b1227](https://support.bloomin8.com/hc/en-us/articles/13924709138831-Download-Firmware).
No physical unit has been tested. Check these signals on stock hardware
before using this target.

- **Panel** — 1200 × 1600 Spectra 6, two controllers. Clock 12, MOSI 11,
  CS 10 and 15, D/C 16 held low, reset 17, BUSY 18. Verify single-lane
  transfers and the D/C level. Check GPIO6 (high while awake) and GPIO7
  (panel supply) before relying on sleep. Compare labeled corners, all
  six colors and a line across the center on two successive refreshes.
- **Storage and sleep** — internal LittleFS only. Leave the factory SD card
  out during testing. The external RTC is unused. Check GPIO8 button wake,
  a scheduled server download and sleep current. Compare the GPIO1 battery
  estimate against a meter. USB data connection is a charging proxy.
- **Bluetooth** — the built-in radio is off by default. After verifying
  the stock radio's F000/F001 pulse and address, enable Bluetooth wake
  under Power. The firmware uses GPIO47 for radio power and GPIO3 for
  active-low wake. It leaves the radio's UART configuration untouched.
  Test with the frame asleep, then check that the button and timer
  still work. No external wiring or LINK mode applies.

## Bloomin8 Canvas 13.3 Gen 2

Install it from the [web installer](https://aitjcize.github.io/esp32-photoframe/#bloomin8),
or build it with `./build.py --board bloomin8_133_gen2 --fullclean` in the
[development environment](DEV.md). It is for the **133C5** board: an
ESP32-C5HR8 with 16 MB flash and a Nations N32 companion. The **Gen 1**
ESP32-S3 board uses different hardware.

The pin map, panel sequence and companion protocol come from the 133C5
v1.1.13 firmware. Read [the hardware notes](bloomin8.md) first, and make a
full flash backup.
Flash over the USB-C serial bridge only: the partition layout changes, so
never feed this build to the vendor updater.

- **Companion** — the N32 keeps its factory firmware. It switches the
  ESP32-C5's power, so a sleeping frame is off and its state is kept in NVS.
- **Power button** — press to wake, press again to sleep. Hold for 10
  seconds, twice, to set up WiFi again. Pictures and settings stay.
- **Clock** — estimated from the N32's alarm after each wake, then synced
  over WiFi. Without auto-rotate there is no alarm, so a frame in hotspot
  mode loses the time when it sleeps.
- **Storage** — the SD card when one is in at power-on, otherwise about 8.9 MB
  of internal flash. Use a card of your own and keep the factory one with your
  backup: the frame adds its albums to the card, and can format it.
- **Battery** — read from the gauge and charger, so any charger counts as
  external power. At 5% the frame stops waking on schedule until it is charged,
  as with the factory firmware. The power button and Bluetooth still wake it.
- **Bluetooth** — setup works over the ESP32-C5's own radio. The N32's radio
  wakes the frame from ESP Frame, PhotoFrame Server and Home Assistant with no
  wiring or settings. It cannot be turned off.

## paperlesspaper OpenPaper 7

The [7" frame](https://paperlesspaper.de/en/buy-7-inch-epaper-picture-frame)
with the Paper 7 V2 board: an ESP32-C6 with 4 MB of flash and no PSRAM.
Support was built from paperlesspaper's
[firmware](https://github.com/paperlesspaper/paperlesspaper-firmware) and
[schematic](https://github.com/paperlesspaper/paperlesspaper-hardware) and
hasn't been tried on the frame yet. Please report what you see on
[#164](https://github.com/aitjcize/esp32-photoframe/issues/164). The larger
OpenPaper L is not supported.

**Back up the original firmware first.** The frame's memory holds the
certificates it uses to reach paperlesspaper's service, and only they can issue
new ones. Use [Back up my frame](https://aitjcize.github.io/esp32-photoframe/#backup),
or hold the small button, press the large one, and run:

```bash
esptool.py --chip esp32c6 --port /dev/ttyUSB0 read_flash 0 0x400000 openpaper7-backup.bin
```

The photos on the separate flash chip are erased at the first start.

- **Batteries**: the firmware **never charges them**, on USB or asleep. The
  board can't tell rechargeable cells from ordinary ones, and paperlesspaper's
  own firmware doesn't charge either. Charge NiMH cells in a charger. The
  percentage is worked out for four NiMH cells and is approximate. Below
  4.2 V the frame stops running on battery and looks again once a day.
- **Pictures**: without PSRAM the frame can't convert a photo itself. The web
  interface, the ESP Frame app, PhotoFrame Server and the Home Assistant
  integration all send pictures ready for its screen. A plain JPEG from
  another image URL is refused, and the settings say why.
- **Buttons**: the large one restarts the frame, which comes up with WiFi and
  the web interface. The small one can't wake it. While the frame is awake,
  press it to rotate, or hold it for 5 seconds to set up WiFi again.
- **WiFi setup** uses the hotspot. There is no room for Bluetooth setup, and
  no Tailscale.
- **Clock**: from the network. Pressing the large button clears it until the
  frame is online.

## PicPak

The 4.2" frame in black, white, red and yellow: an ESP32-C3 with 32 MB of flash
and no PSRAM. PicPak publishes neither its firmware nor a schematic, so support
was built from what owners found out about the frame
([open-PicPak](https://github.com/faultoverload/open-PicPak)) and hasn't been
tried on it yet. Please report what you see on
[#119](https://github.com/aitjcize/esp32-photoframe/issues/119).

**Back up the original firmware first.** It can't be downloaded, and the
frame's memory holds its serial number and radio calibration. Hold the button
while you plug in USB, let go once the port appears, and use
[Back up my frame](https://aitjcize.github.io/esp32-photoframe/#backup), or run:

```bash
esptool.py --chip esp32c3 --port /dev/ttyACM0 read_flash 0 0x1000000 picpak-backup.bin
```

Those 16 MB are all that PicPak's firmware uses.

- **Run it from the battery or a charger, not a computer.** On a computer's USB
  port the frame can restart over and over once its WiFi starts. Unplug it
  after installing, then press the button.
- **Colors**: blue and green are missing, so skies and leaves come out in black,
  white, yellow and red. Portraits and warm pictures suit it best.
- **Pictures**: as on the [OpenPaper 7](#paperlesspaper-openpaper-7), they have
  to arrive ready for the screen, as the web interface, the app, the server and
  the Home Assistant integration send them.
- **Button**: press it to wake the frame. While the frame is awake, hold it for
  5 seconds to set up WiFi again. It wakes on nothing else: the motion sensor
  isn't used.
- **WiFi setup** uses the hotspot. There is no Bluetooth setup and no
  Tailscale. The radio is held to 11 dBm, since the frame can reset above 14,
  so keep it closer to your access point than other frames.
- **Battery**: the button shares a pin with the battery's voltage, so the level
  isn't updated while it is held. On a plain charger the frame can't tell that
  it is charging. Below 3.2 V it stops running and looks again once a day.
- **Clock**: from the network.

## Bluetooth wake

An external BLE module can listen while the ESP32-S3 sleeps. Waking this way
starts Wi-Fi and the web interface without rotating the picture. This is
experimental and requires soldering. The module runs its stock firmware.

| Module | Output | How clients wake the frame |
| --- | --- | --- |
| [Newbit XY-MBO26A](https://www.newbitinfo.com/static/upload/file/20261116/1794796457747144.pdf#page=7) | IO1 (pin 8, P02) | **Pulse** (default). Write byte `01` to `F001` under service `F000`, then `00` about 100 ms later. |
| [Newbit XY-MBO6BA](https://www.newbitinfo.com/static/upload/file/20261116/1794796428322827.pdf#page=7) | LINK (pin 14, P14) | **Link**. Connect for about 200 ms and disconnect. No GATT write is needed. |

With LINK, **any connection can wake the frame**, including a scanner that
connects to inspect services. Disable automatic reconnection. The supplier's
pin descriptions disagree on polarity. Measure LINK before wiring. This
design expects LOW when idle, HIGH while connected and LOW after disconnect.
If your module does the reverse, condition the signal before using it.

| Board | Default Wake connection |
| --- | --- |
| XIAO EE02, EE03, EE04 | Button 3, GPIO5 |
| XIAO EE05 | Button 3, GPIO8 |
| Generic ESP32-S3 | BOOT, GPIO0 |

1. Check the module and board revisions. Disconnect power before wiring.
   Use a regulated 3.3 V supply that stays on in deep sleep and a common
   ground. The panel's switched supply turns off. Never use raw battery
   voltage for the module. No UART connection to the frame is required.
2. Choose **one** connection below. Module pin numbers and ESP32 GPIOs
   refer to separate devices. Verify the output and its idle level first.
3. In **Settings > Power > Bluetooth wake**, enable wake and choose the
   module and the frame's GPIO. Changing modules in the form clears the old
   address. Enter the **module's** Bluetooth address for Home Assistant
   and PhotoFrame Server. Find it with a BLE scanner or `AT+MAC?`. Save
   and refresh the clients while the frame is online. On iOS, select the
   module on the phone too.
4. Use **Enter deep sleep** to test. The generic board assumes external
   power and stays awake automatically. Wake from a nearby client, verify
   Wi-Fi returns, then retest the physical buttons and any scheduled wake.
   Measure current while advertising before estimating battery life.

### Shared Wake button

**Never connect IO1 or LINK directly to a button.** Use a pulse-limited,
inverting open-drain circuit
across Wake that briefly pulls the switch signal to ground and then releases
it even if the module stays high. A five-second press while awake clears
Wi-Fi settings. Holding GPIO0 low through reset can also enter the bootloader.

With Bluetooth wake enabled, the firmware waits for a held button to be
released before counting a new Wi-Fi setup press after boot. The physical
button always works. Turning Bluetooth wake off cannot disconnect a module
wired across that switch. Disconnect or power down the module to prevent
electrical wake pulses.

### Dedicated GPIO

Connect the verified active-high output to an unused 3.3 V RTC input in the list. Check the
physical pinout first. The list excludes the frame's reserved GPIOs but
does not guarantee a solder pad. In particular, the XIAO modules on EE
boards may not expose GPIO14–18. Use Button 3 if no spare input is accessible.

On EE05, GPIO5 and GPIO6 are on J2 (I²C), and GPIO11–13 are on J4 (SPI).
Use a pin only if the corresponding bus is unused. The [EE05 v1.0
schematic](https://files.seeedstudio.com/wiki/Epaper/EE05/XIAO_ePaper_Display_Board_Ex05_V1.0.pdf#page=4)
shows a switched supply on J4. Use a separate always-on 3.3 V rail for the
module and verify the voltage during sleep.

The frame arms the dedicated input only when enabled and idle low. If it is
already high at bedtime, the frame skips that input for this sleep cycle
to avoid an immediate wake loop. Release IO1 or disconnect LINK, then press
the physical Wake button to recover.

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
  - The **XIAO EE02, EE03, EE04, EE05 and ESP32-C5**, and **reTerminal E1001 and
    E1002 boards older than V1.2** (with the ETA6003 charger), can only detect
    a USB connection to a **computer**. A charger or power bank does not keep
    them awake.
  - The **Waveshare 13.3E6** detects a computer, and any charger while the battery
    is charging. Once the battery is full, a charger does not keep it awake.
  - The **M5Paper** cannot detect USB power at all.

  **Workaround** (for the last three groups): to keep the frame reachable on a
  charger, turn off deep sleep in **Settings > Power**.
- **M5Paper Clear button**: the original ESP32 can only tell two buttons apart
  when waking from deep sleep, so the right-hand **Clear** button works only
  while the frame is awake. Press the centre button first to wake it.
