#pragma once

#include <stdbool.h>

// Whether a config key is the owner's alone to set: one the image server's
// push (X-Config-Payload) must not change. Moving the frame to another
// network, DNS server, clock source or Home Assistant is made on the frame
// itself, not by whatever server the image URL names.
// Compared case-insensitively, as cJSON_GetObjectItem() looks keys up.
bool remote_config_key_is_owner_only(const char *key);
