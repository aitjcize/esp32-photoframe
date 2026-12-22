import { test } from "./support/fixtures.js";
import { scheduledWake, wakeOptions } from "./support/scheduled-wake.js";

test.use(wakeOptions);

test(
  "scheduled HTTP wake with debug log on @device",
  scheduledWake({ secure: false, debug: true })
);
test(
  "three consecutive scheduled HTTPS wakes with debug log on @device",
  scheduledWake({ secure: true, debug: true, cycles: 3 })
);
