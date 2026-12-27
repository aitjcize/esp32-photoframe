# Agent instructions

## Tests come with every change

- Every change to code adds or updates tests in the same change, whenever the code can be tested at all. A bug fix comes with a test that fails without the fix; new or changed behavior comes with tests that pin it down.
- If the code can't run in a test as written (it needs hardware, the network or a platform SDK), move the logic that decides things into a function that can (plain inputs, injected dependencies) and test that.
- Tests never call real third-party services; use fakes and local test servers.
- Run the tests below, and the format check, before committing.

## Keep settings and NVS keys in the same order

- Insert each setting in its group and keep the same relative order within each group wherever it appears. Follow the NVS section of `main/config.h` for the order.
  1. General
  2. Network (Wi-Fi, IP, DNS, then NTP)
  3. Device API password
  4. Tailscale
  5. Home Assistant, then the status update URL
  6. Auto Rotate
  7. Auto Rotate - storage
  8. Auto Rotate - URL
  9. Power (deep sleep, Bluetooth wake, then low battery)
  10. AI API Keys
  11. Firmware updates (channel, then automatic updates)
  12. Debugging
  13. Config sync
- This is the order of the web UI's settings tabs, with groups 2 to 5 in its Network tab. Move a group in both. `main/config_apply.c` has one exception: it stores the addresses before it joins a Wi-Fi network, which uses them.
- Check sizes, defaults and NVS key definitions in `main/config.h`, accessor declarations in `main/config_manager.h`, and static variables, initialization loads and accessor definitions in `main/config_manager.c`. For settings exposed through `/api/config`, match that order in `main/config_apply.c` and the GET handler in `main/http_server.c`.
- Preserve existing NVS namespaces, key names, value types and the write order needed for recovery after power loss. Keep internal state such as cached OTA offers, trial records and rollback markers in the owning module.
- For example, `ota/dev_channel` and `photoframe/auto_update` belong together under Firmware updates. Change the channel through `ota_set_channel()` so OTA clears the destination's cached offer under the same lock before switching. Keep channel changes out of generic config writes.

## System info or config

- `GET /api/system-info` is what the frame is and how to reach it: read-only facts and current state, such as the board, panel, version, storage, supported features and how to wake it. Clients read these here, on every board.
- `/api/config` is what the owner chooses: writable settings kept in NVS. Everything it reports can be changed there, except read-only fields that only help show or edit a setting, such as `bt_wake_pins`.
- Ask who decides the value. If the hardware or firmware does, it is system info, even if only some boards have it. If the owner does, it is config, and only on boards where it can be changed.
- When clients act on the result of a setting, report the result in system-info too and have them read it there. For example, an owner sets `bt_wake_mode` in config for a module they wired, but clients wake every frame from system-info's `bt_wake`.
- Follow the fields already there: snake_case names, one nested object for several related facts (`bt_wake`, `last_crash`), flat keys with a shared prefix for settings (`bt_wake_*`). Leave out what doesn't apply to the board rather than sending a placeholder, and say in the docs what an absent field means.
- What a board can do comes from its `board_*.h` through a define named for that ability, not from its name or an unrelated define.
- A new or changed field updates `docs/API.md` and its tests in the same change. Check the clients that read it: the web UI and its mock frame (`webapp/e2e/mock-frame/`), the app, the server and the Home Assistant integration. Keep the released meaning of a field, since clients and frames are updated separately.
- For a new setting, also decide whether an image server may change it (`main/remote_config.c` lists the owner-only ones) and whether it belongs in a settings export to another frame. Never return a password.

## TLA+ models stay in sync with the code

- `specs/` models the firmware logic where the order of flash writes and resets matters (`specs/README.md`): today the OTA update, trial and rollback (`main/ota_manager.c`, `main/ota_trial.c`, `main/ota_policy.c`, `main/ota_wake.c`), and Wi-Fi setup with the STA / hotspot modes (`main/wifi_store.c`, `config_manager_set_wifi_credentials`, the setup and hotspot paths in `main/main.c`, `main/wifi_provisioning.c` and the mode switch in `main/http_server.c`), the station link's reconnects (`main/wifi_manager.c`, `main/wifi_retry_policy.c`), the current-image files (`main/display_flow.c`, `display_received_image` in `main/http_server.c`, the link in `main/display_manager.c`), and the rotation schedules, pinned certificates and image ETag in NVS with their copies for older firmware (`main/config_manager.c`, the save in `main/config_apply.c`, the fetch in `main/utils.c`).
- A change to that logic updates the model in the same change: the order of NVS and partition writes, what a boot decides, when an install may start. A change to `ota_policy.c`'s decisions updates `specs/ota/OtaPolicy.tla` and regenerates the table (`scripts/check_tla.sh --write-table`).
- Run `make check-tla` before committing such a change; CI runs it too.

## Test on a real frame before a firmware release

- Build the release candidate for the reTerminal E1002 (`./build.py --board seeedstudio_reterminal_e1002 --fullclean`: without `--fullclean` a build directory left by another board keeps that board's sdkconfig), flash it, and run the device suite on the E1002 (`reterminal-photoframe.local`). Back up NVS before testing and restore it afterward. See [device prerequisites](webapp/e2e/README.md#before-a-firmware-release).
- Run `cd webapp && FRAME_HOST=<ip> FRAME_SERIAL=<its USB serial port> FRAME_WIFI_FILE=<private test WiFi JSON path> npm run test:e2e:release` without filters. Require the suite to pass before tagging, including BLE provisioning with verified NVS restoration, one scheduled HTTP wake with logging off and one HTTPS wake with logging on (#186).
- For changes to Wi-Fi, memory, TLS, scheduling or logging, also run `FRAME_HOST=<ip> FRAME_SERIAL=<its USB serial port> npm run test:e2e:wake-extra` from `webapp`. This adds HTTP with logging and three consecutive HTTPS wakes. Keep them out of routine release runs.
- A change to a panel driver is also tested on a board with that driver when one is at hand.
- A change to waking over Bluetooth (the companion driver, the radio's name, `bt_wake`, or how a companion-powered frame sleeps and starts) is also tested on a Bloomin8 Gen 2: `E2E_BLE_WAKE=1 FRAME_HOST=<ip> npm run test:e2e:device -- e2e/ble-wake.spec.js` from `webapp`. Other releases don't need it.
- A test driven by hand on a frame becomes a device test (`webapp/e2e/`, tagged `@device`).
- Afterwards put the frame back on the firmware it ran and a picture of its own: the firmware install test does it, alone (the other `@destructive` tests factory-reset and format): `E2E_DESTRUCTIVE=1 FIRMWARE_BIN=<the release's .bin> FIRMWARE_VERSION=<its version> npm run test:e2e -- -g "installs a firmware file"`.

## Commands

- `make test-host`: firmware host tests (gtest, in `host_tests/`; no ESP-IDF needed). Pure logic lives in ESP-IDF-free files such as `main/ota_policy.c` so it can be tested here; `make coverage-host` reports coverage.
- `make test-webapp`: the web UI unit tests (vitest).
- `cd webapp && npm run test:e2e`: Playwright against the mock frame. Against a real frame: `E2E_MODE=device FRAME_HOST=<ip> npm run test:e2e`; the destructive tests (factory reset, format storage) run only with `E2E_DESTRUCTIVE=1`.
- `make test-process-cli`: the process-cli tests.
- `make format-check`: CI uses clang-format 18.1.8.
- `make check-tla`: TLC over `specs/` (needs Java), and the table `host_tests/test_ota_policy_spec.cpp` reads.
