// The mock frame's in-memory state and the boards it can pretend to be.
import { readFileSync } from "node:fs";

const fixture = (name) => readFileSync(new URL(`../fixtures/${name}`, import.meta.url));
export const THUMBNAIL_JPEG = fixture("thumb.jpg");

// What /api/system-info reports for each board (BOARD_HAL_* in
// components/board_hal/include), plus how its storage is set up
export const PROFILES = {
  // Spectra 6 colour panel with an SD card in the slot
  e1002: {
    board_name: "seeedstudio_reterminal_e1002",
    display_type: "spectra6",
    wakeup_key_name: "Green Button",
    width: 800,
    height: 480,
    has_sdcard: true,
    sdcard_inserted: true,
    has_flash_storage: false,
  },
  // GC16 grayscale (10.3" IT8951)
  e1003: {
    board_name: "seeedstudio_reterminal_e1003",
    display_type: "gc16",
    wakeup_key_name: "Green Button",
    width: 1872,
    height: 1404,
    has_sdcard: true,
    sdcard_inserted: true,
    has_flash_storage: false,
  },
  // 4-level gray UC8179
  e1001: {
    board_name: "seeedstudio_reterminal_e1001",
    display_type: "gc4",
    wakeup_key_name: "Green Button",
    width: 800,
    height: 480,
    has_sdcard: true,
    sdcard_inserted: true,
    has_flash_storage: false,
  },
  // Albums on internal flash, no SD slot
  "ee02-flash": {
    board_name: "seeedstudio_xiao_ee02",
    display_type: "spectra6",
    wakeup_key_name: "Button 3",
    width: 800,
    height: 480,
    has_sdcard: false,
    sdcard_inserted: false,
    has_flash_storage: true,
  },
  // An SD slot with no card in it, and no flash storage: display-only
  "photopainter-nosd": {
    board_name: "waveshare_photopainter_73",
    display_type: "spectra6",
    wakeup_key_name: "BOOT button",
    width: 800,
    height: 480,
    has_sdcard: true,
    sdcard_inserted: false,
    has_flash_storage: false,
  },
};

// processing_settings_get_defaults()
// processing_settings_get_defaults(): the library's balanced preset on a color
// panel and its grayscale preset on a gc* one, from the fixture the firmware's
// host tests check it against
const PROCESSING_PRESETS = JSON.parse(
  readFileSync(new URL("../../../host_tests/fixtures/processing_presets.json", import.meta.url))
);
export function defaultProcessing(displayType = "spectra6") {
  const preset = displayType.startsWith("gc") ? "grayscale" : "balanced";
  return { ...PROCESSING_PRESETS[preset], scaleMode: "cover", backgroundColor: "white" };
}

// color_palette_get_defaults()
export function defaultPalette() {
  return {
    black: { r: 2, g: 2, b: 2 },
    white: { r: 190, g: 200, b: 200 },
    yellow: { r: 205, g: 202, b: 0 },
    red: { r: 135, g: 19, b: 0 },
    blue: { r: 5, g: 64, b: 158 },
    green: { r: 39, g: 102, b: 60 },
    black_y: Math.fround(0.009),
    white_y: Math.fround(0.65),
    gamma: Math.fround(1.42),
  };
}

export function defaultConfig() {
  return {
    device_name: "PhotoFrame",
    device_id: "aabbccddeeff",
    timezone: "UTC0",
    ntp_server: "pool.ntp.org",
    ip_mode: "dhcp",
    static_ip: "",
    static_netmask: "255.255.255.0",
    static_gateway: "",
    dns_server: "",
    wifi_ssid: "HomeNet",
    display_orientation: "landscape",
    display_rotation_deg: 180,
    display_mirror: false,
    auto_update: false,
    auto_rotate: true,
    rotate_cron: ["0 */12 *"],
    rotation_mode: "storage",
    sd_rotation_mode: "random",
    image_url: "",
    ca_cert_set: false,
    last_fetch_error: "",
    access_token: "",
    http_header_key: "",
    http_header_value: "",
    save_downloaded_images: true,
    ha_url: "",
    openai_api_key: "",
    google_api_key: "",
    deep_sleep_enabled: true,
    debug_log_enabled: false,
    low_battery_indicator: true,
    low_battery_threshold: 10,
  };
}

function image(album, base, ext = ".epdgz", withThumb = true) {
  return {
    filename: `${base}${ext}`,
    album,
    data: Buffer.from("seeded"),
    thumbnail: withThumb ? { filename: `${base}.jpg`, data: THUMBNAIL_JPEG } : null,
  };
}

export function createState(profileName = "e1002") {
  const profile = PROFILES[profileName];
  if (!profile) throw new Error(`unknown mock profile ${profileName}`);
  const hasStorage = profile.sdcard_inserted || profile.has_flash_storage;
  return {
    profile: profileName,
    // "normal" is the frame on the home network, "provision" its setup hotspot
    mode: "normal",
    // A sleeping frame answers nothing (the connection is reset)
    asleep: false,
    system: {
      ...profile,
      version: "v2.21.0",
      project_name: "esp32-photoframe",
      compile_time: "12:34:56",
      compile_date: "Dec  1 2026",
      idf_version: "v5.5.1",
      storage_total: hasStorage ? 4 * 1024 * 1024 * 1024 : 0,
      storage_used: hasStorage ? 512 * 1024 * 1024 : 0,
      last_crash: null,
    },
    battery: {
      battery_level: 85,
      battery_voltage: 4100,
      charging: false,
      usb_connected: false,
      battery_connected: true,
    },
    config: defaultConfig(),
    // Write-only: GET /api/config reports only http_auth_enabled
    httpPassword: "",
    processing: defaultProcessing(profile.display_type),
    palette: defaultPalette(),
    // album name -> { enabled, images: [...] }; in creation order like readdir
    albums: hasStorage
      ? {
          Default: {
            enabled: true,
            images: [image("Default", "sunset"), image("Default", "beach", ".png")],
          },
          Vacation: { enabled: false, images: [image("Vacation", "mountain", ".png", false)] },
        }
      : {},
    // What the panel shows: { source: "album" | "direct" | "calibration", filepath? }
    displayed: null,
    displayCount: 0,
    // Set to make the next panel refresh answer 503 busy
    displayBusy: false,
    calibrationFails: false,
    // Rotation in URL mode fails with this reason (502) when set
    urlFetchError: "",
    // Networks the frame can join from the settings page: ssid -> password
    reachableNetworks: { HomeNet: "hunter22", OfficeNet: "office-pass" },
    time: { wallClock: "2026-12-02 09:30:00", timestamp: 1796203800 },
    timeSyncFails: false,
    debugLog: "I (1234) main: boot\nI (2345) wifi: connected\n",
    ota: {
      state: "idle",
      current_version: "2.21.0",
      latest_version: "",
      progress_percent: 0,
      error_message: "",
      rolled_back_version: "",
      // What the next check finds; empty: nothing newer
      release: "",
      checkFails: false,
    },
    otaInstalls: 0,
    factoryResets: 0,
    sleeps: 0,
    keepAlives: 0,
    provision: {
      // Raw scan results; the frame drops hidden networks, keeps the strongest
      // entry per SSID and sorts by signal
      aps: [
        { ssid: "HomeNet", rssi: -48, auth: "WPA2_PSK" },
        { ssid: "Neighbour", rssi: -81, auth: "WPA2_PSK" },
        { ssid: "HomeNet", rssi: -67, auth: "WPA2_PSK" },
        { ssid: "", rssi: -40, auth: "WPA2_PSK" },
        { ssid: "CafeOpen", rssi: -58, auth: "OPEN" },
      ],
      info: {
        device_name: "PhotoFrame",
        ip_mode: "dhcp",
        static_ip: "",
        static_netmask: "255.255.255.0",
        static_gateway: "",
        dns_server: "",
      },
      // Credentials the hotspot test connection accepts: ssid -> password
      joinable: { HomeNet: "hunter22", CafeOpen: "" },
      saved: null,
    },
  };
}
