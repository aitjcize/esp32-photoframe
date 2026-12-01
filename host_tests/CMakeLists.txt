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

# Enable testing
enable_testing()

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

# Random rotation picks during the album walk instead of listing every path (#165)
add_executable(
  image_pick_test
  test_image_pick.cpp
  ../main/image_pick.c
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
include(GoogleTest)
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

add_executable(
  image_pipeline_test
  test_image_pipeline.cpp
  ../main/image_processor.c
  ../main/jpeg_header.c
  stubs/esp_stubs.c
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
  PNG::PNG
  m
)

gtest_discover_tests(image_pipeline_test)

# .current.* / thumbnail lifecycle tests for the shared display flow.
# FS_MOUNT_POINT is redirected to a local directory so the tests exercise
# the real path scheme against the host filesystem.
add_executable(
  display_flow_test
  test_display_flow.cpp
  ../main/display_flow.c
  ../main/image_processor.c
  ../main/jpeg_header.c
  stubs/esp_stubs.c
  stubs/fake_display_manager.c
  stubs/fake_config_manager.c
  stubs/fake_processing_settings.c
  stubs/fake_storage.c
)

target_compile_definitions(
  display_flow_test
  PRIVATE
  FS_MOUNT_POINT="pf_storage"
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
  PNG::PNG
  m
)

gtest_discover_tests(display_flow_test)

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
