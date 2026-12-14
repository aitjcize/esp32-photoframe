# TLA+ specs

Models of the parts of the firmware where the order of flash writes and resets
matters, checked with TLC: `make check-tla` (needs Java 11+; the script fetches a
pinned `tla2tools.jar` into `specs/.tools/`).

## ota/

- `OtaPolicy.tla`: the decisions of `main/ota_policy.c`. `OtaPolicyTable.tla`
  prints its answers into `host_tests/fixtures/ota_policy_table.txt`, and
  `host_tests/test_ota_policy_spec.cpp` checks the C against every row.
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

The model writes NVS keys in the order the C does. A change to that order, to
what a boot decides or to when an install may start goes into the spec in the
same change.

To read a counterexample, run TLC on the failing config by hand:

```bash
cd specs/ota
java -cp ../.tools/tla2tools-*.jar tlc2.TLC -config OtaUpdate_fix_release.cfg OtaUpdate.tla
```
