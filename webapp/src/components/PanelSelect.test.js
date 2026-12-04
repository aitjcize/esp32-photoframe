// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import PanelSelect from "./PanelSelect.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { fakeFetch, textResponse } from "../test/fakeFetch.js";
import { flushPromises, mountApp } from "../test/mount.js";

const EE04_PANELS = [
  {
    id: "7in3_spectra6",
    label: '7.3" Spectra 6 (800x480)',
    display_type: "spectra6",
    connector: "50-pin",
  },
  {
    id: "7in5_gray4",
    label: '7.5" 4-level gray (800x480)',
    display_type: "gc4",
    connector: "24-pin",
  },
  {
    id: "7in5_bw",
    label: '7.5" black and white (800x480)',
    display_type: "bw",
    connector: "24-pin",
  },
];

function mountWith(info) {
  const wrapper = mountApp(PanelSelect);
  const store = useAppStore();
  store.systemInfo = { ...store.systemInfo, ...info };
  return { wrapper, store };
}

async function choose(wrapper, id) {
  wrapper.findComponent({ name: "VSelect" }).vm.$emit("update:modelValue", id);
  await flushPromises();
}

function button(wrapper) {
  return wrapper.findAll("button").find((b) => b.text().includes("Restart with this panel"));
}

beforeEach(() => {
  vi.spyOn(console, "error").mockImplementation(() => {});
});
afterEach(() => {
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe("PanelSelect", () => {
  it("shows nothing on a board built around one panel", async () => {
    const { wrapper } = mountWith({
      panel: "7in3_spectra6",
      panels: [EE04_PANELS[0]],
    });
    await flushPromises();
    expect(wrapper.text()).toBe("");
  });

  it("shows nothing for a frame too old to report its panels", async () => {
    const { wrapper } = mountWith({ panel: undefined, panels: undefined });
    await flushPromises();
    expect(wrapper.text()).toBe("");
  });

  it("offers the board's panels with their connectors", async () => {
    const { wrapper } = mountWith({ panel: "7in3_spectra6", panels: EE04_PANELS });
    await flushPromises();
    expect(wrapper.findComponent({ name: "VSelect" }).props("items")).toEqual([
      { value: "7in3_spectra6", title: '7.3" Spectra 6 (800x480), 50-pin' },
      { value: "7in5_gray4", title: '7.5" 4-level gray (800x480), 24-pin' },
      { value: "7in5_bw", title: '7.5" black and white (800x480), 24-pin' },
    ]);
    // nothing to apply until another panel is picked
    expect(button(wrapper).attributes("disabled")).toBeDefined();
    expect(wrapper.text()).not.toContain("jumper");
  });

  it("restarts the frame with the chosen panel and waits for it", async () => {
    vi.useFakeTimers();
    let restarted = false;
    const fetch = fakeFetch({
      "POST /api/panel": () => {
        restarted = true;
        return { status: "success", restart: true };
      },
      "GET /api/system-info": () =>
        restarted
          ? { panel: "7in5_bw", panels: EE04_PANELS, display_type: "bw" }
          : new Error("frame restarting"),
      "GET /api/settings/palette": () =>
        restarted ? { black_y: 0.02, white_y: 0.6, gamma: 1.3 } : new Error("restarting"),
      "GET /api/settings/processing": { saturation: 0 },
    });
    vi.stubGlobal("fetch", fetch);
    const { wrapper, store } = mountWith({ panel: "7in3_spectra6", panels: EE04_PANELS });
    await flushPromises();

    await choose(wrapper, "7in5_bw");
    expect(wrapper.text()).toContain("Set the board's jumper to the panel's connector");
    await button(wrapper).trigger("click");
    await flushPromises();
    expect(fetch.to("POST /api/panel")[0].body).toEqual({ panel: "7in5_bw" });
    expect(wrapper.text()).toContain('Restarting to drive the 7.5" black and white (800x480)');

    await vi.advanceTimersByTimeAsync(3000);
    await flushPromises();
    expect(store.systemInfo.display_type).toBe("bw");
    // the gray panel's calibration replaces the 6-ink palette
    expect(useSettingsStore().palette).toEqual({ black_y: 0.02, white_y: 0.6, gamma: 1.3 });
    expect(wrapper.text()).toContain('Driving the 7.5" black and white (800x480).');
  });

  it("says so when the frame doesn't come back", async () => {
    vi.useFakeTimers();
    vi.stubGlobal(
      "fetch",
      fakeFetch({
        "POST /api/panel": { status: "success", restart: true },
        "GET /api/system-info": new Error("gone"),
      })
    );
    const { wrapper } = mountWith({ panel: "7in3_spectra6", panels: EE04_PANELS });
    await flushPromises();
    await choose(wrapper, "7in5_gray4");
    await button(wrapper).trigger("click");
    await vi.advanceTimersByTimeAsync(93_000);
    await flushPromises();
    expect(wrapper.text()).toContain("The frame hasn't come back yet");
  });

  it("shows the frame's refusal", async () => {
    vi.stubGlobal(
      "fetch",
      fakeFetch({ "POST /api/panel": textResponse("Unknown panel", 400, "text/plain") })
    );
    const { wrapper } = mountWith({ panel: "7in3_spectra6", panels: EE04_PANELS });
    await flushPromises();
    await choose(wrapper, "7in5_gray4");
    await button(wrapper).trigger("click");
    await flushPromises();
    expect(wrapper.text()).toContain("Couldn't change the panel: Unknown panel");
  });
});
