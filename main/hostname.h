#pragma once

#include <stddef.h>

// Host names derived from the device name, kept free of ESP-IDF so they are
// host-tested.

// Sanitize device name to create a valid mDNS hostname
// Converts to lowercase, replaces spaces and special chars with hyphens
// Example: "Living Room PhotoFrame" -> "living-room-photoframe"
// hostname buffer must be at least max_len bytes
void sanitize_hostname(const char *device_name, char *hostname, size_t max_len);

// Sanitize device name to create a DHCP hostname (shown in router device lists)
// Preserves case, drops spaces and special chars (CamelCase)
// Example: "Living Room PhotoFrame" -> "LivingRoomPhotoFrame"
// hostname buffer must be at least max_len bytes
void sanitize_dhcp_hostname(const char *device_name, char *hostname, size_t max_len);

// The frame's own names for the request guard (request_guard_host_allowed):
// its mDNS and DHCP names, each into a buffer of `size` bytes. Returns how
// many apply: 2, or 0 while the frame has the default name every frame
// shares (default_name, the firmware's DEFAULT_DEVICE_NAME).
size_t hostname_own_names(const char *device_name, const char *default_name, char *mdns_name,
                          char *dhcp_name, size_t size);
