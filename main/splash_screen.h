#ifndef SPLASH_SCREEN_H
#define SPLASH_SCREEN_H

#include "esp_err.h"

// Display the OOBE splash screen with WiFi QR code.
//
// Loads the pre-rendered splash EPDGZ (gradient background, icon, app QR),
// generates a WiFi QR code for the device's unique hotspot SSID,
// composites the QR code onto the splash buffer, and displays the result.
esp_err_t splash_screen_display(void);

// Display the standalone hotspot's screen (#90): the same splash art, its
// WiFi QR joining with the hotspot's kept password. Draw it after
// wifi_provisioning_start_hotspot(), which settles the password.
esp_err_t splash_screen_display_hotspot(void);

// Display the setup-complete screen after first successful WiFi connection.
//
// Shows the device hostname as a QR code (http://hostname.local) and
// a prompt to use the companion app or web interface.
esp_err_t splash_screen_display_setup_complete(const char *hostname);

// Setup chose the standalone hotspot (#90): how to wake the frame and reach
// its hotspot from then on. No QR; the phone that set it up knows the hotspot.
esp_err_t splash_screen_display_hotspot_complete(void);

// Show that the Wi-Fi network keeps rejecting the saved password: the
// frame keeps it and tries again, and holding the wake key opens Wi-Fi setup
//
// @return ESP_OK on success
esp_err_t splash_screen_display_wifi_rejected(void);

#endif
