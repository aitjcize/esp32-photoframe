#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "board_hal.h"
#include "config_manager.h"

#if defined(CONFIG_IDF_TARGET_ESP32S3) || defined(BOARD_HAL_TAILSCALE) || defined(TEST_TAILSCALE)
#define FRAME_TAILSCALE 1
#else
#define FRAME_TAILSCALE 0
#endif

typedef enum { ROUTE_NORMAL, ROUTE_TAILSCALE, ROUTE_UNAVAILABLE } frame_route_t;

// Called before the HTTP server starts. Only a station with an IP starts the tunnel.
void tailscale_boot(void);
void tailscale_prepare(void);
void tailscale_start(bool scheduled);
bool tailscale_wake_needed(bool wifi_connected, rotation_mode_t mode, time_t wake_time,
                           bool ha_configured);
bool tailscale_needed(const char *url);
frame_route_t tailscale_route(const char *url);
// Only online notifications can wait for a session. Updates and sleep are best effort.
frame_route_t tailscale_notify_route(const char *url, const char *state);
struct ifreq *tailscale_interface(frame_route_t route);
// Looks up a device's full tailnet name (*.ts.net). False leaves the name to
// DNS. True with *ip 0 means no such device, and DNS must not be asked. The
// address is in host byte order.
bool tailscale_resolve(const char *name, uint32_t *ip);

// After opt-in, a redirect must never move a request across tunnel boundaries.
typedef struct {
    frame_route_t source;
    bool seen;
    bool allowed;
} tailscale_redirect_t;
bool tailscale_manage_redirects(void);
void tailscale_location(tailscale_redirect_t *redirect, const char *location);
struct esp_http_client_event;
void tailscale_redirect_event(tailscale_redirect_t *redirect, struct esp_http_client_event *event);

typedef struct {
    const char *state;
    bool can_forget;
    char ip[16];
    char login_url[256];
} tailscale_status_t;

tailscale_status_t tailscale_status(void);
esp_err_t tailscale_change(const char *action);
