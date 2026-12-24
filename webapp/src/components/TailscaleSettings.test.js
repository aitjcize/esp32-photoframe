// @vitest-environment jsdom
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import TailscaleSettings from "./TailscaleSettings.vue";
import { useSettingsStore } from "../stores";
import { fakeFetch, jsonResponse } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

let wrapper;
async function mount(status, save = { restart: true }) {
  const request = fakeFetch({ "GET /api/tailscale": status, "PUT /api/tailscale": save });
  vi.stubGlobal("fetch", request);
  wrapper = mountApp(TailscaleSettings);
  await vi.advanceTimersByTimeAsync(0);
  return request;
}

function button(text) {
  return wrapper.findAll("button").find((b) => b.text() === text);
}

beforeEach(() => vi.useFakeTimers());
afterEach(() => {
  wrapper?.unmount();
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

it("requires a saved device password and home WiFi", async () => {
  await mount({ state: "off" });
  const device = useSettingsStore().deviceSettings;
  const enable = button("Enable Tailscale");
  expect(enable.element.disabled).toBe(true);
  Object.assign(device, { httpAuthEnabled: true, httpAuthWasEnabled: true, wifiMode: "hotspot" });
  await wrapper.vm.$nextTick();
  expect(enable.element.disabled).toBe(true);
  device.wifiMode = "sta";
  await wrapper.vm.$nextTick();
  expect(enable.element.disabled).toBe(false);
});

it("recovers from reboot, polls until connected and stops on close", async () => {
  const replies = [
    new Error("offline"),
    { state: "connecting" },
    { state: "connected", ip: "100.65.1.2" },
  ];
  const request = await mount(() => replies.shift());
  expect(wrapper.text()).toContain("Unable to read");
  await vi.advanceTimersByTimeAsync(8000);
  expect(wrapper.text()).toContain("100.65.1.2");
  wrapper.unmount();
  wrapper = null;
  await vi.advanceTimersByTimeAsync(20000);
  expect(request.calls).toHaveLength(3);
});

it("only links to the Tailscale login host", async () => {
  await mount({ state: "login", login_url: "https://login.tailscale.com.example.org/a/key" });
  expect(wrapper.find("a").exists()).toBe(false);
});

it.each([
  ["Disable Tailscale", "disable"],
  ["Forget identity", "forget"],
])("confirms %s before restarting", async (label, action) => {
  const request = await mount({ state: "connected", can_forget: true });
  await button(label).trigger("click");
  await button("Cancel").trigger("click");
  expect(request.to("PUT /api/tailscale")).toHaveLength(0);
  await button(label).trigger("click");
  await button("Confirm and restart").trigger("click");
  await vi.advanceTimersByTimeAsync(0);
  expect(request.to("PUT /api/tailscale")[0].body).toEqual({ action });
  expect(wrapper.text()).toContain("Restarting");
});

it("can retry a failed erase and reports storage errors", async () => {
  await mount(
    { state: "erase_failed", can_forget: true },
    jsonResponse({ error: "Storage full" }, 500)
  );
  expect(button("Enable Tailscale")).toBeUndefined();
  await button("Forget identity").trigger("click");
  await button("Confirm and restart").trigger("click");
  await vi.advanceTimersByTimeAsync(0);
  expect(wrapper.text()).toContain("Storage full");
  // The status poll that follows leaves it there
  await vi.advanceTimersByTimeAsync(6000);
  expect(wrapper.text()).toContain("Storage full");
});
