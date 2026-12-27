# Web UI end-to-end tests

Playwright drives the web UI from this tree (the Vite dev server) against
either a fake frame or a real one. The specs are the same; tags decide what
runs where.

## Mock mode (no hardware; what CI runs)

```bash
npm ci
npx playwright install chromium     # once; CI uses --with-deps
npm run test:e2e
```

Playwright starts two servers:

- `e2e/mock-frame/server.mjs` on port 4810: every `/api/*` route the UI
  calls, plus the setup hotspot's `/save`, `/api/wifi/scan` and
  `/api/provision/info`, with the firmware's status codes and bodies
  (`main/http_server.c`, `main/wifi_provisioning.c`, `docs/API.md`): the
  Host/Origin guard (403), the optional device password (401, then 429 after
  five wrong guesses), plain-text `httpd_resp_send_err` errors, float32
  rounding of processing values. State lives in memory.
- `vite` on port 5199 with `FRAME_HOST=127.0.0.1:4810`, so the dev server's
  `/api` proxy points at the fake frame.

`SCREENSHOTS=1 npx playwright test screenshots` takes the README's picture of
the web interface again.

Each test resets the fake frame (the `mock` fixture in `support/fixtures.js`).
Locally Playwright reuses a dev server already listening on port 5199, so
before the first test the `mockGuard` fixture checks that a request through it
reaches the fake frame, and refuses to run otherwise: mock mode includes the
destructive specs, which must never reach a real frame that way.
`test.use({ profile })` picks the board it pretends to be:

| profile             | panel             | storage                 |
| ------------------- | ----------------- | ----------------------- |
| `e1002` (default)   | Spectra 6 800x480 | SD card                 |
| `e1003`             | gc16 1872x1404    | SD card                 |
| `e1001`             | gc4 800x480       | SD card                 |
| `ee02-flash`        | Spectra 6 13.3"   | internal flash, no slot |
| `ee03`              | gc16, 2 panels    | internal flash, no slot |
| `ee04`              | 3 panels          | internal flash, no slot |
| `photopainter-nosd` | Spectra 6         | empty SD slot, no flash |

`test.use({ frameMode: "provision" })` turns it into the setup hotspot, and
`test.use({ framePatch })` deep-merges into its state (see `mock-frame/state.mjs`).
Tests steer and inspect it through `/__mock/*`: `mock.patch()`, `mock.state()`
and `mock.requests()`.

The fake frame also runs on its own for working on the UI without hardware:

```bash
npm run mock-frame -- --profile e1003      # in one terminal
FRAME_HOST=127.0.0.1:4810 npm run dev      # in another
```

The AI tab's calls to OpenAI and Gemini never leave the browser: a catch-all
route aborts them, and the specs that need an answer fulfil the request
themselves with `page.route`.

## Before a firmware release

Back up NVS and check the [Bluetooth setup](#bluetooth-setup) and
[scheduled wake](#scheduled-wake-and-debug-logging-186) prerequisites.
Run the complete E1002 suite before tagging, then restore NVS.

```bash
FRAME_HOST=192.168.0.125 FRAME_SERIAL=/dev/cu.wchusbserial210 \
  FRAME_WIFI_FILE="$HOME/.config/photoframe/test-wifi.json" npm run test:e2e:release
```

This runs the device suite with destructive tests and retries disabled.
Bluetooth provisioning and both scheduled wakes must pass. The suite stops
on the first failure. Missing prerequisites fail the run.

### Bluetooth setup

Use a dedicated, unencrypted E1002 on a trusted test network. Keep USB
connected throughout. The frame must have a stable DHCP address on a
visible 2.4 GHz WPA2 network. During setup it runs with default settings,
including no device password. Setup changes the e-paper display.

Install `uv` and enable Bluetooth on the test computer. On macOS, allow
Bluetooth access for the terminal running the suite. The helper uses
Bleak with CoreBluetooth. The computer stays on Wi-Fi. Put the test
network credentials outside the checkout in a private file (mode 600)
with the following JSON structure.

```json
{ "ssid": "Test network", "password": "test passphrase" }
```

To run just this case, use the release command above with
`-- e2e/ble-setup.spec.js`. Ordinary device runs never replace NVS.
Run `npm run test:ble` for the simulated version without a frame.

The test matches the USB MAC to the network device ID, checks the partition
layout and saves a private, verified NVS snapshot. It boots a temporary
setup profile with a random setup password and SD Wi-Fi import disabled.
The Mac checks BLE discovery, rejection of a wrong QR secret, authenticated
Wi-Fi scanning, rejection of a bad passphrase and a successful retry. It
checks that the same frame returns over Wi-Fi with its temporary name and
stops advertising setup. Phone permissions, camera scanning and merging
Wi-Fi and BLE results still need a phone.

The helper restores NVS even on test failure and verifies every byte
before reboot. If restoration fails or the process is killed, stop testing.
The printed recovery file contains secrets. Keep it private and restore it
to the matching frame's NVS at `0x9000` before continuing. This snapshot
covers the BLE case only. Keep the separate pre-suite backup until all
release testing is complete.

## Device mode (a real frame on your network)

```bash
FRAME_HOST=192.168.0.125 npm run test:e2e:device
```

The dev server proxies to the frame instead (any `FRAME_HOST` also works for
`npm run dev`; it defaults to 192.168.0.140). Tagged tests decide what runs:

- `@mock` needs the fake frame's controls: skipped.
- `@device` runs only here: a real upload into a temporary album (gzip
  payload the size of the panel, a JPEG thumbnail), shown on the panel, then
  deleted. Every way a picture reaches the panel is tested: a JPEG, PNG,
  BMP and EPDGZ pushed to it (checking what `/api/current_image` serves
  after each), the calibration pattern, and auto-rotate from an album of
  its own and from a URL served by process-cli's image server on this
  machine in each format. The frame's rotation settings and albums are put
  back, and a rotation leaves it on one of its own pictures. With
  `FRAME_SERIAL` set, the [scheduled wake tests](#scheduled-wake-and-debug-logging-186)
  also exercise deep sleep with debug logging off and on.
  `https.spec.js` points the frame at HTTPS servers it starts on this
  machine, with certificates the `openssl` CLI makes for the run:
  self-signed and private-CA image URLs (pinned on save, refused after a
  change until trusted again) and a Home Assistant URL over HTTPS. The frame
  must be able to connect to this machine (mind the firewall). It skips itself
  when the frame's own image URL is HTTPS, whose pin it couldn't put back, and
  restores the image URL, Home Assistant URL and rotation mode afterwards.
  Its last test puts the frame to sleep with Home Assistant on a public
  name over HTTPS (#179), and runs only with `FRAME_SERIAL` set to the
  frame's USB serial port, which resets the frame awake again through
  `esptool` (on `PATH` after ESP-IDF's `export.sh`, or set `ESPTOOL`). That
  has to be a USB-to-UART bridge (the reTerminal's CH340, say): the ESP32-S3's
  own USB is off in deep sleep, and the test skips itself on one. It leaves
  the frame's crash record as it was, and fails if a crash replaces it. The
  name resolves through a DNS server the test runs on this machine's port 53
  (macOS allows that; the test skips itself where it can't), so it briefly
  sets the frame's DNS server and restores it, with a reset, afterwards.
- `@destructive` (factory reset, formatting storage, changing WiFi,
  installing firmware) is skipped unless you also set `E2E_DESTRUCTIVE=1`.
  The firmware install also needs `FIRMWARE_BIN`, a firmware file for the
  frame's board (a release's `esp32-photoframe-<board>.bin`), and checks the
  version it then reports against `FIRMWARE_VERSION` when set: a way to put a
  test frame back on a release after a dev build.
  Do not set it on a frame you care about.

Everything else runs in both modes. Those tests only read, or change one
setting and put the frame's own value back in a `finally`, so a default
device run leaves the frame as it was (apart from showing the uploaded
picture). The request-guard spec talks to `http://$FRAME_HOST` directly to
check that the firmware itself refuses foreign Host and Origin headers.

A frame in deep sleep does not answer: wake it (or turn deep sleep off) first.
A frame with a device password set needs it in the browser context: the
device-mode specs do not send one.

### Scheduled wake and debug logging (#186)

Use a USB-to-UART bridge for `FRAME_SERIAL` and the same frame's address
for `FRAME_HOST`. Back up NVS before the run. The release cases in
`scheduled-wake.spec.js` cover HTTP with logging off and HTTPS with
logging on. To run only those two cases, use

```bash
FRAME_HOST=192.168.0.125 FRAME_SERIAL=/dev/cu.wchusbserial210 \
  npm run test:e2e:release -- e2e/scheduled-wake.spec.js
```

Each timer wake fetches a JPEG with a configuration update, refreshes
the panel and returns to sleep. A local Home Assistant stand-in records
the wake sequence. The tests check the schedule ID, displayed image,
applied configuration and crash record. HTTPS uses a local self-signed
certificate generated by `openssl`. The frame must pin it, log heap
statistics and reach sleep with zero failed allocations.

For Wi-Fi, memory, TLS, scheduling or logging changes, also run the
optional cases in `scheduled-wake-optional.spec.js` separately. They
cover HTTP with logging on and three consecutive HTTPS wakes with no USB
reset between rotations. Each response advances the next URL or disables
rotation on the final wake. Two more cases rotate from the frame's
storage: one expects its report at the status update URL, the other expects
WiFi to stay off except once for the clock.

```bash
FRAME_HOST=192.168.0.125 FRAME_SERIAL=/dev/cu.wchusbserial210 \
  npm run test:e2e:wake-extra
```

These tests need persistent storage, a nonempty JPEG or PNG preview of
at most 5 MiB and no HTTPS source or certificate pin.
They put back the settings and redraw the saved
preview, which can be lower resolution than the original. They leave the
new debug log entries in place. Restore the NVS backup after testing to
recover the original internal state, including config timestamps.

### Waking over Bluetooth

`ble-wake.spec.js` puts a frame with a built-in wake radio (Bloomin8 Gen 2)
to sleep, finds the radio by the name in the frame's system info, as an
iPhone has to, wakes it and waits for it to come online. It changes no
settings. It needs `uv` and Bluetooth on this machine, as above, with the
frame awake and in range:

```bash
E2E_BLE_WAKE=1 FRAME_HOST=192.168.0.125 \
  npm run test:e2e:device -- e2e/ble-wake.spec.js
```

It is not part of the release suite. Run it when a change touches the wake
radio, its name or `bt_wake`, or how such a frame sleeps and starts.

## An older image server (opt-in)

`compat-old-server.spec.js` runs the image server v1.24.0, released before
per-schedule rotation, against the fake frame with two schedules: adding and
refreshing the frame, its dashboard save, and the config its image response
pushes. It is skipped unless `OLD_SERVER_BIN` names a build of that server:

```bash
mkdir -p /tmp/srv-v1.24.0
git -C ../esp32-photoframe-server archive v1.24.0 | tar -x -C /tmp/srv-v1.24.0
(cd /tmp/srv-v1.24.0/backend && CGO_ENABLED=1 go build -o photoframe-server .)
OLD_SERVER_BIN=/tmp/srv-v1.24.0/backend/photoframe-server \
  npm run test:e2e -- e2e/compat-old-server.spec.js
```

The server reads `db/migrations` from its working directory, the binary's
own unless `OLD_SERVER_DIR` names another backend directory.

## Files

- `mock-frame/`: the fake frame (`server.mjs`), its request guard and auth
  limiter (`guard.mjs`), multipart parsing and the board profiles (`state.mjs`)
- `support/fixtures.js`: the `test` to import, `openApp()` and other helpers
- `fixtures/`: test pictures; `node e2e/fixtures/make-fixtures.mjs` rebuilds
  the PNGs
- `*.spec.js`: one file per area of the UI

Unit tests live next to the code (`src/**/*.test.js`, `npm run test:unit`,
`npm run coverage` for the v8 report in `coverage/`).
