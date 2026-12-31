import { defineStore } from "pinia";
import { computed, ref, watch } from "vue";
import {
  getPreset,
  getPresetOptions,
  SPECTRA6,
  getDefaultParams,
} from "@aitjcize/epaper-image-convert";
import { validateTimezone } from "../utils/timezone";
import { SCHEDULE_SETTINGS } from "../utils/cron";
import { useAppStore } from "./app";

// The pinned servers; firmware before per-server pins reports its one
export function pinnedServers(data) {
  if (Array.isArray(data.ca_cert_servers)) return data.ca_cert_servers;
  return data.ca_cert_set && data.ca_cert_server ? [data.ca_cert_server] : [];
}

export const useSettingsStore = defineStore("settings", () => {
  const API_BASE = "";

  // UI state
  const activeSettingsTab = ref("general");

  // Processing parameters
  const params = ref(getDefaultParams());

  // Frame settings (UI representation)
  const deviceSettings = ref({
    // General
    deviceName: "PhotoFrame",
    displayOrientation: "landscape",
    displayRotationDeg: 180,
    // The POSIX TZ rule exactly as the device applies it (tzset). Kept
    // verbatim: a DST rule such as CET-1CEST,M3.5.0,M10.5.0/3 has no
    // numeric form, and reducing it to an offset would clobber it on save.
    timezone: "UTC0",
    // Network
    wifiSsid: "",
    wifiPassword: "",
    // "sta" (the owner's network) or "hotspot" (the frame's own, #90)
    wifiMode: "sta",
    // Static IP / DNS override (#43)
    ipMode: "dhcp",
    staticIp: "",
    staticNetmask: "255.255.255.0",
    staticGateway: "",
    dnsServer: "",
    ntpServer: "pool.ntp.org",
    // Write-only: the device reports only whether a password is set, never the
    // value. Blank means "leave whatever is stored alone".
    httpPassword: "",
    httpAuthEnabled: false,
    httpAuthWasEnabled: false,
    // Home Assistant
    haUrl: "",
    // Not on firmware before v2.28.0
    statusUrl: null,
    // Auto Rotate
    autoRotate: true,
    // Each schedule (#180): { id, cron: [rules], ...SCHEDULE_SETTINGS }; a
    // frame with them keeps every source setting there
    rotateSchedules: [{ id: "", cron: ["0 */12 *"], ...SCHEDULE_SETTINGS }],
    rotationMode: "storage",
    // Auto Rotate - SDCARD
    sdRotationMode: "random",
    // Auto Rotate - URL
    imageUrl: "",
    caCertSet: false,
    caCertServer: "", // a URL on the first pinned server
    caCertServers: [], // a URL on each pinned server
    lastFetchError: "",
    accessToken: "",
    httpHeaderKey: "",
    httpHeaderValue: "",
    saveDownloadedImages: true,
    // Power
    deepSleepEnabled: true,
    btWakePins: [],
    btWakeBuiltin: false,
    btWakeEnabled: false,
    btWakeMode: null,
    btWakeGpio: null,
    btWakeMac: "",
    lowBatteryIndicator: true,
    lowBatteryThreshold: 10,
    // AI API Keys (for client-side AI generation)
    aiCredentials: {
      openaiApiKey: "",
      googleApiKey: "",
    },
    // Debugging
    debugLogEnabled: false,
  });

  // ... (existing code)

  // Original config from server (for change detection)
  const originalConfig = ref({});
  // Whether the frame reports rotate_schedules (#180), or only rotate_cron
  const frameSchedules = ref(true);

  // The time zone rule as the device last reported or accepted it, so the UI
  // can tell a rule the user edited from one it merely loaded.
  const savedTimezone = ref("UTC0");

  // Orientation as currently saved/applied on the device. The image preview uses
  // this (not the live dropdown) so it only re-lays-out when the user saves.
  const appliedOrientation = ref("landscape");

  // As the frame has them, a parameter it doesn't report at its default
  const originalParams = ref({ ...params.value });

  // Palette - use defaults from epaper-image-convert library
  const palette = ref({ ...SPECTRA6.perceived });

  // Preset
  const preset = ref("balanced");

  // Get preset names from library (excluding "custom")
  const presetNames = getPresetOptions().map((p) => p.value);

  // Keys to compare for preset matching
  const presetKeys = [
    "exposure",
    "saturation",
    "toneMode",
    "contrast",
    "strength",
    "shadowBoost",
    "highlightCompress",
    "midpoint",
    "colorMethod",
    "ditherAlgorithm",
    "compressDynamicRange",
  ];

  // Compare numbers with a tolerance: the device persists floats as 32-bit,
  // so e.g. 1.4 round-trips as 1.39999998 and exact matching would never
  // detect the preset (it would fall back to "custom").
  function sameParam(a, b) {
    return typeof a === "number" && typeof b === "number" ? Math.abs(a - b) <= 1e-3 : a === b;
  }

  function matchesPreset(presetName) {
    const target = getPreset(presetName);
    if (!target) return false;

    const current = params.value;
    for (const key of presetKeys) {
      if (!(key in target)) continue;
      if (!sameParam(current[key], target[key])) return false;
    }
    return true;
  }

  function derivePresetFromParams() {
    for (const name of presetNames) {
      if (matchesPreset(name)) return name;
    }
    return "custom";
  }

  // Actions
  function applyPreset(presetName) {
    const presetParams = getPreset(presetName);
    if (presetParams) {
      preset.value = presetName;
      // Copy only processing params (exclude name, title, description)
      // eslint-disable-next-line no-unused-vars
      const { name, title, description, ...processingParams } = presetParams;
      Object.assign(params.value, processingParams);
    }
  }

  watch(
    params,
    () => {
      preset.value = derivePresetFromParams();
    },
    { deep: true }
  );

  async function loadSettings() {
    try {
      const response = await fetch(`${API_BASE}/api/settings/processing`);
      if (!response.ok || response.headers.get("content-type")?.includes("text/html")) {
        return;
      }
      const data = await response.json();
      Object.assign(params.value, data);
      // Store original params for change detection
      originalParams.value = JSON.parse(JSON.stringify(params.value));
    } catch (_error) {
      console.log("Settings API not available (standalone mode)");
    }
  }

  // Whether the Image URL in the form is the one the frame has; the
  // trust-certificate action acts on the saved one.
  function isImageUrlSaved() {
    return (deviceSettings.value.imageUrl || "") === (originalConfig.value.image_url || "");
  }

  async function loadDeviceSettings() {
    try {
      const response = await fetch(`${API_BASE}/api/config`);
      if (!response.ok || response.headers.get("content-type")?.includes("text/html")) {
        return;
      }
      const data = await response.json();

      // Store original config for change detection
      originalConfig.value = JSON.parse(JSON.stringify(data));

      // Parse config into UI-friendly format
      deviceSettings.value.autoRotate = data.auto_rotate || false;

      // Rotation schedules, else a schedule per rule of rotate_cron, else the default
      const rules =
        Array.isArray(data.rotate_cron) && data.rotate_cron.length
          ? data.rotate_cron
          : ["0 */12 *"];
      deviceSettings.value.rotateSchedules =
        Array.isArray(data.rotate_schedules) && data.rotate_schedules.length
          ? JSON.parse(JSON.stringify(data.rotate_schedules))
          : rules.map((r) => ({ id: "", cron: [r], ...SCHEDULE_SETTINGS }));
      // An older firmware without them: unchanged schedules aren't sent
      frameSchedules.value = Array.isArray(data.rotate_schedules);
      if (!frameSchedules.value) {
        originalConfig.value.rotate_schedules = JSON.parse(
          JSON.stringify(deviceSettings.value.rotateSchedules)
        );
      }

      deviceSettings.value.displayRotationDeg = data.display_rotation_deg ?? 180;
      deviceSettings.value.imageUrl = data.image_url || "";
      deviceSettings.value.caCertSet = data.ca_cert_set || false;
      deviceSettings.value.caCertServer = data.ca_cert_server || "";
      deviceSettings.value.caCertServers = pinnedServers(data);
      deviceSettings.value.lastFetchError = data.last_fetch_error || "";
      deviceSettings.value.deepSleepEnabled = data.deep_sleep_enabled !== false;
      const pins = data.bt_wake_pins ?? [];
      deviceSettings.value.btWakeBuiltin = data.bt_wake_builtin === true;
      const mode = data.bt_wake_mode;
      const legacy = !("bt_wake_mode" in data);
      deviceSettings.value.btWakePins = legacy || mode === "pulse" || mode === "link" ? pins : [];
      deviceSettings.value.btWakeMode = legacy ? null : mode;
      deviceSettings.value.btWakeMac = data.bt_wake_mac || "";
      deviceSettings.value.btWakeEnabled = data.bt_wake_enabled === true;
      deviceSettings.value.btWakeGpio = data.bt_wake_gpio ?? pins[0] ?? null;
      deviceSettings.value.lowBatteryIndicator = data.low_battery_indicator !== false;
      deviceSettings.value.lowBatteryThreshold = data.low_battery_threshold ?? 10;
      deviceSettings.value.debugLogEnabled = data.debug_log_enabled === true;
      deviceSettings.value.haUrl = data.ha_url || "";
      deviceSettings.value.statusUrl = data.status_url ?? null;
      deviceSettings.value.saveDownloadedImages = data.save_downloaded_images !== false;
      deviceSettings.value.accessToken = data.access_token || "";
      // The HTTP API password is never echoed back; keep the input blank and
      // track only whether one is configured.
      deviceSettings.value.httpPassword = "";
      deviceSettings.value.httpAuthEnabled = data.http_auth_enabled === true;
      deviceSettings.value.httpAuthWasEnabled = data.http_auth_enabled === true;
      deviceSettings.value.httpHeaderKey = data.http_header_key || "";
      deviceSettings.value.httpHeaderValue = data.http_header_value || "";
      deviceSettings.value.displayOrientation = data.display_orientation || "landscape";
      appliedOrientation.value = deviceSettings.value.displayOrientation;
      deviceSettings.value.rotationMode = data.rotation_mode || "storage";
      deviceSettings.value.sdRotationMode = data.sd_rotation_mode || "random";
      deviceSettings.value.deviceName = data.device_name || "PhotoFrame";
      deviceSettings.value.ntpServer = data.ntp_server || "pool.ntp.org";
      deviceSettings.value.ipMode = data.ip_mode || "dhcp";
      deviceSettings.value.staticIp = data.static_ip || "";
      deviceSettings.value.staticNetmask = data.static_netmask || "255.255.255.0";
      deviceSettings.value.staticGateway = data.static_gateway || "";
      deviceSettings.value.dnsServer = data.dns_server || "";
      deviceSettings.value.wifiSsid = data.wifi_ssid || "";
      // Don't load password from server for security
      deviceSettings.value.wifiPassword = "";
      deviceSettings.value.wifiMode = data.wifi_mode === "hotspot" ? "hotspot" : "sta";
      // A hotspot frame has no time server: it takes this device's clock
      if (deviceSettings.value.wifiMode === "hotspot") {
        syncClockFromBrowser();
      }

      // AI API Keys (for client-side AI generation)
      deviceSettings.value.aiCredentials.openaiApiKey = data.openai_api_key || "";
      deviceSettings.value.aiCredentials.googleApiKey = data.google_api_key || "";

      deviceSettings.value.timezone = data.timezone || "UTC0";
      savedTimezone.value = deviceSettings.value.timezone;

      // The form fills in defaults where the frame reports nothing (a netmask
      // never set, say); those count as unchanged, or every save sends them
      originalConfig.value = {
        ...originalConfig.value,
        ...JSON.parse(JSON.stringify(formConfig())),
      };
    } catch (_error) {
      console.log("Device settings API not available (standalone mode)");
    }
  }

  // The device stores at most this many bytes (HTTP_PASSWORD_MAX_LEN - 1).
  const HTTP_PASSWORD_MAX_BYTES = 63;

  // The password is write-only, so it never appears in originalConfig and
  // can't go through the changed-fields diff. Decide here whether this save
  // touches it: undefined leaves the stored password alone, "" clears it, and
  // a non-empty string sets it.
  function httpPasswordChange() {
    const { httpAuthEnabled, httpAuthWasEnabled, httpPassword } = deviceSettings.value;
    if (!httpAuthEnabled) {
      return { value: httpAuthWasEnabled ? "" : undefined };
    }
    if (!httpPassword) {
      // Blank keeps an existing password; there is nothing to keep when auth
      // is being switched on, and saving would silently leave it off.
      return httpAuthWasEnabled
        ? { value: undefined }
        : { error: "Enter a password to require one for this frame" };
    }
    if (new TextEncoder().encode(httpPassword).length > HTTP_PASSWORD_MAX_BYTES) {
      return { error: `Frame password is too long (max ${HTTP_PASSWORD_MAX_BYTES} bytes)` };
    }
    return { value: httpPassword };
  }

  // The device-wide source settings of a frame before #180; a frame with
  // schedules keeps them per schedule
  const LEGACY_SOURCE_KEYS = [
    "rotation_mode",
    "sd_rotation_mode",
    "image_url",
    "save_downloaded_images",
    "access_token",
    "http_header_key",
    "http_header_value",
  ];

  // The form's fields as /api/config names them
  function formConfig() {
    const config = formFields();
    if (deviceSettings.value.btWakePins.length) {
      config.bt_wake_enabled = deviceSettings.value.btWakeEnabled;
      // Hidden edits, including a partial address, must not prevent disabling wake.
      if (config.bt_wake_enabled) {
        if (deviceSettings.value.btWakeMode !== null) {
          config.bt_wake_mode = deviceSettings.value.btWakeMode;
        }
        config.bt_wake_gpio = deviceSettings.value.btWakeGpio;
        const mac = deviceSettings.value.btWakeMac.trim().toUpperCase();
        config.bt_wake_mac = /^[0-9A-F]{12}$/.test(mac) ? mac.match(/../g).join(":") : mac;
      }
    }
    if (frameSchedules.value) {
      for (const key of LEGACY_SOURCE_KEYS) delete config[key];
    }
    return config;
  }

  function formFields() {
    return {
      device_name: deviceSettings.value.deviceName,
      display_orientation: deviceSettings.value.displayOrientation,
      display_rotation_deg: deviceSettings.value.displayRotationDeg,
      timezone: deviceSettings.value.timezone,
      wifi_ssid: deviceSettings.value.wifiSsid,
      ip_mode: deviceSettings.value.ipMode,
      static_ip: deviceSettings.value.staticIp,
      static_netmask: deviceSettings.value.staticNetmask,
      static_gateway: deviceSettings.value.staticGateway,
      dns_server: deviceSettings.value.dnsServer,
      ntp_server: deviceSettings.value.ntpServer,
      ha_url: deviceSettings.value.haUrl,
      status_url: deviceSettings.value.statusUrl?.trim(),
      auto_rotate: deviceSettings.value.autoRotate,
      rotate_schedules: deviceSettings.value.rotateSchedules,
      rotation_mode: deviceSettings.value.rotationMode,
      sd_rotation_mode: deviceSettings.value.sdRotationMode,
      image_url: deviceSettings.value.imageUrl,
      access_token: deviceSettings.value.accessToken,
      http_header_key: deviceSettings.value.httpHeaderKey,
      http_header_value: deviceSettings.value.httpHeaderValue,
      save_downloaded_images: deviceSettings.value.saveDownloadedImages,
      deep_sleep_enabled: deviceSettings.value.deepSleepEnabled,
      low_battery_indicator: deviceSettings.value.lowBatteryIndicator,
      low_battery_threshold: deviceSettings.value.lowBatteryThreshold,
      openai_api_key: deviceSettings.value.aiCredentials.openaiApiKey,
      google_api_key: deviceSettings.value.aiCredentials.googleApiKey,
      debug_log_enabled: deviceSettings.value.debugLogEnabled,
    };
  }

  // The form's fields that differ from what the frame has
  function changedConfig() {
    const currentConfig = formConfig();

    // Only include password if it's been changed (not empty)
    if (deviceSettings.value.wifiPassword && deviceSettings.value.wifiPassword.length > 0) {
      currentConfig.wifi_password = deviceSettings.value.wifiPassword;
    }
    // A hotspot frame changes networks through switchWifiMode only
    if (deviceSettings.value.wifiMode === "hotspot") {
      delete currentConfig.wifi_ssid;
      delete currentConfig.wifi_password;
    }

    // Compare with original config and only send changed fields.
    // Arrays (rotate_schedules) need a value comparison, not reference equality.
    const changedFields = {};
    for (const key in currentConfig) {
      const cur = currentConfig[key];
      const orig = originalConfig.value[key];
      const differs =
        Array.isArray(cur) || Array.isArray(orig)
          ? JSON.stringify(cur) !== JSON.stringify(orig)
          : cur !== orig;
      if (differs) {
        changedFields[key] = cur;
      }
    }
    return changedFields;
  }

  async function saveDeviceSettings() {
    const changedFields = changedConfig();
    // An older firmware knows only rotate_cron
    if (changedFields.rotate_schedules && !frameSchedules.value) {
      changedFields.rotate_cron = changedFields.rotate_schedules.flatMap((s) => s.cron);
    }
    // Static mode checks the stored netmask, which may only be the form's
    // default on a frame that never had one
    if (changedFields.ip_mode === "static") {
      changedFields.static_netmask = deviceSettings.value.staticNetmask;
    }

    // Only a rule that is about to be sent is checked, so an odd value that
    // an older firmware let through can't block unrelated saves.
    const mac = changedFields.bt_wake_mac;
    if (
      mac &&
      (!/^([0-9A-F]{2}:){5}[0-9A-F]{2}$/.test(mac) ||
        mac === "00:00:00:00:00:00" ||
        mac === "FF:FF:FF:FF:FF:FF")
    ) {
      return {
        success: false,
        message: "Use the module's Bluetooth address (AA:BB:CC:DD:EE:FF) or leave it blank.",
      };
    }
    if (changedFields.timezone !== undefined) {
      const tzError = validateTimezone(changedFields.timezone);
      if (tzError) {
        return { success: false, message: tzError };
      }
    }

    const passwordChange = httpPasswordChange();
    if (passwordChange.error) {
      return { success: false, message: passwordChange.error };
    }
    if (passwordChange.value !== undefined) {
      changedFields.http_password = passwordChange.value;
    }

    // If nothing changed, return success
    if (Object.keys(changedFields).length === 0) {
      return { success: true, message: "No changes to save" };
    }

    // Check if WiFi credentials are being changed
    const wifiChanging =
      changedFields.wifi_ssid !== undefined || changedFields.wifi_password !== undefined;

    // The WiFi flow below polls /api/config to confirm the reconnect. If the
    // same save switched on the password, those polls would carry no
    // credentials, get a 401 and report a failed reconnect.
    if (wifiChanging && changedFields.http_password) {
      return {
        success: false,
        message: "Change WiFi and the frame password in separate saves",
      };
    }

    if (wifiChanging) {
      return applyWifiChange(
        changedFields,
        changedFields.wifi_ssid || deviceSettings.value.wifiSsid
      );
    }

    // Normal save flow for non-WiFi changes
    try {
      const response = await fetch(`${API_BASE}/api/config`, {
        method: "PATCH",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(changedFields),
      });

      const data = await response.json();

      if (data.status === "success") {
        // Update original config with new values. The write-only password
        // is not part of it; record only whether one is now set.
        const { http_password: savedPassword, ...savedFields } = changedFields;
        Object.assign(originalConfig.value, savedFields);
        if (savedFields.timezone !== undefined) {
          savedTimezone.value = savedFields.timezone;
        }
        if (savedPassword !== undefined) {
          deviceSettings.value.httpAuthWasEnabled = savedPassword !== "";
          deviceSettings.value.httpPassword = "";
        }
        appliedOrientation.value = deviceSettings.value.displayOrientation;
        return { success: true, message: "Settings saved successfully" };
      } else {
        return { success: false, message: data.message || "Failed to save settings" };
      }
    } catch (error) {
      console.error("Error saving config:", error);
      return { success: false, message: "Error saving settings" };
    }
  }

  // Sends a change of network (wifi_ssid / wifi_password among fields) and
  // waits for the frame to come back: on targetSsid, or reverted to its old
  // network when it couldn't join
  async function applyWifiChange(fields, targetSsid) {
    try {
      // Send the PATCH request (will likely fail with connection reset)
      await fetch(`${API_BASE}/api/config`, {
        method: "PATCH",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(fields),
      });
    } catch (error) {
      // Expected - connection will reset when WiFi switches
      console.log("Connection reset during WiFi change (expected):", error.message);
    }

    // Wait for device to switch networks
    await new Promise((resolve) => setTimeout(resolve, 2000));

    // Retry logic to check if device is back online
    const maxRetries = 10;
    const retryDelay = 2000; // 2 seconds

    for (let i = 0; i < maxRetries; i++) {
      try {
        const statusResponse = await fetch(`${API_BASE}/api/config`, {
          method: "GET",
          signal: AbortSignal.timeout(3000), // 3 second timeout
        });

        console.log(`Retry ${i + 1}: status=${statusResponse.status}, ok=${statusResponse.ok}`);

        if (statusResponse.ok) {
          const data = await statusResponse.json();
          console.log(`Retry ${i + 1}: wifi_ssid="${data.wifi_ssid}", target="${targetSsid}"`);

          // Check if WiFi SSID actually changed
          if (data.wifi_ssid === targetSsid) {
            // Success! WiFi changed to new network
            console.log("WiFi change successful!");
            await loadDeviceSettings();
            return { success: true, message: "WiFi settings updated successfully" };
          } else {
            // Device came back but on old network (connection failed)
            console.log("WiFi change failed - device reverted to old network");
            await loadDeviceSettings();
            return {
              success: false,
              message:
                "Failed to connect to new WiFi network. The frame went back to its previous network.",
            };
          }
        }
      } catch (retryError) {
        // Connection failed, retry
        console.log(`Retry ${i + 1}/${maxRetries} failed:`, retryError.message);
        await new Promise((resolve) => setTimeout(resolve, retryDelay));
      }
    }

    // If we get here, device didn't come back online
    return {
      success: false,
      message: "WiFi changed, but the frame did not reconnect. Please check your network settings.",
    };
  }

  // Moves a frame on WiFi to another network; a blank password keeps the saved
  // one when the network stays the same
  async function changeWifiNetwork(ssid, password = "") {
    const fields = { wifi_ssid: ssid };
    if (password) fields.wifi_password = password;
    return applyWifiChange(fields, ssid);
  }

  async function loadPalette() {
    try {
      const response = await fetch(`${API_BASE}/api/settings/palette`);
      if (!response.ok || response.headers.get("content-type")?.includes("text/html")) {
        return;
      }
      const data = await response.json();
      palette.value = data;
    } catch (_error) {
      console.log("Palette API not available (standalone mode)");
    }
  }

  // Everything persisted to the device: the preset params plus the layout
  // fields, which are deliberately not part of preset identity
  const persistedKeys = [...presetKeys, "scaleMode", "backgroundColor"];

  function hasProcessingSettingsChanged() {
    const current = params.value;
    for (const key of persistedKeys) {
      if (!sameParam(current[key], originalParams.value[key])) {
        return true;
      }
    }
    return false;
  }

  // Whether Save has anything to do. A frame password switched on but not typed
  // yet counts: saving says what is missing.
  const hasUnsavedChanges = computed(() => {
    // Nothing to compare with until the frame has answered
    if (!Object.keys(originalConfig.value).length) return false;
    const password = httpPasswordChange();
    return (
      hasProcessingSettingsChanged() ||
      Object.keys(changedConfig()).length > 0 ||
      password.value !== undefined ||
      password.error !== undefined
    );
  });

  async function saveSettings() {
    // Skip save if nothing changed
    if (!hasProcessingSettingsChanged()) {
      return true;
    }

    try {
      const response = await fetch(`${API_BASE}/api/settings/processing`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(params.value),
      });
      if (response.ok) {
        // Update original params after successful save
        originalParams.value = JSON.parse(JSON.stringify(params.value));
      }
      return response.ok;
    } catch (error) {
      console.error("Failed to save settings:", error);
      return false;
    }
  }

  async function savePalette() {
    try {
      const response = await fetch(`${API_BASE}/api/settings/palette`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(palette.value),
      });
      return response.ok;
    } catch (error) {
      console.error("Failed to save palette:", error);
      return false;
    }
  }

  // Bumped each time the frame's clock is set from this device
  const clockSets = ref(0);

  // Set the frame's clock from this device's when they are more than a minute
  // apart, or always when forced. Only a hotspot frame accepts it. Resolves
  // to whether it was set.
  async function syncClockFromBrowser(now = Date.now, force = false) {
    try {
      const browserTime = Math.floor(now() / 1000);
      if (!force) {
        const response = await fetch(`${API_BASE}/api/time`);
        if (!response.ok) return false;
        const { timestamp } = await response.json();
        if (typeof timestamp === "number" && Math.abs(browserTime - timestamp) <= 60) {
          return false;
        }
      }
      const set = await fetch(`${API_BASE}/api/time`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ timestamp: browserTime }),
      });
      if (set.ok) clockSets.value++;
      return set.ok;
    } catch (error) {
      console.error("Setting the frame's clock failed:", error);
      return false;
    }
  }

  // Switch between the owner's network ("sta", with { ssid, password }) and the
  // standalone hotspot ("hotspot"). The frame tries the network first and
  // restarts into the new mode.
  async function switchWifiMode(mode, network = {}) {
    try {
      const response = await fetch(`${API_BASE}/api/wifi/mode`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ mode, ...network }),
      });
      const data = await response.json().catch(() => ({}));
      if (!response.ok) {
        return { success: false, message: data.error || `Request failed (${response.status})` };
      }
      if (data.restart === true) useAppStore().frameMoved = true;
      // Switching to the hotspot also names its network and new password
      return {
        success: true,
        restart: data.restart === true,
        ssid: data.ssid,
        password: data.password,
      };
    } catch (error) {
      console.error("Switching the WiFi mode failed:", error);
      return { success: false, message: "Could not reach the frame" };
    }
  }

  async function factoryReset() {
    try {
      const response = await fetch(`${API_BASE}/api/factory-reset`, {
        method: "POST",
      });

      if (response.ok) {
        return {
          success: true,
          message:
            "Factory reset successful. The frame is restarting... Connect to the 'PhotoFrame' WiFi network to reconfigure.",
        };
      } else {
        return { success: false, message: "Failed to perform factory reset" };
      }
    } catch (error) {
      console.error("Error performing factory reset:", error);
      return { success: false, message: "Error performing factory reset" };
    }
  }

  // The schedule URLs the frame has saved, which it may be asked to trust
  const savedScheduleUrls = computed(() =>
    (originalConfig.value.rotate_schedules || []).map((s) => s.url).filter(Boolean)
  );

  // When the frame changes its picture, as saved on it; null until it is read
  const savedRotation = computed(() => {
    const { auto_rotate, rotate_schedules, rotation_mode, image_url } = originalConfig.value;
    if (!rotate_schedules) return null;
    // Older firmware has one source for all of them
    const schedules = frameSchedules.value
      ? rotate_schedules
      : rotate_schedules.map((s) => ({ ...s, source: rotation_mode, url: image_url }));
    return { on: !!auto_rotate, schedules };
  });

  return {
    activeSettingsTab,
    frameSchedules,
    savedScheduleUrls,
    savedRotation,
    params,
    deviceSettings,
    savedTimezone,
    appliedOrientation,
    palette,
    preset,
    presetNames,
    applyPreset,
    loadSettings,
    loadDeviceSettings,
    isImageUrlSaved,
    saveDeviceSettings,
    hasUnsavedChanges,

    loadPalette,
    saveSettings,
    savePalette,
    factoryReset,
    clockSets,
    syncClockFromBrowser,
    switchWifiMode,
    changeWifiNetwork,
  };
});
