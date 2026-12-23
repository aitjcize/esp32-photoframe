#include "bt_wake_info.h"

void bt_wake_info_add(cJSON *info, bool enabled, bool on_connect, const char *mac)
{
    if (!enabled) {
        return;
    }
    // Its presence tells that the frame can be woken
    cJSON *wake = cJSON_AddObjectToObject(info, "bt_wake");
    cJSON_AddStringToObject(wake, "mode", on_connect ? "link" : "pulse");
    cJSON_AddStringToObject(wake, "mac", mac);
}
