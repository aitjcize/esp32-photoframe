set(SOURCES
    "album_manager.c"
    "bt_wake_info.c"
    "cert_pin.c"
    "color_palette.c"
    "config_apply.c"
    "config_manager.c"
    "crash_log.c"
    "crash_record.c"
    "debug_log.c"
    "display_flow.c"
    "display_type.c"
    "display_manager.c"
    "dns_reply.c"
    "dns_server.c"
    "frame_stream.c"
    "ha_integration.c"
    "ha_response.c"
    "heap_log.c"
    "heap_report.c"
    "heap_watch.c"
    "hostname.c"
    "http_server.c"
    "image_pick.c"
    "image_processor.c"
    "image_routes.c"
    "jpeg_header.c"
    "main.c"
    "mdns_service.c"
    "network_backoff.c"
    "notify_post.c"
    "ota_attempt.c"
    "ota_policy.c"
    "ota_store.c"
    "ota_trial.c"
    "ota_wake.c"
    "ota_manager.c"
    "panel_hint.c"
    "panel_hint_format.c"
    "panel_store.c"
    "periodic_tasks.c"
    "png_decoder.c"
    "power_manager.c"
    "processing_settings.c"
    "rtc_clock.c"
    "sleep_record.c"
    "splash_screen.c"
    "storage.c"
    "cron.c"
    "rotation_source.c"
    "pin_store.c"
    "tailscale.c"
    "tailscale_platform.c"
    "utils.c"
    "http_auth.c"
    "http_upload.c"
    "request_guard.c"
    "album_name.c"
    "download_name.c"
    "download_sink.c"
    "shown_history.c"
    "random_rotation.c"
    "remote_config.c"
    "server_request.c"
    "status_report.c"
    "reset_reason.c"
    "tls_error.c"
    "url_util.c"
    "version.c"
    "wake_policy.c"
    "clock_sync.c"
    "wake_scheduler_companion.c"
    "wake_scheduler_rtc.c"
    "wifi_qr.c"
    "wifi_manager.c"
    "wifi_mode.c"
    "wifi_store.c"
    "wifi_provisioning.c"
    "setup_ble.c"
    "setup_commands.c"
    "setup_transfer.c"
    "wifi_retry_policy.c"
)

set(INCLUDE_DIRS ".")

set(PRIV_REQUIRES
    bt
    app_update
    board_hal
    espressif__qrcode
    epaper
    epaper_src
    esp_app_format
    esp_driver_gpio
    esp_event
    esp_http_client
    esp_http_server
    esp_https_ota
    esp-tls
    esp_netif
    esp_timer
    esp_wifi
    espressif__cjson
    espressif__esp_jpeg
    espressif__libpng
    espressif__zlib
    espressif__mdns
    fatfs
    mbedtls
    memfs
    nvs_flash
    sdcard
    espcoredump
)

idf_component_register(
    SRCS ${SOURCES}
    INCLUDE_DIRS "."
    REQUIRES ""
    PRIV_REQUIRES ${PRIV_REQUIRES} 
    EMBED_FILES "webapp/index.html.gz" "webapp/icon.svg.gz" "webapp/assets/index.css.gz" "webapp/assets/index.js.gz" "webapp/assets/index2.js.gz" "webapp/assets/exif-reader.js.gz" "webapp/assets/browser.js.gz" "webapp/assets/__vite-browser-external.js.gz" "resources/measurement_sample.jpg"
)

# Embed splash screen EPDGZ files (generated at build time by generate_splash.py)
target_add_binary_data(${COMPONENT_LIB} "splash_data/splash.epdgz" BINARY)
target_add_binary_data(${COMPONENT_LIB} "splash_data/setup_complete.epdgz" BINARY)
target_add_binary_data(${COMPONENT_LIB} "splash_data/wifi_rejected.epdgz" BINARY)
target_add_binary_data(${COMPONENT_LIB} "splash_data/hotspot_complete.epdgz" BINARY)

# The pin and config paths run on 8 KB task stacks: no large locals there
set_source_files_properties(config_manager.c config_apply.c pin_store.c
    PROPERTIES COMPILE_OPTIONS "-Werror=frame-larger-than=2048")
