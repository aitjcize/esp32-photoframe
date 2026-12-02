// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import OtaUpdate from "./OtaUpdate.vue";
import { fakeFetch, textResponse } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

const status = (state, extra = {}) => ({
  state,
  current_version: "2.21.0",
  latest_version: "2.22.0",
  progress_percent: 0,
  ...extra,
});

// The status the frame reports, one entry per poll (the last one repeats)
function frame(statuses, routes = {}) {
  let i = 0;
  const fetch = fakeFetch({
    "GET /api/ota/status": () => statuses[Math.min(i++, statuses.length - 1)],
    "GET /api/config": { auto_update: false },
    "POST /api/ota/check": { status: "success", update_available: true },
    "POST /api/ota/update": { status: "success", message: "OTA update started" },
    ...routes,
  });
  vi.stubGlobal("fetch", fetch);
  return fetch;
}

const buttonNamed = (wrapper, name) => wrapper.findAll("button").find((b) => b.text() === name);

async function mounted() {
  const wrapper = mountApp(OtaUpdate);
  await vi.advanceTimersByTimeAsync(0);
  return wrapper;
}

beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(console, "error").mockImplementation(() => {});
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("OtaUpdate", () => {
  it.each([
    ["idle", null],
    ["checking", "Checking for updates..."],
    ["update_available", "Update available: 2.22.0"],
    ["downloading", "Downloading firmware..."],
    ["installing", "Installing firmware..."],
    ["success", "Update successful! Device will reboot..."],
    ["error", "Update failed"],
  ])("state %s shows %s", async (state, message) => {
    frame([status(state)]);
    const wrapper = await mounted();
    const alert = wrapper.find(".v-alert");
    if (message === null) expect(alert.exists()).toBe(false);
    else expect(alert.text()).toBe(message);
  });

  it("shows the frame's reason for a failure", async () => {
    frame([status("error", { error_message: "Download failed" })]);
    const wrapper = await mounted();
    expect(wrapper.find(".v-alert").text()).toBe("Download failed");
  });

  it("offers Install only when an update is available", async () => {
    frame([status("idle")]);
    expect(buttonNamed(await mounted(), "Install")).toBeUndefined();
    frame([status("update_available")]);
    expect(buttonNamed(await mounted(), "Install")).toBeDefined();
  });

  it("polls every second while installing and stops at the end", async () => {
    const fetch = frame([
      status("update_available"),
      status("downloading", { progress_percent: 40 }),
      status("installing", { progress_percent: 100 }),
      status("success", { progress_percent: 100 }),
    ]);
    const wrapper = await mounted();
    await buttonNamed(wrapper, "Install").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.text()).toContain("40%");

    await vi.advanceTimersByTimeAsync(1000);
    expect(wrapper.text()).toContain("Installing firmware...");
    await vi.advanceTimersByTimeAsync(1000);
    expect(wrapper.text()).toContain("Update successful!");

    const polls = fetch.to("GET /api/ota/status").length;
    await vi.advanceTimersByTimeAsync(5000);
    expect(fetch.to("GET /api/ota/status")).toHaveLength(polls);
  });

  it("says the frame is up to date when a check finds nothing", async () => {
    frame([status("idle", { latest_version: "2.21.0" })], {
      "POST /api/ota/check": { status: "success", update_available: false },
    });
    const wrapper = await mounted();
    expect(wrapper.find(".v-alert").exists()).toBe(false);
    await buttonNamed(wrapper, "Check").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find(".v-alert").text()).toBe("You're running the latest version.");
    expect(buttonNamed(wrapper, "Install")).toBeUndefined();
  });

  it("follows a check that is still running to its end", async () => {
    const fetch = frame([status("idle"), status("checking"), status("update_available")]);
    const wrapper = await mounted();
    await buttonNamed(wrapper, "Check").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find(".v-alert").text()).toBe("Checking for updates...");
    await vi.advanceTimersByTimeAsync(1000);
    expect(wrapper.find(".v-alert").text()).toBe("Update available: 2.22.0");
    const polls = fetch.to("GET /api/ota/status").length;
    await vi.advanceTimersByTimeAsync(3000);
    expect(fetch.to("GET /api/ota/status")).toHaveLength(polls);
  });

  it("says why a check could not start", async () => {
    frame([status("idle")], { "POST /api/ota/check": textResponse("", 500) });
    const wrapper = await mounted();
    await buttonNamed(wrapper, "Check").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find(".v-alert").text()).toBe("Failed to check for updates: HTTP 500");
  });

  it("names a release the frame went back from", async () => {
    frame([status("idle", { rolled_back_version: "2.22.0" })]);
    const wrapper = await mounted();
    expect(wrapper.text()).toContain("Firmware 2.22.0 didn't start properly");
  });

  it("saves the auto update switch on its own and undoes it on failure", async () => {
    const fetch = frame([status("idle")], {
      "PATCH /api/config": textResponse("", 401, "application/json"),
    });
    const wrapper = await mounted();
    const toggle = wrapper.find('input[type="checkbox"]');
    await toggle.setValue(true);
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("PATCH /api/config")[0].body).toEqual({ auto_update: true });
    expect(toggle.element.checked).toBe(false);
    expect(wrapper.find(".v-alert").text()).toBe(
      "Failed to save the auto update setting: HTTP 401"
    );
  });

  it("loads the auto update switch from the frame", async () => {
    frame([status("idle")], { "GET /api/config": { auto_update: true } });
    const wrapper = await mounted();
    expect(wrapper.find('input[type="checkbox"]').element.checked).toBe(true);
  });
});
