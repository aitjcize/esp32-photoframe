#include "setup_commands.h"

#include <stdlib.h>
#include <string.h>

save_result_t setup_save(const setup_actions_t *actions, const char *form, const char **error)
{
    // A second client can still reach setup while the frame waits to reboot.
    if (actions->provisioned()) {
        *error = "Setup already complete";
        return SAVE_INVALID;
    }
    return actions->save(form, error);
}

static char *dispatch(const setup_actions_t *actions, const char *command)
{
    if (actions->provisioned()) {
        return NULL;
    }
    actions->keep_alive();
    if (strcmp(command, "info") == 0) {
        return actions->info();
    }
    if (strcmp(command, "scan") == 0) {
        return actions->scan();
    }
    if (strncmp(command, "save:", 5) == 0) {
        const char *error;
        save_result_t result = setup_save(actions, command + 5, &error);
        return strdup(result == SAVE_STA || result == SAVE_HOTSPOT ? "ok" : "failed");
    }
    return NULL;
}

size_t setup_process(const setup_actions_t *actions, setup_transfer_t *t, uint8_t *text,
                     size_t (*open_request)(const uint8_t *packet, size_t length, uint8_t *text),
                     size_t (*seal_reply)(const uint8_t *nonce, const char *reply))
{
    size_t size = open_request(t->request, t->length, text);
    char *answer = NULL;
    if (size && size <= SETUP_TEXT_MAX && !memchr(text, 0, size)) {
        text[size] = 0;
        answer = dispatch(actions, (const char *) text);
    }
    memset(text, 0, SETUP_TEXT_MAX + 1);
    if (!answer) {
        return 0;
    }
    t->request[0] |= 0x80;
    size_t length = seal_reply(t->request, answer);
    free(answer);
    return length;
}

bool setup_ssid_visible(const uint8_t *ssid)
{
    if (!*ssid) {
        return false;
    }
    // Reject overlong encodings, surrogate code points and values above U+10FFFF.
    while (*ssid) {
        uint8_t lead = *ssid++;
        if (lead < 0x80) {
            continue;
        }
        if (lead < 0xc2 || lead > 0xf4 || (lead == 0xe0 && *ssid < 0xa0) ||
            (lead == 0xed && *ssid >= 0xa0) || (lead == 0xf0 && *ssid < 0x90) ||
            (lead == 0xf4 && *ssid >= 0x90)) {
            return false;
        }
        int trailing = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        while (trailing--) {
            if ((*ssid++ & 0xc0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}
