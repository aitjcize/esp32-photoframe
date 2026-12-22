#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "ha_integration.h"

ota_request_t ha_parse_reply(const char *body, size_t length, ota_channel_t channel, bool *rotate)
{
    ota_request_t request = {0};
    if (strlen(body) != length) {
        return request;
    }
    // cJSON decodes malformed hex escapes as NUL, truncating keys and versions.
    // Replace them only to recover the rotation decision, never an install.
    bool invalid_target = false;
    char *copy = NULL;
    if (strstr(body, "\\u")) {
        copy = strdup(body);
        if (!copy) {
            return request;
        }
        for (char *p = copy; *p; p++) {
            if (*p != '\\' || !p[1] || *++p != 'u') {
                continue;
            }
            if (copy + length - p < 5) {
                free(copy);
                return request;
            }
            if (!strncmp(p + 1, "0000", 4) || strspn(p + 1, "0123456789abcdefABCDEF") < 4) {
                memcpy(p + 1, "fffd", 4);
                invalid_target = true;
            }
            p += 4;
        }
    }
    cJSON *json = cJSON_ParseWithOpts(copy ? copy : body, NULL, true);
    free(copy);
    const cJSON *decision = cJSON_GetObjectItem(json, "rotate");
    if (rotate && cJSON_IsBool(decision)) {
        *rotate = cJSON_IsTrue(decision);
    }
    if (invalid_target) {
        cJSON_Delete(json);
        return request;
    }
    const cJSON *install = cJSON_GetObjectItem(json, "install_update");
    const cJSON *source = cJSON_GetObjectItem(json, "install_channel");
    const cJSON *version = cJSON_GetObjectItem(json, "install_version");
    // Never interpret ambiguous or incomplete targets as a legacy install.
    const cJSON *item;
    cJSON_ArrayForEach(item, json)
    {
        if (item->string && ((item != install && !strcasecmp(item->string, "install_update")) ||
                             (item != source && !strcasecmp(item->string, "install_channel")) ||
                             (item != version && !strcasecmp(item->string, "install_version")))) {
            cJSON_Delete(json);
            return request;
        }
    }
    if (channel.name && cJSON_IsTrue(install)) {
        if (!source && !version) {
            request.channel = channel;
        } else if (cJSON_IsString(source) && !strcmp(source->valuestring, channel.name) &&
                   cJSON_IsString(version) && version->valuestring[0] &&
                   strlen(version->valuestring) < sizeof(request.version)) {
            request.channel = channel;
            strcpy(request.version, version->valuestring);
        }
    }
    cJSON_Delete(json);
    return request;
}
