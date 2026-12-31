import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { nextTick } from "vue";
import { createPinia, setActivePinia } from "pinia";
import { getDefaultParams, getPreset } from "@aitjcize/epaper-image-convert";
import { useAppStore } from "./app.js";
import { useSettingsStore } from "./settings.js";
import { fakeFetch, jsonResponse, textResponse } from "../test/fakeFetch.js";
import { SCHEDULE_SETTINGS } from "../utils/cron";

// A schedule as the frame reports it
const sched = (o) => ({ id: "", cron: ["0 */12 *"], ...SCHEDULE_SETTINGS, ...o });

// GET /api/config of a frame on its defaults
const CONFIG = {
  device_name: "PhotoFrame",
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
  auto_rotate: true,
  rotate_cron: ["0 */12 *"],
  rotate_schedules: [
    sched({
      id: "00000000",
      url: "https://images.example/photo",
      save_downloaded_images: true,
      manage_config: true,
    }),
  ],
  rotation_mode: "storage",
  sd_rotation_mode: "random",
  image_url: "https://images.example/photo",
  ca_cert_set: false,
  access_token: "",
  http_auth_enabled: false,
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

// float32 as the frame stores it
const f32 = (params) =>
  Object.fromEntries(
    Object.entries(params).map(([k, v]) => [k, typeof v === "number" ? Math.fround(v) : v])
  );

async function loadedStore(routes = {}, config = CONFIG) {
  const fetch = fakeFetch({ "GET /api/config": config, ...routes });
  vi.stubGlobal("fetch", fetch);
  const store = useSettingsStore();
  await store.loadDeviceSettings();
  fetch.reset();
  return { store, fetch };
}

beforeEach(() => {
  setActivePinia(createPinia());
  vi.spyOn(console, "log").mockImplementation(() => {});
  vi.spyOn(console, "error").mockImplementation(() => {});
});

afterEach(() => {
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe("loadDeviceSettings", () => {
  it("maps the frame's config to the form", async () => {
    const { store } = await loadedStore(
      {},
      {
        ...CONFIG,
        device_name: "Hall",
        rotate_cron: ["0 8 *", "0 20 *"],
        rotate_schedules: [
          { id: "3f9a12c4", cron: ["0 8 *", "0 20 *"], source: "url", url: "http://a/" },
        ],
        display_rotation_deg: 0,
        http_auth_enabled: true,
        openai_api_key: "sk",
        timezone: "CET-1CEST,M3.5.0,M10.5.0/3",
        display_orientation: "portrait",
      }
    );
    const s = store.deviceSettings;
    expect(s).toMatchObject({
      deviceName: "Hall",
      rotateSchedules: [
        { id: "3f9a12c4", cron: ["0 8 *", "0 20 *"], source: "url", url: "http://a/" },
      ],
      displayRotationDeg: 0,
      httpAuthEnabled: true,
      httpAuthWasEnabled: true,
      httpPassword: "",
      wifiPassword: "",
      timezone: "CET-1CEST,M3.5.0,M10.5.0/3",
    });
    expect(s.aiCredentials.openaiApiKey).toBe("sk");
    expect(store.savedTimezone).toBe("CET-1CEST,M3.5.0,M10.5.0/3");
    expect(store.appliedOrientation).toBe("portrait");
  });

  it("fills what an older firmware leaves out with the defaults", async () => {
    const { store } = await loadedStore({}, { wifi_ssid: "x", rotate_cron: [] });
    expect(store.deviceSettings).toMatchObject({
      autoRotate: false,
      rotateSchedules: [sched()],
      displayRotationDeg: 180,
      deepSleepEnabled: true,
      lowBatteryIndicator: true,
      lowBatteryThreshold: 10,
      rotationMode: "storage",
      timezone: "UTC0",
      ipMode: "dhcp",
      staticNetmask: "255.255.255.0",
      imageUrl: "",
    });
  });

  it("ignores an HTML answer (the dev server without a frame)", async () => {
    const { store } = await loadedStore({ "GET /api/config": textResponse("<html>", 200) });
    expect(store.deviceSettings.wifiSsid).toBe("");
  });
});

describe("isImageUrlSaved", () => {
  it("compares the form's URL with the frame's", async () => {
    const { store } = await loadedStore();
    expect(store.isImageUrlSaved()).toBe(true);
    store.deviceSettings.imageUrl = "https://other.example/";
    expect(store.isImageUrlSaved()).toBe(false);
  });
});

describe("Bluetooth wake", () => {
  it.each([0, 5])("keeps Wake GPIO %i and only patches changed fields", async (wake) => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      {
        ...CONFIG,
        bt_wake_pins: [wake, 14],
        bt_wake_gpio: wake,
        bt_wake_enabled: false,
        bt_wake_mac: "",
      }
    );
    expect(store.deviceSettings.btWakeGpio).toBe(wake);
    store.deviceSettings.btWakeEnabled = true;
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({ bt_wake_enabled: true });
    store.deviceSettings.btWakeGpio = 14;
    await store.saveDeviceSettings();
    expect(fetch.calls[1].body).toEqual({ bt_wake_gpio: 14 });
    expect((await store.saveDeviceSettings()).message).toBe("No changes to save");
  });

  it("validates the module address and formats the bare AT+MAC? reply", async () => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      { ...CONFIG, bt_wake_pins: [5], bt_wake_gpio: 5, bt_wake_enabled: true, bt_wake_mac: "" }
    );
    store.deviceSettings.btWakeMac = "bad";
    expect((await store.saveDeviceSettings()).success).toBe(false);
    expect(fetch.calls).toHaveLength(0);
    store.deviceSettings.btWakeMac = "aabbcc001122";
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({ bt_wake_mac: "AA:BB:CC:00:11:22" });
    store.deviceSettings.btWakeMac = "";
    await store.saveDeviceSettings();
    expect(fetch.calls[1].body).toEqual({ bt_wake_mac: "" });
  });

  it.each(["pulse", "link"])("loads %s and sends only a changed mode", async (mode) => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      {
        ...CONFIG,
        bt_wake_pins: [5],
        bt_wake_gpio: 5,
        bt_wake_enabled: true,
        bt_wake_mac: "",
        bt_wake_mode: mode,
      }
    );
    expect(store.deviceSettings.btWakeMode).toBe(mode);
    expect((await store.saveDeviceSettings()).message).toBe("No changes to save");
    const next = mode === "link" ? "pulse" : "link";
    store.deviceSettings.btWakeMode = next;
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({ bt_wake_mode: next });
  });

  it.each([null, "unknown"])("omits unsupported wake mode %s", async (mode) => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      { ...CONFIG, bt_wake_pins: [5], bt_wake_enabled: true, bt_wake_mode: mode }
    );
    expect(store.deviceSettings.btWakePins).toEqual([]);
    store.deviceSettings.deepSleepEnabled = false;
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({ deep_sleep_enabled: false });
  });

  it("can disable wake without saving a hidden pin or incomplete address", async () => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      {
        ...CONFIG,
        bt_wake_pins: [5, 14],
        bt_wake_gpio: 5,
        bt_wake_enabled: true,
        bt_wake_mac: "AA:BB:CC:00:11:22",
      }
    );
    store.deviceSettings.btWakeGpio = 14;
    store.deviceSettings.btWakeMac = "AA:BB:";
    store.deviceSettings.btWakeEnabled = false;
    expect((await store.saveDeviceSettings()).success).toBe(true);
    expect(fetch.calls[0].body).toEqual({ bt_wake_enabled: false });
    expect((await store.saveDeviceSettings()).message).toBe("No changes to save");
  });

  it("omits module settings without board support", async () => {
    const { store, fetch } = await loadedStore({ "PATCH /api/config": { status: "success" } });
    store.deviceSettings.btWakeEnabled = true;
    store.deviceSettings.deepSleepEnabled = false;
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({ deep_sleep_enabled: false });
  });
});

describe("schedules (#180)", () => {
  it("a frame that reports only rotate_cron gets a schedule per rule", async () => {
    const { store } = await loadedStore(
      {},
      { ...CONFIG, rotate_cron: ["0 8 *", "0 20 *"], rotate_schedules: undefined }
    );
    expect(store.deviceSettings.rotateSchedules).toEqual([
      sched({ cron: ["0 8 *"] }),
      sched({ cron: ["0 20 *"] }),
    ]);
    expect(store.frameSchedules).toBe(false);
    expect((await loadedStore()).store.frameSchedules).toBe(true);
  });

  it("sends the schedules when they change, and nothing when they don't", async () => {
    const { store, fetch } = await loadedStore({ "PATCH /api/config": { status: "success" } });
    store.deviceSettings.rotateSchedules[0].source = "url";
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({
      rotate_schedules: [{ ...CONFIG.rotate_schedules[0], source: "url" }],
    });
    expect((await store.saveDeviceSettings()).message).toBe("No changes to save");
  });

  it("never sends a frame with schedules the device-wide source settings", async () => {
    const { store, fetch } = await loadedStore({ "PATCH /api/config": { status: "success" } });
    Object.assign(store.deviceSettings, {
      rotationMode: "url",
      imageUrl: "http://other/",
      accessToken: "t",
      saveDownloadedImages: false,
      haUrl: "http://ha.lan:8123",
    });
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({ ha_url: "http://ha.lan:8123" });
    expect(store.savedScheduleUrls).toEqual(["https://images.example/photo"]);
  });

  it("sends the status update URL, but not to firmware without it", async () => {
    const old = await loadedStore();
    expect(old.store.deviceSettings.statusUrl).toBeNull();
    expect((await old.store.saveDeviceSettings()).message).toBe("No changes to save");

    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      { ...CONFIG, status_url: "" }
    );
    store.deviceSettings.statusUrl = " http://nas:9607/api/frame-status ";
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({ status_url: "http://nas:9607/api/frame-status" });
  });

  it("sends an older firmware rotate_cron too, and only when changed", async () => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      { ...CONFIG, rotate_schedules: undefined }
    );
    expect((await store.saveDeviceSettings()).message).toBe("No changes to save");
    store.deviceSettings.rotateSchedules = [sched({ cron: ["0 7 *", "30 12 *"] })];
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({
      rotate_schedules: [sched({ cron: ["0 7 *", "30 12 *"] })],
      rotate_cron: ["0 7 *", "30 12 *"],
    });
  });
});

describe("hasUnsavedChanges", () => {
  const PROCESSING = f32({
    ...getPreset("balanced"),
    scaleMode: "cover",
    backgroundColor: "white",
  });

  async function loaded() {
    const { store } = await loadedStore({
      "GET /api/settings/processing": PROCESSING,
      "POST /api/settings/processing": { status: "success" },
      "PATCH /api/config": { status: "success" },
    });
    await store.loadSettings();
    return store;
  }

  it("is false before the frame has answered, and just after", async () => {
    vi.stubGlobal("fetch", fakeFetch({ "GET /api/config": textResponse("", 500) }));
    const store = useSettingsStore();
    await store.loadDeviceSettings();
    expect(store.hasUnsavedChanges).toBe(false);
    expect((await loaded()).hasUnsavedChanges).toBe(false);
  });

  it.each([
    ["a setting", (s) => (s.deviceSettings.deviceName = "Hall")],
    ["a schedule's rule", (s) => (s.deviceSettings.rotateSchedules[0].cron = ["0 9 *"])],
    ["a WiFi password", (s) => (s.deviceSettings.wifiPassword = "hunter22")],
    // Saving says what is missing
    ["a frame password still to type", (s) => (s.deviceSettings.httpAuthEnabled = true)],
    ["image processing", (s) => (s.params.contrast = 1.7)],
  ])("sees %s", async (_, edit) => {
    const store = await loaded();
    edit(store);
    expect(store.hasUnsavedChanges).toBe(true);
  });

  it("is false again once put back or saved", async () => {
    const store = await loaded();
    store.deviceSettings.deviceName = "Hall";
    store.deviceSettings.deviceName = CONFIG.device_name;
    expect(store.hasUnsavedChanges).toBe(false);
    store.deviceSettings.deviceName = "Hall";
    store.params.contrast = 1.7;
    await store.saveSettings();
    await store.saveDeviceSettings();
    expect(store.hasUnsavedChanges).toBe(false);
  });

  it("takes the preset the frame has, stored as float32, for no change", async () => {
    const store = await loaded();
    store.applyPreset("balanced");
    expect(store.hasUnsavedChanges).toBe(false);
  });
});

describe("saveDeviceSettings", () => {
  it("does nothing when nothing changed", async () => {
    const { store, fetch } = await loadedStore();
    expect(await store.saveDeviceSettings()).toEqual({
      success: true,
      message: "No changes to save",
    });
    expect(fetch).not.toHaveBeenCalled();
  });

  it("sends only the changed fields, comparing schedules by value", async () => {
    const { store, fetch } = await loadedStore({ "PATCH /api/config": { status: "success" } });
    // A new array, same schedules
    store.deviceSettings.rotateSchedules = JSON.parse(JSON.stringify(CONFIG.rotate_schedules));
    store.deviceSettings.haUrl = "http://ha.lan:8123";
    store.deviceSettings.lowBatteryThreshold = 20;

    expect(await store.saveDeviceSettings()).toEqual({
      success: true,
      message: "Settings saved successfully",
    });
    expect(fetch.calls[0].body).toEqual({
      ha_url: "http://ha.lan:8123",
      low_battery_threshold: 20,
    });

    // saved values are the new baseline
    expect((await store.saveDeviceSettings()).message).toBe("No changes to save");
  });

  it("doesn't send the defaults the form fills in for fields the frame left empty", async () => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      { ...CONFIG, static_netmask: "", ntp_server: "" }
    );
    expect(store.deviceSettings.staticNetmask).toBe("255.255.255.0");
    expect((await store.saveDeviceSettings()).message).toBe("No changes to save");

    store.deviceSettings.ntpServer = "time.google.com";
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({ ntp_server: "time.google.com" });
  });

  it("sends the default netmask when switching to static addressing", async () => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      { ...CONFIG, static_netmask: "" }
    );
    store.deviceSettings.ipMode = "static";
    store.deviceSettings.staticIp = "192.168.1.50";
    store.deviceSettings.staticGateway = "192.168.1.1";
    await store.saveDeviceSettings();
    expect(fetch.calls[0].body).toEqual({
      ip_mode: "static",
      static_ip: "192.168.1.50",
      static_netmask: "255.255.255.0",
      static_gateway: "192.168.1.1",
    });
  });

  it("applies a saved orientation to the preview only once saved", async () => {
    const { store } = await loadedStore({ "PATCH /api/config": { status: "success" } });
    store.deviceSettings.displayOrientation = "portrait";
    expect(store.appliedOrientation).toBe("landscape");
    await store.saveDeviceSettings();
    expect(store.appliedOrientation).toBe("portrait");
  });

  it("refuses an edited time zone rule the frame cannot store", async () => {
    const { store, fetch } = await loadedStore();
    store.deviceSettings.timezone = "x".repeat(64);
    const result = await store.saveDeviceSettings();
    expect(result.success).toBe(false);
    expect(result.message).toMatch(/too long/);
    expect(fetch).not.toHaveBeenCalled();
  });

  it("does not re-check a stored rule it is not sending", async () => {
    const { store } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      { ...CONFIG, timezone: "Ünknown" }
    );
    store.deviceSettings.haUrl = "http://ha";
    expect((await store.saveDeviceSettings()).success).toBe(true);
  });

  it("records a new time zone as saved", async () => {
    const { store } = await loadedStore({ "PATCH /api/config": { status: "success" } });
    store.deviceSettings.timezone = "CST-8";
    await store.saveDeviceSettings();
    expect(store.savedTimezone).toBe("CST-8");
  });

  it("shows the frame's own reason for refusing", async () => {
    const { store } = await loadedStore({
      "PATCH /api/config": () =>
        jsonResponse({ status: "error", message: "Invalid cron expression: 61 * *" }, 400),
    });
    store.deviceSettings.rotateSchedules = [{ id: "", cron: ["61 * *"], source: "", url: "" }];
    expect(await store.saveDeviceSettings()).toEqual({
      success: false,
      message: "Invalid cron expression: 61 * *",
    });
    // not taken as the new baseline
    expect((await store.saveDeviceSettings()).message).toBe("Invalid cron expression: 61 * *");
  });

  it("reports a frame it cannot reach", async () => {
    const { store } = await loadedStore({ "PATCH /api/config": new TypeError("Failed to fetch") });
    store.deviceSettings.haUrl = "http://ha";
    expect(await store.saveDeviceSettings()).toEqual({
      success: false,
      message: "Error saving settings",
    });
  });
});

describe("device password", () => {
  // [auth on now, auth on before, typed password] -> what is sent or the error
  it.each([
    [false, false, "", { sent: undefined }],
    [false, true, "", { sent: "" }],
    [true, true, "", { sent: undefined }],
    [true, false, "", { error: "Enter a password to require one for this frame" }],
    [true, false, "s3cret", { sent: "s3cret" }],
    [true, true, "new-one", { sent: "new-one" }],
    [true, false, "🔒".repeat(16), { error: "Frame password is too long (max 63 bytes)" }],
    [true, false, "a".repeat(63), { sent: "a".repeat(63) }],
  ])("enabled=%s, was=%s, typed=%j", async (enabled, was, typed, expected) => {
    const { store, fetch } = await loadedStore(
      { "PATCH /api/config": { status: "success" } },
      { ...CONFIG, http_auth_enabled: was }
    );
    store.deviceSettings.httpAuthEnabled = enabled;
    store.deviceSettings.httpPassword = typed;
    store.deviceSettings.haUrl = "http://ha"; // so there is always something to save

    const result = await store.saveDeviceSettings();
    if (expected.error) {
      expect(result).toEqual({ success: false, message: expected.error });
      expect(fetch).not.toHaveBeenCalled();
      return;
    }
    expect(result.success).toBe(true);
    expect(fetch.calls[0].body.http_password).toBe(expected.sent);
    if (expected.sent !== undefined) {
      expect(store.deviceSettings.httpAuthWasEnabled).toBe(expected.sent !== "");
      expect(store.deviceSettings.httpPassword).toBe("");
    }
  });

  it("is never changed in the same save as WiFi", async () => {
    const { store, fetch } = await loadedStore();
    store.deviceSettings.wifiSsid = "Other";
    store.deviceSettings.httpAuthEnabled = true;
    store.deviceSettings.httpPassword = "pw";
    expect((await store.saveDeviceSettings()).message).toBe(
      "Change WiFi and the frame password in separate saves"
    );
    expect(fetch).not.toHaveBeenCalled();
  });
});

describe("WiFi change", () => {
  // The frame drops off the network while it switches, then comes back
  function wifiFrame(answers) {
    let polls = 0;
    return {
      "PATCH /api/config": new TypeError("network changed"),
      "GET /api/config": () => answers[Math.min(polls++, answers.length - 1)],
    };
  }

  async function saveWifi(store) {
    vi.useFakeTimers();
    const pending = store.saveDeviceSettings();
    await vi.runAllTimersAsync();
    return pending;
  }

  it("succeeds once the frame is back on the new network", async () => {
    const { store, fetch } = await loadedStore();
    fetch.mockImplementation(
      fakeFetch(
        wifiFrame([
          new TypeError("down"),
          new TypeError("down"),
          { ...CONFIG, wifi_ssid: "Office" },
        ])
      )
    );
    store.deviceSettings.wifiSsid = "Office";
    store.deviceSettings.wifiPassword = "pw";

    expect(await saveWifi(store)).toEqual({
      success: true,
      message: "WiFi settings updated successfully",
    });
    expect(store.deviceSettings.wifiSsid).toBe("Office");
  });

  it("says the frame went back when it returns on the old network", async () => {
    const { store, fetch } = await loadedStore();
    fetch.mockImplementation(fakeFetch(wifiFrame([CONFIG])));
    store.deviceSettings.wifiSsid = "Office";

    const result = await saveWifi(store);
    expect(result.success).toBe(false);
    expect(result.message).toMatch(/The frame went back to its previous network/);
    expect(store.deviceSettings.wifiSsid).toBe("HomeNet");
  });

  it("gives up after ten tries when the frame never comes back", async () => {
    const { store, fetch } = await loadedStore();
    const frame = fakeFetch(wifiFrame([new TypeError("down")]));
    fetch.mockImplementation(frame);
    store.deviceSettings.wifiSsid = "Office";

    const result = await saveWifi(store);
    expect(result.message).toMatch(/did not reconnect/);
    expect(frame.to("GET /api/config")).toHaveLength(10);
  });

  it("a password alone counts as a WiFi change", async () => {
    const { store, fetch } = await loadedStore();
    const frame = fakeFetch(wifiFrame([CONFIG]));
    fetch.mockImplementation(frame);
    store.deviceSettings.wifiPassword = "new-pass";

    // same SSID back: the frame reports it as reconnected
    expect((await saveWifi(store)).success).toBe(true);
    expect(frame.to("PATCH /api/config")[0].body).toEqual({ wifi_password: "new-pass" });
  });
});

describe("processing presets", () => {
  it("recognises a preset stored as float32", async () => {
    const vivid = getPreset("vivid");
    const fetch = fakeFetch({ "GET /api/settings/processing": f32(vivid) });
    vi.stubGlobal("fetch", fetch);
    const store = useSettingsStore();
    await store.loadSettings();
    await nextTick();
    expect(store.preset).toBe("vivid");
  });

  it("becomes custom once a value moves off every preset", async () => {
    const store = useSettingsStore();
    store.applyPreset("balanced");
    await nextTick();
    expect(store.preset).toBe("balanced");
    store.params.exposure = 1.37;
    await nextTick();
    expect(store.preset).toBe("custom");
  });

  it("copies a preset's processing values but not its name or description", () => {
    const store = useSettingsStore();
    store.applyPreset("soft");
    expect(store.params).toMatchObject({ contrast: 0.9, ditherAlgorithm: "stucki" });
    expect(store.params.title).toBeUndefined();
    expect(store.params.description).toBeUndefined();
    store.applyPreset("no-such-preset");
    expect(store.preset).toBe("soft");
  });
});

describe("saveSettings (processing)", () => {
  async function loaded(saved) {
    const fetch = fakeFetch({
      "GET /api/settings/processing": saved,
      "POST /api/settings/processing": { success: true },
    });
    vi.stubGlobal("fetch", fetch);
    const store = useSettingsStore();
    await store.loadSettings();
    fetch.reset();
    return { store, fetch };
  }

  it("skips the request when nothing changed", async () => {
    const { store, fetch } = await loaded({ ...getDefaultParams(), scaleMode: "cover" });
    expect(await store.saveSettings()).toBe(true);
    expect(fetch).not.toHaveBeenCalled();
  });

  it.each([
    ["a preset value", { exposure: 1.2 }],
    ["the scale mode", { scaleMode: "fit" }],
    ["the background", { backgroundColor: "black" }],
  ])("sends everything when %s changed, then counts it as saved", async (_n, change) => {
    const { store, fetch } = await loaded({
      ...getDefaultParams(),
      scaleMode: "cover",
      backgroundColor: "white",
    });
    Object.assign(store.params, change);
    expect(await store.saveSettings()).toBe(true);
    expect(fetch.calls[0].body).toMatchObject(change);
    fetch.reset();
    await store.saveSettings();
    expect(fetch).not.toHaveBeenCalled();
  });

  it("keeps the change pending when the frame refuses", async () => {
    const { store, fetch } = await loaded(getDefaultParams());
    fetch.mockImplementation(
      fakeFetch({ "POST /api/settings/processing": textResponse("Invalid JSON", 400) })
    );
    store.params.exposure = 1.5;
    expect(await store.saveSettings()).toBe(false);
    expect(await store.saveSettings()).toBe(false);
  });
});

describe("palette and reset", () => {
  it("loads the frame's palette, ignoring an HTML answer", async () => {
    const palette = { black_y: 0.01, white_y: 0.7, gamma: 1.3 };
    vi.stubGlobal("fetch", fakeFetch({ "GET /api/settings/palette": palette }));
    const store = useSettingsStore();
    await store.loadPalette();
    expect(store.palette).toEqual(palette);

    vi.stubGlobal("fetch", fakeFetch({ "GET /api/settings/palette": textResponse("<html>", 200) }));
    await store.loadPalette();
    expect(store.palette).toEqual(palette);
  });

  it("savePalette posts the store's palette", async () => {
    const fetch = fakeFetch({ "POST /api/settings/palette": { success: true } });
    vi.stubGlobal("fetch", fetch);
    const store = useSettingsStore();
    store.palette.red = { r: 1, g: 2, b: 3 };
    expect(await store.savePalette()).toBe(true);
    expect(fetch.calls[0].body.red).toEqual({ r: 1, g: 2, b: 3 });
  });

  it.each([
    [{ status: "success" }, true],
    [jsonResponse({ status: "error", message: "Failed to erase NVS" }, 500), false],
    [new TypeError("Failed to fetch"), false],
  ])("factoryReset reports the outcome", async (answer, success) => {
    vi.stubGlobal("fetch", fakeFetch({ "POST /api/factory-reset": answer }));
    const result = await useSettingsStore().factoryReset();
    expect(result.success).toBe(success);
    if (success) expect(result.message).toMatch(/'PhotoFrame' WiFi network/);
  });
});

describe("standalone hotspot (#90)", () => {
  const HOTSPOT = { ...CONFIG, wifi_mode: "hotspot" };
  const NOW_MS = Date.UTC(2026, 11, 11, 12, 0, 0);
  const NOW_S = NOW_MS / 1000;

  it("reads the mode, STA when an older firmware leaves it out", async () => {
    const { store } = await loadedStore();
    expect(store.deviceSettings.wifiMode).toBe("sta");
    const hotspot = await loadedStore({ "GET /api/time": { timestamp: 0 } }, HOTSPOT);
    expect(hotspot.store.deviceSettings.wifiMode).toBe("hotspot");
  });

  it("sets a hotspot frame's clock when it is more than a minute off", async () => {
    const fetch = fakeFetch({
      "GET /api/time": { timestamp: NOW_S - 3600 },
      "POST /api/time": { status: "success" },
    });
    vi.stubGlobal("fetch", fetch);
    const store = useSettingsStore();
    expect(await store.syncClockFromBrowser(() => NOW_MS)).toBe(true);
    expect(fetch.to("POST /api/time")[0].body).toEqual({ timestamp: NOW_S });
  });

  it("leaves a clock within a minute alone", async () => {
    const fetch = fakeFetch({ "GET /api/time": { timestamp: NOW_S - 30 } });
    vi.stubGlobal("fetch", fetch);
    expect(await useSettingsStore().syncClockFromBrowser(() => NOW_MS)).toBe(false);
    expect(fetch.to("POST /api/time")).toHaveLength(0);
  });

  it("syncs the clock on loading a hotspot frame's settings, not an STA one's", async () => {
    const routes = { "GET /api/time": { timestamp: 0 }, "POST /api/time": {} };
    const sta = fakeFetch({ "GET /api/config": CONFIG, ...routes });
    vi.stubGlobal("fetch", sta);
    await useSettingsStore().loadDeviceSettings();
    await vi.waitFor(() => expect(sta.calls.length).toBeGreaterThan(0));
    expect(sta.to("GET /api/time")).toHaveLength(0);

    setActivePinia(createPinia());
    const hotspot = fakeFetch({ "GET /api/config": HOTSPOT, ...routes });
    vi.stubGlobal("fetch", hotspot);
    await useSettingsStore().loadDeviceSettings();
    await vi.waitFor(() => expect(hotspot.to("POST /api/time")).toHaveLength(1));
  });

  it("a hotspot frame's settings save never sends a WiFi network", async () => {
    const { store, fetch } = await loadedStore(
      { "GET /api/time": { timestamp: 0 }, "POST /api/time": {}, "PATCH /api/config": {} },
      HOTSPOT
    );
    fetch.reset();
    store.deviceSettings.wifiSsid = "Other";
    store.deviceSettings.wifiPassword = "pw";
    store.deviceSettings.deviceName = "Den";
    await store.saveDeviceSettings();
    const sent = fetch.calls.find((c) => c.path === "/api/config" && c.method !== "GET");
    expect(sent.body).toEqual({ device_name: "Den" });
  });

  it("switches modes through /api/wifi/mode", async () => {
    const fetch = fakeFetch({ "POST /api/wifi/mode": { status: "success", restart: true } });
    vi.stubGlobal("fetch", fetch);
    const result = await useSettingsStore().switchWifiMode("sta", { ssid: "Home", password: "p" });
    expect(result).toEqual({ success: true, restart: true });
    expect(fetch.to("POST /api/wifi/mode")[0].body).toEqual({
      mode: "sta",
      ssid: "Home",
      password: "p",
    });
    // The frame is moving to another network: nothing left here to keep awake
    expect(useAppStore().frameMoved).toBe(true);
  });

  it("a switch the frame needed no restart for leaves it where it is", async () => {
    vi.stubGlobal("fetch", fakeFetch({ "POST /api/wifi/mode": { status: "success" } }));
    await useSettingsStore().switchWifiMode("hotspot");
    expect(useAppStore().frameMoved).toBe(false);
  });

  it.each([
    [jsonResponse({ error: "Could not join that network." }, 400), "Could not join that network."],
    [textResponse("oops", 500), "Request failed (500)"],
    [new TypeError("offline"), "Could not reach the frame"],
  ])("explains a refused mode switch", async (answer, message) => {
    vi.stubGlobal("fetch", fakeFetch({ "POST /api/wifi/mode": answer }));
    const result = await useSettingsStore().switchWifiMode("hotspot");
    expect(result).toEqual({ success: false, message });
  });
});
