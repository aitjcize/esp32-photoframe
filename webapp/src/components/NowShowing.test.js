// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import NowShowing from "./NowShowing.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { fakeFetch, jsonResponse, textResponse } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

const jpeg =
  (...bytes) =>
  () =>
    new Response(new Uint8Array(bytes), { headers: { "content-type": "image/jpeg" } });
const config = (more) => ({
  auto_rotate: true,
  rotate_schedules: [{ id: "a", source: "storage", cron: ["0 13 *"] }],
  ...more,
});

let visibility;
async function mounted(routes = {}) {
  const fetch = fakeFetch({
    "GET /api/current_image": jpeg(1, 2, 3),
    "GET /api/config": config(),
    "POST /api/rotate": { status: "success" },
    ...routes,
  });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(NowShowing);
  await useSettingsStore().loadDeviceSettings();
  await vi.advanceTimersByTimeAsync(0);
  return { wrapper, fetch, asked: () => fetch.to("GET /api/current_image").length };
}

beforeEach(() => {
  vi.useFakeTimers({ now: new Date(2026, 11, 31, 11, 0) });
  vi.spyOn(console, "error").mockImplementation(() => {});
  let n = 0;
  URL.createObjectURL = vi.fn(() => `blob:${++n}`);
  URL.revokeObjectURL = vi.fn();
  visibility = vi.spyOn(document, "visibilityState", "get").mockReturnValue("visible");
});
afterEach(() => {
  vi.useRealTimers();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

describe("NowShowing", () => {
  it("shows the frame's picture, and when and from where the next one comes", async () => {
    const { wrapper } = await mounted();
    expect(wrapper.find("img").attributes("src")).toBe("blob:1");
    expect(wrapper.text()).toMatch(/Changes today at/);
    expect(wrapper.text()).toContain("The next picture comes from the frame's storage.");
  });

  it("names the server the next picture comes from, without the rest of its URL", async () => {
    const url = "http://nas.local:9607/image?token=secret";
    const { wrapper } = await mounted({
      "GET /api/config": config({
        rotate_schedules: [{ id: "a", source: "url", url, cron: ["0 13 *"] }],
      }),
    });
    expect(wrapper.text()).toContain("The next picture comes from nas.local:9607.");
    expect(wrapper.html()).not.toContain("secret");
  });

  it("goes by the saved schedule, not one being edited", async () => {
    const { wrapper } = await mounted();
    useSettingsStore().deviceSettings.autoRotate = false;
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.text()).toMatch(/Changes today at/);
  });

  it("says that the picture stays with auto rotate off", async () => {
    const { wrapper } = await mounted({ "GET /api/config": config({ auto_rotate: false }) });
    expect(wrapper.text()).toContain("Auto rotate is off");
  });

  it("takes the panel's shape as it hangs until a picture has loaded", async () => {
    const { wrapper } = await mounted({
      "GET /api/current_image": textResponse("No image currently displayed", 404),
    });
    const shape = () => wrapper.find(".panel").element.style.getPropertyValue("--shape");
    expect(wrapper.text()).toContain("No preview of this picture");
    expect(Number(shape())).toBeCloseTo(800 / 480);
    useSettingsStore().appliedOrientation = "portrait";
    await vi.advanceTimersByTimeAsync(0);
    expect(Number(shape())).toBeCloseTo(480 / 800);
  });

  it("shows the next picture when asked, and that the panel is being redrawn", async () => {
    let drawn;
    const { wrapper, asked } = await mounted({
      "POST /api/rotate": () => new Promise((done) => (drawn = done)),
    });
    const before = asked();
    await wrapper.find("button").trigger("click");
    expect(wrapper.text()).toContain("Updating the display…");
    expect(wrapper.find("button").attributes("disabled")).toBeDefined();
    drawn({ status: "success" });
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.text()).toMatch(/Changes today at/);
    expect(asked()).toBe(before + 1);
  });

  it("keeps the picture when the frame refuses to change it", async () => {
    const { wrapper } = await mounted({
      "POST /api/rotate": jsonResponse({ status: "busy", message: "Installing" }, 503),
    });
    await wrapper.find("button").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(useAppStore().nextFailure).toBe("Installing");
    expect(wrapper.find("img").attributes("src")).toBe("blob:1");
  });

  it("follows changes made at the frame, and leaves the same picture alone", async () => {
    let picture = jpeg(1, 2, 3);
    const { wrapper } = await mounted({ "GET /api/current_image": () => picture() });
    await vi.advanceTimersByTimeAsync(30000);
    expect(wrapper.find("img").attributes("src")).toBe("blob:1");
    picture = jpeg(1, 2, 4);
    await vi.advanceTimersByTimeAsync(30000);
    expect(wrapper.find("img").attributes("src")).toBe("blob:2");
    expect(URL.revokeObjectURL).toHaveBeenCalledWith("blob:1");
  });

  it("keeps the last picture of a frame that fell asleep", async () => {
    let asleep = false;
    const { wrapper } = await mounted({
      "GET /api/current_image": () => (asleep ? new TypeError("Failed to fetch") : jpeg(1)()),
    });
    asleep = true;
    await vi.advanceTimersByTimeAsync(30000);
    expect(wrapper.find("img").attributes("src")).toBe("blob:1");
  });

  it("asks only while the page is in view, and at once when it is again", async () => {
    const { asked } = await mounted();
    const before = asked();
    visibility.mockReturnValue("hidden");
    await vi.advanceTimersByTimeAsync(90000);
    expect(asked()).toBe(before);
    visibility.mockReturnValue("visible");
    document.dispatchEvent(new Event("visibilitychange"));
    expect(asked()).toBe(before + 1);
  });

  it("doesn't read a whole picture again every 30 s", async () => {
    const { asked } = await mounted({ "GET /api/current_image": jpeg(...Array(103000).fill(7)) });
    const before = asked();
    await vi.advanceTimersByTimeAsync(90000);
    expect(asked()).toBe(before);
  });

  it("is being redrawn until the last of two requests is answered", async () => {
    let drawn;
    const { wrapper, asked } = await mounted({
      "POST /api/rotate": () => new Promise((done) => (drawn = done)),
      "POST /api/display": jsonResponse({ status: "busy", message: "Busy" }, 503),
    });
    const before = asked();
    await wrapper.find("button").trigger("click");
    await useAppStore().displayImage("Default", "a.png");
    // Nor does it read the picture meanwhile
    await vi.advanceTimersByTimeAsync(30000);
    expect(wrapper.text()).toContain("Updating the display…");
    expect(asked()).toBe(before);
    drawn({ status: "success" });
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.text()).not.toContain("Updating the display…");
    expect(asked()).toBe(before + 1);
  });

  it("takes a slow answer though a later request failed, but not after a newer one", async () => {
    const answers = [];
    const { wrapper } = await mounted({
      "GET /api/current_image": () => new Promise((done) => answers.push(done)),
    });
    const store = useAppStore();
    store.loadCurrentImage();
    answers[1](textResponse("Busy", 503));
    await vi.advanceTimersByTimeAsync(0);
    answers[0](jpeg(1)());
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find("img").attributes("src")).toBe("blob:1");

    store.loadCurrentImage();
    store.loadCurrentImage();
    answers[3](jpeg(3)());
    await vi.advanceTimersByTimeAsync(0);
    answers[2](jpeg(2)());
    await vi.advanceTimersByTimeAsync(0);
    expect(URL.createObjectURL).toHaveBeenCalledTimes(2);
  });

  it("names the one source of firmware without schedules", async () => {
    const { wrapper } = await mounted({
      "GET /api/config": {
        auto_rotate: true,
        rotate_cron: ["0 13 *"],
        rotation_mode: "url",
        image_url: "http://nas.local/image",
      },
    });
    expect(wrapper.text()).toContain("The next picture comes from nas.local.");
  });

  it("stops asking once it is gone", async () => {
    const { wrapper, asked } = await mounted();
    const before = asked();
    wrapper.unmount();
    await vi.advanceTimersByTimeAsync(90000);
    expect(asked()).toBe(before);
  });
});
