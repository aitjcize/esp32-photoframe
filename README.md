<h1 align="center">
  <img src="webapp/public/icon.svg" alt="" width="96"><br>
  ESP32 PhotoFrame
</h1>

<p align="center">
  <strong>Beautiful e-paper photo frames, with full control of your data.</strong><br>
  Open-source firmware for ESP32 frames. No account, no cloud and no server needed.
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

Open-source firmware for ESP32-based e-paper photo frames from Waveshare, Seeed Studio, M5Stack, Bloomin8 and paperlesspaper. It replaces the stock firmware with a web interface, a REST API and **significantly better image quality**, and gives you **full control of your data**. Use a frame on its own from its web interface, or add the [mobile app](https://github.com/aitjcize/esp32-photoframe-app) for iOS and Android, a self-hosted [image server](https://github.com/aitjcize/esp32-photoframe-server) that brings in photos from Immich, Google Photos, Synology and more, and the [Home Assistant integration](https://github.com/aitjcize/ha-esp32-photoframe).

**Your data stays yours.** There is nothing to sign up for and no cloud service of ours: your photos stay on your frame and your own network unless you choose otherwise. Every part is open source. See [Privacy](#privacy).

**No server needed.** A frame runs perfectly on its own: it keeps your photos, changes them on a schedule and can update itself. The [mobile app](#mobile-app) works without a server, too. It talks directly to the frame to set it up, send it photos and change its settings. Add the server only if you want more, such as photos from Immich or Google Photos.

**Is yours supported?** It runs on ready-made frames and on driver boards for building your own, with color and grayscale screens from 4.26" to 13.3". See [Supported Hardware](#supported-hardware).

![An e-paper frame and the companion app](.img/social_preview.png)

## Key Features

- 🔒 **Private and Open Source**: no account, no cloud of ours, no tracking, and every part is under the MIT license
- 🚀 **Works on Its Own**: the frame, its web interface and the mobile app need no server
- 🎨 **Superior Image Quality**: dithering with the panel's measured colors, calibrated for your own display, on color and grayscale panels
- 🔋 **Smart Power Management**: deep sleep for months of battery life, or always-on for Home Assistant
- 📁 **Flexible Image Sources**: rotate through photos stored on the frame, or fetch a new picture from a URL on a schedule
- 🌐 **Web Interface**: drag-and-drop uploads, gallery, settings and battery status
- 📱 **Mobile App**: [companion app](https://github.com/aitjcize/esp32-photoframe-app) for WiFi setup, image processing and AI generation
- 🖼️ **Image Server**: optional, self-hosted [companion server](https://github.com/aitjcize/esp32-photoframe-server) with Google Photos, Immich, Synology Photos, Nextcloud, Unsplash, Pexels, Telegram and AI generation, plus [pages](#image-server) with the date, weather, calendar and Home Assistant widgets
- 🏠 **Home Assistant**: [companion integration](https://github.com/aitjcize/ha-esp32-photoframe)
- ⬆️ **Firmware Updates**: over the air from GitHub releases, optionally automatic
- 🔌 **REST API**: full programmatic control ([API docs](docs/API.md))

## Privacy

You have full control of your data: where your photos are kept, and what leaves your network.

- **Your photos stay with you.** The frame, the app and the server talk to each other directly. Your photos never pass through a server of ours.
- **No account and no tracking.** You sign up for nothing with us, and there are no analytics or ads in the firmware, the app or the server.
- **The server is optional and self-hosted.** A frame works without it. If you want it, you run it on your own hardware, in Docker or as a Home Assistant add-on, and your photos, passwords and settings are kept there.
- **Everything is open source.** The [firmware](https://github.com/aitjcize/esp32-photoframe), [app](https://github.com/aitjcize/esp32-photoframe-app), [server](https://github.com/aitjcize/esp32-photoframe-server), [Home Assistant integration](https://github.com/aitjcize/ha-esp32-photoframe) and [image converter](https://github.com/aitjcize/epaper-image-convert) are all under the MIT license, so you can read, change and build them yourself.

**What does go online?** The frame gets the time from a public time server (`pool.ntp.org`, which you can change) and looks for firmware updates on GitHub. Everything else is a service you choose to turn on, such as Google Photos, the weather or Tailscale. AI generation sends your prompt to OpenAI or Google with your own API key.

## Mobile App

<a href="https://aitjcize.github.io/esp32-photoframe/#companion-app"><img src="https://raw.githubusercontent.com/aitjcize/esp32-photoframe-app/main/docs/feature_graphic.png" alt="ESP Frame, the mobile app: all your frames, your photos, and a photo being edited for e-paper"></a>

**ESP Frame** sets up your frames, sends them photos and chooses what they show next. It works directly with your frames, with or without a server. [See what it does and get it](https://aitjcize.github.io/esp32-photoframe/#companion-app) for iPhone or Android.

## Image Server

<a href="https://github.com/aitjcize/esp32-photoframe-server#pages"><img src="https://raw.githubusercontent.com/aitjcize/esp32-photoframe-server/main/docs/images/page-examples.jpg" alt="Four frames with pages from the server: cards around a photo, text on a photo, a panel beside a photo, and a page with a chart, a to-do list and values from Home Assistant"></a>

The optional, self-hosted [**image server**](https://github.com/aitjcize/esp32-photoframe-server) brings in photos from Immich, Google Photos, Synology and more. With its [**pages**](https://github.com/aitjcize/esp32-photoframe-server#pages), a frame can show more than photos:

- **Widgets**: photos, the date, the weather and your calendar, plus values, charts, to-do lists and cameras from Home Assistant
- **Ready-made or your own**: start from a page that is there, move and color its widgets, or write it in HTML
- **One page, many frames**: each frame fills it with its own photos, calendar, town and sensors
- **A page for each time of day**: your day at breakfast, photos for the rest of it
- **Made by your AI agent**: describe the page you want, and Claude Code or Codex [builds it and puts it on your frame](https://github.com/aitjcize/esp32-photoframe-server/blob/main/docs/AI_AGENTS.md)

[Install the server](https://github.com/aitjcize/esp32-photoframe-server#install) with Docker or as a Home Assistant add-on.

## Getting Started

### 1. Flash the firmware

**[🌐 Flash from your browser](https://aitjcize.github.io/esp32-photoframe/#flash)** (Chrome, Edge or Opera). Your settings and WiFi are kept unless you tick "Erase device".

**Want to be able to go back to the original firmware?** Before the first install, use [Back up my frame](https://aitjcize.github.io/esp32-photoframe/#backup) on the same page. It saves everything in the frame's memory to a file on your computer (around 11 minutes), and the same page can write it back. **On a Bloomin8 Canvas this is essential**: its official downloads contain only the app, so your own backup is the only way back. Most other makers, such as Seeed Studio, let you reinstall their firmware from a web page. Keep the file private: it holds your WiFi password and the manufacturer's firmware, which we can't provide.

### 2. Set it up with your phone

1. Install the **ESP Frame** app ([App Store](https://apps.apple.com/tw/app/esp-frame/id6762510995?l=en-GB), [Google Play](https://play.google.com/store/apps/details?id=com.aitjcize.espframe)).
2. Tap **+**, allow Bluetooth and select your frame.
3. Scan the **Scan to connect** code on the frame's screen, then pick your WiFi network.

[WiFi Setup](docs/WIFI_SETUP.md) covers the other ways: [without the app](docs/WIFI_SETUP.md#without-the-app), [from a computer](docs/WIFI_SETUP.md#from-a-computer), [from an SD card](docs/WIFI_SETUP.md#sd-card-boards-with-an-sd-card-slot), or [with no WiFi at all](docs/WIFI_SETUP.md#hotspot-mode-no-wifi-network). Frames join 2.4 GHz networks; the XIAO ESP32-C5 and Bloomin8 Gen 2 also join 5 GHz ones.

### 3. Open the web interface

Go to `http://photoframe.local` (or the frame's IP address) to upload photos and change settings. The frame is reachable while it is awake; press its wake button if it is sleeping.

![The web interface: a photo as it will look on the frame, with its processing settings](.img/web_interface.jpg)

**Optional:** require a [password](docs/API.md#authentication) for the web interface and the API under **Settings > Network**, or reach the frame over [Tailscale](docs/WIFI_SETUP.md#tailscale-experimental).

### Buttons

| Board | Wake | Rotate | Clear |
|-------|------|--------|-------|
| Waveshare PhotoPainter | BOOT button | KEY button | — |
| Waveshare ESP32-S3-ePaper-13.3E6 | BOOT button | — | — |
| Seeed Studio XIAO EE02 / EE03 / EE04 / EE05 | Button 3 | Button 1 | Button 2 |
| Seeed Studio reTerminal E1001 / E1002 / E1003 | Green button | Left button | Right button |
| Seeed Studio reTerminal Sticky | AI / Power button | Up | Down |
| Seeed Studio reTerminal E1004 | Refresh button | Right button | Left button |
| M5Stack M5Paper | Centre (push) button | Left button | Right button (awake only) |
| Bloomin8 13.3" Gen 2 | Power button (press again to sleep) | — | — |
| paperlesspaper OpenPaper 7 | Large button (restarts the frame) | Small button (awake only) | — |
| PicPak | The button | — | — |
| Generic ESP32-S3 | BOOT button | — | — |
| Seeed Studio XIAO ESP32-C5 | [D0 to GND](docs/WIFI_SETUP.md#changing-the-wifi-network) (optional button) | — | — |

- **Wake**: wakes the frame and keeps it awake with the web interface running
- **Rotate**: shows the next image (from deep sleep: wakes, rotates, sleeps again)
- **Clear**: clears the display to white (from deep sleep: wakes, clears, sleeps again)

On XIAO EE02/03/04/05 and generic ESP32-S3 boards you can add an external
[Bluetooth wake module](docs/BOARDS.md#bluetooth-wake). Check the wiring
before enabling it in **Settings > Power**.

**New WiFi network or password?** Hold the Wake button for 5 seconds while the frame is awake, then repeat [step 2](#2-set-it-up-with-your-phone). Every other setting is kept. On a Bloomin8, hold the power button for 10 seconds, twice. On an OpenPaper 7, hold the small button. See [Changing the WiFi network](docs/WIFI_SETUP.md#changing-the-wifi-network).

## Power and Rotation

**Deep sleep (default)**: the frame sleeps between scheduled rotations and button presses, and a battery lasts months. The web interface is reachable only while it is awake. **Always-on** (deep sleep off in **Settings > Power**) keeps it reachable, which suits Home Assistant, but a battery lasts days to weeks.

**Auto rotate** (**Settings > Auto rotate**) shows a new picture on a schedule, in your time zone (set in **Settings > General**):

- **Storage** rotates through photos stored on the frame (SD card or internal flash), randomly or in order. Random shows every photo in the enabled albums once before any repeats.
- **URL** fetches a picture from a URL, such as the [image server](https://github.com/aitjcize/esp32-photoframe-server). A failed fetch keeps the current picture and shows the error in the settings. A sleeping frame whose fetches keep failing backs off, from 5 minutes up to 6 hours, rather than spending battery on every scheduled wake; a successful fetch or a button press resets it.

**Low battery badge**: when the battery drops below the threshold in **Settings > Power** (10% by default), a small empty-battery icon appears in the picture's top-right corner. It is never shown on USB power or while charging, and can be turned off.

**Firmware updates**

Choose a release channel in **Settings > Firmware**. **Stable** (the default) tracks published GitHub releases. **Dev** tracks the development build for your board in the [web flasher](https://aitjcize.github.io/esp32-photoframe/#flash) and may be unstable. Changing the channel saves your preference and clears the previous offer. Select **Check**, then **Install** to update now.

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

## Supported Hardware

### Ready-made frames

| Frame | Screen | Support |
|-------|--------|---------|
| [Waveshare PhotoPainter](https://www.waveshare.com/wiki/ESP32-S3-PhotoPainter) | 7.3" 6-color | Official |
| [Seeed Studio reTerminal E1001](https://wiki.seeedstudio.com/getting_started_with_reterminal_e1001/) | 7.5" 4-level grayscale | Community |
| [Seeed Studio reTerminal E1002](https://www.seeedstudio.com/reTerminal-E1002-p-6533.html) | 7.3" 6-color | Official |
| [Seeed Studio reTerminal E1003](https://www.seeedstudio.com/reTerminal-E1003-p-6731.html) | 10.3" 16-level grayscale | Official |
| [Seeed Studio reTerminal Sticky](docs/BOARDS.md#seeed-studio-reterminal-sticky) | 3.97" 4-level grayscale | Untested |
| [Seeed Studio reTerminal E1004](https://www.seeedstudio.com/reTerminal-E1004-p-6692.html) | 13.3" 6-color | Official |
| [M5Stack M5Paper v1.1](https://docs.m5stack.com/en/core/m5paper_v1.1) | 4.7" 16-level grayscale | Community |
| [Bloomin8 Canvas 13.3" Gen 2](docs/BOARDS.md#bloomin8-canvas-133-gen-2) | 13.3" 6-color | Official |
| [paperlesspaper OpenPaper 7](docs/BOARDS.md#paperlesspaper-openpaper-7) | 7.3" 6-color | Community |
| [PicPak](docs/BOARDS.md#picpak) | 4.2" 4-color | Untested |

### Driver boards

For a frame you build yourself. A board listed with several panels drives any one of them: pick yours in the web flasher, or later under **Settings > General > Panel** ([choosing the panel](docs/BOARDS.md#choosing-the-panel)).

<table>
<tr><th align="left">Board</th><th align="left">Panel</th><th align="left">Support</th></tr>
<tr><td><a href="docs/BOARDS.md#waveshare-esp32-s3-epaper-133e6">Waveshare ESP32-S3-ePaper-13.3E6</a></td><td>13.3" 6-color</td><td>Untested</td></tr>
<tr><td rowspan="2"><a href="https://www.seeedstudio.com/XIAO-ePaper-DIY-Kit-EE02-for-13-3-Spectratm-6-E-Ink.html">Seeed Studio XIAO EE02</a></td><td>13.3" 6-color (default)</td><td>Official</td></tr>
<tr><td><a href="https://wiki.seeedstudio.com/7inch09_epaper_kit_with_esp_idf/">7.09" 6-color, GDEB0709E01</a></td><td>Untested</td></tr>
<tr><td rowspan="2"><a href="https://wiki.seeedstudio.com/getting_started_with_ee03/">Seeed Studio XIAO EE03</a></td><td>10.3" 16-level grayscale, ED103TC2 (default)</td><td>Community</td></tr>
<tr><td>10.3" 16-level grayscale, ES103TC1</td><td>Community</td></tr>
<tr><td rowspan="3"><a href="https://www.seeedstudio.com/XIAO-ePaper-EE04-DIY-Bundle-Kit.html">Seeed Studio XIAO EE04</a></td><td>7.3" 6-color, 50-pin (default)</td><td>Community</td></tr>
<tr><td>7.5" 4-level grayscale, 24-pin</td><td>Untested</td></tr>
<tr><td>7.5" black and white, 24-pin</td><td><a href="https://github.com/aitjcize/esp32-photoframe/issues/169#issuecomment-7438845361">Community</a></td></tr>
<tr><td><a href="https://wiki.seeedstudio.com/ogdiy_kit_works_with_arduino/">TRMNL 7.5" OG DIY Kit (XIAO ESP32-S3 Plus)</a></td><td>7.5" black and white, EE04 firmware</td><td>Untested</td></tr>
<tr><td rowspan="3"><a href="https://wiki.seeedstudio.com/epaper_ee05/">Seeed Studio XIAO EE05</a></td><td>4.26" black and white, 24-pin (default)</td><td>Untested</td></tr>
<tr><td>7.5" 4-level grayscale, 24-pin</td><td>Untested</td></tr>
<tr><td>7.5" black and white, 24-pin</td><td>Untested</td></tr>
<tr><td><a href="docs/BOARDS.md#seeed-studio-xiao-esp32-c5--waveshare-e-paper-hat">Seeed Studio XIAO ESP32-C5 + Waveshare e-Paper HAT</a></td><td>7.3" 6-color</td><td>Community</td></tr>
<tr><td rowspan="3"><a href="docs/BOARDS.md#generic-esp32-s3--waveshare-e-paper-hat">Generic ESP32-S3 + Waveshare e-Paper HAT</a></td><td>7.3" 6-color (default)</td><td>Untested</td></tr>
<tr><td>7.5" 4-level grayscale</td><td>Untested</td></tr>
<tr><td>7.5" black and white</td><td>Untested</td></tr>
</table>

### What the support levels mean

| Support | Meaning |
|---------|---------|
| **Official** | I own the board and test changes on it. |
| **Community** | I don't have the board. Support was built from its documentation and is tested by users who have one, so a release can break it without my noticing. Please [open an issue](https://github.com/aitjcize/esp32-photoframe/issues) if it does. |
| **Untested** | Built from the panel's documentation, but nobody has reported it working yet. If you have one, please [open an issue](https://github.com/aitjcize/esp32-photoframe/issues) with what you see. |

**Bloomin8 owners:** back up the original firmware before the first install, since your own backup is the only way back. See the [Bloomin8 instructions](https://aitjcize.github.io/esp32-photoframe/#bloomin8).

**OpenPaper 7 owners:** back up first too, and read the [board notes](docs/BOARDS.md#paperlesspaper-openpaper-7). This firmware never charges the batteries and hasn't been tried on the frame yet.

**PicPak owners:** back up first too, and read the [board notes](docs/BOARDS.md#picpak). This firmware hasn't been tried on the frame yet.

Storage, sensors and known issues are in [Board Notes](docs/BOARDS.md), and the names used to build each board in [DEV.md](docs/DEV.md).

- **Want a board added, or moved to Official?** See [Donate a board](#donate-a-board-).
- **Your panel isn't listed?** Support can be added on request: [open an issue](https://github.com/aitjcize/esp32-photoframe/issues/new) naming the board and the panel (its model number, usually printed on the panel's ribbon cable).

## Companion Projects

| Project | Description |
|---------|-------------|
| [**ha-esp32-photoframe**](https://github.com/aitjcize/ha-esp32-photoframe) | Home Assistant integration for control, monitoring, and automation |
| [**esp32-photoframe-server**](https://github.com/aitjcize/esp32-photoframe-server) | The optional, self-hosted server. Shows photos from Google Photos, Immich, Synology Photos, Nextcloud, Telegram, stock photo sites, web addresses and AI on your frames, with the date, weather and calendar if you like. Runs on your own hardware, in Docker or as a Home Assistant add-on. |
| [**esp32-photoframe-app**](https://github.com/aitjcize/esp32-photoframe-app) | The iPhone and Android app: set up frames, send them photos and choose what they show. iOS: [App Store](https://apps.apple.com/tw/app/esp-frame/id6762510995?l=en-GB) (USD 2.99, to offset Apple's USD 99/yr developer fee). Android: [Google Play](https://play.google.com/store/apps/details?id=com.aitjcize.espframe) (free); join the [beta testers Google Group](https://groups.google.com/g/esp32-photoframe-app-testers) for early access to new features. |
| [**epaper-image-convert**](https://github.com/aitjcize/epaper-image-convert) | CLI tool & npm library for e-paper image conversion with advanced dithering |

**Third party:** the [Puppet](https://github.com/balloob/home-assistant-addons/tree/main/puppet) Home Assistant add-on renders a dashboard as an image; use its URL as the frame's auto rotate URL.

## Troubleshooting

- **Can't find the WiFi network / won't connect**: check the network name and password. Use 2.4 GHz on all boards except the XIAO ESP32-C5 and Bloomin8 Gen 2, which also support 5 GHz.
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
