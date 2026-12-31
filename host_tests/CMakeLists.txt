cmake_minimum_required(VERSION 3.14)
project(esp32_photoframe_tests)

# Set C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Fetch Google Test
include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.14.0
)
# For Windows: Prevent overriding the parent project's compiler/linker settings
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# cJSON as the firmware links it (the espressif__cjson managed component is
# the same upstream project, at this version). managed_components/ is not in
# the repository, so the host build fetches the source; SOURCE_SUBDIR points
# at a directory that doesn't exist so only the sources are populated, and
# cJSON.c is built into a library here.
FetchContent_Declare(
  cjson
  GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git
  GIT_TAG v1.7.19
  SOURCE_SUBDIR cmake-not-used
)
FetchContent_MakeAvailable(cjson)
add_library(cjson STATIC ${cjson_SOURCE_DIR}/cJSON.c)
target_include_directories(cjson PUBLIC ${cjson_SOURCE_DIR})

# Enable testing
enable_testing()
include(GoogleTest)

# A firmware module built against the ESP-IDF stubs in stubs/, with cJSON and
# the platform fakes (error names, mutexes, esp_timer) linked in.
function(firmware_test name)
  cmake_parse_arguments(T "" "" "SOURCES;DEFINES;LIBS;PROPERTIES" ${ARGN})
  add_executable(${name} ${T_SOURCES} stubs/fake_platform.c)
  target_include_directories(
    ${name}
    PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs
    ${CMAKE_CURRENT_SOURCE_DIR}/../main
    ${CMAKE_CURRENT_SOURCE_DIR}/../components/epaper/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../components/memfs/include
  )
  if(T_DEFINES)
    target_compile_definitions(${name} PRIVATE ${T_DEFINES})
  endif()
  target_link_libraries(${name} GTest::gtest_main cjson ${T_LIBS})
  if(T_PROPERTIES)
    gtest_discover_tests(${name} PROPERTIES ${T_PROPERTIES})
  else()
    gtest_discover_tests(${name})
  endif()
endfunction()

firmware_test(heap_watch_test SOURCES test_heap_watch.cpp ../main/heap_watch.c)

# Cron engine tests
add_executable(
  cron_test
  test_cron.cpp
  ../main/cron.c
)

target_link_libraries(
  cron_test
  GTest::gtest_main
)

target_include_directories(
  cron_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# Wake-schedule simulation (early-wake re-sleep loop vs. the real cron engine)
add_executable(
  wake_schedule_test
  test_wake_schedule.cpp
  ../main/cron.c
)

target_link_libraries(
  wake_schedule_test
  GTest::gtest_main
)

target_include_directories(
  wake_schedule_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# Backoff between failed unattended network wakes (#121), against the real cron engine
add_executable(
  network_backoff_test
  test_network_backoff.cpp
  ../main/network_backoff.c
  ../main/cron.c
)

target_link_libraries(
  network_backoff_test
  GTest::gtest_main
)

target_include_directories(
  network_backoff_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# Random rotation picks during the album walk instead of listing every path
# (#165), every image once before any repeats (#114)
add_executable(
  image_pick_test
  test_image_pick.cpp
  ../main/image_pick.c
  ../main/shown_history.c
)

target_link_libraries(
  image_pick_test
  GTest::gtest_main
)

target_include_directories(
  image_pick_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# HTTP Basic credential checking for the optional device API password (#130)
add_executable(
  http_auth_test
  test_http_auth.cpp
  ../main/http_auth.c
)

target_link_libraries(
  http_auth_test
  GTest::gtest_main
)

target_include_directories(
  http_auth_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# Last-crash record: reason and the one-line summary
add_executable(
  crash_record_test
  test_crash_record.cpp
  ../main/crash_record.c
)

target_link_libraries(
  crash_record_test
  GTest::gtest_main
)

target_include_directories(
  crash_record_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# The reset reason in /api/system-info and the boot log
add_executable(
  reset_reason_test
  test_reset_reason.cpp
  ../main/reset_reason.c
)
target_link_libraries(reset_reason_test GTest::gtest_main)
target_include_directories(
  reset_reason_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)
gtest_discover_tests(reset_reason_test)

# Station reconnect policy: only an AP that keeps rejecting the credentials
# fails a connect; an absent one never does
add_executable(
  wifi_retry_test
  test_wifi_retry.cpp
  ../main/wifi_retry_policy.c
)

target_link_libraries(
  wifi_retry_test
  GTest::gtest_main
)

target_include_directories(
  wifi_retry_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# JPEG frame size as tjpgd will decode it (last SOF0 before SOS)
add_executable(
  jpeg_header_test
  test_jpeg_header.cpp
  ../main/jpeg_header.c
)

target_link_libraries(
  jpeg_header_test
  GTest::gtest_main
)

target_include_directories(
  jpeg_header_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# External RTC contents written by older firmware (local time) read back by the
# UTC-storing drivers (#121)
add_executable(
  rtc_clock_test
  test_rtc_clock.cpp
  ../main/rtc_clock.c
)

target_link_libraries(
  rtc_clock_test
  GTest::gtest_main
)

target_include_directories(
  rtc_clock_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

# Row copies the panel drivers use to mirror the picture (#161)
add_executable(
  epaper_row_test
  test_epaper_row.cpp
  ../components/epaper/src/epaper_row.c
)

target_link_libraries(
  epaper_row_test
  GTest::gtest_main
)

target_include_directories(
  epaper_row_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../components/epaper/include
)

# Discover tests
gtest_discover_tests(cron_test)
gtest_discover_tests(wake_schedule_test)
gtest_discover_tests(http_auth_test)
gtest_discover_tests(network_backoff_test)
gtest_discover_tests(image_pick_test)
gtest_discover_tests(crash_record_test)
gtest_discover_tests(epaper_row_test)
gtest_discover_tests(wifi_retry_test)
gtest_discover_tests(jpeg_header_test)
gtest_discover_tests(rtc_clock_test)

# On-device image pipeline characterization tests (host build of
# main/image_processor.c against ESP-IDF stubs + system libpng)
find_package(PNG REQUIRED)
find_package(ZLIB REQUIRED)

add_executable(
  image_pipeline_test
  test_image_pipeline.cpp
  ../main/image_processor.c
  ../main/display_type.c
  ../main/jpeg_header.c
  stubs/esp_stubs.c
  stubs/fake_platform.c
  stubs/fake_display_manager.c
  stubs/fake_config_manager.c
  stubs/fake_processing_settings.c
)

target_include_directories(
  image_pipeline_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

target_link_libraries(
  image_pipeline_test
  GTest::gtest_main
  cjson
  PNG::PNG
  m
)

target_compile_definitions(image_pipeline_test PRIVATE CONFIG_SPIRAM=1)

gtest_discover_tests(image_pipeline_test)

# .current.* / thumbnail lifecycle tests for the shared display flow.
# FS_MOUNT_POINT is redirected to a local directory so the tests exercise
# the real path scheme against the host filesystem.
add_executable(
  display_flow_test
  test_display_flow.cpp
  ../main/display_flow.c
  ../main/image_processor.c
  ../main/display_type.c
  ../main/jpeg_header.c
  stubs/esp_stubs.c
  stubs/fake_platform.c
  stubs/fake_display_manager.c
  stubs/fake_config_manager.c
  stubs/fake_processing_settings.c
  stubs/fake_storage.c
)

target_compile_definitions(
  display_flow_test
  PRIVATE
  FS_MOUNT_POINT="pf_storage"
  CONFIG_SPIRAM=1
)

target_include_directories(
  display_flow_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)

target_link_libraries(
  display_flow_test
  GTest::gtest_main
  cjson
  PNG::PNG
  m
)

# Every test shares pf_storage/ in the build dir; never run two at once
gtest_discover_tests(display_flow_test PROPERTIES RESOURCE_LOCK pf_storage)

# Host/Origin guard against DNS rebinding and cross-site writes
add_executable(
  request_guard_test
  test_request_guard.cpp
  ../main/request_guard.c
)

target_link_libraries(
  request_guard_test
  GTest::gtest_main
)

target_include_directories(
  request_guard_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)
gtest_discover_tests(request_guard_test)

# Album names stay inside the images folder
add_executable(
  album_name_test
  test_album_name.cpp
  ../main/album_name.c
)

target_link_libraries(
  album_name_test
  GTest::gtest_main
)

target_include_directories(
  album_name_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)
gtest_discover_tests(album_name_test)

# Downloads album names from the server's X-Image-Id
add_executable(
  download_name_test
  test_download_name.cpp
  ../main/download_name.c
)

target_link_libraries(
  download_name_test
  GTest::gtest_main
)

target_include_directories(
  download_name_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)
gtest_discover_tests(download_name_test)

# One random rotation from storage: no repeats within a cycle (#114), and
# recovery from images that won't display
firmware_test(random_rotation_test SOURCES test_random_rotation.cpp ../main/random_rotation.c
              ../main/image_pick.c ../main/shown_history.c)

# Which source each schedule rule rotates from (#180)
# Pinned certificates, one per server
firmware_test(pin_store_test SOURCES test_pin_store.cpp ../main/pin_store.c ../main/url_util.c)

firmware_test(rotation_source_test SOURCES test_rotation_source.cpp ../main/rotation_source.c
              ../main/cron.c ../main/url_util.c)

# Writing URL downloads to storage, and a full storage
firmware_test(download_sink_test SOURCES test_download_sink.cpp ../main/download_sink.c
              stubs/limited_file.c)

# Small pure helpers: remote config keys, same-server URLs, versions, Wi-Fi QR
add_executable(
  small_helpers_test
  test_small_helpers.cpp
  ../main/remote_config.c
  ../main/url_util.c
  ../main/version.c
  ../main/wifi_qr.c
)

target_link_libraries(
  small_helpers_test
  GTest::gtest_main
)

target_include_directories(
  small_helpers_test
  PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../main
)
gtest_discover_tests(small_helpers_test)

# Upload request bodies: multipart parser, raw body, names and paths
firmware_test(
  http_upload_test
  SOURCES test_http_upload.cpp ../main/http_upload.c ../main/album_name.c
)

firmware_test(
  bloomin8_wake_test
  DEFINES TEST_BLOOMIN8
  SOURCES test_bloomin8_wake.cpp ../main/config_manager.c ../main/cron.c ../main/rotation_source.c ../main/wifi_mode.c ../main/url_util.c ../main/pin_store.c ../main/download_name.c
          stubs/fake_nvs.cpp stubs/fake_storage.c
)

# system-info's Bluetooth wake fields
firmware_test(
  bt_wake_info_test
  SOURCES test_bt_wake_info.cpp ../main/bt_wake_info.c
)
target_include_directories(bt_wake_info_test PRIVATE ../main)

firmware_test(
  bloomin8_gen2_config_test
  DEFINES TEST_BLOOMIN8_GEN2
  SOURCES test_bloomin8_gen2_config.cpp ../main/config_manager.c ../main/cron.c ../main/rotation_source.c ../main/wifi_mode.c ../main/url_util.c ../main/pin_store.c ../main/download_name.c
          stubs/fake_nvs.cpp stubs/fake_storage.c
)

# The Bloomin8 Gen 2 companion MCU's messages and battery registers
firmware_test(
  n32_proto_test
  SOURCES test_n32_proto.cpp ../components/board_hal/src/n32_proto.c
)
target_include_directories(n32_proto_test PRIVATE ../components/board_hal/include)

# Sleep state kept in NVS where a companion cuts the power
firmware_test(
  sleep_record_test
  SOURCES test_sleep_record.cpp ../main/sleep_record.c stubs/fake_nvs.cpp
)
target_include_directories(sleep_record_test PRIVATE ../components/board_hal/include)

# Sleeping by having that companion cut the power
firmware_test(
  wake_scheduler_companion_test
  SOURCES test_wake_scheduler_companion.cpp ../main/wake_scheduler_companion.c ../main/sleep_record.c
          stubs/fake_nvs.cpp
)
target_include_directories(wake_scheduler_companion_test PRIVATE ../components/board_hal/include)

# Sleeping on the chip's own RTC, with a USB-serial chip on the console UART
firmware_test(
  wake_scheduler_rtc_test
  DEFINES TEST_GPIO_CONFIG BOARD_HAL_CONSOLE_USB_BRIDGE=1 CONFIG_SOC_USB_SERIAL_JTAG_SUPPORTED=1
  SOURCES test_wake_scheduler_rtc.cpp ../main/wake_scheduler_rtc.c
)
target_include_directories(
  wake_scheduler_rtc_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/stubs/deep_sleep
)

# Settings: what a boot loads from NVS, defaults, migrations, setters
firmware_test(
  config_manager_test
  SOURCES test_config_manager.cpp ../main/config_manager.c ../main/cron.c ../main/rotation_source.c ../main/wifi_mode.c ../main/url_util.c ../main/pin_store.c ../main/download_name.c
          stubs/fake_nvs.cpp
          stubs/fake_storage.c
)

firmware_test(
  tailscale_test
  SOURCES test_tailscale.cpp ../main/tailscale.c ../main/hostname.c ../main/config_manager.c
          ../main/cron.c ../main/rotation_source.c ../main/wifi_mode.c ../main/url_util.c
          ../main/pin_store.c ../main/download_name.c stubs/fake_nvs.cpp stubs/fake_storage.c
  DEFINES TEST_TAILSCALE
)

# When the status update URL hears from the frame
firmware_test(
  status_report_test
  SOURCES test_status_report.cpp ../main/status_report.c ../main/config_manager.c ../main/cron.c
          ../main/rotation_source.c ../main/wifi_mode.c ../main/url_util.c ../main/pin_store.c
          ../main/download_name.c stubs/fake_nvs.cpp stubs/fake_storage.c
)

# Saved WiFi setup changes across power loss (specs/wifi)
firmware_test(
  wifi_store_test
  SOURCES test_wifi_store.cpp ../main/wifi_store.c ../main/config_manager.c ../main/cron.c ../main/rotation_source.c ../main/url_util.c ../main/pin_store.c ../main/download_name.c
          ../main/wifi_mode.c stubs/fake_nvs.cpp stubs/fake_storage.c
)

# NVS-backed settings outside config_manager and their JSON round trips
firmware_test(
  settings_store_test
  SOURCES test_settings_store.cpp ../main/processing_settings.c ../main/color_palette.c
          ../main/display_type.c
          ../main/periodic_tasks.c stubs/fake_nvs.cpp
)

# When a wake joins WiFi for the clock, with the stored times of the last sync
firmware_test(
  clock_sync_test
  SOURCES test_clock_sync.cpp ../main/clock_sync.c ../main/periodic_tasks.c
          ../main/wake_policy.c ../main/network_backoff.c ../main/cron.c stubs/fake_nvs.cpp
)

# Album directories and the enabled-album list; each test runs in its own
# temporary directory, so the relative mount point never collides
firmware_test(
  album_manager_test
  SOURCES test_album_manager.cpp ../main/album_manager.c ../main/album_name.c stubs/fake_nvs.cpp
          stubs/fake_storage.c
  DEFINES FS_MOUNT_POINT="album_root"
)

# Rotating from storage through the real display and album managers, with a
# frame buffer and, on a board without PSRAM, streaming to the panel
foreach(variant "" "_stream")
if(variant STREQUAL "")
  set(psram CONFIG_SPIRAM=1)
else()
  set(psram "")
endif()
firmware_test(
  display_rotation${variant}_test
  SOURCES test_display_rotation.cpp ../main/display_manager.c ../main/album_manager.c
          ../main/album_name.c ../main/random_rotation.c ../main/image_pick.c
          ../main/shown_history.c ../main/image_routes.c ../main/http_upload.c
          ../main/display_type.c ../components/epaper/src/epaper_panel.c
          ../components/epaper_src/GUI_Paint.c ../components/epaper_src/GUI_RawBuffer.c
          stubs/fake_nvs.cpp stubs/fake_storage.c stubs/fake_config_manager.c
          stubs/fake_processing_settings.c
  DEFINES FS_MOUNT_POINT="rotation_root" ${psram}
  LIBS ZLIB::ZLIB m
)
target_include_directories(
  display_rotation${variant}_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../components/epaper_src
  ${CMAKE_CURRENT_SOURCE_DIR}/../components/epaper_src/Fonts
)
endforeach()

firmware_test(sticky_test SOURCES test_sticky.cpp DEFINES TEST_STICKY)
target_include_directories(sticky_test PRIVATE ../components/board_hal/src)

# The SD card's power rail
firmware_test(sd_power_test SOURCES test_sd_power.cpp ../components/board_hal/src/sd_power.c)
target_include_directories(
  sd_power_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../components/board_hal/include
)

# Applying a config object (device API and image-server push) against the
# real config_manager, with the modules it drives faked in the test
firmware_test(
  config_apply_test
  DEFINES TEST_HEAP_PREFER TEST_BT_WAKE_BOARD
  SOURCES test_config_apply.cpp ../main/config_apply.c ../main/config_manager.c ../main/cron.c ../main/rotation_source.c ../main/url_util.c ../main/pin_store.c ../main/download_name.c
          ../main/wifi_mode.c
          ../main/remote_config.c stubs/fake_nvs.cpp stubs/fake_storage.c
)

# Firmware update decisions: release asset, automatic install, trial/rollback
firmware_test(
  ota_policy_test
  SOURCES test_ota_policy.cpp ../main/ota_policy.c ../main/version.c ../main/ha_response.c
)

# Trying an automatic update again soon after one that was cut short
firmware_test(
  ota_attempt_test
  SOURCES test_ota_attempt.cpp ../main/ota_attempt.c ../main/periodic_tasks.c
          ../main/ota_policy.c ../main/version.c stubs/fake_nvs.cpp
)

firmware_test(
  ota_store_test
  SOURCES test_ota_store.cpp ../main/ota_store.c ../main/ota_policy.c ../main/version.c
          ../main/config_manager.c ../main/cron.c ../main/rotation_source.c ../main/wifi_mode.c
          ../main/url_util.c ../main/pin_store.c ../main/download_name.c
          stubs/fake_nvs.cpp stubs/fake_storage.c
)

# What a boot writes for firmware on trial, and when (specs/ota)
firmware_test(
  ota_trial_test
  SOURCES test_ota_trial.cpp ../main/ota_trial.c ../main/ota_policy.c ../main/version.c
          stubs/fake_nvs.cpp
)

# A scheduled wake's handshake with installs (specs/ota/OtaWake.tla)
firmware_test(
  ota_wake_test
  SOURCES test_ota_wake.cpp ../main/ota_wake.c
)

# The same decisions against the TLA+ spec's table (specs/ota)
firmware_test(
  ota_policy_spec_test
  SOURCES test_ota_policy_spec.cpp ../main/ota_policy.c ../main/version.c ../main/ha_response.c
)

# Which of a board's panels is driven, and epaper.h reaching its driver
firmware_test(
  epaper_panel_test
  SOURCES test_epaper_panel.cpp ../components/epaper/src/epaper.c
          ../components/epaper/src/epaper_panel.c
)

# Drive the real dual-controller refresh through fake SPI and BUSY pins
firmware_test(
  ed2208_nca_test
  SOURCES test_ed2208_nca.cpp ../components/epaper/src/epaper.c
          ../components/epaper/src/epaper_row.c
          ../components/epaper_driver_ed2208_nca/src/driver_ed2208_nca.c
)

# The other SPI panel drivers through fake SPI and BUSY pins
firmware_test(
  epaper_drivers_test
  DEFINES TEST_GPIO_CONFIG TEST_GPIO_HOLD
  SOURCES test_epaper_drivers.cpp ../components/epaper/src/epaper.c
          ../components/epaper/src/epaper_row.c
          ../components/epaper_driver_ed2208_gca/src/driver_ed2208_gca.c
          ../components/epaper_driver_ssd1677/src/driver_ssd1677.c
          ../components/epaper_driver_uc8179/src/driver_uc8179.c
          ../components/epaper_driver_it8951/src/driver_it8951.c
          ../components/epaper_driver_hx8717/src/driver_hx8717.c
)

# The panel remembered across boots and factory resets
firmware_test(
  panel_store_test
  SOURCES test_panel_store.cpp ../main/panel_store.c ../components/epaper/src/epaper.c
          ../components/epaper/src/epaper_panel.c stubs/fake_nvs.cpp
)

# The panel image the web flasher writes
firmware_test(panel_hint_test SOURCES test_panel_hint.cpp ../main/panel_hint_format.c)

# The battery reader every board shares, with real threads
find_package(Threads REQUIRED)
add_executable(battery_adc_test test_battery_adc.cpp ../components/board_hal/src/battery_adc.c)
target_compile_definitions(battery_adc_test PRIVATE TEST_TASK_DELAY)
target_include_directories(
  battery_adc_test PRIVATE stubs ../components/board_hal/src ../components/board_hal/include
)
target_link_libraries(battery_adc_test GTest::gtest_main Threads::Threads)
gtest_discover_tests(battery_adc_test)

# The battery percentage every board reports, from its voltage
firmware_test(
  battery_percent_test
  SOURCES test_battery_percent.cpp ../components/board_hal/src/battery_percent.c
)
target_include_directories(
  battery_percent_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../components/board_hal/include
)

# Putting the E1003's unused touch controller to sleep before deep sleep
firmware_test(
  gt911_sleep_test
  SOURCES test_gt911_sleep.cpp ../components/touch_driver_gt911/src/gt911_sleep.c
)
target_include_directories(
  gt911_sleep_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../components/touch_driver_gt911/include
)

# The reTerminals' charge limits
firmware_test(
  sy6974b_setup_test
  SOURCES test_sy6974b_setup.cpp ../components/charger_driver_sy6974b/src/sy6974b_setup.c
)
target_include_directories(
  sy6974b_setup_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../components/charger_driver_sy6974b/include
)

# Panel color models
firmware_test(display_type_test SOURCES test_display_type.cpp ../main/display_type.c)

# Which failed TLS handshakes were the server's certificate
firmware_test(tls_error_test SOURCES test_tls_error.cpp ../main/tls_error.c)

# Wake source, wake pins, WiFi power save and the backoff-stretched sleep
firmware_test(
  wake_policy_test
  SOURCES test_wake_policy.cpp ../main/wake_policy.c ../main/network_backoff.c ../main/cron.c
)

# RAM filesystem for boards without persistent storage, through its VFS
# callbacks
firmware_test(
  memfs_test
  SOURCES test_memfs.cpp ../components/memfs/src/memfs.c
)

# Host names derived from the device name (mDNS and DHCP)
firmware_test(
  hostname_test
  SOURCES test_hostname.cpp ../main/hostname.c
)

# Image processor entry points: format detection, JPEG decode (fake esp_jpeg),
# PNG layouts, size limits and file-to-file processing
firmware_test(
  image_formats_test
  SOURCES test_image_formats.cpp ../main/image_processor.c ../main/display_type.c
          ../main/jpeg_header.c
          stubs/esp_stubs.c stubs/fake_display_manager.c stubs/fake_config_manager.c
          stubs/fake_processing_settings.c
  DEFINES CONFIG_SPIRAM=1
  LIBS PNG::PNG m
)

# The same code built for a board without PSRAM, which leaves the converter out
firmware_test(
  image_no_psram_test
  SOURCES test_image_no_psram.cpp ../main/image_processor.c ../main/display_type.c
          ../main/jpeg_header.c
          stubs/esp_stubs.c stubs/fake_display_manager.c stubs/fake_config_manager.c
          stubs/fake_processing_settings.c
  LIBS PNG::PNG m
)

# The BMP reader, whose input is any file in an album
firmware_test(
  bmp_reader_test
  SOURCES test_bmp_reader.cpp ../components/epaper_src/GUI_BMPfile.c
          ../components/epaper_src/GUI_Paint.c
  LIBS m
)
target_include_directories(
  bmp_reader_test PRIVATE ../components/epaper_src ../components/epaper_src/Fonts
)

# Frames sent row by row on boards without PSRAM
firmware_test(
  frame_stream_test
  SOURCES test_frame_stream.cpp ../main/frame_stream.c ../main/display_type.c
          ../components/epaper_src/GUI_EPDGZfile.c ../components/epaper_src/GUI_Paint.c
          stubs/esp_stubs.c
  LIBS ZLIB::ZLIB PNG::PNG m
)
target_include_directories(
  frame_stream_test PRIVATE ../components/epaper_src ../components/epaper_src/Fonts
)

# Album image routes: serving with fallbacks, thumbnail names, request body
# check and the album listing
firmware_test(
  image_routes_test
  SOURCES test_image_routes.cpp ../main/image_routes.c ../main/http_upload.c ../main/album_name.c
)

# The standalone-hotspot decisions and the hotspot password generator (#90)
firmware_test(wifi_mode_test SOURCES test_wifi_mode.cpp ../main/wifi_mode.c)
firmware_test(setup_transfer_test SOURCES test_setup_transfer.cpp ../main/setup_transfer.c ../main/setup_commands.c)

# The captive portal DNS answer
firmware_test(dns_reply_test SOURCES test_dns_reply.cpp ../main/dns_reply.c)

# The heap line: internal RAM and PSRAM apart
add_executable(
  heap_report_test
  test_heap_report.cpp
  ../main/heap_report.c
)
target_link_libraries(heap_report_test GTest::gtest_main)
target_include_directories(heap_report_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../main)
gtest_discover_tests(heap_report_test)
