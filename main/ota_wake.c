#include "ota_wake.h"

ota_wake_step_t ota_wake_wait_step(bool install_running, bool finishing, bool out_of_time)
{
    if (!install_running) {
        return OTA_WAKE_DONE;
    }
    if (!out_of_time) {
        return OTA_WAKE_WAIT;
    }
    return finishing ? OTA_WAKE_WAIT_FINISH : OTA_WAKE_CANCEL;
}

bool ota_wake_admits(bool is_check, bool installs_closed)
{
    return is_check || !installs_closed;
}

bool ota_wake_sleeps_after(bool flag, bool software_restart)
{
    return flag && software_restart;
}
