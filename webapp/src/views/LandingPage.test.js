// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import LandingPage from "./LandingPage.vue";
import { fakeFetch, textResponse } from "../test/fakeFetch.js";
import { mountApp } from "../test/mount.js";

const stubs = { ImageProcessing: true, ProcessingControls: true };
const BOARD = "waveshare_photopainter_73";
const missing = () => textResponse("Not Found", 404);

async function mounted(routes) {
  const fetch = fakeFetch({ "GET /taipei101.jpg": missing, ...routes });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(LandingPage, { global: { stubs } });
  await vi.advanceTimersByTimeAsync(0);
  return { wrapper, fetch, setup: wrapper.vm.$.setupState };
}

beforeEach(() => {
  vi.useFakeTimers();
  vi.spyOn(console, "error").mockImplementation(() => {});
  vi.spyOn(console, "log").mockImplementation(() => {});
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("LandingPage firmware versions", () => {
  it("labels stable with the version the flasher really installs", async () => {
    const { setup, fetch } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v2.21.0" },
      [`GET /${BOARD}/manifest-dev.json`]: { version: "v2.21.0-12-gabc" },
    });
    expect(setup.stableVersion).toBe("v2.21.0");
    expect(setup.devVersion).toBe("v2.21.0-12-gabc");
    expect(setup.selectedVersion).toBe("stable");
    // the release API is not asked when a manifest is deployed
    expect(fetch.calls.some((c) => c.path.includes("/releases/latest"))).toBe(false);
  });

  it("a board with only a dev build defaults to dev and names the latest release", async () => {
    const { setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: missing,
      "GET /repos/aitjcize/esp32-photoframe/releases/latest": { tag_name: "v2.20.1" },
      [`GET /${BOARD}/manifest-dev.json`]: missing,
      "GET /manifest-dev.json": { version: "dev-shared" },
    });
    expect(setup.stableAvailable).toBe(false);
    expect(setup.selectedVersion).toBe("dev");
    expect(setup.stableVersion).toBe("v2.20.1");
    expect(setup.devVersion).toBe("dev-shared");
  });

  it("says unknown when neither the manifest nor the release API answer", async () => {
    const { setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: new TypeError("offline"),
      "GET /repos/aitjcize/esp32-photoframe/releases/latest": new TypeError("offline"),
    });
    expect(setup.stableVersion).toBe("unknown");
    expect(setup.devVersion).toBe("loading…");
  });

  it("looks the versions up again for another board", async () => {
    const { setup, fetch } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v1" },
      "GET /seeedstudio_reterminal_e1001/manifest.json": { version: "v2" },
    });
    setup.selectedBoard = "seeedstudio_reterminal_e1001";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.stableVersion).toBe("v2");
    expect(fetch.to("GET /seeedstudio_reterminal_e1001/manifest.json")).toHaveLength(1);
  });
});

describe("LandingPage demo", () => {
  it("opens the sample photo when it is deployed", async () => {
    const { setup } = await mounted({ "GET /taipei101.jpg": new Response("jpeg") });
    expect(setup.selectedFile.name).toBe("taipei101.jpg");
  });

  it("starts on custom (stucki) and switches to a preset's values", async () => {
    const { setup } = await mounted({});
    expect(setup.currentPreset).toBe("custom");
    setup.onPresetChange("vivid");
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.currentPreset).toBe("vivid");
    expect(setup.params.saturation).toBe(1.6);
    setup.onPresetChange("custom");
    expect(setup.params.saturation).toBe(1.6);
  });

  it("only takes an image from a drop", async () => {
    const { setup } = await mounted({});
    await setup.onDrop({
      dataTransfer: { files: [new File(["x"], "a.txt", { type: "text/plain" })] },
    });
    expect(setup.selectedFile).toBeNull();
    const photo = new File(["x"], "a.png", { type: "image/png" });
    await setup.onDrop({ dataTransfer: { files: [photo] } });
    expect(setup.selectedFile).toBe(photo);
    setup.newImage();
    expect(setup.selectedFile).toBeNull();
  });

  it("lists every board from boards.json", async () => {
    const { setup } = await mounted({});
    expect(setup.supportedBoards.map((b) => b.value)).toContain("seeedstudio_reterminal_e1002");
    expect(setup.selectedBoardMeta.value).toBe(BOARD);
  });
});

describe("LandingPage panel choice", () => {
  const EE04 = "seeedstudio_xiao_ee04";

  it("offers no panel choice on a board built around one panel", async () => {
    const { wrapper, setup } = await mounted({});
    expect(setup.boardPanels).toHaveLength(0);
    expect(wrapper.find("#flash-panel").exists()).toBe(false);
  });

  it("installs the board's manifest unless a panel is chosen", async () => {
    const { wrapper, setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v3" },
      [`GET /${EE04}/manifest.json`]: { version: "v3" },
      [`GET /${EE04}/manifest-7in5_gray4.json`]: { version: "v3" },
    });
    setup.selectedBoard = EE04;
    await vi.advanceTimersByTimeAsync(0);
    const options = wrapper.findAll("#flash-panel option").map((o) => o.text());
    expect(options).toEqual([
      'Keep the panel it has (a new frame: 7.3" Spectra 6, 50-pin)',
      '7.3" Spectra 6, 50-pin',
      '7.5" 4-level gray, 24-pin',
      '7.5" black and white, 24-pin',
    ]);
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest.json`);

    setup.selectedPanel = "7in5_gray4";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest-7in5_gray4.json`);
    expect(setup.panelManifestAvailable).toBe(true);

    setup.selectedVersion = "dev";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest-dev-7in5_gray4.json`);
  });

  it("says so when the version has no manifest for the panel", async () => {
    const { wrapper, setup } = await mounted({
      [`GET /${EE04}/manifest.json`]: { version: "v2.22.1" },
      [`GET /${EE04}/manifest-7in5_bw.json`]: missing,
    });
    setup.selectedBoard = EE04;
    await vi.advanceTimersByTimeAsync(0);
    setup.selectedPanel = "7in5_bw";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.panelManifestAvailable).toBe(false);
    expect(wrapper.text()).toContain("This version can't be installed with a panel chosen");
  });

  it("forgets the panel when another board is picked", async () => {
    const { setup } = await mounted({});
    setup.selectedBoard = EE04;
    await vi.advanceTimersByTimeAsync(0);
    setup.selectedPanel = "7in5_bw";
    setup.selectedBoard = "seeedstudio_xiao_ee03";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.selectedPanel).toBe("");
  });
});
