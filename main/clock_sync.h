#ifndef CLOCK_SYNC_H
#define CLOCK_SYNC_H

#include <stdbool.h>

// Whether a scheduled or ROTATE wake should join WiFi to set the clock, even if
// nothing else needs the network: about once a day (wake_policy_clock_sync_due),
// counted from the last sync or failed try of such a wake
bool clock_sync_due(void);

// Before joining WiFi on such a wake: the sync runs once connected, and the next
// wake that needs one is a day away even if this one gets no answer
void clock_sync_begin(void);

// After any successful sync, with the corrected time
void clock_sync_done(void);

// Lets the next wake try again, for a time server the owner just changed
void clock_sync_forget_try(void);

#endif  // CLOCK_SYNC_H
