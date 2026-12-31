#pragma once

#include <stdbool.h>
#include <stddef.h>

// The unattended check for new firmware, and the install that may follow, as one
// try kept in NVS. It is written down before it starts, so whatever cuts it short
// (sleep, a lost network, no memory, a crash) leaves it due again soon, not a
// day later. The caller has reserved the update state: one try at a time.

// Count a try, due again after ota_retry_delay_sec() unless it is concluded
void ota_attempt_begin(void);

// The try ended with nothing left to do: up to date, or installed. The next one is
// in a day.
void ota_attempt_conclude(void);

// Not now, and trying again soon won't help (a low battery): in a day, keeping
// the reason
void ota_attempt_put_off(const char *reason);

// The try failed: due again as ota_attempt_begin() left it, keeping the reason.
// Does nothing without one, such as when an install the user asked for fails.
void ota_attempt_failed(const char *reason);

// Forget earlier tries: the owner changed the channel or turned updates on. Leaves
// when the next is due.
void ota_attempt_reset(void);

// Why the last try didn't end well, false if it did or one is open
bool ota_attempt_last_error(char *buf, size_t len);
