# PhotoFrame API Documentation

Complete REST API reference for the ESP32 PhotoFrame firmware.

## Base URL

All endpoints are relative to: `http://<device-ip>/`

## Authentication

Off by default. When a device password is set (`http_password` via
`PATCH /api/config`, or **Settings → Network** in the web UI), every route is gated — the API, `/` and the web UI's assets alike.
`GET /api/config` reports `http_auth_enabled: true` while one is set; the
password itself is never returned.

The scheme is HTTP Basic. The username is ignored: the password is the whole
credential, so any `user:password` pair with the right password is accepted.

```bash
curl -u ":secret" http://photoframe.local/api/system-info
```

A request without a valid credential gets `401 Unauthorized` with
`WWW-Authenticate: Basic realm="ESP32 PhotoFrame"` and the body
`{"error":"authentication required"}`.

Wrong passwords are rate-limited per client address: 5 wrong passwords are
free, the next one locks the client out for 30 s, and each further wrong
password doubles the lockout up to 15 minutes. While locked out the client gets
`429 Too Many Requests` with a `Retry-After` header (seconds) and the body
`{"error":"too many wrong passwords, try again later"}` — its password is not
even checked until the lockout expires. A correct password clears the client's
record, and changing the device password resets every lockout.

Wrong passwords are also counted across all clients, since a client on the
network can take as many addresses as it likes: more than 20 within 10 minutes
lock out every client the same way (30 s, doubling up to 15 minutes), except
clients that gave the right password in the last 24 hours — the image server,
Home Assistant, your phone — which keep only their own limit. A locked-out
client is never dropped from the table to make room for a new one. A request with
no `Authorization` header at all (a browser's first request before it shows its
prompt) answers `401` without counting as a wrong password.

Note that Basic credentials travel base64-encoded, not encrypted: over plain
HTTP anyone on the same network can read and replay them. The password raises
the bar against casual access on a shared LAN; it is not a defence against
someone who can already sniff your traffic.

There is no way back in over the network: `POST /api/factory-reset` sits
behind the gate like everything else. A forgotten password is cleared by
erasing the settings (NVS) partition over USB, which resets WiFi and every
other setting too but keeps the stored photos:

```bash
esptool.py --chip esp32s3 --port /dev/ttyUSB0 erase_region 0x9000 0x6000
```

Use `--chip esp32` on the M5Paper and `--chip esp32c5` on the XIAO ESP32-C5.
`erase-flash` followed by a reflash wipes the whole internal flash instead,
photos included on boards that store them there (an SD card is untouched
either way).

### Requests from web pages

Every endpoint, before the password check, refuses two kinds of request a web
page could make through a browser on the same network:

- **A `Host` that could be a public domain** (DNS rebinding, where a page
  points its own domain at the frame to read its replies). Accepted: an IP
  address, a single-label name (`photoframe`), a name under `.local`, `.lan`,
  `.home`, `.internal`, `.home.arpa` or `.localdomain`, and — once the device
  has been renamed from the default `PhotoFrame` — the frame's own name under
  any domain, such as a router's `livingroom.fritz.box`.
- **A write (`POST`, `PUT`, `PATCH`, `DELETE`) whose `Origin` names another
  site.** Browsers add `Origin` to such requests; the frame's own web UI is
  same-origin.

Both answer `403` with a JSON `error`. Scripts and integrations are unaffected:
`curl`, Python, Home Assistant and the like send no `Origin`, and address the
frame by its IP or `.local` name. Only a page served from somewhere else that
calls the frame from the browser is refused.

---

## System

### `GET /api/system-info`

Get device system information.

**Response:**
```json
{
  "device_name": "PhotoFrame",
  "device_id": "aabbccddeeff",
  "board_name": "Waveshare 7.3\" 7-Color",
  "version": "2.7.0",
  "project_name": "esp32-photoframe",
  "compile_time": "12:34:56",
  "compile_date": "Apr 17 2026",
  "idf_version": "v5.3",
  "width": 800,
  "height": 480,
  "display_type": "spectra6",
  "image_accept": "application/x-epdgz, image/png;q=0.9, image/jpeg;q=0.8, image/bmp;q=0.5",
  "tailscale_supported": true,
  "panel": "7in3_spectra6",
  "panels": [
    {
      "id": "7in3_spectra6",
      "label": "7.3\" Spectra 6 (800x480)",
      "display_type": "spectra6",
      "connector": "50-pin"
    },
    {
      "id": "7in5_gray4",
      "label": "7.5\" 4-level gray (800x480)",
      "display_type": "gc4",
      "connector": "24-pin"
    },
    {
      "id": "7in5_bw",
      "label": "7.5\" black and white (800x480)",
      "display_type": "bw",
      "connector": "24-pin"
    }
  ],
  "has_sdcard": true,
  "sdcard_inserted": true,
  "has_flash_storage": false,
  "storage_total": 31914983424,
  "storage_used": 1048576,
  "reset_reason": "deepsleep",
  "heap_internal_free": 41236,
  "heap_internal_largest": 30720,
  "heap_internal_min_free": 18044,
  "heap_psram_free": 7340032,
  "heap_alloc_failures": 0,
  "last_crash": null
}
```

`width`, `height` and `display_type` are those of the panel the board drives.
`display_type` is the color model the picture is dithered for: `spectra6`
(6 inks), `bwry` (black, white, red and yellow), `gc16`, `gc4` or `bw` (16, 4
or 2 gray levels). `panels` lists the
panels the board can drive, its default first, and `panel` is the `id` of the
one it drives. A board built around one panel lists just that; a driver board
that takes several (the XIAO EE02, EE03, EE04 and EE05) lets the owner choose with
[`POST /api/panel`](#post-apipanel). `connector` is the connector the panel
takes on a board with more than one, else `null`. Firmware before panel
selection omits `panel` and `panels`.

`image_accept` lists the formats [`POST /api/display-image`](#post-apidisplay-image)
takes, as an `Accept` header would, EPDGZ first: a server pushing pictures to
the frame picks one from it. It is the `Accept` the frame sends when it
fetches a picture ([Request Headers](#request-headers)). Firmware before
v2.26.0 omits it.

`tailscale_supported` is `true` on a board that can join a tailnet by itself
(ESP32-S3 boards and the Bloomin8 Gen 2), and says nothing about whether it is
on: ask [`GET /api/tailscale`](#get-apitailscale). Other boards, and firmware
before Tailscale support, omit it.

`reset_reason` is why the chip last reset: `deepsleep` for a scheduled or
button wake, `poweron`, `software` (a restart), `panic`, `task_wdt`,
`int_wdt`, `wdt`, `brownout`, or another of ESP-IDF's reasons (`external`,
`sdio`, `usb`, `jtag`, `efuse`, `power_glitch`, `cpu_lockup`); `unknown`
if the firmware can't tell. The `heap_internal_*` fields are internal RAM, in
bytes. They report free space, the largest free block and the sum of
per-region minima since reset. Those minima can occur at different times.
Wi-Fi, timers and task stacks need internal RAM, and running out of it aborts
the frame even with PSRAM to spare. `heap_psram_free` is free PSRAM, `0` on a
board without it. Firmware before v2.27.0 omits these.

`heap_alloc_failures` counts failed requests since startup. When nonzero,
`heap_last_failed_bytes` and `heap_last_failed_caps` give the latest size
and ESP-IDF capability mask. A deep-sleep wake starts fresh counters.
Use the debug log for earlier wakes.

`bt_wake` is there while the frame can be
[woken over Bluetooth](BOARDS.md#bluetooth-wake), through a built-in radio or
a module the owner wired and enabled, and absent otherwise. Remember it for
when the frame sleeps, and take it from here only: the `bt_wake_*` fields in
[`GET /api/config`](#get-apiconfig) are the owner's settings.

```json
"bt_wake": {
  "mode": "pulse",
  "mac": "AA:BB:CC:DD:EE:FF",
  "name": "Frame DAFC8"
}
```

- `mode` names the whole exchange. For `pulse`, write byte `01` then `00` about
  100 ms later to BLE service `F000`, characteristic `F001`. For `link`,
  connect briefly (about 200 ms) and disconnect without writing. Don't wake a
  frame whose mode you don't know.
- `mac` is the radio's address. It is empty if the owner entered none, and
  absent if the frame couldn't read it: keep the one you know.
- `name` is what a built-in radio advertises once the frame is set up. iOS and
  macOS never show an app a radio's address, so there it is the way to find
  the radio. Absent if unknown, as for wired modules.

`last_crash` is `null` until the frame recovers from a crash, then describes
the newest one (see [Decoding a crash report](DEV.md#decoding-a-crash-report)):

```json
{
  "summary": "LoadProhibited, vaddr 0x00000000 | task httpd, pc 0x4201a2b3, bt 0x4201a2b3 0x4201c3d4 | fw v2.20.1, elf 1a2b3c4d, board seeedstudio_xiao_ee02 | found 2026-09-21T14:13:20Z | dump 23456 B",
  "reason": "LoadProhibited, vaddr 0x00000000",
  "task": "httpd",
  "pc": "0x4201a2b3",
  "backtrace": ["0x4201a2b3", "0x4201c3d4"],
  "backtrace_corrupted": false,
  "firmware": "v2.20.1",
  "elf_sha256": "1a2b3c4d",
  "time": 1790000000,
  "dump_size": 23456
}
```

`time` is when the next boot found the crash (Unix seconds), `null` if the
clock wasn't set. `firmware` is `null` when the crash came from a different
build than the one running; `elf_sha256` (the first 8 hex digits of the
crashed build's ELF SHA-256) still identifies it, unless the dump did not
record one, in which case it is `null` too.

### `POST /api/crash/clear`

Forget the `last_crash` record.

**Response:**
```json
{
  "status": "success"
}
```

### `GET /api/battery`

Get battery status (boards with AXP2101 PMIC).

**Response:**
```json
{
  "battery_level": 85,
  "battery_voltage": 4100,
  "charging": false,
  "usb_connected": true,
  "battery_connected": true
}
```

### `GET /api/sensor`

Get environmental sensor data (boards with SHT40/SHTC3).

**Response:**
```json
{
  "temperature": 25.3,
  "humidity": 45.2
}
```

### `GET /api/time`

Get device time.

**Response:**
```json
{
  "time": "2026-04-12T01:00:00+08:00",
  "timestamp": 1776124800
}
```

### `POST /api/time`

Set the clock from the client's: only a frame in hotspot mode,
which has no time server, accepts it, and only a time after 2024. The web
interface sends it when it opens on such a frame.

**Request:** `{"timestamp": 1796957956}`

**Response:** `{"status": "success"}`, or 409 with `{"error": "..."}`.

### `POST /api/time/sync`

Trigger NTP time sync.

**Response:**
```json
{
  "status": "success"
}
```

### `POST /api/keep_alive`

Reset the auto-sleep timer.

**Response:**
```json
{
  "status": "success"
}
```

---

## Configuration

### `GET /api/config`

Get current device configuration.

**Response:**
```json
{
  "device_name": "PhotoFrame",
  "device_id": "aabbccddeeff",
  "display_orientation": "landscape",
  "display_rotation_deg": 180,
  "timezone": "PST8PDT,M3.2.0,M11.1.0",
  "wifi_ssid": "MyNetwork",
  "wifi_mode": "sta",
  "ntp_server": "pool.ntp.org",
  "http_auth_enabled": false,
  "ha_url": "",
  "status_url": "http://server:9607/api/frame-status",
  "auto_rotate": true,
  "rotate_cron": ["0 */12 *"],
  "rotate_schedules": [
    {
      "id": "00000000",
      "cron": ["0 */12 *"],
      "source": "url",
      "order": "random",
      "url": "http://server:9607/image/immich",
      "access_token": "",
      "http_header_key": "",
      "http_header_value": "",
      "save_downloaded_images": true,
      "manage_config": true
    }
  ],
  "rotation_mode": "url",
  "sd_rotation_mode": "random",
  "image_url": "http://server:9607/image/immich",
  "ca_cert_set": false,
  "ca_cert_server": "",
  "ca_cert_servers": [],
  "access_token": "",
  "http_header_key": "",
  "http_header_value": "",
  "save_downloaded_images": true,
  "last_fetch_error": "",
  "deep_sleep_enabled": true,
  "low_battery_indicator": true,
  "low_battery_threshold": 10,
  "openai_api_key": "",
  "google_api_key": "",
  "auto_update": false
}
```

**Fields:**
- `device_name`: Device name (used for mDNS hostname)
- `display_orientation`: `"landscape"` or `"portrait"`. Defaults to the
  board's own: portrait on the Bloomin8 Canvas, reTerminal E1004, XIAO EE02 and
  Waveshare 13.3E6, landscape on the others. A frame set up before that default stays in landscape
- `display_rotation_deg`: How far the picture is turned: 0 or 180. A frame ignores any other angle. The web UI's **Upside down** flips the board's usual one, 0 except on the PhotoPainter 7.3" and the OpenPaper 7 (180)
- `timezone`: POSIX TZ string, applied with `tzset()`. A fixed offset is
  `UTC±H[:MM]` with the POSIX sign, which is inverted from everyday notation:
  `UTC-8` is eight hours *ahead* of UTC (Taipei), `UTC+5` five hours behind.
  A zone that observes DST needs the full POSIX rule so hours-based schedules
  follow the changeover, e.g. `PST8PDT,M3.2.0,M11.1.0` for US Pacific or
  `CET-1CEST,M3.5.0,M10.5.0/3` for Central Europe. The web UI's time zone
  picker fills this in from an IANA zone name. Must be 1–63 printable ASCII
  characters; the rule itself is not parsed, and one `tzset()` cannot read
  silently behaves as UTC.
- `ntp_server`: NTP server address. The frame sets its clock at startup and about
  once a day. A frame that rotates from its storage and needs WiFi for nothing
  else joins it for this alone on one of its wakes that day
- `http_auth_enabled`: Whether a device password is set (see
  [Authentication](#authentication)). Read-only; the password itself is never
  returned — set or clear it with `http_password` on `PATCH /api/config`
- `ha_url`: Home Assistant URL for integration
- `status_url`: where the frame reports that it is online or goes to sleep, see
  [Status Reports](#status-reports). An `http://` or `https://` URL of at most
  255 characters, or empty for no reports. Absent on firmware without them
- `auto_rotate`: Enable automatic image rotation
- `rotate_cron`: Array of 1 to 7 simplified 3-field cron expressions
  (`minute hour day-of-week`), evaluated in the device's `timezone`. The next
  rotation is the earliest time matching any rule. Supports `*`, `a`, `a-b`, `*/n`, `a-b/n` and comma lists; day-of-week
  `0`/`7` = Sunday (7 is also valid in ranges, e.g. `5-7` = Fri–Sun). (Day-of-month
  and month are intentionally omitted.) Invalid expressions and empty arrays are
  rejected with `400` — turn `auto_rotate` off to stop rotating. For backward
  compatibility, `POST`/`PATCH` also accept a legacy `rotate_interval` (seconds)
  and convert it to a single cron rule. (To avoid rotating at night, bound the
  active hours in the cron rules, e.g. `0 7-23/2 *`, or split overnight coverage
  into two rules — there is no separate quiet-hours setting.)
- `rotate_schedules`: The schedules (#180). Each one carries everything about
  where its pictures come from:
  - `id`: 8 lowercase hex digits that stay with the schedule through edits; a
    client creating one may pick a fresh id, or send `""` for the frame to
    assign one.
  - `cron`: its rules (1 or more, at most 7 across all schedules;
    `rotate_cron` is all of them, in order).
  - `source`: `"storage"` or `"url"`.
  - `order`: `"random"` (every image in the enabled albums once, in random
    order, before any repeats) or `"sequential"`, for `"storage"`.
  - `url`: the image URL (max 255 chars), for `"url"`.
  - `access_token`: sent as `Authorization: Bearer <token>` to `url` only.
  - `http_header_key`/`http_header_value`: a custom header sent to `url`
    only.
  - `save_downloaded_images`: save what `url` serves to the Downloads album.
  - `manage_config`: whether `url`'s server may change the frame's settings
    with `X-Config-Payload` (see
    [Config Payload Structure](#config-payload-structure)). It is the
    server's (scheme, host and port): allowed only when every `url`
    schedule on that server has it on.

  Every field but `id` and `cron` may be omitted: the schedule keeps its
  value (matched by `id`), and a new one starts with `storage`, `random`,
  empty strings and `false`. So a client that doesn't know a field leaves
  it alone.
  - A rotation uses the schedule whose slot is the latest at or before it,
    so the ROTATE button, `POST /api/rotate` and Home Assistant rotate from
    the schedule in force; where two schedules fall on the same minute, the
    first in the list wins. With `auto_rotate` off, every rotation uses the
    first schedule.
  - When a URL keeps failing and the frame backs off, it still wakes for
    the slots that rotate from storage, which leave the backoff alone.
  - Rejected with `400`: a malformed schedule or id, a repeated id, an
    invalid rule, more than 7 rules, a URL that isn't `http://` or
    `https://`, and `"storage"` on a frame without storage. Firmware before
    it omits the field.
  - Next to `rotate_schedules`, the device-wide fields below and
    `rotate_cron` are ignored.
- `rotation_mode`, `sd_rotation_mode`, `image_url`, `access_token`,
  `http_header_key`, `http_header_value`, `save_downloaded_images`: the
  device-wide settings of firmware before `rotate_schedules`, kept for
  clients that don't know it (Home Assistant, the app). `GET` reports the
  first schedule's `source`, `order`, `url` and so on; a `POST` or `PATCH`
  without `rotate_schedules` sets that field on every schedule.
  `rotate_cron` sent that way keeps each rule whose text is unchanged in its
  schedule and puts new rules in the first schedule; a schedule left without
  rules goes. A frame updated from firmware before `rotate_schedules` starts
  with one schedule, `00000000`, holding its rules and these settings, with
  `manage_config` on when `image_url` was set.
- `ca_cert_servers`: A URL on each server with a pinned certificate, one pin
  per server (see **TLS certificate pinning**); `ca_cert_set` is whether
  there is any, and `ca_cert_server` the first (for older clients)
- `last_fetch_error`: Last image fetch error message (empty if no error)
- `deep_sleep_enabled`: Enable deep sleep between rotations
- The following [Bluetooth wake](BOARDS.md#bluetooth-wake) fields appear
  together on capable boards. A managing image server's configuration push can
  change `bt_wake_enabled` only (firmware up to v2.27.0 ignores that too): how
  the module is wired is set on the frame. The web UI and app exclude
  them from settings transfers between frames. To wake a frame, use the
  [`bt_wake` object in system-info](#get-apisystem-info) instead, which every
  frame that can be woken has.
  - `bt_wake_pins` is a read-only array of allowed integer GPIOs. For
    external modules the first entry is the shared, active-low Wake
    button. Others use active-high pulses.
  - `bt_wake_builtin` is read-only and present only for an integrated radio.
    When true, hide the module and wiring choices. The Gen 1 Canvas has a
    single dedicated active-low input and accepts only `pulse` mode, so
    `bt_wake_mode` is absent. The Gen 2 Canvas has nothing to configure and
    reports none of these fields.
  - `bt_wake_enabled` is a boolean, initially false.
  - `bt_wake_gpio` defaults to the first entry in `bt_wake_pins`.
  - `bt_wake_mode` is the module's kind: `pulse` (default, XY-MBO26A) or
    `link` (XY-MBO6BA). Any connection to a `link` module can wake the frame.
  - `bt_wake_mac` is the BLE radio address, e.g. `AA:BB:CC:DD:EE:FF`.
    A blank string clears it. The frame accepts either case and returns uppercase.

  POST or PATCH any subset of the four writable fields. The frame validates
  and stores them together. Built-in radio power changes when saved.
  Wake detection takes effect at the next deep sleep.
- `low_battery_indicator`: Draw an empty-battery icon on the picture when the battery is at or below `low_battery_threshold` (5-50 %). Not drawn on USB power, while charging, or when the frame has no battery reading
- `openai_api_key`/`google_api_key`: AI API keys for client-side generation
- `auto_update`: Install builds from the selected channel found by the device's own
  update check (at boot and once a day), off by default. A frame that sleeps
  installs on a scheduled wake after rotating, restarts into the new firmware
  and goes straight back to sleep; an awake frame reboots into it. On battery
  below 3.6 V it skips the update until the next daily check. An update that
  fails is tried again on the first wake after 15 minutes, then after 1 and 6
  hours, then once a day; `auto_update_error` in `GET /api/ota/status` says why.
  Turning it on makes the daily check due at once. A user's
  `POST /api/ota/check` doesn't install, unless it takes the place of the check
  at boot. Firmware without it omits the field.

### `POST /api/config`

Update configuration. Only include fields to change.

**Request:**
```json
{
  "auto_rotate": true,
  "rotate_schedules": [
    { "id": "00000000", "cron": ["*/30 8-22 1-5"], "source": "url", "url": "https://example.com/image" },
    { "id": "", "cron": ["0 10 0,6"], "source": "storage" }
  ]
}
```

**Response:**
```json
{
  "status": "success"
}
```

**TLS certificate pinning:** The frame pins one certificate per server (scheme, host and port), up to one per schedule and 6 KB in all (`ca_cert_servers`); a schedule whose URL is on a pinned server uses that server's pin, the others the public CAs only. If the request changes a schedule's `url` (or `image_url`) to an HTTPS URL on another server than before, the device connects to that server before applying the config. A server whose certificate the built-in CA bundle verifies (Let's Encrypt and the other public CAs) is not pinned, and its earlier pin is cleared; otherwise the server's own CA — the issuer it sends, or the certificate itself when it is self-signed — is pinned, trust on first use, replacing that server's earlier pin and leaving the other servers' alone. If the connection fails, or the pins would exceed their limits, the request returns `400 Bad Request` with a `message` describing the failure and nothing is changed. A pin no schedule's URL uses any more is cleared. For firmware before schedules, the older `ca_cert` key holds the first schedule's server's pin.

**Device password:** `http_password` sets the password that gates the whole
HTTP API (see [Authentication](#authentication)). A string sets it, `""` clears
it (authentication off), and JSON `null` or an absent key leaves it unchanged.
It must be at most 63 bytes; a longer one is refused with `400` and
`"Device password is too long (max 63 bytes)"`, nothing truncated. Changing or
clearing it resets any brute-force lockouts. It takes effect immediately: the
next request must already carry the new password. The key is ignored when it
arrives in a server-pushed config (see
[Config Payload Structure](#config-payload-structure)).

### `PATCH /api/config`

Same as `POST /api/config`. Both methods accept partial updates.

### `GET /api/wifi/scan`

The WiFi networks the frame can see, strongest first, one entry per name.
The setup hotspot's page uses the same endpoint.

**Response:**
```json
[{"ssid": "MyNetwork", "rssi": -48, "auth": "WPA2"}]
```

### `POST /api/wifi/mode`

Switch between joining a WiFi network (`"sta"`) and hotspot mode
(`"hotspot"`); the frame restarts into the new mode. Leaving the hotspot
names the network, which the frame joins (keeping its hotspot up) before
anything changes. Without a password, the saved network uses its saved one.

**Request:** `{"mode": "hotspot"}` or `{"mode": "sta", "ssid": "MyNetwork", "password": "..."}`

**Response:** `{"status": "success", "restart": true}` (`false` when already
in that mode), or 400 with `{"error": "..."}` when the network can't be joined.

### `GET /api/tailscale`

Available when `GET /api/system-info` includes `tailscale_supported: true` (ESP32-S3 boards and the Bloomin8 Gen 2).
The response includes `state` and `can_forget`. Possible states are `off`,
`paused` (hotspot), `waiting` (WiFi), `connecting`,
`login`, `connected`, `error` and
`erase_failed`. A connected frame includes its IPv4 address in `ip`. During enrollment, open `login_url` in a trusted
browser. Never log or cache this temporary URL.

### `PUT /api/tailscale`

Send `{"action":"enable"}`, `{"action":"disable"}` or `{"action":"forget"}`.
Enabling requires station mode. Disabling keeps the identity. Forgetting removes it
locally on reboot. On a storage read or erase failure, restart or retry Forget before enabling again.

Success returns `{"restart":true}`. Reconnect to check the new state.
Invalid actions return 400, unmet prerequisites and active installations
return 409, and storage errors return 500. The generic configuration API,
exports and server-managed settings exclude the tunnel and its identity.
See [setup and routing](WIFI_SETUP.md#tailscale-experimental).

### `POST /api/trust-certificate`

Repeats the trust decision described under **TLS certificate pinning** for a schedule's URL without changing it (body `{"url": "..."}`, which must be one of the schedules' URLs; without it the first URL schedule's): a server the CA bundle verifies ends up with no pin, any other server has its certificate pinned afresh. This is how a self-signed server's new certificate is accepted, since saving an unchanged URL does nothing. Clears `last_fetch_error`.

**Response:**
```json
{
  "status": "success",
  "ca_cert_set": true,
  "ca_cert_server": "https://server:9607/image",
  "ca_cert_servers": ["https://server:9607/image", "https://nas.lan/photo"]
}
```

`ca_cert_set` and `ca_cert_server` are about the requested URL's server: whether it is now pinned, and the URL if so; `ca_cert_servers` lists every pinned server.

`400 Bad Request` with `{"status": "error", "message": "..."}` when the URL is not HTTPS or the server could not be reached.

---

## Image Display

### `POST /api/display`

Display a specific image from storage.

**Request:**
```json
{
  "filepath": "Vacation/photo.bmp"
}
```

### `POST /api/display-image`

Upload and display an image directly. Supports JPEG, PNG, EPDGZ and (legacy) BMP. The body is limited to 5 MB.

**Single file:**
```bash
curl -X POST -H "Content-Type: image/jpeg" \
  --data-binary @photo.jpg \
  http://photoframe.local/api/display-image
```

EPDGZ goes as `Content-Type: application/x-epdgz`. A generic type such as
`application/octet-stream` is read by the file's first bytes.

**Multipart with thumbnail:**
```bash
curl -X POST \
  -F "image=@photo.jpg" \
  -F "thumbnail=@thumb.jpg" \
  http://photoframe.local/api/display-image
```

**Processing:**
- JPEG/PNG: decoded, dithered to e-paper palette, displayed
- EPDGZ: decompressed and displayed directly (4bpp gzipped raw data)
- BMP (legacy): 24-bit, displayed directly (must be pre-processed). Deprecated: it is uncompressed, so a full-panel BMP is 16 times the size of the same picture as EPDGZ, and on the 1200x1600 panels (5.6 MB) it is over the upload limit. Send EPDGZ, or a pre-processed PNG, instead

### `POST /api/rotate`

Trigger image rotation (respects rotation mode). Synchronous: the response is
sent once the panel has been updated.

**Response:**
```json
{ "status": "success", "message": "Image rotation triggered" }
```

In URL mode a fetch that fails leaves the current picture on the panel (there
is no fallback to a local rotation) and answers `502 Bad Gateway` with
`{ "status": "error", "message": "<reason>" }`; the same reason is reported as
`last_fetch_error` by `GET /api/config`.

### `GET /api/current_image`

Get the currently displayed image: its thumbnail (JPEG), or the picture itself
when it came without one. `404` when the frame has neither, as after a
panel-ready `.epdgz` sent without a thumbnail.

### `POST /api/calibration/display`

Display the color calibration pattern on the e-paper.

---

## Image Management

### `GET /api/images?album=<name>`

List images in an album.

**Response:**
```json
[
  {
    "filename": "photo1.png",
    "album": "Vacation",
    "thumbnail": "photo1.jpg"
  }
]
```

### `GET /api/image?filepath=<album/filename>`

Serve an image file (thumbnail JPEG or fallback).

### `POST /api/upload`

Upload an image to an album.

- Content-Type: `multipart/form-data`
- Fields: `album` (text), `image` (file), `thumbnail` (file, optional)

### `POST /api/delete`

Delete an image.

**Request:**
```json
{
  "filepath": "Vacation/photo.png"
}
```

### `POST /api/move`

Move an image, with its thumbnail, to another album. It keeps its file name.

**Request:**
```json
{
  "filepath": "Vacation/photo.png",
  "album": "Family"
}
```

**Response:**
```json
{ "status": "success", "filepath": "Family/photo.png" }
```

Errors: `400` for a path that isn't an album image or an invalid album name, `404` when the image or the album doesn't exist, `409` when the image is already in that album or the album has an image of the same name, `503` while the display is updating.

---

## Albums

### `GET /api/albums`

List all albums with enabled status.

**Response:**
```json
[
  { "name": "Default", "enabled": true },
  { "name": "Vacation", "enabled": false }
]
```

### `POST /api/albums`

Create an album.

**Request:**
```json
{
  "name": "Vacation"
}
```

### `DELETE /api/albums?name=<name>`

Delete an album and all its images.

### `PUT /api/albums/enabled?name=<name>`

Enable/disable an album for auto-rotation.

**Request:**
```json
{
  "enabled": true
}
```

---

## Processing Settings

### `GET /api/settings/processing`

Get image processing parameters.

**Response:**
```json
{
  "exposure": 1.0,
  "saturation": 1.0,
  "toneMode": "contrast",
  "contrast": 1.0,
  "strength": 0.5,
  "shadowBoost": 0.0,
  "highlightCompress": 0.0,
  "midpoint": 0.5,
  "colorMethod": "rgb",
  "ditherAlgorithm": "floyd-steinberg",
  "compressDynamicRange": true
}
```

### `POST /api/settings/processing`

Update processing parameters.

### `DELETE /api/settings/processing`

Reset to defaults.

---

## Color Palette

### `GET /api/settings/palette`

Get color palette calibration (RGB values for each e-paper color).

**Response:**
```json
{
  "black": { "r": 2, "g": 2, "b": 2 },
  "white": { "r": 190, "g": 200, "b": 200 },
  "yellow": { "r": 205, "g": 202, "b": 0 },
  "red": { "r": 135, "g": 19, "b": 0 },
  "blue": { "r": 5, "g": 64, "b": 158 },
  "green": { "r": 39, "g": 102, "b": 60 }
}
```

### `POST /api/settings/palette`

Update palette calibration.

### `DELETE /api/settings/palette`

Reset palette to defaults.

---

## Power Management

### `POST /api/sleep`

Enter deep sleep immediately.

**Response:**
```json
{
  "status": "success",
  "message": "Entering sleep mode"
}
```

---

## OTA Updates

### `GET /api/ota/status`

Get OTA update status. `progress_percent` only moves while the state is
`downloading` or `installing`; `error_message` is present only after a failure.

**Response:**
```json
{
  "state": "update_available",
  "device_id": "aabbccddeeff",
  "channel": "stable",
  "current_version": "2.19.0",
  "latest_version": "2.20.0",
  "progress_percent": 0
}
```

- `state`: `"idle"` (no update, or none checked for yet), `"checking"`,
  `"update_available"`, `"downloading"`, `"installing"`, `"success"` (the new
  firmware is written and the device is about to reboot) or `"error"`
- `device_id` matches `GET /api/system-info`. Clients can check which frame
  answered before sending a queued change. Older versions may omit it.
- `current_version`: Firmware running on the device
- `channel` is `"stable"` by default. Older firmware omits this field.
- `latest_version` is the version found by the last successful check on
  this channel. It is empty after a channel change.
- `progress_percent`: Download/install progress, 0–100
- `error_message`: Reason for the last failure (only when `state` is `"error"`)
- `auto_update_error`: Why the last automatic update didn't go through, such as
  `"Battery too low to update (3510 mV)"` (only with `auto_update` on, and until
  one does). It survives sleep. Older firmware omits this field.
- `rolled_back_version`: A release this frame installed and then went back
  from because it kept crashing (only when there is one). Automatic updates
  skip it. A manual install can retry it. A healthy retry clears the warning.
  Failed release tags and Dev hashes are remembered separately. A newer
  release clears a rolled-back release. A tag served on Dev shares the
  Stable exclusion. Dev hashes are unordered. If both a release and a Dev
  build failed, `rolled_back_version` names the release and
  `other_rolled_back_version` names the Dev build, regardless of channel.

### `PUT /api/ota/channel`

Send `{"channel":"stable"}` or `{"channel":"dev"}`. The setting survives
sleep and reboot. A change clears the previous offer and any pending
automatic or queued Home Assistant install on this boot. It leaves
`auto_update` unchanged and starts no check or installation. Send the
channel only to this endpoint. The frame ignores channel fields in
`/api/config` and image server configuration payloads.

The response is `{"status":"success"}`. Invalid channels return 400,
an active check or install returns 409, and storage errors return 500.

- **Stable** follows GitHub Releases. Switching back from a running
  `dev-…` build requires a manual check and install even with automatic
  updates enabled.
- **Dev** follows the web flasher's board-specific `manifest-dev.json`.
  A different commit hash is an update. A tag deployment may serve the
  same release on both channels. Only the application image is installed.
  If the image changed after the check, check again before installing.

### Home Assistant wake notifications

The frame sends the message described under [Status Reports](#status-reports)
to `/api/esp32_photoframe/notify`, with `ota_channel` in the online one, and
also with the `state` `update` when it shows a new picture. A queued install
can be handed over when that channel matches the one the user chose. For
example, HA can reply with

```json
{"rotate":true,"install_update":true,"install_channel":"dev","install_version":"dev-012abcd"}
```

Keep the reply under 160 bytes. The frame checks both fields against the
offer before starting the install. A channel switch during the wake
invalidates the request even if the user switches back. An incomplete or
mismatched target leaves the rotation decision intact. Older HA integrations
that send only `install_update: true` still request the latest build on
the channel selected at notification time. Older frames omit `ota_channel`
and may ignore the target fields.

### `POST /api/ota/check`

Check the selected channel. The response is sent once the
check has finished, or after 30 seconds if it has not.

**Response:**
```json
{ "status": "success", "update_available": true }
```

Answers `{ "status": "error", "message": "Failed to check for updates" }` when
a check or an update is already running. The device also checks on its own once
a day and after an interactive start; `GET /api/ota/status` reports the outcome
either way. With `auto_update` on, a requested check still running when the one
after the start is due takes its place, and installs the release it finds.

### `POST /api/ota/update`

Install the build found by the last check during this boot. Send both
`X-OTA-Channel` and `X-OTA-Version` from the displayed offer to reject
stale requests if another client changed the channel or checked a newer
build. Legacy clients may omit both headers. Empty values are rejected.

The download runs in the
background; follow it with `GET /api/ota/status`. The device reboots into the
new firmware after a successful install. During a scheduled wake from deep
sleep the wake waits up to 5 minutes for the install, then restarts into the
new firmware, which goes straight back to sleep until the next scheduled wake.
An install still running after 5 minutes is abandoned and the current firmware
kept.

New firmware is on trial until it has been up 5 minutes or a scheduled wake has
got through its rotation. If it crashes (panic or watchdog reset) 3 times
before that, the frame boots the firmware it updated from again and reports the
release in `rolled_back_version`. Frames flashed with this release or later also
have a bootloader that goes back if the new firmware resets before it starts up
properly; OTA never replaces the bootloader, so older frames rely on the trial
alone.

**Response:**
```json
{ "status": "success", "message": "OTA update started" }
```

Answers `{ "status": "error", "message": "No update available or update already in progress" }`
when no update has been found or an update is already running, and
`{ "status": "error", "message": "Failed to start OTA update" }` when the update
task could not be created.

### `POST /api/ota/upload`

Install firmware sent as the request body, for a frame that can't reach GitHub
(the web UI's "Install firmware from a file"). The body is the board's app
image, `esp32-photoframe-<board>.bin` from a release, sent as
`application/octet-stream` with a `Content-Length`. It is written to the next
app partition as it arrives and goes on trial like a release installed with
`POST /api/ota/update`. The frame answers once the file is installed, then
restarts into it 3 seconds later.

The frame refuses, with `400`, a file that is not an app image (the merged
`photoframe-firmware-<board>-merged.bin` is not one), an app image of another
project, firmware built for another board, or an image that fails validation.
A check or update already running gives `409`.

**Response:**
```json
{ "status": "success", "message": "Firmware installed, restarting" }
```
or, for example:
```json
{ "status": "error", "message": "The firmware is for another board" }
```

---

## Storage Management

### `POST /api/format-storage`

Format the currently mounted storage filesystem. Supported for both
internal flash (LittleFS) and SD cards (FAT32). Returns `400` if the
active storage is neither (e.g. MemFS fallback when no persistent
storage is available).

### `POST /api/factory-reset`

Factory reset all settings to defaults. The panel chosen with
[`POST /api/panel`](#post-apipanel) is kept: it is the hardware, not a
setting.

### `POST /api/panel`

Choose the panel a driver board drives, from the `panels` of
[`GET /api/system-info`](#get-apisystem-info). The frame restarts to bring a
new panel up, and keeps it through a factory reset.

**Request:**
```json
{"panel": "7in5_bw"}
```

**Response:**
```json
{"status": "success", "restart": true}
```

`restart` is `false` when the panel asked for is already the one driven.
`400 Unknown panel` for an `id` the board doesn't list. On the XIAO EE04 the
board's jumper must be set to the panel's `connector` as well.

Replaces the `display_mirror` setting of earlier firmware, which was for an
ES103TC1 on a XIAO EE03: that panel is now one of the EE03's. The setting isn't
carried over, so such a frame needs the ES103TC1 picked once.

---

## URL Rotation Fetch

When the schedule in force has `source` `"url"`, the device issues an HTTP `GET` against its `url` on every rotation. This section describes that request — the headers sent, what the server can send back, and the caching / config-sync protocol.

**Transport:**
- Method: `GET`
- Timeout: 30 s per socket operation (connect, time to first byte, and every wait for more data), so a dead link fails fast while a slow transfer on weak WiFi may still take a minute or more
- Retries: up to 3 attempts with a 3 s delay between them, but a retry only starts while the fetch has used less than 20 s in total — quick failures (connection refused, DNS, a server hiccup, zero-length body) are retried, an attempt that already ran into the I/O timeout is not. A completed `4xx` response is never retried: it is the server's verdict on the request (bad URL, bad token, `429`), while `5xx` and transport errors — including a `4xx` whose body was cut off — get their retries
- Redirects: up to 5 followed automatically
- User-Agent: `Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36`
- TLS: the URL's server's pinned certificate (listed in `ca_cert_servers` in `/api/config`) is tried first; if it rejects the server, the built-in CA bundle is tried, and if that verifies the server the pin is dropped (the server renewed under a new intermediate or moved to a public CA). Without a pin only the bundle is consulted. A fetch never pins anything: a certificate it cannot verify is reported as `last_fetch_error` ("Server certificate not trusted…") and is accepted only through `POST /api/trust-certificate` or a changed URL

### Request Headers

Every image-fetch request carries these headers so the server can tailor the response:

| Header | Description |
|--------|-------------|
| `X-Display-Width` | Native panel width in pixels (e.g., `800`) |
| `X-Display-Height` | Native panel height in pixels (e.g., `480`) |
| `X-Display-Orientation` | `landscape` or `portrait` |
| `X-Firmware-Version` | Firmware version string |
| `X-OTA-Channel` | Selected update channel (`stable` or `dev`) at fetch time. The running build may be from another channel. Older frames omit it. |
| `Accept` | The formats the frame takes, preferred first: `application/x-epdgz, image/png;q=0.9, image/jpeg;q=0.8, image/bmp;q=0.5` (also `image_accept` in [`GET /api/system-info`](#get-apisystem-info)). A schedule's custom header named `Accept` replaces it. Firmware before v2.26.0 sends none, and servers chose the format by `X-Firmware-Version` |
| `X-Rotation-Trigger` | What asked for this picture: `schedule` (cron rotation, whether the frame woke from deep sleep or was awake), `rotate_button` (the ROTATE button, from deep sleep or while awake) or `api` (`POST /api/rotate`, e.g. the web UI or Home Assistant). New values may be added later; treat unknown ones like `schedule` |
| `X-Rotation-Schedule` | The `id` of the schedule in `rotate_schedules` whose slot this rotation belongs to: the one that fired for `schedule`, the one in force for the other triggers, the first with `auto_rotate` off. A server can use it to show something different per schedule |
| `X-Config-Last-Updated` | Unix timestamp of the last local config change (used for remote sync reconciliation) |
| `X-Config-Format` | `2`: the frame keeps its source settings in `rotate_schedules`, and a pushed `config` must use it (see [Config Payload Structure](#config-payload-structure)). Firmware before it omits the header |
| `X-Processing-Settings` | JSON blob of the current processing parameters |
| `X-Color-Palette` | JSON blob of the current color palette |
| `X-Battery-Percentage` | Battery level `0`–`100`, sent whenever the board reports a percentage in that range and omitted otherwise (a board with no battery gauge reports none), so absence means "unknown" rather than `0`. A frame running without a battery may still send `0` if its gauge reads the empty rail that way |
| `X-Temperature` | Ambient temperature in °C with one decimal (e.g., `23.4`), sent only when the board has a sensor that answered |
| `X-Humidity` | Relative humidity in % with one decimal (e.g., `45.2`), sent together with `X-Temperature` |

Authentication and custom headers, the schedule's own (`rotate_schedules`):

| Header | Description |
|--------|-------------|
| `Authorization` | `Bearer <access_token>` when `access_token` is non-empty |
| *custom* | The `http_header_key`/`http_header_value` pair, if both are non-empty. Skipped when the key is `Authorization` and an access token is already set (access token wins). A custom `Accept` replaces the frame's, e.g. `image/png` to ask the server for PNG |

Conditional request (ETag caching):

| Header | Description |
|--------|-------------|
| `If-None-Match` | The ETag persisted from the previous successful `200` response, if it came from this same URL and its picture is still on the panel. Enables the server to short-circuit with `304 Not Modified` when the image has not changed |

### Response Headers

The server can include these headers on a `200` response:

| Header | Description |
|--------|-------------|
| `X-Thumbnail-URL` | URL the device fetches next to store a companion thumbnail (30s timeout, no retries, no custom headers) |
| `X-Config-Payload` | JSON blob of config to merge into device state — see [Config Payload Structure](#config-payload-structure) |
| `X-Image-Id` | Optional. A stable id for the source photo, the same each time that photo is served (1–64 characters of `A-Z a-z 0-9 _ -`; ids differing only in case count as one photo on FAT). With `save_downloaded_images` on, the album copy is named `download_id_<id>`, and a photo the album already holds is shown but not saved again (the first copy stays, with its overlay). Without the header, or if it is unusable, every download is saved under a time-based name. Omit it for content with no stable identity (generated pictures, a URL whose content changes) |
| `ETag` | Opaque validator cached by the device and echoed back as `If-None-Match` on the next fetch. It is persisted only once the picture is on the panel — after a failed decode or display the previous ETag stays, so the next fetch asks for this image again instead of getting a `304` for one it never showed — and only if a config push in the same response did not change the schedule's URL (the new URL starts without one). The device keeps one ETag, with the URL it came from; anything else drawn forgets it. If the server drops the header on a later `200`, the device clears its cached value |

### Response Body

The picture, as JPEG, PNG, EPDGZ or (legacy) BMP; the format is detected from the bytes, with `Content-Type` as the fallback (`image/jpeg`, `image/png`, `application/x-epdgz`, `image/bmp`). The device saves the body to its storage before showing it, and keeps the shown picture until the next one is on the panel, so storage must hold both. A body whose `Content-Length` is larger than the free space is refused up front, and one that fills the storage while downloading fails the fetch at that point. Either way `last_fetch_error` says so, the fetch is not retried, and the panel keeps its picture.

Prefer EPDGZ: already processed and compressed (about 350 KB for a 1200x1600 picture). BMP is deprecated: it is uncompressed (5.6 MB for 1200x1600, 1.1 MB for 800x480), slow to save on boards with only internal flash, and two of them don't fit in the internal flash of the 13.3" boards.

### HTTP 304 Not Modified

If the server responds `304 Not Modified`, the device:
- Keeps its cached ETag unchanged
- Skips the decode, dither, and e-paper refresh pipeline entirely (the e-paper retains the last rendered image without power)
- Clears `last_fetch_error`
- Reports success to the rotation scheduler

A `304` response body is ignored. The server should still honor the conditional semantics from RFC 7232 — in particular, do not send `304` when no `If-None-Match` was received.

### Status Reports

With a `status_url` in its [config](#get-apiconfig), the frame tells that address when it is up and when it goes to sleep. Any server can take the reports; it doesn't have to serve images. The PhotoFrame server fills in its own address when a schedule uses it.

The frame sends `POST <status_url>`:

```json
{
  "state": "online",
  "device_id": "aabbccddeeff",
  "device_name": "Living Room",
  "firmware_version": "v2.28.0",
  "battery_level": 85
}
```

| `state` | Sent |
|---------|------|
| `online` | When the frame starts for its owner (not for a scheduled rotation, whose image request tells an image server as much), and every 5 minutes while it stays up |
| `offline` | Right before deep sleep, also after a scheduled rotation, and after an update installed during one, with the new `firmware_version`. A scheduled rotation from the frame's storage joins WiFi for this, as it does for Home Assistant |

`battery_level` is left out when unknown. A frame that loses its power or WiFi can't say so: take it as offline when nothing has come for two intervals. Answer `200`; the body is ignored. After any other answer the frame tries again a minute later while it is up.

If a schedule fetches from the same server (scheme, host and port), the report carries that schedule's `Authorization` and custom header, and redirects aren't followed. Any other server gets neither; to recognize the frame it can use `device_id`, as the PhotoFrame server does, or a secret in the URL. An `https` server needs a certificate the frame trusts, as for an image request.

Home Assistant gets the same message through `ha_url`, see [Home Assistant wake notifications](#home-assistant-wake-notifications).

### Config Payload Structure

The `X-Config-Payload` response header carries a JSON object matching the schemas used by `/api/config`, `/api/settings/processing`, and `/api/settings/palette`. Any top-level key may be omitted. At most 8191 bytes: a longer one is ignored whole (firmware before `X-Config-Format: 2` cut it at 2047).

```json
{
  "config": { "auto_rotate": true, "rotate_schedules": [{ "id": "00000000", "cron": ["0 */12 *"] }], ... },
  "processing_settings": { "exposure": 1.0, ... },
  "color_palette": { "black": { "r": 2, "g": 2, "b": 2 }, ... }
}
```

A pushed `config` is applied only from a server whose schedules all have
`manage_config` on (see `rotate_schedules`). It has no credential check,
so it can't change what is the owner's to decide. The device logs a
warning for each of these and applies the rest:

- `http_password`, so a server can't lock the owner out or quietly open the
  device;
- `wifi_ssid`, `wifi_password`, `ip_mode`, `static_ip`, `static_netmask`,
  `static_gateway`, `dns_server` and `ntp_server`, so it can't move the frame
  to another network, DNS server or clock source. Firmware up to v2.26.0
  refuses `ha_url` too;
- `bt_wake_gpio`, `bt_wake_mode` and `bt_wake_mac`, which are how a Bluetooth
  module is wired. Firmware up to v2.27.0 refuses `bt_wake_enabled` too.

A firmware that sends `X-Config-Format: 2` also refuses, with the rest
applied, a pushed `rotate_cron`, `rotate_interval`, `rotation_mode`,
`sd_rotation_mode`, `image_url`, `access_token`, `http_header_key`,
`http_header_value` or `save_downloaded_images` without `rotate_schedules`:
a server holding a config saved before the frame's update must take the
frame's schedules first, not push the old form over them.

---

## Error Responses

Which body an error carries depends on what failed, not only on which
endpoint was called, so pick the parser from the response's `Content-Type`
(JSON bodies are sent as `application/json`), never from the route alone.

Failures an endpoint diagnoses itself — a rejected config value, a failed
fetch, a certificate that could not be pinned, a reset that could not erase
NVS — come back on `/api/config`, `/api/rotate` and `/api/factory-reset` as:

```json
{
  "status": "error",
  "message": "Error description"
}
```

Request-level rejections — a body over the size limit, malformed JSON, a
missing multipart boundary, a request while the device is still initializing
— are answered with the message as plain text on every endpoint, those three
included. Image upload, delete and album operations report all their failures
as plain text, and `/api/format-storage` is mixed (its unsupported-storage
`400` is plain text, a failed format is JSON). The display endpoints
(`/api/display`, `/api/display-image`) report a panel refresh already in
progress as `503` with JSON of their own,
`{"status":"busy","message":"Display is currently updating, please wait"}`,
and other failures as plain text. While a firmware update is being installed,
every request that draws or stores a picture (those two, `/api/rotate`,
`/api/upload` and `/api/calibration/display`) gets the same `503`, with the
message `Installing a firmware update, try again in a minute`. The frame
restarts when the update is done.

The authentication gate (see [Authentication](#authentication)) answers before
any endpoint runs and uses a different shape:

```json
{
  "error": "authentication required"
}
```

Common HTTP status codes:
- `200 OK`: Success
- `400 Bad Request`: Invalid parameters
- `401 Unauthorized`: A device password is set and the request carried no valid credential (`WWW-Authenticate: Basic realm="ESP32 PhotoFrame"`)
- `404 Not Found`: Resource not found
- `429 Too Many Requests`: Too many wrong passwords from this client; `Retry-After` says how many seconds to wait
- `500 Internal Server Error`: Server error
- `502 Bad Gateway`: `POST /api/rotate` in URL mode could not fetch the image (the panel is left unchanged)
- `503 Service Unavailable`: Device busy (display updating, or installing a firmware update)
