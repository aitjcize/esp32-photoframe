import { test } from "./support/fixtures.js";
import { scheduledWake, wakeOptions } from "./support/scheduled-wake.js";

test.use(wakeOptions);

test(
  "scheduled HTTP wake with debug log off @device",
  scheduledWake({ secure: false, debug: false })
);
test(
  "scheduled HTTPS wake with debug log on @device",
  scheduledWake({ secure: true, debug: true })
);
