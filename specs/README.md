# TLA+ specs

Models of the parts of the firmware where the order of flash writes and resets
matters, checked with TLC: `make check-tla` (needs Java 11+; the script fetches a
pinned `tla2tools.jar` into `specs/.tools/`).

## ota/

- `OtaPolicy.tla`: the decisions of `main/ota_policy.c`. `OtaPolicyTable.tla`
  prints its answers into `host_tests/fixtures/ota_policy_table.txt`, and
  `host_tests/test_ota_policy_spec.cpp` checks the C against every row.
- `OtaChannel.tla` follows the two NVS writes in `ota_store_switch` and
  the OTA mutex in `ota_manager.c`. A channel switch or reboot may
  interrupt a queued install. Only an offer checked on the selected
  channel during this boot can start a download. Failed tags and hashes
  remain excluded from automatic installs independently.
- `OtaRollback.tla` checks the two rollback keys across resets during
  migration from older firmware, including a newer Dev failure in the
  legacy key and a release tag available on both channels.
- `OtaUpdate.tla`: updates, the trial of new firmware and rollback
  (`main/ota_manager.c`, `main/ota_trial.c`) with the bootloader's otadata,
  deep sleep, crashes and power loss between any two flash writes (an otadata
  sector's erase and write too). Each
  `OtaUpdate_*.cfg` is one scenario: bad releases crashing before or after
  `ota_manager_init`, a bootloader with or without rollback, how many power
  losses. Checked:
  - `NeverBricked`: the bootloader always has a whole image to boot
  - `NoAutoReinstallOfCrashed`: automatic updates skip a version that crashed
    on the frame
  - `EventuallyGood`: bad firmware never stays
- `OtaWake.tla`: a scheduled wake and the install it starts or lets run
  (`main/main.c`, `main/ota_manager.c`, `main/ota_wake.c`, `main/ota_attempt.c`): the wait before
  sleeping, its cancel, an install from the web UI or Home Assistant meanwhile,
  the restart into the new firmware and its `sleep_after` flag, power loss.
  Checked:
  - `NoSleepIntoNewFirmware`: the frame never deep-sleeps with the boot
    partition switched (the new image would wake on the old one's RTC memory)
  - `OnlyTheRestartSleeps`: only the restart into the install goes straight
    back to sleep, not a power-on after a power loss
  - `CutShortTriedSoon`: an automatic install that was cut short, whatever
    stopped it, is due again soon rather than a day later
  - `WakeEnds`: the wake ends

## wifi/

- `WifiSetup.tla`: Wi-Fi setup and the STA / hotspot modes as NVS holds them
  across restarts and power loss: first setup, `wifi.txt`, the wake-key hold,
  the web UI's mode switch and the credential change (`main/main.c`,
  `main/wifi_provisioning.c`, `main/wifi_store.c`,
  `config_manager_set_wifi_credentials`, `main/http_server.c`,
  `main/config_apply.c`). Each `WifiSetup_*.cfg` is a board with or without
  storage, or one with `wifi.txt` on its card. Checked:
  - `SetupJoinable`: the setup screen's QR joins the setup AP
  - `HotspotJoinable`: the owner's phone has the hotspot's password, or the
    panel shows it
  - `StaCredsEntered`: a station joins with a pair the owner gave, never one
    network with another's password
  - `WakeReleaseGate`: a Bluetooth assertion held across boot cannot clear
    Wi-Fi credentials. Release allows a new hold on STA and hotspot boots.
  - `HoldOpensSetup`: holding the wake key opens setup; one cut short leaves
    the frame as it was
- `WifiLink.tla`: the station link's reconnects (`main/wifi_manager.c`,
  `main/wifi_retry_policy.c`) as the event handler, the rejected-retry timer,
  `wifi_manager_connect` and `late_wifi_task` interleave, with the access
  points coming and going. Each `WifiLink_*.cfg` is a frame that stays awake, a
  scheduled wake, or a network change to one that works, rejects the password
  or isn't there. Checked:
  - `AwakeComesOnline`: a frame that stays awake comes back online once its
    network is up
  - `OnlineWorkRuns`: what waits for the network runs once it is up
  - `GaveUpOff`: a scheduled wake that gives up turns the radio off

## display/

- `CurrentImage.tla`: the `.current.*` files and the panel: what
  `/api/current_image` serves and what a hotspot session's restore
  (`display_manager_show_last`) draws, after uploads of each format
  (`display_received_image` in `main/http_server.c`, `main/display_flow.c`)
  interleaved with album rotation. `CurrentImage_sd.cfg` checks:
  - `ServesThePanel`: `/api/current_image` serves the panel's picture, or
    nothing
  - `RedrawsThePanel`: a restore draws the panel's picture, or nothing

  `CurrentImage_boot.cfg` cuts power mid-display and checks the boot cleanup
  (`display_flow_clean_at_boot`): it leaves no download, upload or original
  the link doesn't need (`NoLeftoversAfterBoot`), and removes nothing
  `/api/current_image` serves or a restore draws (`BootKeepsTheCurrentImage`).

  Two windows are known and accepted; the constants open them. Power lost in
  the milliseconds between a refresh and the link or file moves after it
  (`MaxLosses`), and a restore that reads the link while an upload is between
  publishing it and moving its file into place (`Restores`), can leave the
  preview, or the restore, one picture behind until the next display.

The models write NVS keys, and take locks, in the order the C does. A change to
that order, to what a boot decides or to when an install may start goes into
the spec in the same change.

To read a counterexample, run TLC on the failing config by hand:

```bash
cd specs/ota   # or specs/wifi, with its .cfg and .tla
java -cp ../.tools/tla2tools-*.jar tlc2.TLC -metadir ../.tools/states \
    -config OtaUpdate_fix_release.cfg OtaUpdate.tla
```

## rotation/

- `RotationStore.tla`: what NVS holds for the rotation schedules (#180), the
  pinned certificates and the image ETag (`main/config_manager.c`:
  `schedules_persist`, `pins_save_locked`, `config_manager_set_image_etag`, the
  boot in `config_manager_init` with `load_schedules`, `adopt_legacy_pin`,
  `drop_unused_pins` and `pins_reread_locked`,
  `config_manager_note_reset_boot`; a save in `main/config_apply.c`; the fetch
  in `main/utils.c`), with power lost between any two writes, `ca_pins`
  failing to read at a boot, and a rollback to firmware before schedules (its
  fetches, its moves to another self-signed server, its dropped pins) and the
  return from it. The config and fetch tasks' writes interleave. Checked:
  - `PinsKept`: every server a schedule uses and the owner trusts has its own
    certificate pinned once the firmware has finished writing
  - `NoWrong304`: a 304 only ever keeps the picture it was asked for

  `RotationStore_pins.cfg` lets `ca_pins` fail to read and to be stored (NVS
  full: the change is refused and the pins put back); `_etag` doesn't, with
  an operation more; `_deep` has two power losses. The older firmware's own
  writes are taken whole: a power loss in the middle of one leaves its
  settings half-changed for itself too, and the return can't tell that apart
  from a deliberate edit.

  The config sync with the image server, `config_last_updated` and which
  X-Config-Payload the frame applies (`config_apply_as_manager`: none after
  an edit since the fetch asked), is modelled in the server's repository:
  `specs/sync/ConfigSync.tla`.

