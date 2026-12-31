// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import MainApp from "./MainApp.vue";
import { getPreset } from "@aitjcize/epaper-image-convert";
import { useSettingsStore } from "../stores";
import { fakeFetch } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

const INFO = {
  sdcard_inserted: true,
  has_sdcard: true,
  has_flash_storage: false,
  display_type: "spectra6",
  wakeup_key_name: "Green Button",
  project_name: "esp32-photoframe",
  version: "v2.21.0",
};

// The cards have their own tests; here only the page around them
const stubs = {
  AppHeader: true,
  NowShowing: true,
  AlbumGallery: { template: "<div class='album-gallery' />" },
  ImageUpload: true,
  SettingsPanel: true,
};

function frame(info = INFO, extra = {}) {
  let awake = true;
  const fetch = fakeFetch({
    "GET /api/system-info": info,
    "GET /api/battery": { battery_connected: true, battery_level: 50 },
    "GET /api/albums": [{ name: "Default", enabled: true }],
    "GET /api/images": [],
    "GET /api/settings/processing": {},
    "GET /api/config": {},
    "GET /api/settings/palette": {},
    "POST /api/keep_alive": () => (awake ? { status: "ok" } : new TypeError("Failed to fetch")),
    ...extra,
  });
  vi.stubGlobal("fetch", fetch);
  return { fetch, sleep: () => (awake = false), wake: () => (awake = true) };
}

async function mounted() {
  const wrapper = mountApp(MainApp, { global: { stubs }, attachTo: document.body });
  await vi.advanceTimersByTimeAsync(0);
  return wrapper;
}

// An open overlay (a closed one can linger in jsdom, which never ends transitions)
const asleepDialog = () =>
  [...document.querySelectorAll(".v-overlay--active")].some((o) =>
    o.textContent.includes("The frame is asleep")
  );

beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(console, "error").mockImplementation(() => {});
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("MainApp", () => {
  it("loads system info first, then the rest, then the Default album", async () => {
    const { fetch } = frame();
    await mounted();
    const paths = fetch.calls.map((c) => `${c.method} ${c.path}`);
    expect(paths[0]).toBe("GET /api/system-info");
    expect(paths).toEqual(
      expect.arrayContaining(["GET /api/albums", "GET /api/config", "GET /api/settings/palette"])
    );
    expect(fetch.to("GET /api/images")[0].query).toEqual({ album: "Default" });
  });

  it("shows the footer from the frame's info", async () => {
    frame();
    const wrapper = await mounted();
    expect(wrapper.find("footer").text()).toBe("esp32-photoframe v2.21.0");
  });

  it("asks for an SD card when the slot is empty and hides the gallery", async () => {
    frame({ ...INFO, sdcard_inserted: false });
    const wrapper = await mounted();
    expect(wrapper.text()).toContain("SD card not detected");
    expect(wrapper.find(".album-gallery").exists()).toBe(false);
  });

  // The frame reports its own defaults (the grayscale preset on a grayscale
  // panel); the UI shows what the frame has and changes nothing itself
  it.each([
    ["the grayscale preset", "grayscale"],
    ["balanced", "balanced"],
  ])("a grayscale frame reporting %s shows it", async (_label, preset) => {
    // eslint-disable-next-line no-unused-vars
    const { name, title, description, ...params } = getPreset(preset);
    frame({ ...INFO, display_type: "gc16" }, { "GET /api/settings/processing": params });
    await mounted();
    expect(useSettingsStore().preset).toBe(preset);
  });

  it("pings every 30 s and refreshes the battery", async () => {
    const { fetch } = frame();
    await mounted();
    expect(fetch.to("POST /api/keep_alive")).toHaveLength(1);
    await vi.advanceTimersByTimeAsync(30_000);
    expect(fetch.to("POST /api/keep_alive")).toHaveLength(2);
    expect(fetch.to("GET /api/battery")).toHaveLength(2);
  });

  it("names the wake button when the frame stops answering, and clears once it is back", async () => {
    const f = frame();
    await mounted();
    expect(asleepDialog()).toBe(false);

    f.sleep();
    await vi.advanceTimersByTimeAsync(30_000);
    expect(asleepDialog()).toBe(true);
    expect(document.body.textContent).toContain("Press the Green Button");

    // while asleep it retries every 5 s
    const before = f.fetch.to("POST /api/keep_alive").length;
    await vi.advanceTimersByTimeAsync(10_000);
    expect(f.fetch.to("POST /api/keep_alive").length).toBe(before + 2);

    f.wake();
    await vi.advanceTimersByTimeAsync(5_000);
    expect(asleepDialog()).toBe(false);
  });

  it("stops pinging while the tab is hidden and pings again on return", async () => {
    const { fetch } = frame();
    await mounted();
    const visibility = vi.spyOn(document, "visibilityState", "get");

    visibility.mockReturnValue("hidden");
    document.dispatchEvent(new Event("visibilitychange"));
    await vi.advanceTimersByTimeAsync(60_000);
    expect(fetch.to("POST /api/keep_alive")).toHaveLength(1);

    visibility.mockReturnValue("visible");
    document.dispatchEvent(new Event("visibilitychange"));
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("POST /api/keep_alive")).toHaveLength(2);
  });
});
