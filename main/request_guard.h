#pragma once

#include <stdbool.h>
#include <stddef.h>

// Who a request to the frame's HTTP API may come from, for a browser on the
// same network: the API has no password by default, so a web page must not
// be able to use it.
//
// DNS rebinding: a page on a domain the attacker controls resolves that
// domain to the frame's address, and the browser then treats the frame's
// replies as the page's own. Such a request names the attacker's domain in
// Host, so only names that can't be a public domain are accepted.
//
// Cross-site requests: a page elsewhere can POST to the frame without being
// able to read the reply. Browsers send Origin on those; other clients (the
// image server, Home Assistant, the app) send none.

// Whether a Host header names this frame in a way no public domain can.
//
// With no own_names, this is also the test for "a name on the local network",
// e.g. to tell a LAN Home Assistant from one reached across the internet.
//
// Accepted: an IPv4 or bracketed IPv6 address, a single-label name, a name
// under a private suffix (.local, .lan, .home, .internal, .home.arpa,
// .localdomain), or a name whose first label is one of own_names. Any port is
// ignored, and the comparison is case-insensitive.
//
// @param host       Host header value, e.g. "photoframe.local:80"
// @param own_names  The frame's own names (its mDNS and DHCP host names), so a
//                   router's DNS name such as "livingroom.fritz.box" works. Pass
//                   none while the device name is the default: everyone's
//                   default name is the same, so it would let a rebinding page
//                   use "photoframe.evil.example".
// @param own_count  Number of entries in own_names
bool request_guard_host_allowed(const char *host, const char *const *own_names, size_t own_count);

// Whether a Host header names a device on a tailnet (*.ts.net). Only Tailscale
// can point these anywhere, so a rebinding page can't use one. Not part of the
// test above: Tailscale Funnel serves such a name to the whole internet, so it
// doesn't make a Home Assistant a local one.
bool request_guard_tailnet_host(const char *host);

// Whether a state-changing request's Origin header allows it.
//
// @param origin  Origin header value, or NULL when the request had none
// @param host    Host header value, or NULL when the request had none
// @return true when there is no Origin (not a browser, or same-origin from an
//         older browser) or it names the same host and port as Host
bool request_guard_origin_allowed(const char *origin, const char *host);
