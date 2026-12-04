// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import ProvisionPage from "./ProvisionPage.vue";
import { fakeFetch, textResponse } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

const SCAN = [
  { ssid: "Strong", rssi: -45, auth: "WPA2_PSK" },
  { ssid: "Good", rssi: -55, auth: "WPA2_PSK" },
  { ssid: "Fair", rssi: -65, auth: "OPEN" },
  { ssid: "Weak", rssi: -80, auth: "WPA3_PSK" },
];
const INFO = {
  device_name: "PhotoFrame",
  ip_mode: "dhcp",
  static_ip: "",
  static_netmask: "255.255.255.0",
  static_gateway: "",
  dns_server: "",
};

async function mounted(routes = {}) {
  const fetch = fakeFetch({
    "GET /api/wifi/scan": SCAN,
    "GET /api/provision/info": INFO,
    "GET /api/keep_alive": { status: "ok" },
    ...routes,
  });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(ProvisionPage);
  await vi.advanceTimersByTimeAsync(0);
  return { wrapper, fetch };
}

// The page's own refs, for what the combobox list would otherwise take a menu to show
const state = (wrapper) => wrapper.vm.$.setupState;

async function submit(wrapper, fields) {
  Object.assign(state(wrapper), fields);
  await wrapper.find("form").trigger("submit");
  await vi.advanceTimersByTimeAsync(0);
}

beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(console, "error").mockImplementation(() => {});
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("ProvisionPage", () => {
  it("gives each network a signal icon by strength and a dBm subtitle", async () => {
    const { wrapper } = await mounted();
    const networks = state(wrapper).networks;
    expect(networks.map((n) => n.subtitle)).toEqual([
      "-45 dBm · WPA2_PSK",
      "-55 dBm · WPA2_PSK",
      "-65 dBm · OPEN",
      "-80 dBm · WPA3_PSK",
    ]);
    // four bars down to one
    expect(new Set(networks.map((n) => n.iconPath)).size).toBe(4);
    const { ICON_PATHS } = state(wrapper);
    expect(networks[0].iconPath).toBe(ICON_PATHS.wifiStrength4);
    expect(networks[3].iconPath).toBe(ICON_PATHS.wifiStrength1);
  });

  it("starts from the frame's static settings and opens Advanced for them", async () => {
    const { wrapper } = await mounted({
      "GET /api/provision/info": {
        ...INFO,
        device_name: "Den",
        ip_mode: "static",
        static_ip: "10.0.0.9",
        static_gateway: "10.0.0.1",
      },
    });
    expect(state(wrapper)).toMatchObject({
      deviceName: "Den",
      ipMode: "static",
      staticIp: "10.0.0.9",
      staticGateway: "10.0.0.1",
      showAdvanced: true,
    });
  });

  it("posts the form fields the frame reads, static ones only in static mode", async () => {
    const { wrapper, fetch } = await mounted({ "POST /save": textResponse("ok", 200) });
    await submit(wrapper, {
      ssid: "Home",
      password: "pw",
      deviceName: "Den",
      ipMode: "dhcp",
      dnsServer: " 1.1.1.1 ",
    });
    expect(Object.fromEntries(new URLSearchParams(fetch.to("POST /save")[0].body))).toEqual({
      ssid: "Home",
      password: "pw",
      deviceName: "Den",
      ipMode: "dhcp",
      dnsServer: "1.1.1.1",
    });

    await submit(wrapper, {
      ipMode: "static",
      staticIp: "10.0.0.9 ",
      staticGateway: "10.0.0.1",
      dnsServer: "",
    });
    const sent = Object.fromEntries(new URLSearchParams(fetch.to("POST /save")[1].body));
    expect(sent).toMatchObject({
      ipMode: "static",
      staticIp: "10.0.0.9",
      staticNetmask: "255.255.255.0",
      staticGateway: "10.0.0.1",
    });
    expect(sent.dnsServer).toBeUndefined();
  });

  it("asks which panel is fitted on a board that takes more than one", async () => {
    const panels = [
      {
        id: "7in3_spectra6",
        label: '7.3" Spectra 6 (800x480)',
        display_type: "spectra6",
        connector: "50-pin",
      },
      {
        id: "7in5_bw",
        label: '7.5" black and white (800x480)',
        display_type: "bw",
        connector: "24-pin",
      },
    ];
    const { wrapper, fetch } = await mounted({
      "GET /api/provision/info": { ...INFO, panel: "7in3_spectra6", panels },
      "POST /save": textResponse("ok", 200),
    });
    const select = wrapper
      .findAllComponents({ name: "VSelect" })
      .find((c) => c.props("label") === "Panel");
    expect(select.props("items")).toEqual([
      { value: "7in3_spectra6", title: '7.3" Spectra 6 (800x480), 50-pin' },
      { value: "7in5_bw", title: '7.5" black and white (800x480), 24-pin' },
    ]);
    expect(wrapper.text()).toContain("Check the board's jumper matches the panel's connector");

    await submit(wrapper, { ssid: "Home", panel: "7in5_bw" });
    expect(new URLSearchParams(fetch.to("POST /save")[0].body).get("panel")).toBe("7in5_bw");
  });

  it("asks nothing about the panel on a board built around one", async () => {
    const { wrapper, fetch } = await mounted({
      "GET /api/provision/info": {
        ...INFO,
        panel: "7in3_spectra6",
        panels: [{ id: "7in3_spectra6", label: "7.3", display_type: "spectra6", connector: null }],
      },
      "POST /save": textResponse("ok", 200),
    });
    expect(
      wrapper.findAllComponents({ name: "VSelect" }).some((c) => c.props("label") === "Panel")
    ).toBe(false);
    await submit(wrapper, { ssid: "Home" });
    expect(new URLSearchParams(fetch.to("POST /save")[0].body).has("panel")).toBe(false);
  });

  it("after saving, points at the frame's new .local name", async () => {
    const { wrapper } = await mounted({ "POST /save": textResponse("ok", 200) });
    await submit(wrapper, { ssid: "Home", deviceName: "My  Frame" });
    expect(wrapper.text()).toContain('attempt to connect to "Home"');
    await vi.advanceTimersByTimeAsync(3000);
    expect(wrapper.text()).toContain("http://my-frame.local");
  });

  it.each([
    [textResponse("<h1>WiFi Connection Failed</h1>", 400), "WiFi Connection Failed. Please check"],
    [textResponse("Missing SSID", 400), "An error occurred. Please try again."],
    [new TypeError("Load failed"), "Error: Load failed"],
  ])("explains a failed save", async (answer, message) => {
    const { wrapper } = await mounted({ "POST /save": answer });
    await submit(wrapper, { ssid: "Home" });
    expect(wrapper.text()).toContain(message);
    expect(state(wrapper).loading).toBe(false);
  });

  it("pings the hotspot every minute so it stays up", async () => {
    const { fetch } = await mounted();
    await vi.advanceTimersByTimeAsync(120_000);
    expect(fetch.to("GET /api/keep_alive")).toHaveLength(2);
  });
});
