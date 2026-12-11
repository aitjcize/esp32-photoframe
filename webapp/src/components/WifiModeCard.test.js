// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import WifiModeCard from "./WifiModeCard.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { fakeFetch, jsonResponse } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

async function mounted(wifiMode, routes = {}) {
  const fetch = fakeFetch({ "GET /api/wifi/scan": [], ...routes });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(WifiModeCard, { attachTo: document.body });
  const store = useSettingsStore();
  store.deviceSettings.wifiMode = wifiMode;
  store.deviceSettings.deviceName = "Living Room";
  await vi.advanceTimersByTimeAsync(0);
  return { wrapper, fetch, setup: wrapper.vm.$.setupState };
}

const button = (wrapper, text) => wrapper.findAll("button").find((b) => b.text() === text);

beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(console, "error").mockImplementation(() => {});
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
  document.body.innerHTML = "";
});

// Opens the editor ("Change") set up for mode
async function changeTo(wrapper, setup, mode) {
  await button(wrapper, "Change").trigger("click");
  setup.targetMode = mode;
  await wrapper.vm.$nextTick();
}

describe("WifiModeCard on a frame on WiFi", () => {
  it("shows the network, and scans only once asked to change it", async () => {
    const { wrapper, fetch, setup } = await mounted("sta");
    useSettingsStore().deviceSettings.wifiSsid = "Dynosaur";
    await wrapper.vm.$nextTick();
    expect(wrapper.text()).toContain("Home WiFi");
    expect(wrapper.text()).toContain("Dynosaur");
    expect(fetch.to("GET /api/wifi/scan")).toHaveLength(0);
    expect(button(wrapper, "Switch to Standalone Hotspot")).toBeUndefined();

    await changeTo(wrapper, setup, "sta");
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("GET /api/wifi/scan")).toHaveLength(1);
    expect(setup.ssid).toBe("Dynosaur");
    // Nothing to do until the network or password changes
    expect(button(wrapper, "Connect").attributes("disabled")).toBeDefined();
  });

  it("moves to another network, and says so", async () => {
    const { wrapper, fetch, setup } = await mounted("sta", {
      "PATCH /api/config": { status: "success" },
      "GET /api/config": { wifi_ssid: "Office", wifi_mode: "sta" },
    });
    await changeTo(wrapper, setup, "sta");
    setup.ssid = "Office";
    setup.password = "pw";
    const done = setup.changeNetwork();
    await vi.advanceTimersByTimeAsync(5000);
    await done;
    expect(fetch.to("PATCH /api/config")[0].body).toEqual({
      wifi_ssid: "Office",
      wifi_password: "pw",
    });
    await wrapper.vm.$nextTick();
    expect(wrapper.text()).toContain('The frame is on "Office"');
    expect(setup.editing).toBe(false);
    // Not restarting: it can be changed again
    expect(button(wrapper, "Change").attributes("disabled")).toBeUndefined();
  });

  it("switches to the hotspot only once confirmed", async () => {
    const { wrapper, fetch, setup } = await mounted("sta", {
      "POST /api/wifi/mode": {
        status: "success",
        restart: true,
        ssid: "PhotoFrame - 15790",
        password: "3dv53jnpkpwx",
      },
    });
    await changeTo(wrapper, setup, "hotspot");
    await button(wrapper, "Switch to Standalone Hotspot").trigger("click");
    expect(setup.confirming).toBe(true);
    expect(fetch.to("POST /api/wifi/mode")).toHaveLength(0);

    await setup.switchToHotspot();
    expect(fetch.to("POST /api/wifi/mode")[0].body).toEqual({ mode: "hotspot" });
    await wrapper.vm.$nextTick();
    expect(wrapper.text()).toContain("restarting as a standalone hotspot");
    // Its network and new password, to join from here
    expect(wrapper.text()).toContain("PhotoFrame - 15790");
    expect(wrapper.text()).toContain("3dv53jnpkpwx");
    expect(wrapper.find("img.hotspot-qr").attributes("src")).toMatch(/^data:image\/gif;/);
    expect(button(wrapper, "Switch to Standalone Hotspot").attributes("disabled")).toBeDefined();
    // Restarting into the hotspot: nothing more to change here
    expect(setup.restarting).toBe(true);
  });

  it("shows the frame's reason when it refuses", async () => {
    const { wrapper, setup } = await mounted("sta", {
      "POST /api/wifi/mode": jsonResponse({ error: "busy" }, 400),
    });
    await setup.switchToHotspot();
    await wrapper.vm.$nextTick();
    expect(wrapper.text()).toContain("busy");
  });
});

describe("WifiModeCard on a hotspot frame", () => {
  it("shows the hotspot by name", async () => {
    const { wrapper } = await mounted("hotspot");
    useAppStore().systemInfo.device_id = "3c84271a2b3c";
    await wrapper.vm.$nextTick();
    expect(wrapper.text()).toContain("Standalone hotspot");
    expect(wrapper.text()).toContain("PhotoFrame - A2B3C");
  });

  it("joins the picked network and points at the frame's .local name", async () => {
    const { wrapper, fetch, setup } = await mounted("hotspot", {
      "POST /api/wifi/mode": { status: "success", restart: true },
    });
    await changeTo(wrapper, setup, "sta");
    expect(button(wrapper, "Switch to Home WiFi").attributes("disabled")).toBeDefined();
    setup.ssid = "Home";
    setup.password = "secret";
    await wrapper.vm.$nextTick();
    await button(wrapper, "Switch to Home WiFi").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("POST /api/wifi/mode")[0].body).toEqual({
      mode: "sta",
      ssid: "Home",
      password: "secret",
    });
    expect(wrapper.text()).toContain('Joined "Home"');
    expect(wrapper.text()).toContain("http://living-room.local");
  });

  it("starts at the frame's saved network, whose password a blank keeps", async () => {
    const fetch = fakeFetch({ "GET /api/wifi/scan": [] });
    vi.stubGlobal("fetch", fetch);
    const pinia = (await import("pinia")).createPinia();
    (await import("pinia")).setActivePinia(pinia);
    const store = useSettingsStore();
    store.deviceSettings.wifiMode = "hotspot";
    store.deviceSettings.wifiSsid = "Home";
    const wrapper = mountApp(WifiModeCard, { pinia });
    await vi.advanceTimersByTimeAsync(0);
    const setup = wrapper.vm.$.setupState;
    expect(setup.ssid).toBe("Home");
    expect(setup.passwordHint).toBe("Leave blank to use the saved password");
    setup.ssid = "Cafe";
    expect(setup.passwordHint).toBe("Leave blank for open networks");
  });

  it("takes the saved network from settings that load after it, not over an edit", async () => {
    const { setup } = await mounted("hotspot");
    const store = useSettingsStore();
    store.deviceSettings.wifiSsid = "Home";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.ssid).toBe("Home");

    setup.ssid = "Cafe";
    store.deviceSettings.wifiSsid = "Other";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.ssid).toBe("Cafe");
  });

  it("stays on the hotspot and says why when the network can't be joined", async () => {
    const { wrapper, setup } = await mounted("hotspot", {
      "POST /api/wifi/mode": jsonResponse({ error: "Could not join that network." }, 400),
    });
    await changeTo(wrapper, setup, "sta");
    setup.ssid = "Home";
    await setup.switchToHomeWifi();
    await wrapper.vm.$nextTick();
    expect(wrapper.text()).toContain("Could not join that network.");
    expect(setup.state).toBe("error");
    // Another try is allowed
    expect(button(wrapper, "Switch to Home WiFi").attributes("disabled")).toBeUndefined();
  });
});
