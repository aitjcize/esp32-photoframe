#include <strings.h>

#include "esp_http_client.h"
#include "lwip/api.h"
#include "lwip/inet.h"
#include "lwip/ip_addr.h"
#include "sdkconfig.h"
#include "tailscale.h"

void tailscale_redirect_event(tailscale_redirect_t *redirect, esp_http_client_event_t *event)
{
    if (!tailscale_manage_redirects()) {
        return;
    }
    if (event->event_id == HTTP_EVENT_HEADERS_SENT) {
        redirect->seen = redirect->allowed = false;
    } else if (event->event_id == HTTP_EVENT_ON_HEADER && event->header_key &&
               event->header_value && !strcasecmp(event->header_key, "Location")) {
        tailscale_location(redirect, event->header_value);
    } else if (event->event_id == HTTP_EVENT_REDIRECT && redirect->allowed) {
        esp_http_client_set_redirection(event->client);
    }
}

#if FRAME_TAILSCALE
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netif.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "microlink_internal.h"
#include "tailscale_platform.h"

// ESP-IDF would take wg0's WireGuard device for an esp_netif and crash
#if !LWIP_ESP_NETIF_DATA
#error "Tailscale needs CONFIG_ESP_NETIF_BRIDGE_EN (rebuild with --fullclean)"
#endif

#ifndef CONFIG_LWIP_HOOK_NETCONN_EXT_RESOLVE_CUSTOM
#error "Tailscale names need CONFIG_LWIP_HOOK_NETCONN_EXT_RESOLVE_CUSTOM (rebuild with --fullclean)"
#endif

// Mirror MicroLink 2.3.0's ml_tcp.c without opening a second TCP connection.
// Only the WG manager task may initiate the handshake.
bool tailscale_peer_up(microlink_t *client, uint32_t peer)
{
    return ml_wg_mgr_peer_is_up(client, peer);
}

void tailscale_request_peer(microlink_t *client, uint32_t peer)
{
    ml_wg_mgr_post_request(client, ML_PEER_REQ_HANDSHAKE, peer);
}

int64_t tailscale_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

void tailscale_wait(void)
{
    vTaskDelay(pdMS_TO_TICKS(100));
}

// MicroLink 2.3.0 creates wg0 before the control plane assigns the real IP.
static struct ifreq wg = {.ifr_name = "wg0"};

typedef struct {
    uint32_t ip;
    bool require_link;
    bool found;
} interface_check_t;

static void check_interface(void *arg)
{
    interface_check_t *check = arg;
    struct netif *iface = netif_find(wg.ifr_name);
    // With no active peers, wg0 keeps its assigned address but drops link-up.
    check->found = iface && netif_is_up(iface) &&
                   (!check->require_link || netif_is_link_up(iface)) &&
                   ntohl(ip4_addr_get_u32(netif_ip4_addr(iface))) == check->ip;
}

bool tailscale_has_interface(uint32_t ip, bool require_link)
{
    interface_check_t check = {.ip = ip, .require_link = require_link};
    return tcpip_callback_wait(check_interface, &check) == ERR_OK && check.found;
}

struct ifreq *tailscale_interface(frame_route_t route)
{
    return route == ROUTE_TAILSCALE ? &wg : NULL;
}

#else
struct ifreq *tailscale_interface(frame_route_t route)
{
    return NULL;
}
#endif

#ifdef CONFIG_LWIP_HOOK_NETCONN_EXT_RESOLVE_CUSTOM
// lwIP asks this before DNS
int lwip_hook_netconn_external_resolve(const char *name, ip_addr_t *addr, u8_t addrtype, err_t *err)
{
    uint32_t ip;
    if (!tailscale_resolve(name, &ip)) {
        return 0;
    }
    // A device is briefly missing while the client updates it
    for (int i = 0; !ip && i < 3; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
        tailscale_resolve(name, &ip);
    }
    *err = ip && addrtype != NETCONN_DNS_IPV6 ? ERR_OK : ERR_VAL;
    if (*err == ERR_OK) {
        ip_addr_set_ip4_u32(addr, htonl(ip));
    }
    return 1;
}
#endif
