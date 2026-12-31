<script setup>
import { ref, computed, watch, onMounted, onUnmounted } from "vue";
import { useSettingsStore, useAppStore } from "../stores";
import { pinnedServers } from "../stores/settings";
import PaletteCalibration from "./PaletteCalibration.vue";
import GrayscaleCalibration from "./GrayscaleCalibration.vue";
import ProcessingControls from "./ProcessingControls.vue";
import RotationSchedule from "./RotationSchedule.vue";
import LastCrash from "./LastCrash.vue";
import OtaUpdate from "./OtaUpdate.vue";
import PanelSelect from "./PanelSelect.vue";
import TailscaleSettings from "./TailscaleSettings.vue";
import WifiModeCard from "./WifiModeCard.vue";
import { isValidCron } from "../utils/cron";
import { usualRotationOf } from "../utils/orientation";
import { TIMEZONES } from "../data/timezones";
import {
  APPROXIMATE_ZONES,
  CUSTOM_ZONE,
  FIXED_OFFSET_ZONE,
  TIMEZONE_MAX_BYTES,
  browserTimeZone,
  fixedOffsetLabel,
  ruleForZone,
  validateTimezone,
  zoneForRule,
} from "../utils/timezone";
import { shortNameHint } from "../utils/hostname";
import { wideEditOn } from "../utils/uiPrefs";
import { looksLikeConfigExport, settingsNotTakenIn } from "../utils/configImport";

const settingsStore = useSettingsStore();
const appStore = useAppStore();

// The device rejects the entire config request when any schedule rule is
// invalid, empty or over the 7-rule budget — gate saving on the same checks.
const scheduleValid = computed(() => {
  const rules = (settingsStore.deviceSettings.rotateSchedules || []).flatMap((s) => s.cron);
  return rules.length >= 1 && rules.length <= 7 && rules.every((r) => isValidCron(r));
});

// Time zone picker. The store holds only the POSIX rule the device applies;
// the IANA name shown here is derived from it and never leaves the browser.
const browserZone = browserTimeZone();
const browserZoneKnown = ruleForZone(browserZone) !== null;
const showAdvancedTz = ref(false);
const trustingCert = ref(false);
const trustCertResult = ref(null); // { ok, text }

// Re-runs the frame's trust decision for a saved URL, the first URL
// schedule's without one (needed after a self-signed server changed its
// certificate; saving an unchanged URL does nothing).
async function requestTrust(url) {
  const response = await fetch("/api/trust-certificate", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(url ? { url } : {}),
  });
  const data = await response.json().catch(() => ({}));
  if (!response.ok) {
    throw new Error(data.message || `HTTP ${response.status}`);
  }
  // Only the certificate state changed; a reload would discard unsaved edits.
  // Older firmware reports its one pin; newer whether this URL's server is pinned
  if (Array.isArray(data.ca_cert_servers)) {
    settingsStore.deviceSettings.caCertServers = data.ca_cert_servers;
    settingsStore.deviceSettings.caCertSet = data.ca_cert_servers.length > 0;
  } else {
    settingsStore.deviceSettings.caCertServers = pinnedServers(data);
    settingsStore.deviceSettings.caCertSet = !!data.ca_cert_set;
  }
  settingsStore.deviceSettings.caCertServer = data.ca_cert_server || "";
  settingsStore.deviceSettings.lastFetchError = "";
  return data.ca_cert_set ? "Certificate pinned." : "Verified by a public CA; no pin needed.";
}

// For a schedule's URL (#180)
async function trustScheduleUrl(url) {
  try {
    return { ok: true, text: await requestTrust(url) };
  } catch (error) {
    return { ok: false, text: error.message };
  }
}

async function trustCertificate() {
  trustingCert.value = true;
  trustCertResult.value = null;
  try {
    const text = await requestTrust();
    trustCertResult.value = { ok: true, text };
  } catch (error) {
    trustCertResult.value = { ok: false, text: error.message };
  } finally {
    trustingCert.value = false;
  }
}

const timezoneRule = computed(() => settingsStore.deviceSettings.timezone);
// Only an edited rule is checked: a value an older firmware let through must
// not block saving unrelated settings (the store sends changed fields only).
const timezoneError = computed(() =>
  timezoneRule.value === settingsStore.savedTimezone ? "" : validateTimezone(timezoneRule.value)
);
const approximateNote = computed(() => APPROXIMATE_ZONES[selectedZone.value] ?? "");

const selectedZone = computed({
  get: () => zoneForRule(timezoneRule.value, browserZone),
  set: (name) => {
    // The two sentinel entries stand for the rule already stored, and
    // clearing the field (null) is not a choice either.
    const rule = ruleForZone(name);
    if (rule !== null) settingsStore.deviceSettings.timezone = rule;
  },
});

const timezoneItems = computed(() => {
  const items = Object.keys(TIMEZONES).map((name) => ({ title: name, value: name }));
  if (selectedZone.value === FIXED_OFFSET_ZONE) {
    const label = `Fixed offset ${fixedOffsetLabel(timezoneRule.value)} (no DST)`;
    items.unshift({ title: label, value: FIXED_OFFSET_ZONE });
  } else if (selectedZone.value === CUSTOM_ZONE) {
    items.unshift({ title: "Custom rule", value: CUSTOM_ZONE });
  }
  return items;
});

// A rule no zone in the table produces can only be edited as text, so open
// the field for it. It stays open (even if typing passes through a rule that
// maps to a zone) until the user collapses it.
watch(
  selectedZone,
  (zone) => {
    if (zone === CUSTOM_ZONE) showAdvancedTz.value = true;
  },
  { immediate: true }
);

const saveBlocker = computed(() => {
  if (!scheduleValid.value) return "Fix the rotation schedule first (invalid or too many rules)";
  if (timezoneError.value) return "Fix the time zone rule first";
  if (!settingsStore.hasUnsavedChanges) return "No changes to save";
  return "";
});

// An update to install, or one that didn't go through: shown on the tab, whose
// content is hidden behind the others
const firmwareNotice = ref("");

// Device time. The device reports its local wall-clock time as text; tick it
// forward from there instead of re-deriving local time from the TZ rule,
// which would need a POSIX DST evaluator in the browser.
const deviceTime = ref("");
const syncingTime = ref(false);
let deviceLocalMs = null; // device wall-clock time, parsed as if it were UTC
let receivedAt = 0; // Date.now() when it was reported
let lastTickHour = null; // hour of the last tick, null right after a report
let tickInterval = null;

function updateDisplayTime() {
  if (deviceLocalMs === null) return;
  const now = new Date(deviceLocalMs + (Date.now() - receivedAt));
  // toISOString() prints in UTC, i.e. the wall-clock numbers we stored
  deviceTime.value = now.toISOString().slice(0, 19).replace("T", " ");
  // A DST rule moves the device's clock on an hour boundary, which ticking
  // forward can't reproduce, so ask the device again whenever the hour rolls
  // over. That also corrects any drift.
  const hour = now.getUTCHours();
  if (lastTickHour !== null && hour !== lastTickHour) fetchDeviceTime();
  lastTickHour = hour;
}

function setDeviceTime(data) {
  // "YYYY-MM-DD HH:MM:SS" in the device's zone
  const wallClock = Date.parse(`${String(data.time ?? "").replace(" ", "T")}Z`);
  deviceLocalMs = Number.isFinite(wallClock) ? wallClock : Number(data.timestamp) * 1000;
  receivedAt = Date.now();
  lastTickHour = null; // a report is authoritative, not a rollover
  updateDisplayTime();
}

async function fetchDeviceTime() {
  try {
    const response = await fetch("/api/time");
    if (response.ok) {
      setDeviceTime(await response.json());
    }
  } catch (error) {
    console.error("Failed to fetch device time:", error);
  }
}

async function syncTime() {
  syncingTime.value = true;
  try {
    // A hotspot frame has no time server: it takes this device's clock
    if (settingsStore.deviceSettings.wifiMode === "hotspot") {
      await settingsStore.syncClockFromBrowser(Date.now, true);
      return;
    }
    const response = await fetch("/api/time/sync", { method: "POST" });
    if (response.ok) {
      const data = await response.json();
      if (data.status === "success") {
        setDeviceTime(data);
      }
    }
  } catch (error) {
    console.error("Failed to sync time:", error);
  } finally {
    syncingTime.value = false;
  }
}

// The clock set from this device on loading a hotspot frame's settings
watch(() => settingsStore.clockSets, fetchDeviceTime);

onMounted(() => {
  fetchDeviceTime();
  // Tick every second to update display
  tickInterval = setInterval(updateDisplayTime, 1000);
});

onUnmounted(() => {
  if (tickInterval) {
    clearInterval(tickInterval);
  }
});

const tab = computed({
  get: () => settingsStore.activeSettingsTab,
  set: (val) => (settingsStore.activeSettingsTab = val),
});

const btWakeModes = [
  { value: "pulse", title: "Newbit XY-MBO26A · IO1 pulse" },
  { value: "link", title: "Newbit XY-MBO6BA · LINK" },
];
const wakeOnConnect = computed(() => settingsStore.deviceSettings.btWakeMode === "link");

function changeWakeModule(mode) {
  const settings = settingsStore.deviceSettings;
  if (settings.btWakeMode === mode) return;
  settings.btWakeMode = mode;
  settings.btWakeMac = "";
}

const btWakeOptions = computed(() =>
  settingsStore.deviceSettings.btWakePins.map((gpio, index) => ({
    value: gpio,
    title: index === 0 ? `Wake button (GPIO ${gpio})` : `GPIO ${gpio}`,
  }))
);

const haUrlHint = computed(
  () =>
    (appStore.systemInfo.tailscale_supported &&
      shortNameHint(settingsStore.deviceSettings.haUrl)) ||
    "Configure for dynamic image serving and battery level reporting"
);

const orientationOptions = computed(() => {
  const width = appStore.systemInfo.width || 800;
  const height = appStore.systemInfo.height || 480;
  const maxDim = Math.max(width, height);
  const minDim = Math.min(width, height);

  return [
    { title: `Landscape (${maxDim}×${minDim})`, value: "landscape" },
    { title: `Portrait (${minDim}×${maxDim})`, value: "portrait" },
  ];
});

// 90/270 would swap the panel's logical dimensions, which the streaming
// pipeline and dimensionless .epdgz payloads can't represent; portrait
// mounting is handled by the orientation setting instead
// How the board turns its picture when it hangs as it is meant to
const usualRotation = computed(() => usualRotationOf(appStore.systemInfo.board_name));
const upsideDown = computed({
  get: () => settingsStore.deviceSettings.displayRotationDeg !== usualRotation.value,
  set: (on) => {
    settingsStore.deviceSettings.displayRotationDeg = on
      ? 180 - usualRotation.value
      : usualRotation.value;
  },
});

const rotationModeOptions = computed(() => {
  // A standalone hotspot has no network to fetch an image from
  const options =
    settingsStore.deviceSettings.wifiMode === "hotspot" ? [] : [{ title: "URL", value: "url" }];
  if (appStore.systemInfo.sdcard_inserted || appStore.systemInfo.has_flash_storage) {
    options.unshift({ title: "Frame storage", value: "storage" });
  }
  return options;
});

// What a schedule may be set to: hotspot mode rotates from storage only while
// it lasts (wifi_mode_rotation), so a URL schedule is kept, not refused
const scheduleSourceOptions = computed(() => {
  const options = [{ title: "URL", value: "url" }];
  if (hasStorage.value) {
    options.unshift({ title: "Frame storage", value: "storage" });
  }
  return options;
});

// A frame before #180: one source for every rule, so its settings show
function usesSource(source) {
  return settingsStore.deviceSettings.rotationMode === source;
}
const hasStorage = computed(
  () => !!(appStore.systemInfo.sdcard_inserted || appStore.systemInfo.has_flash_storage)
);

const sdRotationModeOptions = [
  { title: "Random", value: "random" },
  { title: "In order", value: "sequential" },
];

const saving = ref(false);
const saveSuccess = ref(false);

function onPresetChange(preset) {
  if (preset !== "custom") {
    settingsStore.applyPreset(preset);
  }
}

function onParamsUpdate(newParams) {
  Object.assign(settingsStore.params, newParams);
}

const saveMessage = ref("");
const saveError = ref(false);

const showFactoryResetDialog = ref(false);
const resetting = ref(false);
const showImportDialog = ref(false);
const importData = ref(null);
const importFileName = ref("");

// GPIO5 is the Wake button on EE04 but a dedicated input on EE05.
// Never copy a module's address or wiring to a different frame.
function omitBluetoothWake(config) {
  for (const key of Object.keys(config ?? {})) {
    if (key.toLowerCase().startsWith("bt_wake_")) delete config[key];
  }
}

async function exportConfig() {
  try {
    const [configRes, processingRes, paletteRes, systemInfoRes] = await Promise.all([
      fetch("/api/config"),
      fetch("/api/settings/processing"),
      fetch("/api/settings/palette"),
      fetch("/api/system-info"),
    ]);

    const exported = {};

    if (configRes.ok) {
      const config = await configRes.json();
      // Remove sensitive fields
      delete config.wifi_password;
      omitBluetoothWake(config);
      exported.config = config;
    }
    if (processingRes.ok) exported.processing = await processingRes.json();
    if (paletteRes.ok) exported.palette = await paletteRes.json();
    if (systemInfoRes.ok) {
      // What the panel is, so photoframe-process / epaper-image-convert can
      // size and dither for it from this file alone (--device-config). Only
      // the identity fields: the rest of /api/system-info is runtime state.
      // Import ignores this block.
      const info = await systemInfoRes.json();
      exported.system_info = {
        board_name: info.board_name,
        display_type: info.display_type,
        width: info.width,
        height: info.height,
        version: info.version,
      };
    }

    const blob = new Blob([JSON.stringify(exported, null, 2)], { type: "application/json" });
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    const deviceName = settingsStore.deviceSettings.deviceName || "photoframe";
    a.download = `${deviceName.toLowerCase().replace(/\s+/g, "-")}-config.json`;
    a.click();
    URL.revokeObjectURL(url);
  } catch (error) {
    console.error("Failed to export config:", error);
  }
}

const downloadingLog = ref(false);

async function downloadDebugLog() {
  downloadingLog.value = true;
  try {
    const response = await fetch("/api/debug/log");
    if (!response.ok) {
      saveError.value = true;
      saveMessage.value = "No debug logs available";
      setTimeout(() => (saveError.value = false), 5000);
      return;
    }
    const blob = await response.blob();
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    const deviceName = settingsStore.deviceSettings.deviceName || "photoframe";
    a.download = `${deviceName.toLowerCase().replace(/\s+/g, "-")}-debug.log`;
    a.click();
    URL.revokeObjectURL(url);
  } catch (error) {
    console.error("Failed to download debug log:", error);
    saveError.value = true;
    saveMessage.value = "Failed to download debug logs";
    setTimeout(() => (saveError.value = false), 5000);
  } finally {
    downloadingLog.value = false;
  }
}

const clearingLog = ref(false);

async function clearDebugLog() {
  clearingLog.value = true;
  try {
    const response = await fetch("/api/debug/log", { method: "DELETE" });
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    saveSuccess.value = true;
    saveMessage.value = "Debug logs cleared";
    setTimeout(() => (saveSuccess.value = false), 3000);
  } catch (error) {
    console.error("Failed to clear debug logs:", error);
    saveError.value = true;
    saveMessage.value = "Failed to clear debug logs";
    setTimeout(() => (saveError.value = false), 5000);
  } finally {
    clearingLog.value = false;
  }
}

async function settingsNotTaken(config) {
  if (!config || typeof config !== "object") return [];
  try {
    const response = await fetch("/api/config");
    if (!response.ok) return [];
    return settingsNotTakenIn(config, await response.json());
  } catch {
    return []; // nothing to compare with: say nothing rather than guess
  }
}

function onImportFileSelected(event) {
  const file = event.target.files?.[0];
  if (!file) return;

  importFileName.value = file.name;
  const reader = new FileReader();
  reader.onload = (e) => {
    try {
      importData.value = JSON.parse(e.target.result);
      if (!looksLikeConfigExport(importData.value)) {
        importData.value = null;
        saveError.value = true;
        saveMessage.value = "This file is not a config export (it has no settings in it)";
        setTimeout(() => (saveError.value = false), 5000);
        return;
      }
      omitBluetoothWake(importData.value.config);
      showImportDialog.value = true;
    } catch {
      saveError.value = true;
      saveMessage.value = "Invalid JSON file";
      setTimeout(() => (saveError.value = false), 5000);
    }
  };
  reader.readAsText(file);
  // Reset input so the same file can be selected again
  event.target.value = "";
}

async function performImport() {
  if (!importData.value) return;

  showImportDialog.value = false;
  saving.value = true;

  try {
    // One at a time, config last: a config that sets the frame password
    // turns authentication on, and any request still in flight without
    // credentials would then be refused with a 401.
    const requests = [];
    if (importData.value.processing) {
      requests.push(["/api/settings/processing", "POST", importData.value.processing]);
    }
    if (importData.value.palette) {
      requests.push(["/api/settings/palette", "POST", importData.value.palette]);
    }
    if (importData.value.config) {
      requests.push(["/api/config", "PATCH", importData.value.config]);
    }
    for (const [url, method, body] of requests) {
      const response = await fetch(url, {
        method,
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(body),
      });
      if (!response.ok) {
        // the frame says why (an invalid rule, a WiFi network it cannot join, ...): show it
        let detail = "";
        try {
          detail = (await response.json()).message || "";
        } catch {
          // not JSON: the status alone
        }
        throw Object.assign(new Error(`${method} ${url} failed with HTTP ${response.status}`), {
          detail,
        });
      }
    }

    // Reload all settings from device
    await Promise.all([
      settingsStore.loadDeviceSettings(),
      settingsStore.loadSettings(),
      settingsStore.loadPalette(),
    ]);

    // The frame password is write-only: an export records only whether one
    // was set, and http_auth_enabled is informational to the firmware. So an
    // import can neither restore a password nor, deliberately, drop one --
    // silently opening a protected frame is the worse surprise. Compare what
    // the file says against what the device reports now and say so if they
    // differ, rather than claim the import reproduced the exported state.
    const importedAuth = importData.value.config?.http_auth_enabled;
    const deviceAuth = settingsStore.deviceSettings.httpAuthEnabled;
    let authNote = "";
    if (typeof importedAuth === "boolean" && importedAuth !== deviceAuth) {
      authNote = importedAuth
        ? " Exports never include the frame password: set it again under Network to require one."
        : " The frame password was left in place: turn it off under Network if you want the frame open.";
    }

    const notTaken = await settingsNotTaken(importData.value.config);
    const shown =
      notTaken.slice(0, 6).join(", ") +
      (notTaken.length > 6 ? ` and ${notTaken.length - 6} more` : "");
    const taken = notTaken.length
      ? `Config imported, but the frame does not report these as imported (wrong type or not accepted): ${shown}.`
      : "";
    saveSuccess.value = true;
    saveError.value = false;
    saveMessage.value = taken
      ? `${taken}${authNote}`
      : authNote
        ? `Config imported.${authNote}`
        : "Config imported successfully!";
    setTimeout(() => (saveSuccess.value = false), authNote || taken ? 10000 : 3000);
  } catch (error) {
    console.error("Failed to import config:", error);
    saveError.value = true;
    saveMessage.value = error.detail
      ? `Failed to import config: ${error.detail}`
      : "Failed to import config";
    setTimeout(() => (saveError.value = false), 5000);
  } finally {
    saving.value = false;
    importData.value = null;
  }
}

async function saveSettings() {
  saving.value = true;

  // Save processing settings first, then device settings. Not in parallel: the
  // device PATCH may switch on the HTTP password, after which any request
  // still in flight without credentials is refused with a 401.
  const processingSuccess = await settingsStore.saveSettings();
  const deviceResult = await settingsStore.saveDeviceSettings();

  saving.value = false;

  if (deviceResult.success && processingSuccess) {
    saveSuccess.value = true;
    saveError.value = false;
    saveMessage.value = deviceResult.message || "Settings saved!";
    setTimeout(() => (saveSuccess.value = false), 3000);

    // Refresh device time in case timezone changed
    await fetchDeviceTime();
  } else {
    // Show error message
    saveError.value = true;
    saveSuccess.value = false;
    saveMessage.value = deviceResult.message || "Failed to save settings";
    setTimeout(() => (saveError.value = false), 5000);
  }
}

async function performFactoryReset() {
  resetting.value = true;
  const result = await settingsStore.factoryReset();
  resetting.value = false;
  showFactoryResetDialog.value = false;

  if (result.success) {
    saveSuccess.value = true;
    saveError.value = false;
    saveMessage.value = result.message;
    setTimeout(() => (saveSuccess.value = false), 3000);
  } else {
    saveError.value = true;
    saveSuccess.value = false;
    saveMessage.value = result.message;
    setTimeout(() => (saveError.value = false), 5000);
  }
}
</script>

<template>
  <div>
    <v-card style="overflow: visible">
      <v-card-title class="d-flex align-center">
        <v-icon icon="mdi-cog" class="mr-2" />
        Settings
      </v-card-title>

      <v-tabs v-model="tab" color="primary" show-arrows density="compact">
        <v-tab value="general"> General </v-tab>
        <v-tab value="network"> Network </v-tab>
        <v-tab value="autoRotate"> Auto rotate </v-tab>
        <v-tab value="power"> Power </v-tab>
        <v-tab value="processing"> Image processing </v-tab>
        <v-tab value="ai"> AI generation </v-tab>
        <v-tab value="calibration">
          {{ appStore.isGrayscale ? "Grayscale" : "Palette" }}
        </v-tab>
        <v-tab value="firmware">
          <v-badge
            :model-value="!!firmwareNotice"
            :label="firmwareNotice"
            dot
            floating
            color="primary"
            style="line-height: inherit"
          >
            Firmware
          </v-badge>
        </v-tab>
        <v-tab value="maintenance"> Maintenance </v-tab>
      </v-tabs>

      <v-card-text>
        <v-tabs-window v-model="tab">
          <!-- General Tab -->
          <v-tabs-window-item value="general">
            <v-row class="mt-2">
              <v-col cols="12" md="6">
                <v-text-field
                  v-model="settingsStore.deviceSettings.deviceName"
                  label="Frame name"
                  variant="outlined"
                  hint="Used for mDNS hostname (e.g., 'Living Room Frame' → living-room-frame.local)"
                  persistent-hint
                />
              </v-col>
            </v-row>

            <v-row>
              <v-col cols="12" md="6">
                <v-select
                  v-model="settingsStore.deviceSettings.displayOrientation"
                  :items="orientationOptions"
                  item-title="title"
                  item-value="value"
                  label="Orientation"
                  variant="outlined"
                  hide-details
                />
              </v-col>
              <v-col cols="12" md="6">
                <v-switch
                  v-model="upsideDown"
                  label="Upside down"
                  hint="For a frame hung the other way up"
                  persistent-hint
                  color="primary"
                  density="compact"
                />
              </v-col>
            </v-row>

            <PanelSelect />

            <v-row>
              <v-col cols="12" md="6">
                <v-text-field
                  :model-value="deviceTime || 'Loading...'"
                  label="Frame time"
                  variant="outlined"
                  readonly
                  :hint="
                    settingsStore.deviceSettings.wifiMode === 'hotspot'
                      ? 'Click sync to set it from this device'
                      : 'Click sync to update from NTP server'
                  "
                  persistent-hint
                >
                  <template #append-inner>
                    <v-btn
                      icon
                      variant="text"
                      size="small"
                      :loading="syncingTime"
                      @click="syncTime"
                    >
                      <v-icon>mdi-sync</v-icon>
                      <v-tooltip activator="parent" location="top">{{
                        settingsStore.deviceSettings.wifiMode === "hotspot"
                          ? "Set from this device"
                          : "Sync NTP"
                      }}</v-tooltip>
                    </v-btn>
                  </template>
                </v-text-field>
              </v-col>
              <v-col cols="12" md="6">
                <!-- Its extras sit inside the field, as Device Time's sync does, so
                     the row stays one field and one hint line on each side -->
                <v-autocomplete
                  v-model="selectedZone"
                  :items="timezoneItems"
                  label="Time zone"
                  variant="outlined"
                  auto-select-first
                  :hint="`Auto rotate runs in this time zone · POSIX TZ rule: ${timezoneRule}`"
                  persistent-hint
                >
                  <template #append-inner>
                    <v-btn
                      v-if="browserZoneKnown"
                      icon
                      variant="text"
                      size="small"
                      :aria-label="`Use this browser's time zone (${browserZone})`"
                      :disabled="selectedZone === browserZone"
                      @mousedown.stop
                      @keydown.stop
                      @click.stop="selectedZone = browserZone"
                    >
                      <v-icon>mdi-web</v-icon>
                      <v-tooltip activator="parent" location="top">
                        Use this browser's time zone ({{ browserZone }})
                      </v-tooltip>
                    </v-btn>
                    <v-btn
                      icon
                      variant="text"
                      size="small"
                      aria-label="Advanced: POSIX TZ rule"
                      @mousedown.stop
                      @keydown.stop
                      @click.stop="showAdvancedTz = !showAdvancedTz"
                    >
                      <v-icon>mdi-pencil</v-icon>
                      <v-tooltip activator="parent" location="top"
                        >Edit the POSIX TZ rule</v-tooltip
                      >
                    </v-btn>
                  </template>
                </v-autocomplete>
                <div v-if="approximateNote" class="text-caption text-warning mt-1">
                  {{ approximateNote }}
                </div>
                <v-expand-transition>
                  <v-text-field
                    v-if="showAdvancedTz"
                    v-model="settingsStore.deviceSettings.timezone"
                    label="POSIX TZ rule"
                    variant="outlined"
                    density="compact"
                    class="mt-2"
                    :maxlength="TIMEZONE_MAX_BYTES"
                    :error-messages="timezoneError ? [timezoneError] : []"
                    hint="Any rule tzset() accepts, e.g. EST5EDT,M3.2.0,M11.1.0. A fixed offset is UTC-8 for eight hours ahead of UTC (POSIX inverts the sign)."
                    persistent-hint
                  />
                </v-expand-transition>
              </v-col>
            </v-row>
          </v-tabs-window-item>

          <!-- Network Tab -->
          <v-tabs-window-item value="network">
            <v-row class="mt-2">
              <v-col cols="12">
                <WifiModeCard />
              </v-col>
            </v-row>

            <v-row>
              <v-col cols="12" md="6">
                <v-select
                  v-model="settingsStore.deviceSettings.ipMode"
                  :items="[
                    { title: 'Automatic (DHCP)', value: 'dhcp' },
                    { title: 'Static', value: 'static' },
                  ]"
                  label="IP configuration"
                  variant="outlined"
                  hint="Applied on the next boot / wake"
                  persistent-hint
                />
              </v-col>
            </v-row>
            <v-row v-if="settingsStore.deviceSettings.ipMode === 'static'">
              <v-col cols="12" md="4">
                <v-text-field
                  v-model="settingsStore.deviceSettings.staticIp"
                  label="IP address"
                  variant="outlined"
                  placeholder="192.168.1.50"
                />
              </v-col>
              <v-col cols="12" md="4">
                <v-text-field
                  v-model="settingsStore.deviceSettings.staticNetmask"
                  label="Netmask"
                  variant="outlined"
                />
              </v-col>
              <v-col cols="12" md="4">
                <v-text-field
                  v-model="settingsStore.deviceSettings.staticGateway"
                  label="Gateway"
                  variant="outlined"
                  placeholder="192.168.1.1"
                />
              </v-col>
            </v-row>
            <v-row>
              <v-col cols="12" md="6">
                <v-text-field
                  v-model="settingsStore.deviceSettings.dnsServer"
                  label="DNS server"
                  variant="outlined"
                  :hint="
                    settingsStore.deviceSettings.ipMode === 'static'
                      ? 'Leave empty to use the gateway'
                      : 'Optional override; leave empty to use DHCP-provided DNS'
                  "
                  persistent-hint
                />
              </v-col>
              <v-col cols="12" md="6">
                <v-text-field
                  v-model="settingsStore.deviceSettings.ntpServer"
                  label="NTP server"
                  variant="outlined"
                  hint="e.g., pool.ntp.org, cn.pool.ntp.org, or a local IP"
                  persistent-hint
                />
              </v-col>
            </v-row>
            <v-switch
              v-model="settingsStore.deviceSettings.httpAuthEnabled"
              label="Password protection"
              color="primary"
              class="mt-6"
              hide-details
            />
            <div class="text-caption text-medium-emphasis mb-2">
              Off by default. Most frames sit on a trusted home network, where this is unnecessary.
            </div>
            <v-text-field
              v-if="settingsStore.deviceSettings.httpAuthEnabled"
              v-model="settingsStore.deviceSettings.httpPassword"
              :label="
                settingsStore.deviceSettings.httpAuthEnabled &&
                settingsStore.deviceSettings.httpPassword === '' &&
                settingsStore.deviceSettings.httpAuthWasEnabled
                  ? 'Password (set \u2014 leave blank to keep)'
                  : 'Password'
              "
              type="password"
              maxlength="63"
              variant="outlined"
              hint="Any username is accepted; the password is the whole credential."
              persistent-hint
              class="mt-2"
            />
            <v-alert
              v-if="settingsStore.deviceSettings.httpAuthEnabled"
              type="warning"
              variant="tonal"
              density="compact"
              class="mt-3"
            >
              Enter the same password in the photoframe server, the Home Assistant integration and
              the mobile app, or they will stop syncing with this frame; older versions of them
              cannot send it at all. It is also sent unencrypted over plain HTTP &mdash; it guards
              against casual access on a shared network, not against someone who can capture your
              traffic.
            </v-alert>
            <TailscaleSettings v-if="appStore.systemInfo.tailscale_supported" />

            <div class="text-subtitle-1 mt-6 mb-4">Home Assistant</div>
            <v-text-field
              v-model="settingsStore.deviceSettings.haUrl"
              label="Home Assistant URL"
              variant="outlined"
              placeholder="http://homeassistant.local:8123"
              :hint="haUrlHint"
              persistent-hint
            />

            <template v-if="settingsStore.deviceSettings.statusUrl !== null">
              <div class="text-subtitle-1 mt-6 mb-4">Status updates</div>
              <v-text-field
                v-model="settingsStore.deviceSettings.statusUrl"
                label="Status update URL"
                variant="outlined"
                placeholder="http://server.local:9607/api/frame-status"
                maxlength="255"
                hint="Optional. The frame tells this address when it is online, when it goes to sleep, and its battery level and firmware version. The PhotoFrame server fills in its own."
                persistent-hint
              />
            </template>
          </v-tabs-window-item>

          <!-- Auto Rotate Tab -->
          <v-tabs-window-item value="autoRotate">
            <v-switch
              v-model="settingsStore.deviceSettings.autoRotate"
              label="Auto rotate"
              color="primary"
              class="mb-2"
              hide-details
            />

            <!-- Nothing here applies while auto-rotate is off -->
            <v-expand-transition>
              <!-- When it rotates, then what it shows -->
              <div v-if="settingsStore.deviceSettings.autoRotate" class="ml-sm-10">
                <RotationSchedule
                  v-model="settingsStore.deviceSettings.rotateSchedules"
                  :schedule-settings="settingsStore.frameSchedules"
                  :source-options="scheduleSourceOptions"
                  :can-save-downloads="hasStorage"
                  :ca-cert-servers="settingsStore.deviceSettings.caCertServers"
                  :saved-urls="settingsStore.savedScheduleUrls"
                  :trust="trustScheduleUrl"
                  :tailscale="!!appStore.systemInfo.tailscale_supported"
                />

                <v-alert
                  v-if="settingsStore.frameSchedules && settingsStore.deviceSettings.lastFetchError"
                  type="error"
                  variant="tonal"
                  density="compact"
                  class="mt-4"
                >
                  Last fetch error: {{ settingsStore.deviceSettings.lastFetchError }}
                </v-alert>

                <!-- A frame before #180: one source for every rule. Grouped like
                     the WiFi card -->
                <v-card v-if="!settingsStore.frameSchedules" variant="outlined" class="mt-6">
                  <v-card-title class="text-subtitle-1">Pictures</v-card-title>
                  <!-- Room for the first field's floating label -->
                  <v-card-text class="pt-2">
                    <v-select
                      v-model="settingsStore.deviceSettings.rotationMode"
                      :items="rotationModeOptions"
                      item-title="title"
                      item-value="value"
                      label="Source"
                      variant="outlined"
                      class="mb-4"
                    />

                    <v-expand-transition>
                      <div v-if="usesSource('storage')" class="mb-4">
                        <v-select
                          v-model="settingsStore.deviceSettings.sdRotationMode"
                          :items="sdRotationModeOptions"
                          item-title="title"
                          item-value="value"
                          label="Order"
                          variant="outlined"
                          hide-details
                        />
                      </div>
                    </v-expand-transition>

                    <v-expand-transition>
                      <div v-if="usesSource('url')" class="mb-4">
                        <v-text-field
                          v-model="settingsStore.deviceSettings.imageUrl"
                          label="Image URL"
                          variant="outlined"
                          hide-details
                          class="mb-4"
                        />

                        <div
                          v-if="settingsStore.deviceSettings.caCertSet"
                          class="mb-4 d-flex flex-column ga-1"
                        >
                          <v-chip
                            color="success"
                            size="small"
                            variant="tonal"
                            style="align-self: flex-start"
                          >
                            <v-icon start>mdi-check-circle</v-icon>
                            Certificate pinned
                          </v-chip>
                          <div class="text-caption text-medium-emphasis">
                            No public CA vouches for this server, so its own certificate is pinned.
                            If the server moves to a publicly trusted certificate the pin is dropped
                            by itself; after a self-signed certificate changes, use Trust
                            certificate below to accept the new one.
                          </div>
                        </div>

                        <div
                          v-if="settingsStore.deviceSettings.imageUrl?.startsWith('https://')"
                          class="mb-4 d-flex flex-wrap align-center ga-2"
                        >
                          <v-btn
                            variant="tonal"
                            size="small"
                            prepend-icon="mdi-certificate"
                            :loading="trustingCert"
                            :disabled="!settingsStore.isImageUrlSaved()"
                            @click="trustCertificate"
                          >
                            Trust certificate
                          </v-btn>
                          <span
                            v-if="!settingsStore.isImageUrlSaved()"
                            class="text-caption text-medium-emphasis"
                          >
                            Save the URL first.
                          </span>
                          <span
                            v-else-if="trustCertResult"
                            class="text-caption"
                            :class="trustCertResult.ok ? 'text-success' : 'text-error'"
                          >
                            {{ trustCertResult.text }}
                          </span>
                        </div>

                        <v-alert
                          v-if="settingsStore.deviceSettings.lastFetchError"
                          type="error"
                          variant="tonal"
                          density="compact"
                          class="mb-4"
                        >
                          Last fetch error: {{ settingsStore.deviceSettings.lastFetchError }}
                        </v-alert>

                        <v-checkbox
                          v-if="hasStorage"
                          v-model="settingsStore.deviceSettings.saveDownloadedImages"
                          label="Save downloaded images to Downloads album"
                          color="primary"
                          class="mb-8"
                          hide-details
                        />

                        <v-text-field
                          v-model="settingsStore.deviceSettings.accessToken"
                          label="Access token"
                          variant="outlined"
                          hint="Sent as Authorization: Bearer"
                          persistent-hint
                          class="mt-4"
                        />

                        <v-row class="mt-4">
                          <v-col cols="12" md="6">
                            <v-text-field
                              v-model="settingsStore.deviceSettings.httpHeaderKey"
                              label="Custom header name"
                              variant="outlined"
                            />
                          </v-col>
                          <v-col cols="12" md="6">
                            <v-text-field
                              v-model="settingsStore.deviceSettings.httpHeaderValue"
                              label="Custom header value"
                              variant="outlined"
                            />
                          </v-col>
                        </v-row>
                      </div>
                    </v-expand-transition>
                  </v-card-text>
                </v-card>
              </div>
            </v-expand-transition>
          </v-tabs-window-item>

          <!-- Power Tab -->
          <v-tabs-window-item value="power">
            <v-switch
              v-model="settingsStore.deviceSettings.deepSleepEnabled"
              label="Deep sleep"
              color="primary"
              hide-details
              class="mb-4"
            />

            <v-expand-transition>
              <v-alert
                v-if="!settingsStore.deviceSettings.deepSleepEnabled"
                type="warning"
                variant="tonal"
              >
                <strong>Power consumption notice</strong><br />
                Disabling deep sleep keeps the HTTP server accessible but significantly increases
                power consumption. Only disable if permanently powered via USB.
              </v-alert>
            </v-expand-transition>

            <v-divider class="my-4" />

            <template v-if="btWakeOptions.length">
              <v-switch
                v-model="settingsStore.deviceSettings.btWakeEnabled"
                label="Bluetooth wake"
                color="primary"
                :hint="
                  settingsStore.deviceSettings.btWakeBuiltin
                    ? 'Use the built-in Bluetooth radio to wake the frame for Wi-Fi access (experimental).'
                    : 'Use an external Bluetooth module to wake the frame for Wi-Fi access.'
                "
                persistent-hint
                class="mb-4"
              />
              <template v-if="settingsStore.deviceSettings.btWakeEnabled">
                <template v-if="!settingsStore.deviceSettings.btWakeBuiltin">
                  <v-select
                    v-if="settingsStore.deviceSettings.btWakeMode !== null"
                    :model-value="settingsStore.deviceSettings.btWakeMode"
                    :items="btWakeModes"
                    label="Bluetooth module"
                    variant="outlined"
                    hint="Changing modules clears the saved Bluetooth address."
                    persistent-hint
                    class="mb-4"
                    @update:model-value="changeWakeModule"
                  />
                  <v-alert v-if="wakeOnConnect" type="warning" variant="tonal" class="mb-4">
                    Any Bluetooth connection can wake the frame. Verify that LINK is low when idle
                    and high while connected before wiring it.
                  </v-alert>
                  <v-select
                    v-model="settingsStore.deviceSettings.btWakeGpio"
                    :items="btWakeOptions"
                    label="Wake GPIO"
                    variant="outlined"
                    hide-details
                  />
                  <v-alert
                    v-if="settingsStore.deviceSettings.btWakeGpio === btWakeOptions[0].value"
                    type="warning"
                    variant="tonal"
                    class="mt-3"
                  >
                    Use a pulse-limited open-drain inverter across Wake. Never connect
                    {{ wakeOnConnect ? "LINK" : "IO1" }} directly. A five-second hold can clear
                    Wi-Fi settings. The button still works when Bluetooth wake is off, so a wired
                    module can still wake the frame.
                  </v-alert>
                  <p v-else class="text-body-2 mt-3">
                    Use an accessible, unused 3.3 V input with a common ground.
                    <template v-if="wakeOnConnect"
                      >Disconnect after waking to release LINK.</template
                    >
                    <template v-else>Use a short high pulse from IO1, idle low.</template>
                  </p>
                </template>
                <v-text-field
                  v-model="settingsStore.deviceSettings.btWakeMac"
                  label="Module Bluetooth address (optional)"
                  placeholder="AA:BB:CC:DD:EE:FF"
                  hint="Use the BLE module’s MAC address for Home Assistant and PhotoFrame Server. The frame’s Wi-Fi address is different."
                  persistent-hint
                  variant="outlined"
                  autocomplete="off"
                  class="mt-4"
                />
              </template>
              <v-divider class="my-4" />
            </template>

            <v-switch
              v-model="settingsStore.deviceSettings.lowBatteryIndicator"
              label="Low battery badge"
              color="primary"
              hint="A small empty-battery icon in the top-right corner of the picture, drawn when the battery is at or below the threshold. Never shown on USB power or while charging."
              persistent-hint
              class="mb-4"
            />

            <v-slider
              v-model="settingsStore.deviceSettings.lowBatteryThreshold"
              :disabled="!settingsStore.deviceSettings.lowBatteryIndicator"
              aria-labelledby="low-battery-threshold-label"
              :min="5"
              :max="50"
              :step="5"
              thumb-label="always"
              color="primary"
              class="mt-6"
            >
              <!-- Vuetify doesn't tie its label to the slider thumb: name it here -->
              <template #label>
                <v-label id="low-battery-threshold-label" class="v-slider__label">
                  Low battery threshold
                </v-label>
              </template>
              <template #thumb-label="{ modelValue }"> {{ modelValue }}% </template>
            </v-slider>
          </v-tabs-window-item>

          <!-- Processing Tab -->
          <v-tabs-window-item value="processing">
            <div class="mt-2">
              <v-alert v-if="wideEditOn" type="info" variant="tonal" density="compact">
                Processing controls are shown next to the preview in wide-edit mode. Turn wide edit
                off (the split icon on the Upload card) to edit them here.
              </v-alert>
              <ProcessingControls
                v-else
                :params="settingsStore.params"
                :preset="settingsStore.preset"
                @update:params="onParamsUpdate"
                @update:preset="settingsStore.preset = $event"
                @preset-change="onPresetChange"
              />
            </div>
          </v-tabs-window-item>

          <!-- AI Generation Tab -->
          <v-tabs-window-item value="ai">
            <v-alert type="info" variant="tonal" density="compact" class="mt-2 mb-4">
              API keys are used for client-side AI image generation when uploading images.
            </v-alert>

            <v-text-field
              v-model="settingsStore.deviceSettings.aiCredentials.openaiApiKey"
              label="OpenAI API key"
              variant="outlined"
              type="password"
              placeholder="sk-..."
              hint="Get your API key at platform.openai.com"
              persistent-hint
              class="mb-4"
            >
              <template #message>
                Get your API key at
                <a
                  href="https://platform.openai.com/api-keys"
                  target="_blank"
                  class="text-primary text-decoration-none"
                  >platform.openai.com</a
                >
              </template>
            </v-text-field>

            <v-text-field
              v-model="settingsStore.deviceSettings.aiCredentials.googleApiKey"
              label="Google Gemini API key"
              variant="outlined"
              type="password"
              hint="Get your API key at aistudio.google.com"
              persistent-hint
              class="mb-4"
            >
              <template #message>
                Get your API key at
                <a
                  href="https://aistudio.google.com/app/apikey"
                  target="_blank"
                  class="text-primary text-decoration-none"
                  >aistudio.google.com</a
                >
              </template>
            </v-text-field>
          </v-tabs-window-item>

          <!-- Calibration Tab -->
          <v-tabs-window-item value="calibration">
            <GrayscaleCalibration v-if="appStore.isGrayscale" />
            <PaletteCalibration v-else />
          </v-tabs-window-item>

          <!-- Firmware Tab. Eager: it finds updates for the tab's dot, and an
               install or upload goes on while another tab is open -->
          <v-tabs-window-item value="firmware" eager>
            <OtaUpdate class="mt-2" @notice="firmwareNotice = $event" />
          </v-tabs-window-item>

          <!-- Maintenance Tab -->
          <v-tabs-window-item value="maintenance">
            <div class="text-subtitle-1 mt-2 mb-4">Settings backup</div>
            <v-row>
              <v-col cols="12">
                <v-btn variant="outlined" class="mr-2" @click="exportConfig">
                  <v-icon start>mdi-download</v-icon>
                  Export settings
                </v-btn>
                <v-btn variant="outlined" @click="$refs.importInput.click()">
                  <v-icon start>mdi-upload</v-icon>
                  Import settings
                </v-btn>
                <input
                  ref="importInput"
                  type="file"
                  accept=".json"
                  style="display: none"
                  @change="onImportFileSelected"
                />
              </v-col>
            </v-row>

            <v-divider class="my-6" />

            <div class="text-subtitle-1 mb-4">Debug log</div>
            <v-row>
              <v-col cols="12">
                <v-switch
                  v-model="settingsStore.deviceSettings.debugLogEnabled"
                  label="Keep a log"
                  color="primary"
                  hide-details
                  class="mb-2"
                />
                <v-expand-transition>
                  <v-alert
                    v-if="settingsStore.deviceSettings.debugLogEnabled"
                    type="info"
                    variant="tonal"
                    density="compact"
                    class="mb-4"
                  >
                    Serial console output is mirrored to the SD card, keeping only the most recent
                    lines. Takes effect after saving.
                  </v-alert>
                </v-expand-transition>
                <v-btn
                  variant="outlined"
                  class="mr-2"
                  :loading="downloadingLog"
                  @click="downloadDebugLog"
                >
                  <v-icon start>mdi-download</v-icon>
                  Download logs
                </v-btn>
                <v-btn variant="outlined" :loading="clearingLog" @click="clearDebugLog">
                  <v-icon start>mdi-delete</v-icon>
                  Clear logs
                </v-btn>
              </v-col>
            </v-row>

            <v-divider class="my-6" />

            <LastCrash />

            <div class="text-subtitle-1 mb-4">Factory reset</div>
            <v-row>
              <v-col cols="12">
                <v-btn color="error" variant="outlined" @click="showFactoryResetDialog = true">
                  <v-icon start>mdi-restore-alert</v-icon>
                  Factory reset
                </v-btn>
              </v-col>
            </v-row>
          </v-tabs-window-item>
        </v-tabs-window>
      </v-card-text>

      <!-- The Firmware tab saves each choice as it is made -->
      <v-card-actions v-if="tab !== 'firmware'" class="px-4 pb-4">
        <v-spacer />
        <v-fade-transition>
          <v-chip v-if="saveSuccess" color="success" variant="tonal">
            <v-icon icon="mdi-check" start />
            {{ saveMessage || "Settings saved!" }}
          </v-chip>
          <v-chip v-else-if="saveError" color="error" variant="tonal">
            <v-icon icon="mdi-alert-circle" start />
            {{ saveMessage || "Failed to save settings" }}
          </v-chip>
        </v-fade-transition>
        <v-tooltip :text="saveBlocker" location="top" :disabled="!saveBlocker">
          <template #activator="{ props: tooltipProps }">
            <span v-bind="tooltipProps">
              <v-btn
                color="primary"
                :loading="saving"
                :disabled="!!saveBlocker"
                @click="saveSettings"
              >
                <v-icon icon="mdi-content-save" start />
                Save settings
              </v-btn>
            </span>
          </template>
        </v-tooltip>
      </v-card-actions>
    </v-card>

    <!-- Factory Reset Confirmation Dialog -->
    <v-dialog v-model="showFactoryResetDialog" max-width="500">
      <v-card>
        <v-card-title class="text-h5 text-error">
          <v-icon icon="mdi-alert" class="mr-2" />
          Confirm factory reset
        </v-card-title>
        <v-card-text>
          <v-alert type="error" variant="tonal" class="mb-4">
            <div class="text-subtitle-2 mb-2">This action is irreversible!</div>
            <div class="text-body-2">
              All of the frame's settings will be permanently erased, including:
            </div>
            <ul class="mt-2">
              <li>WiFi credentials</li>
              <li>Image processing settings</li>
              <li>Frame configuration</li>
              <li>All custom settings</li>
            </ul>
          </v-alert>
          <div class="text-body-1 mb-3">
            The frame will restart and return to factory defaults. Are you sure you want to
            continue?
          </div>
          <v-alert type="info" variant="tonal" density="compact">
            <div class="text-body-2">
              <strong>After reset:</strong> The frame will create a WiFi access point named
              <strong>"PhotoFrame"</strong>. Connect to it from your phone or computer to restart
              the provisioning process.
            </div>
          </v-alert>
        </v-card-text>
        <v-card-actions>
          <v-spacer />
          <v-btn variant="text" @click="showFactoryResetDialog = false">Cancel</v-btn>
          <v-btn color="error" variant="flat" :loading="resetting" @click="performFactoryReset">
            Reset frame
          </v-btn>
        </v-card-actions>
      </v-card>
    </v-dialog>
    <!-- Import Config Confirmation Dialog -->
    <v-dialog v-model="showImportDialog" max-width="500">
      <v-card>
        <v-card-title>
          <v-icon icon="mdi-upload" class="mr-2" />
          Import settings
        </v-card-title>
        <v-card-text>
          <v-alert type="warning" variant="tonal" class="mb-4">
            This will overwrite your current settings with the imported config.
          </v-alert>
          <div class="text-body-2 mb-2">
            File: <strong>{{ importFileName }}</strong>
          </div>
          <div v-if="importData" class="text-body-2">
            Sections to import:
            <ul class="mt-1 ml-4">
              <li v-if="importData.config">Frame settings</li>
              <li v-if="importData.processing">Processing settings</li>
              <li v-if="importData.palette">Palette calibration</li>
            </ul>
          </div>
        </v-card-text>
        <v-card-actions>
          <v-spacer />
          <v-btn variant="text" @click="showImportDialog = false">Cancel</v-btn>
          <v-btn color="primary" variant="flat" @click="performImport"> Import </v-btn>
        </v-card-actions>
      </v-card>
    </v-dialog>
  </div>
</template>

<style scoped></style>
