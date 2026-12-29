// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import PaletteCalibration from "./PaletteCalibration.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { fakeFetch, jsonResponse, textResponse } from "../test/fakeFetch.js";
import { installFakeCanvas } from "../test/canvas.js";
import { mountApp } from "../test/mount.js";

// Reading colours off a photo has its own tests (utils/paletteExtract.test.js)
const MEASURED = {
  black: { r: 10, g: 10, b: 10 },
  white: { r: 180, g: 190, b: 190 },
  yellow: { r: 200, g: 200, b: 10 },
  red: { r: 140, g: 20, b: 10 },
  blue: { r: 10, g: 60, b: 150 },
  green: { r: 40, g: 100, b: 60 },
};
let validation = { valid: true };
vi.mock("../utils/paletteExtract", () => ({
  extractColorBoxes: () => structuredClone(MEASURED),
  validateExtractedColors: () => validation,
}));

class FakeImage {
  set src(_url) {
    this.width = 300;
    this.height = 200;
    queueMicrotask(() => this.onload());
  }
}

async function mounted(routes = {}) {
  const fetch = fakeFetch(routes);
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(PaletteCalibration, { attachTo: document.body });
  await vi.advanceTimersByTimeAsync(0);
  return { wrapper, fetch, store: useSettingsStore() };
}

const button = (wrapper, text) => wrapper.findAll("button").find((b) => b.text().trim() === text);
const heading = (wrapper) => wrapper.find("h3").text();

async function click(wrapper, text) {
  await button(wrapper, text).trigger("click");
  await vi.advanceTimersByTimeAsync(0);
}

// The R field of the red swatch (the fourth of six, three fields each)
async function editRedR(wrapper, value) {
  await wrapper.findAll('input[type="number"]')[9].setValue(value);
}

async function uploadPhoto(wrapper) {
  const input = wrapper.find('input[type="file"]');
  Object.defineProperty(input.element, "files", {
    value: [new File(["png"], "pattern.png", { type: "image/png" })],
  });
  await input.trigger("change");
  // FileReader in jsdom finishes on its own clock
  await vi.waitFor(() => expect(wrapper.text()).not.toContain("Analyzing photo..."));
}

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
  installFakeCanvas();
  vi.stubGlobal("Image", FakeImage);
  validation = { valid: true };
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("PaletteCalibration", () => {
  it("walks through the four steps and saves what it measured", async () => {
    const { wrapper, fetch, store } = await mounted({
      "POST /api/calibration/display": { status: "success" },
      "POST /api/settings/palette": { success: true },
    });
    await click(wrapper, "Start calibration");
    expect(heading(wrapper)).toBe("Step 1: Display calibration image");

    await click(wrapper, "Display calibration pattern");
    expect(wrapper.text()).toContain("Calibration pattern displayed on the frame");
    await vi.advanceTimersByTimeAsync(1500);
    expect(heading(wrapper)).toBe("Step 2: Take photo");

    await click(wrapper, "Continue to upload");
    await uploadPhoto(wrapper);
    await vi.advanceTimersByTimeAsync(1000);
    expect(heading(wrapper)).toBe("Step 4: Review & save");
    // the measured colours show in the preview as soon as the review opens
    await vi.advanceTimersByTimeAsync(0);
    expect(store.palette).toMatchObject(MEASURED);
    // and an edit while reviewing at once
    await editRedR(wrapper, "150");
    expect(store.palette.red).toEqual({ ...MEASURED.red, r: 150 });

    await click(wrapper, "Save calibration");
    expect(fetch.to("POST /api/settings/palette")[0].body).toEqual({
      ...MEASURED,
      red: { ...MEASURED.red, r: 150 },
    });
    await vi.advanceTimersByTimeAsync(1500);
    expect(heading(wrapper)).toBe("Current palette");
  });

  it("leaves out blue and green on a panel without them, and saves them as black", async () => {
    const { wrapper, fetch, store } = await mounted({
      "POST /api/settings/palette": { success: true },
    });
    useAppStore().systemInfo = { display_type: "bwry" };
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.findAll(".color-swatch")).toHaveLength(4);
    await click(wrapper, "Start calibration");
    expect(wrapper.text()).toContain("Two of them are black");
    await click(wrapper, "Skip (already displayed)");
    await click(wrapper, "Continue to upload");
    await uploadPhoto(wrapper);
    await vi.advanceTimersByTimeAsync(1000);
    expect(wrapper.findAll(".color-swatch")).toHaveLength(4);
    await click(wrapper, "Save calibration");
    const saved = { ...MEASURED, blue: MEASURED.black, green: MEASURED.black };
    expect(fetch.to("POST /api/settings/palette")[0].body).toEqual(saved);
    expect(store.palette).toMatchObject(saved);
  });

  it("cancelling after review puts the previous palette back", async () => {
    const { wrapper, store } = await mounted();
    const before = JSON.parse(JSON.stringify(store.palette));
    await click(wrapper, "Start calibration");
    await click(wrapper, "Skip (already displayed)");
    await click(wrapper, "Continue to upload");
    await uploadPhoto(wrapper);
    await vi.advanceTimersByTimeAsync(1000);
    expect(store.palette).toMatchObject(MEASURED);
    await editRedR(wrapper, "150");
    expect(store.palette.red.r).toBe(150);

    await click(wrapper, "Cancel");
    expect(store.palette).toEqual(before);
    expect(heading(wrapper)).toBe("Current palette");
  });

  it("stays on the upload step when the colours do not look right", async () => {
    validation = { valid: false, message: "Color validation failed:\n• Red is not red enough." };
    const { wrapper } = await mounted();
    await click(wrapper, "Start calibration");
    await click(wrapper, "Skip (already displayed)");
    await click(wrapper, "Continue to upload");
    await uploadPhoto(wrapper);
    expect(wrapper.text()).toContain("Red is not red enough.");
    expect(heading(wrapper)).toBe("Step 3: Crop & upload photo");
  });

  it.each([
    [jsonResponse({ status: "error", message: "Panel busy" }, 500), "Error: Panel busy"],
    [textResponse("", 500), "Error: Failed to display calibration pattern"],
    [new TypeError("Failed to fetch"), "Frame not connected. Use 'Skip'"],
  ])("explains why the pattern was not shown", async (answer, message) => {
    const { wrapper } = await mounted({ "POST /api/calibration/display": answer });
    await click(wrapper, "Start calibration");
    await click(wrapper, "Display calibration pattern");
    expect(wrapper.text()).toContain(message);
    expect(heading(wrapper)).toBe("Step 1: Display calibration image");
  });

  it("keeps the inks a four-color panel lacks black while black is edited", async () => {
    const { store } = await mounted();
    useAppStore().systemInfo = { display_type: "bwry" };
    const red = { ...store.palette.red };
    store.palette.black.r = 33;
    await vi.advanceTimersByTimeAsync(0);
    expect(store.palette.blue).toEqual(store.palette.black);
    expect(store.palette.green.r).toBe(33);
    expect(store.palette.red).toEqual(red);
  });

  it("resets to the frame's defaults after confirming", async () => {
    const defaults = { ...MEASURED, red: { r: 135, g: 19, b: 0 } };
    const { wrapper, store } = await mounted({
      "DELETE /api/settings/palette": { success: true },
      "GET /api/settings/palette": defaults,
    });
    await click(wrapper, "Reset to defaults");
    [...document.querySelectorAll(".v-dialog button")]
      .find((b) => b.textContent.trim() === "Reset")
      .click();
    await vi.advanceTimersByTimeAsync(0);
    expect(store.palette.red).toEqual({ r: 135, g: 19, b: 0 });
    expect(wrapper.text()).toContain("Palette reset to defaults");
  });

  it.each([
    [{ success: true }, "Palette saved successfully"],
    [textResponse("Invalid JSON", 400), "Error: Failed to save palette"],
  ])("Save palette reports %j", async (answer, message) => {
    const { wrapper } = await mounted({ "POST /api/settings/palette": answer });
    await click(wrapper, "Save palette");
    expect(wrapper.text()).toContain(message);
  });
});
