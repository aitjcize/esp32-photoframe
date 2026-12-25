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
  it("lists the scanned networks in the picker", async () => {
    const { wrapper } = await mounted();
    const picker = wrapper.findComponent({ name: "WifiNetworkPicker" });
    expect(picker.vm.networks.map((n) => n.value)).toEqual(["Strong", "Good", "Fair", "Weak"]);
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

  it.each([
    ["UTC0", "Asia/Taipei", "CST-8"], // a new frame takes the phone's
    ["EST5EDT,M3.2.0,M11.1.0", "Asia/Taipei", null], // one already set keeps its own
    [undefined, "Asia/Taipei", null], // older firmware
    ["UTC0", "Nowhere/Unknown", null],
  ])("a frame on %s set up from %s is sent %s", async (current, zone, sent) => {
    vi.spyOn(Intl, "DateTimeFormat").mockReturnValue({
      resolvedOptions: () => ({ timeZone: zone }),
    });
    try {
      const { wrapper, fetch } = await mounted({
        "GET /api/provision/info": { ...INFO, timezone: current },
        "POST /save": textResponse("ok", 200),
      });
      await submit(wrapper, { ssid: "Home" });
      state(wrapper).mode = "hotspot";
      await submit(wrapper, {});
      for (const save of fetch.to("POST /save")) {
        expect(new URLSearchParams(save.body).get("timezone")).toBe(sent);
      }
      expect(fetch.to("POST /save")).toHaveLength(2);
    } finally {
      Intl.DateTimeFormat.mockRestore();
    }
  });

  it("asks nothing about the panel: the web flasher chose it", async () => {
    const panels = [
      { id: "7in3_spectra6", label: "7.3", display_type: "spectra6", connector: "50-pin" },
      { id: "7in5_bw", label: "7.5", display_type: "bw", connector: "24-pin" },
    ];
    const { wrapper, fetch } = await mounted({
      "GET /api/provision/info": { ...INFO, panel: "7in3_spectra6", panels },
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

  it.each(["2.4 GHz", "2.4 GHz or 5 GHz", undefined])(
    "uses the frame's supported bands (%s) when a connection fails",
    async (bands) => {
      const { wrapper } = await mounted({
        "GET /api/provision/info": { ...INFO, wifi_bands: bands },
        "POST /save": textResponse("<h1>WiFi Connection Failed</h1>", 400),
      });
      await submit(wrapper, { ssid: "Home" });
      if (bands) expect(wrapper.text()).toContain(`Use a ${bands} network.`);
      else expect(wrapper.text()).not.toContain("GHz");
    }
  );

  it.each([
    [textResponse("<h1>WiFi Connection Failed</h1>", 400), "WiFi connection failed. Please check"],
    [textResponse("Missing SSID", 400), "An error occurred. Please try again."],
    [new TypeError("Load failed"), "Error: Load failed"],
  ])("explains a failed save", async (answer, message) => {
    const { wrapper } = await mounted({ "POST /save": answer });
    await submit(wrapper, { ssid: "Home" });
    expect(wrapper.text()).toContain(message);
    expect(state(wrapper).loading).toBe(false);
  });

  it("standalone hotspot mode asks only for the name, and posts mode=hotspot", async () => {
    const { wrapper, fetch } = await mounted({ "POST /save": textResponse("ok", 200) });
    state(wrapper).mode = "hotspot";
    await wrapper.vm.$nextTick();
    expect(wrapper.findComponent({ name: "WifiNetworkPicker" }).exists()).toBe(false);
    const labels = wrapper.findAll(".v-label").map((l) => l.text());
    expect(labels).not.toContain("WiFi password");
    expect(wrapper.text()).not.toContain("Advanced network settings");
    expect(wrapper.find("button[type=submit]").text()).toBe("Use hotspot");

    await submit(wrapper, { deviceName: "Den", ssid: "Home", password: "pw" });
    expect(Object.fromEntries(new URLSearchParams(fetch.to("POST /save")[0].body))).toEqual({
      mode: "hotspot",
      deviceName: "Den",
    });
    expect(wrapper.text()).toContain("rejoins it by itself");
    expect(wrapper.text()).toContain("http://192.168.4.1");
  });

  it("explains a hotspot save the frame refused", async () => {
    const { wrapper } = await mounted({ "POST /save": textResponse("Unknown mode", 400) });
    state(wrapper).mode = "hotspot";
    await submit(wrapper, {});
    expect(wrapper.text()).toContain("Error: the frame answered 400");
    expect(state(wrapper).loading).toBe(false);
  });

  it("pings the hotspot every minute so it stays up", async () => {
    const { fetch } = await mounted();
    await vi.advanceTimersByTimeAsync(120_000);
    expect(fetch.to("GET /api/keep_alive")).toHaveLength(2);
  });
});
