#pragma once

#include "esp_system.h"

// A short stable name for why the chip last reset, as /api/system-info
// reports it and the boot log prints it: "deepsleep" on a scheduled wake,
// "panic" after a crash (with last_crash then holding the details), "unknown"
// for a reason this build doesn't name.
const char *reset_reason_name(esp_reset_reason_t reason);
