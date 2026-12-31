// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import boards from "../../../boards/boards.json";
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

describe("LandingPage header", () => {
  it("asks for a star on GitHub", async () => {
    const { wrapper } = await mounted({});
    const link = wrapper.find(".nav-github");
    expect(link.text()).toBe("Star on GitHub");
    expect(link.attributes("href")).toBe("https://github.com/aitjcize/esp32-photoframe");
  });
});

describe("LandingPage demo", () => {
  it("opens the sample photo when it is deployed", async () => {
    const { setup } = await mounted({ "GET /taipei101.jpg": new Response("jpeg") });
    expect(setup.selectedFile.name).toBe("taipei101.jpg");
  });

  it("starts on balanced and switches to a preset's values", async () => {
    const { setup } = await mounted({});
    expect(setup.currentPreset).toBe("balanced");
    expect(setup.params).toMatchObject({ ditherAlgorithm: "floyd-steinberg" });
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

  it("groups every flasher option once by hardware and keeps the selected board's manifest", async () => {
    const c5 = "seeedstudio_xiao_esp32c5";
    const { wrapper, setup } = await mounted({
      [`GET /${c5}/manifest-dev.json`]: { version: "dev-abcdef0" },
    });
    const select = wrapper.get("#flash-board");
    const groups = select
      .findAll("optgroup")
      .map((group) => [
        group.attributes("label"),
        group.findAll("option").map((option) => option.element.value),
      ]);
    expect(groups).toEqual([
      [
        "Ready-made devices",
        [
          BOARD,
          "bloomin8_133_gen2",
          "seeedstudio_reterminal_e1001",
          "seeedstudio_reterminal_e1002",
          "seeedstudio_reterminal_e1003",
          "seeedstudio_reterminal_e1004",
          "seeedstudio_reterminal_sticky",
          "m5stack_m5paper_v11",
          "paperlesspaper_openpaper7",
          "picpak",
        ],
      ],
      [
        "E-paper driver boards",
        [
          "waveshare_epaper_133e6",
          "seeedstudio_xiao_ee02",
          "seeedstudio_xiao_ee03",
          "seeedstudio_xiao_ee04",
          "seeedstudio_xiao_ee04/7in5_bw",
          "seeedstudio_xiao_ee05",
        ],
      ],
      ["ESP32 boards with a HAT", ["generic_esp32s3", c5]],
    ]);
    expect(select.element.options).toHaveLength(setup.supportedBoards.length + 1);
    expect(wrapper.get(".hero-meta strong").text()).toBe(String(setup.supportedBoards.length));
    expect(select.element.value).toBe(BOARD);
    await select.setValue(c5);
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${c5}/manifest-dev.json`);
  });

  it("installs the Bloomin8 Gen 2, not the untried Gen 1", async () => {
    const { setup } = await mounted({});
    const ids = setup.supportedBoards.map((b) => b.value);
    expect(ids).not.toContain("bloomin8_133_gen1");
    expect(ids).toContain("bloomin8_133_gen2");
  });

  it("lists released boards from boards.json", async () => {
    const { setup } = await mounted({});
    expect(setup.supportedBoards.map((b) => b.value)).toContain("seeedstudio_reterminal_e1002");
    expect(setup.selectedBoardMeta.value).toBe(BOARD);
  });

  it("lists the XIAO boards in model order", async () => {
    const { setup } = await mounted({});
    const xiao = setup.supportedBoards.map((b) => b.value).filter((id) => id.includes("xiao"));
    expect(xiao).toEqual([
      "seeedstudio_xiao_ee02",
      "seeedstudio_xiao_ee03",
      "seeedstudio_xiao_ee04",
      "seeedstudio_xiao_ee05",
      "seeedstudio_xiao_esp32c5",
    ]);
  });
});

describe("LandingPage devices", () => {
  const card = (wrapper, id) => wrapper.get(`[data-board="${id}"]`);

  it("shows every board under its vendor with a picture, screen and status", async () => {
    const { wrapper } = await mounted({});
    expect(wrapper.findAll("[data-vendor] h3").map((h) => h.text())).toEqual([
      "Waveshare",
      "Seeed Studio",
      "M5Stack",
      "Bloomin8",
      "paperlesspaper",
      "PicPak",
      "Build your own",
    ]);
    const cards = wrapper.findAll("[data-board]");
    expect(cards).toHaveLength(boards.filter((b) => !b.unlisted).length);
    for (const c of cards) expect(c.find("svg.device-art").exists()).toBe(true);
    const e1002 = card(wrapper, "seeedstudio_reterminal_e1002").text();
    for (const text of ["Supported", "reTerminal E1002", '7.3" 6-color', "800 × 480"]) {
      expect(e1002).toContain(text);
    }
  });

  it("picks the board in the installer from its card", async () => {
    const { wrapper, setup } = await mounted({});
    await card(wrapper, "m5stack_m5paper_v11").get("button").trigger("click");
    expect(setup.selectedBoard).toBe("m5stack_m5paper_v11");
    expect(wrapper.get("#flash-board").element.value).toBe("m5stack_m5paper_v11");
  });

  it("sends Bloomin8 owners to the instructions before the installer", async () => {
    const { wrapper, setup } = await mounted({});
    const gen2 = card(wrapper, "bloomin8_133_gen2");
    expect(gen2.text()).toContain("Supported");
    expect(gen2.get("button").text()).toContain("Instructions");
    await gen2.get("button").trigger("click");
    expect(setup.selectedBoard).toBe(BOARD);
    expect(wrapper.text()).not.toContain("Gen 1");
    await wrapper.get('#bloomin8 a[href="#flash"]').trigger("click");
    expect(setup.selectedBoard).toBe("bloomin8_133_gen2");
    expect(wrapper.get("#bloomin8").text()).toContain("press the power button 4 times");
  });

  it("adds the Canvas's button presses to the installer's steps, only for it", async () => {
    const { wrapper, setup } = await mounted({});
    const steps = () => wrapper.findAll(".flash-steps li").map((li) => li.text());
    expect(steps()).toHaveLength(5);
    expect(steps().join()).not.toContain("power button");
    setup.selectedBoard = "bloomin8_133_gen2";
    await vi.advanceTimersByTimeAsync(0);
    expect(steps()).toHaveLength(7);
    expect(steps()[1]).toContain("4 times to turn on its USB port");
    expect(steps()[2]).toMatch(/once more to wake the frame, listen for the start-up\s+sound/);
    expect(steps()[4]).toContain("around 4 minutes");
  });

  it("asks Bloomin8 owners to confirm a backup before the install button works", async () => {
    const { wrapper, setup } = await mounted({});
    const install = () => wrapper.find("#flash esp-web-install-button").exists();
    expect(install()).toBe(true); // other boards aren't asked
    setup.selectedBoard = "bloomin8_133_gen2";
    await vi.advanceTimersByTimeAsync(0);
    expect(install()).toBe(false);
    await wrapper.get("#flash [data-test=ask]").trigger("click");
    expect(install()).toBe(false);
    await wrapper.get("#flash [data-test=confirm]").trigger("click");
    expect(install()).toBe(true);
    // asked again after another board
    setup.selectedBoard = BOARD;
    await vi.advanceTimersByTimeAsync(0);
    setup.selectedBoard = "bloomin8_133_gen2";
    await vi.advanceTimersByTimeAsync(0);
    expect(install()).toBe(false);
  });

  it("asks OpenPaper 7 owners the same, about their own frame", async () => {
    const { wrapper } = await mounted({});
    await card(wrapper, "paperlesspaper_openpaper7").get("button").trigger("click");
    await wrapper.get("#flash [data-test=ask]").trigger("click");
    const gate = wrapper.get("#flash .gate").text();
    expect(gate).toContain("Have you backed up this OpenPaper 7?");
    expect(gate).toContain("certificates");
    expect(gate).not.toContain("Bloomin8");
  });

  it("tells PicPak owners when to hold the button and when to unplug", async () => {
    const { wrapper } = await mounted({});
    expect(wrapper.get(".flash-steps").text()).not.toContain("Unplug");
    await wrapper.get("#flash-board").setValue("picpak");
    const steps = wrapper.findAll(".flash-steps li").map((li) => li.text());
    expect(steps[0]).toContain("Hold the frame's button while you plug in");
    expect(steps[3]).toContain("Unplug the frame and press its button");
  });

  it("asks PicPak owners too", async () => {
    const { wrapper } = await mounted({});
    await card(wrapper, "picpak").get("button").trigger("click");
    await wrapper.get("#flash [data-test=ask]").trigger("click");
    expect(wrapper.get("#flash .gate").text()).toContain("Have you backed up this PicPak?");
  });

  it("offers a backup next to the installer", async () => {
    const { wrapper } = await mounted({});
    expect(wrapper.get("#flash #backup").text()).toContain("Back up my frame");
  });
});

describe("LandingPage frame finder", () => {
  const shown = (wrapper) => wrapper.findAll("[data-board]").map((c) => c.attributes("data-board"));
  const chip = (wrapper, text) => wrapper.findAll(".chip").find((c) => c.text() === text);
  const total = boards.filter((b) => !b.unlisted).length;

  it("narrows the list while typing, and says how many match", async () => {
    const { wrapper } = await mounted({});
    const count = wrapper.get(".finder-count");
    expect(count.attributes("aria-live")).toBe("polite");
    expect(count.text()).toBe(`${total} frames and boards`);
    expect(wrapper.find(".finder-clear").exists()).toBe(false);

    await wrapper.get("#frame-search").setValue("e1002");
    expect(shown(wrapper)).toEqual(["seeedstudio_reterminal_e1002"]);
    expect(wrapper.findAll("[data-vendor]")).toHaveLength(1);
    expect(count.text()).toBe(`1 of ${total} matches`);
  });

  it("has a label, and clears with the button or Escape", async () => {
    const { wrapper } = await mounted({});
    const field = wrapper.get("#frame-search");
    expect(wrapper.get('label[for="frame-search"]').text()).toContain("Search");
    await field.setValue("sticky");
    await field.trigger("keydown", { key: "Escape" });
    expect(shown(wrapper)).toHaveLength(total);
    await field.setValue("sticky");
    await chip(wrapper, "Grayscale").trigger("click");
    await wrapper.get(".finder-clear").trigger("click");
    expect(field.element.value).toBe("");
    expect(shown(wrapper)).toHaveLength(total);
  });

  it("filters by one kind and one screen at a time", async () => {
    const { wrapper } = await mounted({});
    await chip(wrapper, "Ready-made").trigger("click");
    await chip(wrapper, "Color").trigger("click");
    expect(shown(wrapper)).toContain(BOARD);
    await chip(wrapper, "Grayscale").trigger("click");
    expect(chip(wrapper, "Color").attributes("aria-pressed")).toBe("false");
    expect(chip(wrapper, "Grayscale").attributes("aria-pressed")).toBe("true");
    expect(shown(wrapper)).not.toContain(BOARD);
    expect(shown(wrapper)).toContain("m5stack_m5paper_v11");
    await chip(wrapper, "Ready-made").trigger("click");
    expect(shown(wrapper)).toContain("seeedstudio_xiao_ee03");
  });

  it("says where to ask for a frame that isn't listed", async () => {
    const { wrapper } = await mounted({});
    expect(wrapper.find(".finder-empty").exists()).toBe(false);
    await wrapper.get("#frame-search").setValue("kindle");
    const empty = wrapper.get(".finder-empty");
    expect(empty.get("a").attributes("href")).toBe(
      "https://github.com/aitjcize/esp32-photoframe/issues"
    );
    await empty.get("button").trigger("click");
    expect(shown(wrapper)).toHaveLength(total);
  });

  it("installs on the frame that was found", async () => {
    const { wrapper, setup } = await mounted({});
    await wrapper.get("#frame-search").setValue("trmnl");
    await wrapper.get("[data-board] button").trigger("click");
    expect(setup.selectedBoard).toBe("seeedstudio_xiao_ee04");
  });

  it("shows the chosen frame next to the installer, a kit with its own panel", async () => {
    const { wrapper, setup } = await mounted({});
    expect(wrapper.find(".flash-board-art svg").exists()).toBe(true);
    await wrapper.get("#flash-board").setValue("seeedstudio_xiao_ee04");
    expect(setup.selectedArt).toMatchObject({ tone: "color", other: { tone: "gray" } });
    // and only the panel chosen for the board
    setup.selectedPanel = "7in5_gray4";
    expect(setup.selectedArt).toMatchObject({ diagonal: 7.5, tone: "gray" });
    expect(setup.selectedArt.other).toBeUndefined();
    await wrapper.get("#flash-board").setValue("seeedstudio_xiao_ee04/7in5_bw");
    expect(setup.selectedArt).toMatchObject({ diagonal: 7.5, tone: "bw" });
    expect(setup.selectedArt.other).toBeUndefined();
  });
});

describe("LandingPage disclaimer", () => {
  it("says so next to the installer, with the whole text on the page", async () => {
    const { wrapper } = await mounted({});
    expect(wrapper.get('#flash a[href="#disclaimer"]').text()).toContain("disclaimer");
    const text = wrapper.get("#disclaimer").text();
    expect(text).toContain("without warranty of any kind");
    expect(text).toContain("personal injury");
  });
});

describe("LandingPage panel choice", () => {
  const EE04 = "seeedstudio_xiao_ee04";

  it("offers only EE05's 24-pin panels and installs the selected manifest", async () => {
    const board = "seeedstudio_xiao_ee05";
    const { setup } = await mounted({
      [`GET /${board}/manifest-dev.json`]: { version: "dev-abcdef0" },
      [`GET /${board}/manifest-dev-4in26_bw.json`]: { version: "dev-abcdef0" },
    });
    setup.selectedBoard = board;
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.boardPanels.map((panel) => panel.id)).toEqual([
      "4in26_bw",
      "7in5_gray4",
      "7in5_bw",
    ]);
    setup.selectedPanel = "4in26_bw";
    expect(setup.manifestUrl).toBe(`/${board}/manifest-dev-4in26_bw.json`);
  });

  it("offers no panel choice on a board built around one panel", async () => {
    const { wrapper, setup } = await mounted({});
    expect(setup.boardPanels).toHaveLength(0);
    expect(wrapper.find("#flash-panel").exists()).toBe(false);
  });

  it("installs the board's manifest unless a panel is chosen", async () => {
    const { wrapper, setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v3" },
      [`GET /${EE04}/manifest.json`]: { version: "v3" },
      [`GET /${EE04}/manifest-7in3_spectra6.json`]: { version: "v3" },
      [`GET /${EE04}/manifest-dev-7in3_spectra6.json`]: { version: "v3-dev" },
    });
    setup.selectedBoard = EE04;
    await vi.advanceTimersByTimeAsync(0);
    const options = wrapper.findAll("#flash-panel option").map((o) => o.text());
    expect(options).toEqual([
      'Keep the panel it has (a new frame: 7.3" Spectra 6, 50-pin)',
      '7.3" Spectra 6, 50-pin',
      '7.5" 4-level gray, 24-pin',
      '7.5" black and white, 24-pin (TRMNL OG DIY Kit)',
    ]);
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest.json`);

    setup.selectedPanel = "7in5_gray4";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest-7in5_gray4.json`);

    setup.selectedVersion = "dev";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest-dev-7in5_gray4.json`);
  });

  it("offers no panel choice for a version without per-panel manifests", async () => {
    const { wrapper, setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v2.22.3" },
      [`GET /${EE04}/manifest.json`]: { version: "v2.22.3" },
      [`GET /${EE04}/manifest-7in3_spectra6.json`]: missing,
      [`GET /${EE04}/manifest-dev-7in3_spectra6.json`]: { version: "v2.22.3-4-gabc" },
    });
    setup.selectedBoard = EE04;
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find("#flash-panel").exists()).toBe(false);
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest.json`);

    setup.selectedVersion = "dev";
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find("#flash-panel").exists()).toBe(true);
    setup.selectedPanel = "7in5_bw";
    await vi.advanceTimersByTimeAsync(0);

    // back to stable: the panel chosen for dev is dropped
    setup.selectedVersion = "stable";
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find("#flash-panel").exists()).toBe(false);
    expect(setup.selectedPanel).toBe("");
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest.json`);
  });

  it("holds the install button until it knows whether to ask for the panel", async () => {
    let answer;
    const { wrapper, setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v3" },
      [`GET /${EE04}/manifest.json`]: { version: "v3" },
      [`GET /${EE04}/manifest-7in3_spectra6.json`]: () =>
        new Promise((resolve) => (answer = resolve)),
    });
    setup.selectedBoard = EE04;
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find("esp-web-install-button").exists()).toBe(false);
    expect(wrapper.text()).toContain("Checking this version's panels");

    answer({ version: "v3" });
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find("esp-web-install-button").exists()).toBe(true);
    expect(wrapper.find("#flash-panel").exists()).toBe(true);
  });

  it("asks again, keeping the panel, when the check fails", async () => {
    let fail = false;
    const { wrapper, setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v3" },
      [`GET /${EE04}/manifest.json`]: { version: "v3" },
      [`GET /${EE04}/manifest-7in3_spectra6.json`]: () =>
        fail ? new TypeError("offline") : { version: "v3" },
      [`GET /${EE04}/manifest-dev-7in3_spectra6.json`]: () =>
        fail ? textResponse("Bad Gateway", 502) : { version: "v3-dev" },
    });
    setup.selectedBoard = EE04;
    await vi.advanceTimersByTimeAsync(0);
    setup.selectedPanel = "7in5_bw";
    fail = true;
    for (const version of ["dev", "stable"]) {
      setup.selectedVersion = version;
      await vi.advanceTimersByTimeAsync(0);
      expect(wrapper.find("esp-web-install-button").exists()).toBe(false);
      expect(wrapper.text()).toContain("Couldn't check this version's panels");
      expect(setup.selectedPanel).toBe("7in5_bw");
    }

    fail = false;
    await wrapper.find(".flash-action button").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find("#flash-panel").exists()).toBe(true);
    expect(setup.manifestUrl).toBe(`/${EE04}/manifest-7in5_bw.json`);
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

describe("Seeed kits", () => {
  it("pins the OG DIY kit to EE04 mono on both channels and clears it on leaving", async () => {
    const id = "seeedstudio_xiao_ee04";
    const { wrapper, setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v3" },
      [`GET /${id}/manifest.json`]: { version: "v3" },
      [`GET /${id}/manifest-7in5_bw.json`]: { version: "v3" },
      [`GET /${id}/manifest-dev-7in5_bw.json`]: missing,
      [`GET /${id}/manifest-dev-7in3_spectra6.json`]: { version: "dev-x" },
    });
    await wrapper.get("#flash-board").setValue(id + "/7in5_bw");
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${id}/manifest-7in5_bw.json`);
    expect(wrapper.find("#flash-panel").exists()).toBe(false);
    setup.selectedVersion = "dev";
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${id}/manifest-dev-7in5_bw.json`);
    expect(wrapper.find("esp-web-install-button").exists()).toBe(false);
    await wrapper.get("#flash-board").setValue(id);
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${id}/manifest-dev.json`);
    expect(wrapper.find("#flash-panel").exists()).toBe(true);
  });
  it("keeps EE02 defaults and selects the 7.09 panel explicitly", async () => {
    const id = "seeedstudio_xiao_ee02";
    const { wrapper, setup } = await mounted({
      [`GET /${BOARD}/manifest.json`]: { version: "v3" },
      [`GET /${id}/manifest.json`]: { version: "v3" },
      [`GET /${id}/manifest-13in3_spectra6.json`]: { version: "v3" },
    });
    await wrapper.get("#flash-board").setValue(id);
    await vi.advanceTimersByTimeAsync(0);
    expect(setup.manifestUrl).toBe(`/${id}/manifest.json`);
    await wrapper.get("#flash-panel").setValue("7in09_spectra6");
    expect(setup.manifestUrl).toBe(`/${id}/manifest-7in09_spectra6.json`);
  });
});
