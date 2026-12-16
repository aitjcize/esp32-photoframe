# Agent instructions

## Tests come with every change

- Every change to code adds or updates tests in the same change, whenever the code can be tested at all. A bug fix comes with a test that fails without the fix; new or changed behavior comes with tests that pin it down.
- If the code can't run in a test as written (it needs hardware, the network or a platform SDK), move the logic that decides things into a function that can (plain inputs, injected dependencies) and test that.
- Tests never call real third-party services; use fakes and local test servers.
- Run the tests below, and the format check, before committing.

## TLA+ models stay in sync with the code

- `specs/` models the firmware logic where the order of flash writes and resets matters (`specs/README.md`): today the OTA update, trial and rollback (`main/ota_manager.c`, `main/ota_trial.c`, `main/ota_policy.c`, `main/ota_wake.c`), and Wi-Fi setup with the STA / hotspot modes (`main/wifi_store.c`, `config_manager_set_wifi_credentials`, the setup and hotspot paths in `main/main.c`, `main/wifi_provisioning.c` and the mode switch in `main/http_server.c`), the station link's reconnects (`main/wifi_manager.c`, `main/wifi_retry_policy.c`), and the current-image files (`main/display_flow.c`, `display_received_image` in `main/http_server.c`, the link in `main/display_manager.c`).
- A change to that logic updates the model in the same change: the order of NVS and partition writes, what a boot decides, when an install may start. A change to `ota_policy.c`'s decisions updates `specs/ota/OtaPolicy.tla` and regenerates the table (`scripts/check_tla.sh --write-table`).
- Run `make check-tla` before committing such a change; CI runs it too.

## Commands

- `make test-host`: firmware host tests (gtest, in `host_tests/`; no ESP-IDF needed). Pure logic lives in ESP-IDF-free files such as `main/ota_policy.c` so it can be tested here; `make coverage-host` reports coverage.
- `make test-webapp`: the web UI unit tests (vitest).
- `cd webapp && npm run test:e2e`: Playwright against the mock frame. Against a real frame: `E2E_MODE=device FRAME_HOST=<ip> npm run test:e2e`; the destructive tests (factory reset, format storage) run only with `E2E_DESTRUCTIVE=1`.
- `make test-process-cli`: the process-cli tests.
- `make format-check`: CI uses clang-format 18.1.8.
- `make check-tla`: TLC over `specs/` (needs Java), and the table `host_tests/test_ota_policy_spec.cpp` reads.
