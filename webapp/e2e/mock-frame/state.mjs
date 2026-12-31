// The mock frame's in-memory state and the boards it can pretend to be.
import { readFileSync } from "node:fs";
import { isGrayDisplayType } from "../../src/utils/displayType.js";

const fixture = (name) => readFileSync(new URL(`../fixtures/${name}`, import.meta.url));
export const THUMBNAIL_JPEG = fixture("thumb.jpg");

// The panels the firmware's drivers describe (epaper_panel_t), with the size
// each reports
export const PANELS = {
  "7in3_spectra6": {
    label: '7.3" Spectra 6 (800x480)',
    display_type: "spectra6",
    connector: "50-pin",
    width: 800,
    height: 480,
  },
  "13in3_spectra6": {
    label: '13.3" Spectra 6 (1200x1600)',
    display_type: "spectra6",
    connector: null,
    width: 1200,
    height: 1600,
  },
  "7in09_spectra6": {
    label: '7.09" Spectra 6 (GDEB0709E01, 1200x1600)',
    display_type: "spectra6",
    connector: null,
    width: 1200,
    height: 1600,
  },
  "7in5_gray4": {
    label: '7.5" 4-level gray (800x480)',
    display_type: "gc4",
    connector: "24-pin",
    width: 800,
    height: 480,
  },
  "7in5_bw": {
    label: '7.5" black and white (800x480)',
    display_type: "bw",
    connector: "24-pin",
    width: 800,
    height: 480,
  },
  "10in3_ed103tc2": {
    label: '10.3" ED103TC2 (1872x1404)',
    display_type: "gc16",
    connector: null,
    width: 1872,
    height: 1404,
  },
  "10in3_es103tc1": {
    label: '10.3" ES103TC1 (1872x1404)',
    display_type: "gc16",
    connector: null,
    width: 1872,
    height: 1404,
  },
};

// What /api/system-info reports of a board's panels
export function panelList(ids) {
  return ids.map((id) => {
    const { label, display_type, connector } = PANELS[id];
    return { id, label, display_type, connector };
  });
}

// The system-info fields that follow from the panel driven
export function panelFields(id) {
  const { display_type, width, height } = PANELS[id];
  return { panel: id, display_type, width, height };
}

// What /api/system-info reports for each board (BOARD_HAL_* in
// components/board_hal/include), plus how its storage is set up. `panels` is
// the board's list (board_hal_get_panels), its default first.
export const PROFILES = {
  // Spectra 6 colour panel with an SD card in the slot
  e1002: {
    panels: ["7in3_spectra6"],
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
    panels: ["10in3_ed103tc2"],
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
    panels: ["7in5_gray4"],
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
    panels: ["13in3_spectra6", "7in09_spectra6"],
    board_name: "seeedstudio_xiao_ee02",
    display_type: "spectra6",
    wakeup_key_name: "Button 3",
    width: 800,
    height: 480,
    has_sdcard: false,
    sdcard_inserted: false,
    has_flash_storage: true,
  },
  // A driver board taking 24-pin and 50-pin panels: the owner picks one
  ee04: {
    panels: ["7in3_spectra6", "7in5_gray4", "7in5_bw"],
    board_name: "seeedstudio_xiao_ee04",
    display_type: "spectra6",
    wakeup_key_name: "Button 3",
    width: 800,
    height: 480,
    has_sdcard: false,
    sdcard_inserted: false,
    has_flash_storage: true,
  },
  // The 10.3" driver board: Seeed's ED103TC2, or an ES103TC1 scanning the
  // other way (#161)
  ee03: {
    panels: ["10in3_ed103tc2", "10in3_es103tc1"],
    board_name: "seeedstudio_xiao_ee03",
    display_type: "gc16",
    wakeup_key_name: "Button 3",
    width: 1872,
    height: 1404,
    has_sdcard: false,
    sdcard_inserted: false,
    has_flash_storage: true,
  },
  // An SD slot with no card in it, and no flash storage: display-only
  "photopainter-nosd": {
    panels: ["7in3_spectra6"],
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
  const preset = isGrayDisplayType(displayType) ? "grayscale" : "balanced";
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

export function defaultConfig(hasStorage = true) {
  return {
    device_name: "PhotoFrame",
    device_id: "aabbccddeeff",
    display_orientation: "landscape",
    display_rotation_deg: 180,
    timezone: "UTC0",
    wifi_ssid: "HomeNet",
    wifi_mode: "sta",
    ip_mode: "dhcp",
    static_ip: "",
    static_netmask: "255.255.255.0",
    static_gateway: "",
    dns_server: "",
    ntp_server: "pool.ntp.org",
    ha_url: "",
    status_url: "",
    auto_rotate: true,
    rotate_cron: ["0 */12 *"],
    // The built-in schedule's fixed id (config_manager.c); the keys below it
    // are the first schedule's
    rotate_schedules: [
      {
        id: "00000000",
        cron: ["0 */12 *"],
        // Without storage a fresh frame fetches its URL
        source: hasStorage ? "storage" : "url",
        order: "random",
        url: "",
        access_token: "",
        http_header_key: "",
        http_header_value: "",
        save_downloaded_images: true,
        manage_config: false,
      },
    ],
    rotation_mode: "storage",
    sd_rotation_mode: "random",
    image_url: "",
    ca_cert_set: false,
    ca_cert_server: "",
    ca_cert_servers: [],
    last_fetch_error: "",
    access_token: "",
    http_header_key: "",
    http_header_value: "",
    save_downloaded_images: true,
    deep_sleep_enabled: true,
    low_battery_indicator: true,
    low_battery_threshold: 10,
    openai_api_key: "",
    google_api_key: "",
    auto_update: false,
    debug_log_enabled: false,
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
  const { panels, ...board } = profile;
  return {
    profile: profileName,
    // "normal" is the frame on the home network, "provision" its setup hotspot
    mode: "normal",
    // A sleeping frame answers nothing (the connection is reset)
    asleep: false,
    // The board's panels; system.panel is the one driven
    boardPanels: panels,
    panelChanges: 0,
    system: {
      ...board,
      ...panelFields(panels[0]),
      panels: panelList(panels),
      // As system_info_handler sends it; names the hotspot (#90)
      device_id: "aabbccddeeff",
      // FRAME_IMAGE_ACCEPT: the formats a push may send
      image_accept: "application/x-epdgz, image/png;q=0.9, image/jpeg;q=0.8, image/bmp;q=0.5",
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
    config: defaultConfig(hasStorage),
    // Write-only: GET /api/config reports only http_auth_enabled
    httpPassword: "",
    processing: defaultProcessing(profile.display_type),
    // Whether processing settings were ever saved: until then the frame's are
    // the defaults for the panel it drives
    processingSaved: false,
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
    // Its thumbnail, unless it is an album's
    displayedThumbnail: null,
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
      channel: "stable",
      devRelease: "dev-abcdef0",
      state: "idle",
      current_version: "2.21.0",
      latest_version: "",
      progress_percent: 0,
      error_message: "",
      auto_update_error: "",
      rolled_back_version: "",
      // What the next check finds; empty: nothing newer
      release: "",
      checkFails: false,
    },
    otaInstalls: 0,
    otaUploads: 0,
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
        timezone: "UTC0",
        wifi_bands: "2.4 GHz",
        device_name: "PhotoFrame",
        ip_mode: "dhcp",
        static_ip: "",
        static_netmask: "255.255.255.0",
        static_gateway: "",
        dns_server: "",
        hotspot_ssid: "PhotoFrame - DEEFF",
      },
      // Credentials the hotspot test connection accepts: ssid -> password
      joinable: { HomeNet: "hunter22", CafeOpen: "" },
      saved: null,
    },
  };
}
