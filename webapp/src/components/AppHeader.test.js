// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { defineComponent, h } from "vue";
import { VApp } from "vuetify/components";
import AppHeader from "./AppHeader.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { fakeFetch, jsonResponse } from "../test/fakeFetch.js";
import { flushPromises, mountApp } from "../test/mount.js";

// v-app-bar needs a v-app around it
const InApp = defineComponent({ render: () => h(VApp, () => h(AppHeader)) });

function mounted(battery, rotated = { status: "success" }) {
  const fetch = fakeFetch({ "POST /api/rotate": rotated });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(InApp);
  if (battery) Object.assign(useAppStore().battery, battery);
  return { wrapper, fetch };
}

afterEach(() => {
  vi.unstubAllGlobals();
});

describe("AppHeader", () => {
  it.each([
    [{ connected: true, level: 15 }, "15%", "bg-error"],
    [{ connected: true, level: 35 }, "35%", "bg-warning"],
    [{ connected: true, level: 80 }, "80%", "bg-success"],
    [{ connected: false, level: 0 }, "No battery", "bg-grey-darken-1"],
  ])("battery %j reads %s in %s", async (battery, text, color) => {
    const { wrapper } = mounted(battery);
    await flushPromises();
    const chip = wrapper.find(".v-chip");
    expect(chip.text()).toContain(text);
    expect(chip.classes()).toContain(color);
  });

  it("says when the battery is charging", async () => {
    const { wrapper } = mounted({ connected: true, level: 60, charging: true });
    await flushPromises();
    expect(wrapper.find(".v-chip").text()).toMatch(/60%\s*Charging/);
  });

  it.each([
    ["Living Room", "Living Room"],
    ["   ", "ESP32 PhotoFrame"],
  ])("device name %j titles the page %j", async (name, title) => {
    const { wrapper } = mounted();
    useSettingsStore().deviceSettings.deviceName = name;
    await flushPromises();
    expect(document.title).toBe(title);
    expect(wrapper.find(".v-app-bar-title").text()).toBe(title);
  });

  it("rotate asks the frame for the next picture", async () => {
    const { wrapper, fetch } = mounted();
    await wrapper.find('button[title="Rotate to next image"]').trigger("click");
    await flushPromises();
    expect(fetch.to("POST /api/rotate")).toHaveLength(1);
    expect(document.body.textContent).not.toContain("Could not show the next image");
  });

  it("says why the frame did not rotate", async () => {
    const busy = { status: "busy", message: "Installing a firmware update" };
    const { wrapper } = mounted(undefined, jsonResponse(busy, 503));
    await wrapper.find('button[title="Rotate to next image"]').trigger("click");
    await flushPromises();
    expect(document.body.textContent).toContain(
      "Could not show the next image: Installing a firmware update"
    );
  });
});
