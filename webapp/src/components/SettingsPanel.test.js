// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import SettingsPanel from "./SettingsPanel.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { fakeFetch, jsonResponse, textResponse } from "../test/fakeFetch.js";
import { flushPromises, mountApp } from "../test/mount.js";

async function mounted(routes = {}) {
  const fetch = fakeFetch({
    "GET /api/time": { time: "2026-12-02 09:59:58", timestamp: 1796205598, timezone: "UTC0" },
    ...routes,
  });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(SettingsPanel);
  if (vi.isFakeTimers()) await vi.advanceTimersByTimeAsync(0);
  else await flushPromises();
  return { wrapper, fetch, setup: wrapper.vm.$.setupState };
}

beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(console, "error").mockImplementation(() => {});
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

it("only offers Bluetooth wake on capable frames and explains both wiring modes", async () => {
  const { wrapper, setup } = await mounted();
  const store = useSettingsStore();
  store.activeSettingsTab = "power";
  await wrapper.vm.$nextTick();
  expect(wrapper.text()).not.toContain("Bluetooth wake");
  Object.assign(store.deviceSettings, { btWakePins: [5, 14], btWakeGpio: 5 });
  await wrapper.vm.$nextTick();
  expect(wrapper.text()).toContain("Bluetooth wake");
  expect(wrapper.text()).not.toContain("Wake GPIO");
  store.deviceSettings.btWakeEnabled = true;
  await wrapper.vm.$nextTick();
  expect(setup.btWakeOptions.map((item) => item.value)).toEqual([5, 14]);
  expect(wrapper.text()).toContain("open-drain inverter");
  store.deviceSettings.btWakeGpio = 14;
  await wrapper.vm.$nextTick();
  expect(wrapper.text()).toContain("short high pulse");
  store.deviceSettings.btWakeMode = "pulse";
  store.deviceSettings.btWakeMac = "AA:BB:CC:DD:EE:FF";
  setup.changeWakeModule("pulse");
  expect(store.deviceSettings.btWakeMac).toBe("AA:BB:CC:DD:EE:FF");
  setup.changeWakeModule("link");
  await wrapper.vm.$nextTick();
  expect(store.deviceSettings.btWakeMac).toBe("");
  expect(wrapper.text()).toContain("release LINK");
  expect(wrapper.text()).not.toContain("IO1");
});

it("says that a short Home Assistant name does not use Tailscale", async () => {
  const { wrapper } = await mounted();
  const store = useSettingsStore();
  store.activeSettingsTab = "network";
  store.deviceSettings.haUrl = "http://agent-claw:8000";
  await wrapper.vm.$nextTick();
  expect(wrapper.text()).toContain("Configure for dynamic image serving");
  useAppStore().systemInfo = { ...useAppStore().systemInfo, tailscale_supported: true };
  await wrapper.vm.$nextTick();
  expect(wrapper.text()).toContain("“agent-claw” is looked up on your home network");
  store.deviceSettings.haUrl = "http://agent-claw.tail1.ts.net:8000";
  await wrapper.vm.$nextTick();
  expect(wrapper.text()).toContain("Configure for dynamic image serving");
});

describe("SettingsPanel device clock", () => {
  it("shows the frame's wall clock and ticks it forward", async () => {
    const { setup } = await mounted();
    expect(setup.deviceTime).toBe("2026-12-02 09:59:58");
    await vi.advanceTimersByTimeAsync(1000);
    expect(setup.deviceTime).toBe("2026-12-02 09:59:59");
  });

  it("asks the frame again when the hour rolls over (DST may have moved it)", async () => {
    const { fetch } = await mounted();
    expect(fetch.to("GET /api/time")).toHaveLength(1);
    await vi.advanceTimersByTimeAsync(1000);
    expect(fetch.to("GET /api/time")).toHaveLength(1);
    await vi.advanceTimersByTimeAsync(2000);
    expect(fetch.to("GET /api/time")).toHaveLength(2);
  });

  it("falls back to the timestamp when the wall clock cannot be read", async () => {
    const { setup } = await mounted({
      "GET /api/time": { time: "garbage", timestamp: 1796205598 },
    });
    expect(setup.deviceTime).toBe(
      new Date(1796205598 * 1000).toISOString().slice(0, 19).replace("T", " ")
    );
  });

  it("an NTP sync shows the synced time, a failed one leaves the clock alone", async () => {
    const { setup } = await mounted({
      "POST /api/time/sync": { status: "success", time: "2030-01-01 00:00:00", timestamp: 1 },
    });
    await setup.syncTime();
    expect(setup.deviceTime).toBe("2030-01-01 00:00:00");

    const failed = await mounted({
      "POST /api/time/sync": { status: "error", message: "Failed to trigger NTP sync" },
    });
    await failed.setup.syncTime();
    expect(failed.setup.deviceTime).toBe("2026-12-02 09:59:58");
  });
});

describe("SettingsPanel time zone", () => {
  it("Enter on a button inside the field is the button's, not the zone list's", async () => {
    const { wrapper, setup } = await mounted();
    const button = wrapper.find('[aria-label="Advanced: POSIX TZ rule"]');
    expect(button.exists()).toBe(true);
    await button.trigger("keydown", { key: "Enter" });
    expect(wrapper.find(".v-autocomplete--active-menu").exists()).toBe(false);
    await button.trigger("click");
    expect(setup.showAdvancedTz).toBe(true);
  });
});

const schedules = (...crons) => ({
  rotateSchedules: crons.map((cron) => ({ id: "", cron, source: "", url: "" })),
});

describe("SettingsPanel save gate", () => {
  it.each([
    [schedules(["61 * *"]), "Fix the rotation schedule first"],
    [schedules(), "Fix the rotation schedule first"],
    [schedules(Array(4).fill("0 * *"), Array(4).fill("0 * *")), "Fix the rotation schedule first"],
    [{ timezone: "" }, "Fix the time zone rule first"],
    [schedules(["0 */12 *"], ["0 7 *", "30 12 *"]), ""],
    [{}, "No changes to save"],
  ])("%j blocks saving with %j", async (patch, blocker) => {
    const { setup } = await mounted({ "GET /api/config": { rotate_cron: ["0 */12 *"] } });
    await useSettingsStore().loadDeviceSettings();
    Object.assign(useSettingsStore().deviceSettings, patch);
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.saveBlocker).toMatch(blocker ? new RegExp(`^${blocker}`) : /^$/);
  });
});

describe("SettingsPanel trust certificate", () => {
  it.each([
    [{ status: "success", ca_cert_set: true }, true, "Certificate pinned."],
    [{ status: "success", ca_cert_set: false }, true, "Verified by a public CA; no pin needed."],
    [
      jsonResponse({ status: "error", message: "Image URL is not an HTTPS URL" }, 400),
      false,
      "Image URL is not an HTTPS URL",
    ],
  ])("reports %j", async (answer, ok, text) => {
    const { setup } = await mounted({ "POST /api/trust-certificate": answer });
    const store = useSettingsStore();
    store.deviceSettings.lastFetchError = "Server certificate not trusted";
    await setup.trustCertificate();
    expect(setup.trustCertResult).toEqual({ ok, text });
    if (ok) {
      expect(store.deviceSettings.caCertSet).toBe(answer.ca_cert_set);
      expect(store.deviceSettings.lastFetchError).toBe("");
    } else {
      expect(store.deviceSettings.lastFetchError).toBe("Server certificate not trusted");
    }
  });
});

describe("SettingsPanel save", () => {
  it.each([
    [{ success: true, message: "Settings saved successfully" }, true, false],
    [{ success: true, message: "No changes to save" }, true, false],
    [{ success: false, message: "Invalid static IP address" }, false, true],
  ])("shows the store's verdict %j", async (result, success, error) => {
    const { setup } = await mounted();
    const store = useSettingsStore();
    vi.spyOn(store, "saveSettings").mockResolvedValue(true);
    vi.spyOn(store, "saveDeviceSettings").mockResolvedValue(result);
    await setup.saveSettings();
    expect([setup.saveSuccess, setup.saveError, setup.saveMessage]).toEqual([
      success,
      error,
      result.message,
    ]);
    // the verdict fades
    await vi.advanceTimersByTimeAsync(5000);
    expect(setup.saveSuccess || setup.saveError).toBe(false);
  });

  it("a refused processing save is a failure even when the config saved", async () => {
    const { setup } = await mounted();
    const store = useSettingsStore();
    vi.spyOn(store, "saveSettings").mockResolvedValue(false);
    vi.spyOn(store, "saveDeviceSettings").mockResolvedValue({ success: true, message: "ok" });
    await setup.saveSettings();
    expect(setup.saveError).toBe(true);
  });

  it.each([
    [{ success: true, message: "Factory reset successful" }, "saveSuccess"],
    [{ success: false, message: "Failed to perform factory reset" }, "saveError"],
  ])("factory reset reports %j", async (result, flag) => {
    const { setup } = await mounted();
    vi.spyOn(useSettingsStore(), "factoryReset").mockResolvedValue(result);
    setup.showFactoryResetDialog = true;
    await setup.performFactoryReset();
    expect(setup[flag]).toBe(true);
    expect(setup.saveMessage).toBe(result.message);
    expect(setup.showFactoryResetDialog).toBe(false);
  });
});

describe("SettingsPanel maintenance", () => {
  let downloads;
  beforeEach(() => {
    downloads = [];
    URL.createObjectURL = vi.fn((blob) => {
      downloads.push(blob);
      return "blob:download";
    });
    URL.revokeObjectURL = vi.fn();
    vi.spyOn(HTMLAnchorElement.prototype, "click").mockImplementation(function () {
      downloads.at(-1).filename = this.download;
    });
  });

  it("exports config, processing, palette and the panel, without the WiFi password or local wake wiring", async () => {
    const { setup } = await mounted({
      "GET /api/config": {
        device_name: "Hall Way",
        wifi_password: "x",
        auto_rotate: true,
        bt_wake_enabled: true,
        bt_wake_mode: "link",
        bt_wake_gpio: 5,
        bt_wake_pins: [5, 14],
        bt_wake_mac: "AA:BB:CC:DD:EE:FF",
      },
      "GET /api/settings/processing": { exposure: 1 },
      "GET /api/settings/palette": { black_y: 0.01 },
      "GET /api/system-info": {
        board_name: "b",
        display_type: "gc16",
        width: 1,
        height: 2,
        version: "v",
        storage_used: 5,
      },
    });
    useSettingsStore().deviceSettings.deviceName = "Hall Way";
    await setup.exportConfig();
    const [blob] = downloads;
    expect(blob.filename).toBe("hall-way-config.json");
    expect(JSON.parse(await blob.text())).toEqual({
      config: { device_name: "Hall Way", auto_rotate: true },
      processing: { exposure: 1 },
      palette: { black_y: 0.01 },
      system_info: { board_name: "b", display_type: "gc16", width: 1, height: 2, version: "v" },
    });
  });

  it.each([
    [{ "GET /api/debug/log": new Response("log line\n") }, null],
    [{}, "No debug logs available"],
    [{ "GET /api/debug/log": new TypeError("Failed to fetch") }, "Failed to download debug logs"],
  ])("downloads the debug log or says why not", async (routes, error) => {
    const { setup } = await mounted(routes);
    await setup.downloadDebugLog();
    if (error) {
      expect(setup.saveMessage).toBe(error);
      expect(downloads).toHaveLength(0);
    } else {
      expect(downloads[0].filename).toBe("photoframe-debug.log");
      expect(await downloads[0].text()).toBe("log line\n");
    }
  });

  it.each([
    [{ status: "success" }, "Debug logs cleared"],
    [textResponse("", 500), "Failed to clear debug logs"],
  ])("clearing the log reports %j", async (answer, message) => {
    const { setup } = await mounted({ "DELETE /api/debug/log": answer });
    await setup.clearDebugLog();
    expect(setup.saveMessage).toBe(message);
  });
});

describe("SettingsPanel import", () => {
  // FileReader runs on jsdom's own clock
  beforeEach(() => vi.useRealTimers());

  async function choose(setup, content) {
    const target = { files: [new File([content], "backup.json")], value: "backup.json" };
    setup.onImportFileSelected({ target });
    expect(target.value).toBe("");
    await vi.waitFor(() => expect(setup.showImportDialog || setup.saveError).toBe(true));
  }

  it.each([
    ["{oops", "Invalid JSON file"],
    ['{"hello": 1}', "This file is not a config export (it has no settings in it)"],
  ])("refuses %s", async (content, message) => {
    const { setup } = await mounted();
    await choose(setup, content);
    expect(setup.showImportDialog).toBe(false);
    expect(setup.saveMessage).toBe(message);
  });

  it("keeps the local Bluetooth module and pin when importing another board's settings", async () => {
    const { setup, fetch } = await mounted({
      "PATCH /api/config": { status: "success" },
      "GET /api/config": { device_name: "Office", bt_wake_enabled: false, bt_wake_gpio: 8 },
      "GET /api/settings/processing": {},
      "GET /api/settings/palette": {},
    });
    await choose(
      setup,
      JSON.stringify({
        config: {
          device_name: "Office",
          bt_wake_enabled: true,
          BT_WAKE_GPIO: 5,
          bt_wake_mode: "link",
          bt_wake_pins: [5],
          bt_wake_mac: "AA:BB:CC:DD:EE:FF",
        },
      })
    );
    await setup.performImport();
    expect(fetch.to("PATCH /api/config")[0].body).toEqual({ device_name: "Office" });
    expect(setup.saveMessage).toBe("Config imported successfully!");
  });

  it("sends each section and reloads the settings", async () => {
    const { setup, fetch } = await mounted({
      "POST /api/settings/processing": { success: true },
      "POST /api/settings/palette": { success: true },
      "PATCH /api/config": { status: "success" },
      "GET /api/config": { device_name: "Imported" },
      "GET /api/settings/processing": {},
      "GET /api/settings/palette": {},
    });
    await choose(
      setup,
      JSON.stringify({ config: { device_name: "Imported" }, processing: {}, palette: {} })
    );
    expect(setup.importFileName).toBe("backup.json");
    await setup.performImport();
    expect(
      fetch.calls.filter((c) => c.method !== "GET").map((c) => `${c.method} ${c.path}`)
    ).toEqual(["POST /api/settings/processing", "POST /api/settings/palette", "PATCH /api/config"]);
    expect(setup.saveMessage).toBe("Config imported successfully!");
    expect(useSettingsStore().deviceSettings.deviceName).toBe("Imported");
  });

  it.each([
    [true, false, "Exports never include the frame password"],
    [false, true, "The frame password was left in place"],
  ])("file auth %s vs frame auth %s explains the password", async (fileAuth, frameAuth, text) => {
    const { setup } = await mounted({
      "PATCH /api/config": { status: "success" },
      "GET /api/config": { http_auth_enabled: frameAuth },
    });
    await choose(setup, JSON.stringify({ config: { http_auth_enabled: fileAuth } }));
    await setup.performImport();
    expect(setup.saveMessage).toContain(text);
  });

  it("names more than six settings the frame did not take in short", async () => {
    const config = Object.fromEntries(Array.from({ length: 8 }, (_, i) => [`k${i}`, i]));
    const reported = Object.fromEntries(Object.keys(config).map((k) => [k, "other"]));
    const { setup } = await mounted({
      "PATCH /api/config": { status: "success" },
      "GET /api/config": reported,
    });
    await choose(setup, JSON.stringify({ config }));
    await setup.performImport();
    expect(setup.saveMessage).toContain("k0, k1, k2, k3, k4, k5 and 2 more.");
  });
});

describe("SettingsPanel schedule sources (#180)", () => {
  it("keeps the device-wide image source only for a frame before schedules", async () => {
    const { wrapper } = await mounted();
    const store = useSettingsStore();
    store.activeSettingsTab = "autoRotate";
    store.deviceSettings.autoRotate = true;
    store.frameSchedules = true;
    await wrapper.vm.$nextTick();
    expect(wrapper.text()).not.toContain("Pictures");
    store.frameSchedules = false;
    await wrapper.vm.$nextTick();
    expect(wrapper.text()).toContain("Pictures");
  });

  it("asks the frame to trust a schedule's URL", async () => {
    const { setup, fetch } = await mounted({
      // Another server's pin stays the one reported
      "POST /api/trust-certificate": {
        status: "success",
        ca_cert_set: true,
        ca_cert_server: "https://srv/image",
      },
    });
    const result = await setup.trustScheduleUrl("https://ha.local/d.png");
    expect(result).toEqual({ ok: true, text: "Certificate pinned." });
    expect(fetch.to("POST /api/trust-certificate")[0].body).toEqual({
      url: "https://ha.local/d.png",
    });
    expect(useSettingsStore().deviceSettings.caCertServer).toBe("https://srv/image");
    expect(useSettingsStore().deviceSettings.caCertServers).toEqual(["https://srv/image"]);
  });

  it("says whether the asked URL's own server got a pin (codex review)", async () => {
    const { setup } = await mounted({
      // A public server, while another server stays pinned
      "POST /api/trust-certificate": {
        status: "success",
        ca_cert_set: false,
        ca_cert_server: "",
        ca_cert_servers: ["https://srv/image"],
      },
    });
    const result = await setup.trustScheduleUrl("https://ha.example.com/d.png");
    expect(result).toEqual({ ok: true, text: "Verified by a public CA; no pin needed." });
    expect(useSettingsStore().deviceSettings.caCertServers).toEqual(["https://srv/image"]);
    expect(useSettingsStore().deviceSettings.caCertSet).toBe(true);
  });
});

describe("SettingsPanel on a standalone hotspot frame (#90)", () => {
  async function hotspot(routes = {}) {
    const result = await mounted({ "GET /api/wifi/scan": [], ...routes });
    useSettingsStore().deviceSettings.wifiMode = "hotspot";
    await result.wrapper.vm.$nextTick();
    return result;
  }

  it("shows the WiFi as it is, scanning nothing until asked to change it", async () => {
    const { wrapper, fetch } = await hotspot();
    useSettingsStore().activeSettingsTab = "network";
    await wrapper.vm.$nextTick();
    expect(wrapper.find(".wifi-settings .text-caption").text()).toBe("Hotspot");
    expect(wrapper.findAll("button").some((b) => b.text() === "Change")).toBe(true);
    expect(fetch.to("GET /api/wifi/scan")).toHaveLength(0);
  });

  it("offers no URL rotation", async () => {
    const { setup } = await hotspot();
    expect(setup.rotationModeOptions.map((o) => o.value)).not.toContain("url");
  });

  // It rotates from storage only while it lasts: a URL schedule is kept
  it("still lets a schedule keep its URL source", async () => {
    const { setup } = await hotspot();
    expect(setup.scheduleSourceOptions.map((o) => o.value)).toContain("url");
  });

  it("the clock button sets the frame's clock from this device, then shows it", async () => {
    const { setup, fetch } = await hotspot({ "POST /api/time": { status: "success" } });
    const reads = fetch.to("GET /api/time").length;
    await setup.syncTime();
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("POST /api/time")).toHaveLength(1);
    expect(fetch.to("POST /api/time/sync")).toHaveLength(0);
    expect(fetch.to("GET /api/time").length).toBe(reads + 1);
  });
});
