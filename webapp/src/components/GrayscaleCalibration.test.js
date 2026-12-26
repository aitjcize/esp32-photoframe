// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import GrayscaleCalibration from "./GrayscaleCalibration.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { fakeFetch, textResponse } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

// float32 as the frame reports it
const FRAME_PALETTE = {
  black_y: Math.fround(0.009),
  white_y: Math.fround(0.65),
  gamma: Math.fround(1.42),
};

async function mounted(routes = {}, displayType = "gc16") {
  const fetch = fakeFetch({ "GET /api/settings/palette": FRAME_PALETTE, ...routes });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(GrayscaleCalibration);
  useAppStore().systemInfo.display_type = displayType;
  await vi.advanceTimersByTimeAsync(0);
  const inputs = wrapper.findAll('input[type="number"]');
  return { wrapper, fetch, black: inputs[0], white: inputs[1], gamma: inputs[2] };
}

const button = (wrapper, name) => wrapper.findAll("button").find((b) => b.text().includes(name));

beforeEach(() => {
  vi.useFakeTimers();
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("GrayscaleCalibration", () => {
  it("shows the frame's values without float32 noise", async () => {
    const { black, white, gamma } = await mounted();
    expect([black.element.value, white.element.value, gamma.element.value]).toEqual([
      "0.009",
      "0.65",
      "1.42",
    ]);
  });

  it.each([
    ["gc16", "all 16 raw gray levels"],
    ["gc4", "all 4 raw gray levels"],
  ])("a %s panel's step wedge has %s", async (type, text) => {
    const { wrapper } = await mounted({}, type);
    expect(wrapper.text()).toContain(text);
  });

  it("passes edits to the preview only after a pause", async () => {
    const { white } = await mounted();
    const store = useSettingsStore();
    await white.setValue("0.7");
    await vi.advanceTimersByTimeAsync(400);
    expect(store.palette.white_y).toBeCloseTo(0.65, 6);
    await white.setValue("0.72");
    await vi.advanceTimersByTimeAsync(400);
    expect(store.palette.white_y).toBeCloseTo(0.65, 6);
    await vi.advanceTimersByTimeAsync(100);
    expect(store.palette.white_y).toBe(0.72);
  });

  it("saves a pending edit straight away, rounded to three places", async () => {
    const { wrapper, fetch, gamma } = await mounted({
      "POST /api/settings/palette": { success: true },
    });
    await gamma.setValue("1.23456");
    await button(wrapper, "Save calibration").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("POST /api/settings/palette")[0].body).toMatchObject({
      black_y: 0.009,
      white_y: 0.65,
      gamma: 1.235,
    });
    expect(document.body.textContent).toContain("Calibration saved successfully");
  });

  it.each([
    ["Save calibration", "POST /api/settings/palette", "Failed to save calibration"],
    [
      "Show step wedge",
      "POST /api/calibration/display",
      "Failed to display step wedge: the frame refused",
    ],
  ])("%s reports a refusal", async (name, route, message) => {
    const { wrapper } = await mounted({ [route]: textResponse("", 500) });
    await button(wrapper, name).trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(document.body.textContent).toContain(message);
  });
});
