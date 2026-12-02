import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { nextTick } from "vue";
import { createPinia, setActivePinia } from "pinia";
import { getDefaultParams, getPreset } from "@aitjcize/epaper-image-convert";
import { useSettingsStore } from "./settings.js";
import { fakeFetch, jsonResponse, textResponse } from "../test/fakeFetch.js";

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
  display_mirror: false,
  auto_rotate: true,
  rotate_cron: ["0 */12 *"],
  rotation_mode: "storage",
  sd_rotation_mode: "random",
  image_url: "https://loremflickr.com/800/480",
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
        display_rotation_deg: 0,
        display_mirror: true,
        http_auth_enabled: true,
        openai_api_key: "sk",
        timezone: "CET-1CEST,M3.5.0,M10.5.0/3",
        display_orientation: "portrait",
      }
    );
    const s = store.deviceSettings;
    expect(s).toMatchObject({
      deviceName: "Hall",
      rotateCron: ["0 8 *", "0 20 *"],
      displayRotationDeg: 0,
      displayMirror: true,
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
      rotateCron: ["0 */12 *"],
      displayRotationDeg: 180,
      displayMirror: false,
      deepSleepEnabled: true,
      lowBatteryIndicator: true,
      lowBatteryThreshold: 10,
      rotationMode: "storage",
      timezone: "UTC0",
      ipMode: "dhcp",
      staticNetmask: "255.255.255.0",
      imageUrl: "https://loremflickr.com/800/480",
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
    store.deviceSettings.rotateCron = ["0 */12 *"]; // a new array, same rules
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
    store.deviceSettings.rotateCron = ["61 * *"];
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
    [true, false, "", { error: "Enter a password to require one for this device" }],
    [true, false, "s3cret", { sent: "s3cret" }],
    [true, true, "new-one", { sent: "new-one" }],
    [true, false, "🔒".repeat(16), { error: "Device password is too long (max 63 bytes)" }],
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
      "Change WiFi and the device password in separate saves"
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
    expect(result.message).toMatch(/Device reverted to previous network/);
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

  it("a fresh grayscale frame starts on the grayscale preset", () => {
    const store = useSettingsStore();
    store.applyGrayscaleDefaultIfUntouched();
    expect(store.preset).toBe("grayscale");
    expect(store.params.colorMethod).toBe("lab");
  });

  it("a customised one keeps its settings", () => {
    const store = useSettingsStore();
    store.params.exposure = 1.3;
    store.applyGrayscaleDefaultIfUntouched();
    expect(store.params.exposure).toBe(1.3);
    expect(store.params.colorMethod).toBe(getDefaultParams().colorMethod);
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
