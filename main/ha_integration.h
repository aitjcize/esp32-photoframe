#ifndef HA_INTEGRATION_H
#define HA_INTEGRATION_H

#include <stdbool.h>

#include "esp_err.h"
#include "ota_policy.h"

// Check if Home Assistant URL is configured
//
// @return true if HA URL is configured, false otherwise
bool ha_is_configured(void);

// Notify Home Assistant that device is online (triggers HA to poll all data via REST API)
//
// The response may carry a rotation decision computed by the HA integration,
// and a firmware install someone queued in HA while the frame was asleep.
//
// @param out_should_rotate If non-NULL, set to whether this wake should rotate
//        the image (defaults to true; set to false when HA vetoes the rotation).
//        Only meaningful when the call returns ESP_OK.
// @param request The install HA queued, with zero generation for none.
// @return ESP_OK on success, ESP_FAIL / esp_err_t on error
esp_err_t ha_notify_online(bool *out_should_rotate, ota_request_t *request);

// Decode the online reply against the channel sent with the notification.
// The rotation veto applies even when an install targets a different channel.
ota_request_t ha_parse_reply(const char *body, size_t length, ota_channel_t channel, bool *rotate);

// Notify Home Assistant that device is going offline (entering deep sleep)
//
// @return ESP_OK on success, ESP_FAIL on error
esp_err_t ha_notify_offline(void);

// Notify Home Assistant that device has new data available (e.g., after OTA check)
//
// @return ESP_OK on success, ESP_FAIL on error
esp_err_t ha_notify_update(void);

// Tell Home Assistant the KEY button was held (its KEY event entity fires)
//
// @return ESP_OK once HA accepted it, ESP_ERR_INVALID_STATE when HA isn't
//         configured, another error when it couldn't be reached
esp_err_t ha_notify_key_long_press(void);

#endif
