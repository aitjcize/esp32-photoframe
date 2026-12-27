#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Tells the status update URL (status_url) when the frame
// is up and when it goes to sleep, with its firmware version and battery
// level. Any server can take the reports. One a rotation schedule fetches from
// gets that schedule's login with them, any other gets none.

esp_err_t status_report_init(void);

// Whether an image request to `url` got an answer, to not wait again for a
// server that is away
void status_report_fetched(const char *url, bool answered);

// Whether there is a URL to report to
bool status_report_wanted(void);

// From here on the frame is up for its owner, not for a rotation, whose image
// request tells an image server as much
void status_report_awake(void);

// Called every second: once awake, reports the frame online, and again every
// few minutes, so that the server notices one that lost its power. May block
// for the request.
void status_report_tick(void);

// Before deep sleep. Nothing is sent after it.
void status_report_offline(void);

// Whether the server is reached over Tailscale; if so, waits for the
// connection (tailscale_start comes first)
bool status_report_needs_tailscale(void);
void status_report_wait_tailscale(void);
