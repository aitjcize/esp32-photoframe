// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import WifiNetworkPicker from "./WifiNetworkPicker.vue";
import { fakeFetch } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

const SCAN = [
  { ssid: "Strong", rssi: -45, auth: "WPA2" },
  { ssid: "Good", rssi: -55, auth: "WPA2" },
  { ssid: "Fair", rssi: -65, auth: "Open" },
  { ssid: "Weak", rssi: -80, auth: "WPA3" },
];

async function mounted(routes = {}, props = {}) {
  const fetch = fakeFetch({ "GET /api/wifi/scan": SCAN, ...routes });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(WifiNetworkPicker, { props: { modelValue: "", ...props } });
  await vi.advanceTimersByTimeAsync(0);
  return { wrapper, fetch };
}

beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(console, "error").mockImplementation(() => {});
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("WifiNetworkPicker", () => {
  it("scans on mount and gives each network a signal icon by strength", async () => {
    const { wrapper } = await mounted();
    const { networks } = wrapper.vm;
    expect(networks.map((n) => n.subtitle)).toEqual([
      "-45 dBm · WPA2",
      "-55 dBm · WPA2",
      "-65 dBm · Open",
      "-80 dBm · WPA3",
    ]);
    // four bars down to one
    expect(new Set(networks.map((n) => n.iconPath)).size).toBe(4);
  });

  it("the refresh button scans again", async () => {
    const { wrapper, fetch } = await mounted();
    await wrapper.find('button[aria-label="Scan for networks"]').trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("GET /api/wifi/scan")).toHaveLength(2);
  });

  it.each([
    ["a picked network", { title: "Good", value: "Good" }, "Good"],
    ["a typed name", "Hidden", "Hidden"],
    ["a cleared field", null, ""],
  ])("emits the SSID for %s", async (_l, picked, ssid) => {
    const { wrapper } = await mounted({}, { modelValue: "Old" });
    wrapper.findComponent({ name: "VCombobox" }).vm.$emit("update:modelValue", picked);
    expect(wrapper.emitted("update:modelValue").at(-1)).toEqual([ssid]);
  });

  it("keeps working when the scan fails", async () => {
    const { wrapper } = await mounted({ "GET /api/wifi/scan": new TypeError("offline") });
    expect(wrapper.vm.networks).toEqual([]);
    expect(wrapper.findComponent({ name: "VCombobox" }).props("loading")).toBe(false);
  });
});
