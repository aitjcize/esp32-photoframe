#pragma once

#include "setup_transfer.h"

typedef enum {
    SAVE_STA,
    SAVE_HOTSPOT,
    SAVE_INVALID,
    SAVE_CONNECTION_FAILED,
    SAVE_STORAGE_FAILED
} save_result_t;

typedef struct {
    bool (*provisioned)(void);
    void (*keep_alive)(void);
    char *(*info)(void);
    char *(*scan)(void);
    save_result_t (*save)(const char *form, const char **error);
} setup_actions_t;

// Both transports call this on the setup server task.
save_result_t setup_save(const setup_actions_t *actions, const char *form, const char **error);

// Open and seal return zero on failure. The caller owns the buffers.
size_t setup_process(const setup_actions_t *actions, setup_transfer_t *t, uint8_t *text,
                     size_t (*open_request)(const uint8_t *packet, size_t length, uint8_t *text),
                     size_t (*seal_reply)(const uint8_t *nonce, const char *reply));

// JSON and the companion app can represent only nonempty UTF-8 names.
bool setup_ssid_visible(const uint8_t *ssid);
