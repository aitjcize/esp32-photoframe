import { test } from "./support/fixtures.js";
import {
  scheduledWake,
  storageWakeClock,
  storageWakeReport,
  wakeOptions,
} from "./support/scheduled-wake.js";

test.use(wakeOptions);

test(
  "scheduled HTTP wake with debug log on @device",
  scheduledWake({ secure: false, debug: true })
);
test(
  "three consecutive scheduled HTTPS wakes with debug log on @device",
  scheduledWake({ secure: true, debug: true, cycles: 3 })
);
test("a wake from storage reports to the status update URL @device", storageWakeReport);
test("wakes from storage join WiFi once a day for the clock @device", storageWakeClock);
