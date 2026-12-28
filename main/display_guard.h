#pragma once

#include "board_hal.h"
#include "display_manager.h"
#include "splash_screen.h"

static inline void display_prepare_for_sleep(void (*arm_wake_sources)(void), void (*teardown)(void))
{
    // Finish any refresh before computing the relative wake delay.
#if defined(BOARD_HAL_COMPANION_POWER) || defined(BOARD_HAL_SLEEP_NEEDS_DISPLAY_LOCK)
    // Keep the lock until sleep. An early wake may have no display mutex yet.
    while (display_manager_lock() == ESP_ERR_TIMEOUT) {
    }
#endif
    arm_wake_sources();
    teardown();
}

// A NULL hostname selects the first-boot Wi-Fi QR instead of the frame URL.
static inline esp_err_t display_setup_qr(const char *hostname)
{
    esp_err_t err = display_manager_lock();
    if (err != ESP_OK)
        return err;
    err = hostname ? splash_screen_display_setup_complete(hostname) : splash_screen_display();
    display_manager_unlock();
    return err;
}
