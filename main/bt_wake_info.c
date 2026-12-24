#include "bt_wake_info.h"

void bt_wake_info_add(cJSON *info, bool enabled, bool on_connect, const char *mac, const char *name)
{
    if (!enabled) {
        return;
    }
    // Its presence tells that the frame can be woken
    cJSON *wake = cJSON_AddObjectToObject(info, "bt_wake");
    cJSON_AddStringToObject(wake, "mode", on_connect ? "link" : "pulse");
    // Left out rather than blank, so clients keep the address they know
    if (mac) {
        cJSON_AddStringToObject(wake, "mac", mac);
    }
    // iOS hides addresses from apps, so they look for the name
    if (name) {
        cJSON_AddStringToObject(wake, "name", name);
    }
}
