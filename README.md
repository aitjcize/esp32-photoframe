<h1 align="center">
  <img src="webapp/public/icon.svg" alt="" width="96"><br>
  ESP32 PhotoFrame
</h1>

<p align="center">
  <strong>Open firmware that makes ESP32 e-paper photo frames look their best.</strong>
</p>

<p align="center">
  <a href="https://github.com/aitjcize/esp32-photoframe/releases/latest"><img src="https://img.shields.io/github/v/release/aitjcize/esp32-photoframe?label=release" alt="Latest release"></a>
  <a href="https://github.com/aitjcize/esp32-photoframe/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/aitjcize/esp32-photoframe/build.yml?branch=main&label=build" alt="Build status"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/aitjcize/esp32-photoframe" alt="MIT license"></a>
</p>

<p align="center">
  <a href="https://aitjcize.github.io/esp32-photoframe/"><strong>Website</strong></a> ·
  <a href="https://aitjcize.github.io/esp32-photoframe/#flash"><strong>Web installer</strong></a> ·
  <a href="https://aitjcize.github.io/esp32-photoframe/#hardware"><strong>Supported devices</strong></a> ·
  <a href="https://github.com/aitjcize/esp32-photoframe-app"><strong>App</strong></a> ·
  <a href="https://github.com/aitjcize/esp32-photoframe-server"><strong>Server</strong></a> ·
  <a href="https://github.com/aitjcize/ha-esp32-photoframe"><strong>Home Assistant</strong></a> ·
  <a href="docs"><strong>Docs</strong></a>
</p>

---

Firmware for ESP32-based e-paper photo frames from Waveshare, Seeed Studio, M5Stack and Bloomin8. It replaces the stock firmware with a web interface, a REST API and **significantly better image quality**.

![PhotoFrame](.img/esp32-photoframe.png)

## Key Features

- 🎨 **Superior Image Quality**: dithering with the panel's measured colors, calibrated for your own display, on color and grayscale panels
- 🔋 **Smart Power Management**: deep sleep for months of battery life, or always-on for Home Assistant
- 📁 **Flexible Image Sources**: rotate through photos stored on the frame, or fetch a new picture from a URL on a schedule
- 🌐 **Web Interface**: drag-and-drop uploads, gallery, settings and battery status
- 📱 **Mobile App**: [companion app](https://github.com/aitjcize/esp32-photoframe-app) for WiFi setup, image processing and AI generation
- 🖼️ **Image Server**: [companion server](https://github.com/aitjcize/esp32-photoframe-server) with Google Photos, Immich, Synology Photos, Unsplash, Pexels, Telegram and AI generation, plus date/time and weather overlays
- 🏠 **Home Assistant**: [companion integration](https://github.com/aitjcize/ha-esp32-photoframe)
- ⬆️ **Firmware Updates**: over the air from GitHub releases, optionally automatic
- 🔌 **REST API**: full programmatic control ([API docs](docs/API.md))

## Supported Hardware

| Board | Display | Storage | Board Name | Support |
|-------|---------|---------|------------|---------|
| [Waveshare PhotoPainter](https://www.waveshare.com/wiki/ESP32-S3-PhotoPainter) | 7.3" 6-color | SD card (SDIO) | `waveshare_photopainter_73` | Official |
| [Seeed Studio XIAO EE02](https://www.seeedstudio.com/XIAO-ePaper-DIY-Kit-EE02-for-13-3-Spectratm-6-E-Ink.html) | 13.3" 6-color | Internal flash | `seeedstudio_xiao_ee02` | Official |
| [Seeed Studio XIAO EE03](https://wiki.seeedstudio.com/getting_started_with_ee03/) | 10.3" 16-level grayscale\* | Internal flash | `seeedstudio_xiao_ee03` | |
| &nbsp;&nbsp;└ ED103TC2 (Seeed's, the default) | | | | Community |
| &nbsp;&nbsp;└ ES103TC1 | | | | Community |
| [Seeed Studio XIAO EE04](https://www.seeedstudio.com/XIAO-ePaper-EE04-DIY-Bundle-Kit.html) | 7.3" 6-color or 7.5" grayscale\* | Internal flash | `seeedstudio_xiao_ee04` | |
| &nbsp;&nbsp;└ 7.3" Spectra 6, 50-pin (the default) | | | | Community |
| &nbsp;&nbsp;└ 7.5" 4-level gray, 24-pin | | | | Untested |
| &nbsp;&nbsp;└ 7.5" black and white, 24-pin | | | | [Community](https://github.com/aitjcize/esp32-photoframe/issues/169#issuecomment-7438845361) |
| [Seeed Studio XIAO EE05](https://wiki.seeedstudio.com/epaper_ee05/) | 4.26" black and white or 7.5" grayscale\* | Internal flash | `seeedstudio_xiao_ee05` | |
| &nbsp;&nbsp;└ 4.26" black and white, 24-pin (the default) | | | | Untested |
| &nbsp;&nbsp;└ 7.5" 4-level gray or black and white, 24-pin | | | | Untested |
| [Seeed Studio reTerminal E1001](https://wiki.seeedstudio.com/getting_started_with_reterminal_e1001/) | 7.5" 4-level grayscale | SD card (SPI) + Internal flash | `seeedstudio_reterminal_e1001` | Community |
| [Seeed Studio reTerminal E1002](https://www.seeedstudio.com/reTerminal-E1002-p-6533.html) | 7.3" 6-color | SD card (SPI) + Internal flash | `seeedstudio_reterminal_e1002` | Official |
| [Seeed Studio reTerminal E1003](https://www.seeedstudio.com/reTerminal-E1003-p-6731.html) | 10.3" 16-level grayscale | SD card (SPI) + Internal flash | `seeedstudio_reterminal_e1003` | Official |
| [Seeed Studio reTerminal E1004](https://www.seeedstudio.com/reTerminal-E1004-p-6692.html) | 13.3" 6-color | SD card (SPI) + Internal flash | `seeedstudio_reterminal_e1004` | Official |
| [M5Stack M5Paper v1.1](https://docs.m5stack.com/en/core/m5paper_v1.1) | 4.7" 16-level grayscale | SD card (SPI) | `m5stack_m5paper_v11` | Community |
| [Generic ESP32-S3 + Waveshare e-Paper HAT](docs/BOARDS.md#generic-esp32-s3--waveshare-e-paper-hat) | 7.3" 6-color or 7.5" grayscale\* | Internal flash | `generic_esp32s3` | |
| &nbsp;&nbsp;└ 7.3" Spectra 6 (the default) | | | | Untested |
| &nbsp;&nbsp;└ 7.5" 4-level gray | | | | Untested |
| &nbsp;&nbsp;└ 7.5" black and white | | | | Untested |
| [Seeed Studio XIAO ESP32-C5 + Waveshare e-Paper HAT](docs/BOARDS.md#seeed-studio-xiao-esp32-c5--waveshare-e-paper-hat) | 7.3" 6-color | Internal flash | `seeedstudio_xiao_esp32c5` | Community |
| Bloomin8 Canvas 13.3" [Gen 2](docs/BOARDS.md#bloomin8-canvas-133-gen-2-experimental) | 13.3" 6-color | SD (SPI) + Internal flash | `bloomin8_133_gen2` | Experimental |

\* A driver board that takes more than one panel: you pick yours in the web flasher, or later under **Settings > General > Panel**. See [Choosing the panel](docs/BOARDS.md#choosing-the-panel).

- **Official**: I own the board and test changes on it.
- **Community**: I don't have the board. Support was built from its documentation and is tested by users who have one, so a release can break it without my noticing; please [open an issue](https://github.com/aitjcize/esp32-photoframe/issues) if it does.
- **Untested**: built from the panel's documentation, but nobody has reported it working yet. If you have one, please [open an issue](https://github.com/aitjcize/esp32-photoframe/issues) with what you see.
- **Experimental**: only tried on one frame so far. Back up the original firmware first; see the [Bloomin8 instructions](https://aitjcize.github.io/esp32-photoframe/#bloomin8).

Sensors, storage and known issues for each board are in [Board Notes](docs/BOARDS.md). Want a board added, or moved to Official? See [Donate a board](#donate-a-board-). Your driver board takes a panel that isn't listed? Panel support can be added on request: [open an issue](https://github.com/aitjcize/esp32-photoframe/issues/new) naming the board and the panel (its model number, usually printed on the panel's ribbon cable).

## Getting Started

### 1. Flash the firmware

**[🌐 Flash from your browser](https://aitjcize.github.io/esp32-photoframe/#flash)** (Chrome, Edge or Opera). Your settings and WiFi are kept unless you tick "Erase device".

**Want to be able to go back to the original firmware?** Before the first install, use [Back up my frame](https://aitjcize.github.io/esp32-photoframe/#backup) on the same page. It saves everything in the frame's memory to a file on your computer (around 11 minutes), and the same page can write it back. **On a Bloomin8 Canvas this is essential**: its official downloads contain only the app, so your own backup is the only way back. Most other makers, such as Seeed Studio, let you reinstall their firmware from a web page. Keep the file private: it holds your WiFi password and the manufacturer's firmware, which we can't provide.

### 2. Connect it to WiFi

The frame starts a setup hotspot and shows a **Scan to connect** QR code. Either:

- use the **ESP Frame** app ([App Store](https://apps.apple.com/tw/app/esp-frame/id6762510995?l=en-GB), [Google Play](https://play.google.com/store/apps/details?id=com.aitjcize.espframe)): tap **+** and follow the steps, or
- scan the QR code with your phone's camera to join the hotspot, then pick your network on the setup page that opens.

All boards can join 2.4 GHz networks. The XIAO ESP32-C5 can also join 5 GHz networks. [WiFi Setup](docs/WIFI_SETUP.md) has the details, setup from an SD card, and how to change the network later.

**No WiFi where the frame hangs?** Choose **Hotspot** on the setup page instead. The frame then joins no network: press its wake button and it starts its own hotspot, which your phone remembers from setup, and serves the web interface at `http://192.168.4.1`. The picture stays on the screen. It rotates the photos stored on it, and takes its clock from your phone or computer when you open the web interface. Switch it to your WiFi later under **Settings > Network**.

### 3. Open the web interface

Go to `http://photoframe.local` (or the frame's IP address) to upload photos and change settings. The frame is reachable while it is awake; press its wake button if it is sleeping.

**Device password (optional):** off by default. Turn it on under **Settings > Network** to require a password for the web interface and the API. The image server, the Home Assistant integration and the app then need the same password. It keeps casual visitors on a shared network out; it is not strong protection, since it travels over plain HTTP. See [API.md → Authentication](docs/API.md#authentication), which also explains how to clear a forgotten password.

ESP32-S3 frames and the Bloomin8 Canvas 13.3" Gen 2 can optionally join a tailnet. See [Tailscale setup](docs/WIFI_SETUP.md#tailscale-experimental) for browser sign-in and scheduled image downloads.

### Buttons

| Board | Wake | Rotate | Clear |
|-------|------|--------|-------|
| Waveshare PhotoPainter | BOOT button | KEY button | — |
| Seeed Studio XIAO EE02 / EE03 / EE04 / EE05 | Button 3 | Button 1 | Button 2 |
| Seeed Studio reTerminal E1001 / E1002 / E1003 | Green button | Left button | Right button |
| Seeed Studio reTerminal E1004 | Refresh button | Right button | Left button |
| M5Stack M5Paper | Centre (push) button | Left button | Right button (awake only) |
| Bloomin8 13.3" Gen 2 | Power button (press again to sleep) | — | — |
| Generic ESP32-S3 | BOOT button | — | — |
| Seeed Studio XIAO ESP32-C5 | [D0 to GND](docs/WIFI_SETUP.md#changing-the-wifi-network) (optional button) | — | — |

- **Wake**: wakes the frame and keeps it awake with the web interface running
- **Rotate**: shows the next image (from deep sleep: wakes, rotates, sleeps again)
- **Clear**: clears the display to white (from deep sleep: wakes, clears, sleeps again)

On XIAO EE02/03/04/05 and generic ESP32-S3 boards you can add an external
[Bluetooth wake module](docs/BOARDS.md#bluetooth-wake). Check the wiring
before enabling it in **Settings > Power**.

**Setting up WiFi again**: for a new network or a changed password, hold the Wake button for 5 seconds while the frame is awake (press it once first if the frame is sleeping). The frame forgets only its WiFi network and password (and leaves hotspot mode), keeps every other setting, and restarts into the setup hotspot from [step 2](#2-connect-it-to-wifi). On a frame in hotspot mode this is also how another phone gets in: setting it up again as a hotspot keeps the new QR code's password.

## Power and Rotation

**Deep sleep (default)**: the frame sleeps between scheduled rotations and button presses, and a battery lasts months. The web interface is reachable only while it is awake. **Always-on** (deep sleep off in **Settings > Power**) keeps it reachable, which suits Home Assistant, but a battery lasts days to weeks.

**Auto rotate** (**Settings > Auto Rotate**) shows a new picture on a schedule, in your time zone (set in **Settings > General**):

- **Storage** rotates through photos stored on the frame (SD card or internal flash), randomly or in order. Random shows every photo in the enabled albums once before any repeats.
- **URL** fetches a picture from a URL, such as the [image server](https://github.com/aitjcize/esp32-photoframe-server). A failed fetch keeps the current picture and shows the error in the settings. A sleeping frame whose fetches keep failing backs off, from 5 minutes up to 6 hours, rather than spending battery on every scheduled wake; a successful fetch or a button press resets it.

**Low battery badge**: when the battery drops below the threshold in **Settings > Power** (10% by default), a small empty-battery icon appears in the picture's top-right corner. It is never shown on USB power or while charging, and can be turned off.

**Firmware updates**

Choose a release channel in the **Firmware Update (OTA)** card. **Stable** (the default) tracks published GitHub releases. **Dev** tracks the development build for your board in the [web flasher](https://aitjcize.github.io/esp32-photoframe/#flash) and may be unstable. Changing the channel saves your preference and clears the previous offer. Select **Check**, then **Install** to update now.

**Update firmware automatically** is off by default. When enabled, the frame checks the selected channel daily. A sleeping frame installs after showing its next picture on a scheduled wake. If the battery is below 3.6 V, it waits for a later day. To return from a Dev build to Stable, select **Stable** and use **Check** and **Install**. The frame rolls back firmware that repeatedly crashes and skips that build on automatic updates.

## AI Image Generation 🤖

The web interface can generate images from a text prompt with OpenAI (GPT Image) or Google Gemini (Nano Banana). Generation runs in your browser with your own API key, then the image is uploaded to the frame. Add your keys in **Settings > AI Generation**.

## Image Quality

**🎨 [Try the Interactive Demo](https://aitjcize.github.io/esp32-photoframe/)** - Drag the slider to compare algorithms in real-time with your own images!

<table>
<tr>
<td align="center"><b>Original Image</b></td>
<td align="center"><b>Stock Algorithm<br/>(on computer)</b></td>
<td align="center"><b>Stock Algorithm<br/>(on device)</b></td>
<td align="center"><b>Our Algorithm<br/>(on device)</b></td>
</tr>
<tr>
<td><a href="https://github.com/aitjcize/esp32-photoframe/raw/refs/heads/main/.img/sample.jpg"><img src=".img/sample.jpg" width="200"/></a></td>
<td><a href="https://github.com/aitjcize/esp32-photoframe/raw/refs/heads/main/.img/stock_algorithm_on_computer.bmp"><img src=".img/stock_algorithm_on_computer.bmp" width="200"/></a></td>
<td><a href="https://github.com/aitjcize/esp32-photoframe/raw/refs/heads/main/.img/stock_algorithm.bmp"><img src=".img/stock_algorithm.bmp" width="200"/></a></td>
<td><a href="https://github.com/aitjcize/esp32-photoframe/raw/refs/heads/main/.img/our_algorithm.png"><img src=".img/our_algorithm.png" width="200"/></a></td>
</tr>
<tr>
<td align="center">Source JPEG</td>
<td align="center">Theoretical palette<br/>(looks OK on screen)</td>
<td align="center">Theoretical palette<br/>(washed out on device)</td>
<td align="center">Measured palette<br/>(accurate colors)</td>
</tr>
</table>

**Why Our Algorithm is Better:**

- ✅ **Accurate Color Matching**: Uses actual measured e-paper colors
- ✅ **Automatic Calibration**: Built-in palette calibration tool adapts to your specific display
- ✅ **Better Dithering**: Floyd-Steinberg algorithm with measured palette produces more natural color transitions
- ✅ **No Over-Saturation**: Avoids the washed-out appearance of theoretical palette matching

The measured palette accounts for the fact that e-paper displays show darker, more muted colors than pure RGB values. By dithering with these actual colors, the firmware makes better decisions about which palette color to use for each pixel, resulting in images that look significantly better on the physical display. The automatic calibration feature allows you to measure and optimize the palette for your specific device.

📖 **[Read the technical deep-dive on measured color palettes →](docs/MEASURED_PALETTE.md)**

## Companion Projects

| Project | Description |
|---------|-------------|
| [**ha-esp32-photoframe**](https://github.com/aitjcize/ha-esp32-photoframe) | Home Assistant integration for control, monitoring, and automation |
| [**esp32-photoframe-server**](https://github.com/aitjcize/esp32-photoframe-server) | Image server aggregating many photo sources — Gallery uploads, Google Photos, Immich, Synology Photos, Unsplash, Pexels, Telegram bot, URL proxy, and AI generation (OpenAI/Gemini) — with date/time & weather overlays and smart collage. Can be run as a Home Assistant add-on. |
| [**esp32-photoframe-app**](https://github.com/aitjcize/esp32-photoframe-app) | Mobile companion app for WiFi provisioning and device control. iOS: [App Store](https://apps.apple.com/tw/app/esp-frame/id6762510995?l=en-GB) (USD 2.99, to offset Apple's USD 99/yr developer fee). Android: [Google Play](https://play.google.com/store/apps/details?id=com.aitjcize.espframe) (free); join the [beta testers Google Group](https://groups.google.com/g/esp32-photoframe-app-testers) for early access to new features. |
| [**epaper-image-convert**](https://github.com/aitjcize/epaper-image-convert) | CLI tool & npm library for e-paper image conversion with advanced dithering |

**Third party:** the [Puppet](https://github.com/balloob/home-assistant-addons/tree/main/puppet) Home Assistant add-on renders a dashboard as an image; use its URL as the frame's auto rotate URL.

## Troubleshooting

- **Can't find the WiFi network / won't connect**: check the network name and password. Use 2.4 GHz on all boards except the XIAO ESP32-C5, which also supports 5 GHz.
- **"Wi-Fi password rejected" on the screen**: the network turned down the saved password and the frame keeps retrying it. If the password changed, hold the wake button for 5 seconds to set up WiFi again.
- **SD card not detected**: format it as FAT32, or try another card.
- **Device not detected when flashing**: put it in download mode (on the PhotoPainter: hold BOOT and press PWR).
- **Frame restarted on its own**: if the firmware crashed, **Settings > Maintenance > Last Crash** has a one-line record; **Copy Report** copies it for a bug report.
- **Board-specific issues**: see [Board Notes](docs/BOARDS.md#known-issues).

## For Developers

- **Building from source and flashing from the command line**: [DEV.md](docs/DEV.md)
- **REST API**: [API.md](docs/API.md)
- **Building your own image server**: the URL rotation fetch protocol (headers, authentication, `ETag` / `304` caching) is in [API.md → URL Rotation Fetch](docs/API.md#url-rotation-fetch)
- **Batch processing and a local image server**: the Node.js CLI in [process-cli](process-cli/README.md)
- **Image conversion library**: [epaper-image-convert](https://github.com/aitjcize/epaper-image-convert)
- **Decoding a crash report**: [DEV.md → Decoding a crash report](docs/DEV.md#decoding-a-crash-report)

## Donate a board 🎁

Adding a board is far easier, and keeping it working far more reliable, with the hardware on my desk. If you'd like a board supported, or a Community board moved to Official, consider donating one: [open an issue](https://github.com/aitjcize/esp32-photoframe/issues/new) naming the board and saying you'd like to donate it, and I'll follow up there on where to send it.

## Support

If you find this project useful, consider buying me a coffee! ☕

[![Buy Me A Coffee](https://img.shields.io/badge/Buy%20Me%20A%20Coffee-ffdd00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=black)](https://buymeacoffee.com/aitjcize)

## License

MIT. See [LICENSE](LICENSE). The project started from Waveshare's ESP32-S3-PhotoPainter sample code.

**Disclaimer:** the software is provided "as is", without warranty of any kind, and you install and use it at your own risk. Installing it can erase data, stop a device from working and void its warranty. To the fullest extent the law allows, the authors and contributors are not liable for any damage, loss or injury arising from its use.

## Credits

- Original PhotoPainter sample: Waveshare ESP32-S3-PhotoPainter
- E-paper drivers: Waveshare
- ESP-IDF: Espressif Systems
