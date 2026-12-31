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
    ["success", "Update successful! The frame will restart..."],
    ["error", "Update failed"],
  ])("state %s shows %s", async (state, message) => {
    frame([status(state)]);
    const wrapper = await mounted();
    const alert = wrapper.find(".v-alert");
    if (message === null) expect(alert.exists()).toBe(false);
    else expect(alert.text()).toBe(message);
  });

  it("changes the channel without installing or keeping the old offer", async () => {
    const fetch = frame([status("update_available", { channel: "stable" })], {
      "PUT /api/ota/channel": { status: "success" },
    });
    const wrapper = await mounted();
    await wrapper.get('input[value="dev"]').setValue(true);
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("PUT /api/ota/channel")[0].body).toEqual({ channel: "dev" });
    expect(buttonNamed(wrapper, "Install")).toBeUndefined();
    expect(wrapper.text()).not.toContain("2.22.0");
    expect(fetch.to("POST /api/ota/update")).toHaveLength(0);
    expect(fetch.to("POST /api/ota/check")).toHaveLength(0);
  });

  it("ignores an old status poll that finishes after saving a new channel", async () => {
    let finish;
    const delayed = new Promise((resolve) => (finish = resolve));
    frame([status("idle", { channel: "stable" }), status("idle", { channel: "stable" }), delayed], {
      "PUT /api/ota/channel": { status: "success" },
    });
    const wrapper = await mounted();
    await buttonNamed(wrapper, "Check").trigger("click");
    await vi.advanceTimersByTimeAsync(1000);
    await wrapper.get('input[value="dev"]').setValue(true);
    await vi.advanceTimersByTimeAsync(0);
    finish(status("update_available", { channel: "stable" }));
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.get('input[value="dev"]').element.checked).toBe(true);
    expect(buttonNamed(wrapper, "Install")).toBeUndefined();
  });

  it("keeps the saved selection if the frame is busy", async () => {
    frame([status("idle", { channel: "dev" })], {
      "PUT /api/ota/channel": textResponse("Busy", 409),
    });
    const wrapper = await mounted();
    await wrapper.get('input[value="stable"]').setValue(true);
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.get('input[value="dev"]').element.checked).toBe(true);
    expect(wrapper.text()).toContain("Failed to save the release channel");
  });

  it("disables channel changes during an install and hides them on older firmware", async () => {
    frame([status("installing", { channel: "dev" })]);
    expect((await mounted()).get('input[value="stable"]').element.disabled).toBe(true);
    frame([status("idle")]);
    expect((await mounted()).find('input[value="dev"]').exists()).toBe(false);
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

  it("shows why the frame refused to install", async () => {
    const reason = "The firmware installed last is still on trial; try again in a few minutes";
    const fetch = frame([status("update_available")], {
      "POST /api/ota/update": { status: "error", message: reason },
    });
    const wrapper = await mounted();
    await buttonNamed(wrapper, "Install").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find(".v-alert").text()).toBe(`Failed to install update: ${reason}`);
    const polls = fetch.to("GET /api/ota/status").length;
    await vi.advanceTimersByTimeAsync(3000);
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

  it("keeps warnings for both failed builds when switching channels", async () => {
    frame(
      [
        status("idle", {
          channel: "stable",
          rolled_back_version: "2.22.0",
          other_rolled_back_version: "dev-abcdef0",
        }),
      ],
      {
        "PUT /api/ota/channel": { status: "success" },
      }
    );
    const wrapper = await mounted();
    await wrapper.get('input[value="dev"]').setValue(true);
    await vi.advanceTimersByTimeAsync(0);
    for (const version of ["2.22.0", "dev-abcdef0"]) {
      expect(wrapper.text()).toContain("Firmware " + version + " didn't start properly");
    }
  });

  it("names a release the frame went back from", async () => {
    frame([status("idle", { rolled_back_version: "2.22.0" })]);
    const wrapper = await mounted();
    expect(wrapper.text()).toContain("Firmware 2.22.0 didn't start properly");
  });

  it("says why the last automatic update didn't go through", async () => {
    frame([status("idle", { auto_update_error: "Battery too low to update (3510 mV)" })]);
    const wrapper = await mounted();
    expect(wrapper.text()).toContain("didn't go through: Battery too low to update (3510 mV).");
  });

  it.each([
    ["turning automatic updates off", 'input[type="checkbox"]', false],
    ["switching channels", 'input[value="dev"]', true],
  ])("drops that reason after %s", async (_, selector, value) => {
    frame([status("idle", { channel: "stable", auto_update_error: "OTA update failed" })], {
      "GET /api/config": { auto_update: true },
      "PATCH /api/config": { status: "success" },
      "PUT /api/ota/channel": { status: "success" },
    });
    const wrapper = await mounted();
    expect(wrapper.text()).toContain("OTA update failed");
    await wrapper.get(selector).setValue(value);
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.text()).not.toContain("OTA update failed");
  });

  it.each([
    [status("update_available"), [["Update available"]]],
    [
      status("idle", { auto_update_error: "OTA update failed" }),
      [["The last automatic update didn't go through"]],
    ],
    [status("idle"), undefined],
  ])("tells the tab what to look at: %j", async (answer, notices) => {
    frame([answer]);
    expect((await mounted()).emitted("notice")).toEqual(notices);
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

describe("OtaUpdate: install from a file", () => {
  const firmware = () => new File([new Uint8Array([0xe9, 1, 2])], "esp32-photoframe-x.bin");

  async function withFile(routes) {
    const fetch = frame([status("idle")], routes);
    const wrapper = await mounted();
    return { fetch, wrapper };
  }

  async function openAndChoose(wrapper) {
    const switches = wrapper.findAll(".v-switch input");
    await switches[switches.length - 1].setValue(true);
    await vi.advanceTimersByTimeAsync(0);
    const input = wrapper.find('input[type="file"]');
    Object.defineProperty(input.element, "files", { value: [firmware()] });
    await input.trigger("change");
    await vi.advanceTimersByTimeAsync(0);
  }

  it("lines its switch up with the auto update switch", async () => {
    const { wrapper } = await withFile();
    const [auto, upload] = wrapper.findAll(".v-switch").map((s) => s.classes());
    expect(upload.filter((c) => c.startsWith("v-input--density"))).toEqual(
      auto.filter((c) => c.startsWith("v-input--density"))
    );
  });

  it("is hidden until its switch is turned on", async () => {
    const { wrapper } = await withFile();
    expect(wrapper.find('input[type="file"]').exists()).toBe(false);
    expect(buttonNamed(wrapper, "Install file")).toBeUndefined();
    const switches = wrapper.findAll(".v-switch input");
    await switches[switches.length - 1].setValue(true);
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find('input[type="file"]').exists()).toBe(true);
    expect(wrapper.text()).toContain("esp32-photoframe-waveshare_photopainter_73.bin");
  });

  it("sends the file as the request body and reports the install", async () => {
    const { fetch, wrapper } = await withFile({
      "POST /api/ota/upload": { status: "success", message: "Firmware installed, restarting" },
    });
    await openAndChoose(wrapper);
    await buttonNamed(wrapper, "Install file").trigger("click");
    await vi.advanceTimersByTimeAsync(0);

    expect(fetch.to("POST /api/ota/upload")).toHaveLength(1);
    const [, init] = fetch.mock.calls.find(([url]) => String(url).endsWith("/api/ota/upload"));
    expect(init.body).toBeInstanceOf(File);
    expect(init.headers["Content-Type"]).toBe("application/octet-stream");
    expect(wrapper.find(".v-alert").text()).toBe("Update successful! The frame will restart...");
  });

  it("shows why the frame refused the file", async () => {
    const { wrapper } = await withFile({
      "POST /api/ota/upload": textResponse(
        JSON.stringify({ status: "error", message: "The firmware is for another board" }),
        400,
        "application/json"
      ),
    });
    await openAndChoose(wrapper);
    await buttonNamed(wrapper, "Install file").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find(".v-alert").text()).toBe(
      "Failed to install the file: The firmware is for another board"
    );
  });

  it("names the HTTP status when an older frame has no such endpoint", async () => {
    const { wrapper } = await withFile();
    await openAndChoose(wrapper);
    await buttonNamed(wrapper, "Install file").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find(".v-alert").text()).toBe("Failed to install the file: HTTP 404");
  });
});
