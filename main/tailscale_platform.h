#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "microlink.h"

bool tailscale_peer_up(microlink_t *client, uint32_t peer);
void tailscale_request_peer(microlink_t *client, uint32_t peer);

int64_t tailscale_now_ms(void);
void tailscale_wait(void);
bool tailscale_has_interface(uint32_t ip, bool require_link);
