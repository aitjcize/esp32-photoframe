// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { defineComponent, h } from "vue";
import ImageUpload from "./ImageUpload.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { fakeFetch, jsonResponse, textResponse } from "../test/fakeFetch.js";
import { installFakeCanvas } from "../test/canvas.js";
import { mountApp } from "../test/mount.js";

// The dithering itself runs in the browser (e2e/upload.spec.js); here the
// library only reports what it was asked to do
vi.mock("@aitjcize/epaper-image-convert", async (importOriginal) => ({
  ...(await importOriginal()),
  processImage: vi.fn(() => ({
    canvas: document.createElement("canvas"),
    originalCanvas: document.createElement("canvas"),
  })),
  createEPDGZ: vi.fn(async () => new Uint8Array([0x1f, 0x8b, 1, 2])),
  generateThumbnail: vi.fn(() => document.createElement("canvas")),
}));
const lib = await import("@aitjcize/epaper-image-convert");

const PREVIEW_PALETTE = { name: "preview palette" };
// The preview card: what ImageUpload reads back from it for the upload
const ImageProcessingStub = defineComponent({
  emits: ["error", "processed"],
  setup(_, { expose, emit }) {
    expose({
      scaleMode: "fit",
      getPalette: () => PREVIEW_PALETTE,
      getUploadParams: () => ({
        transform: { rotation: 0, flipH: false },
        zoom: 1.5,
        panX: 10,
        panY: 20,
        backgroundColorName: "black",
      }),
      fail: () => emit("error", new Error("decode")),
    });
    return () => h("div", { class: "image-processing" });
  },
});

// Decodes instantly to a 640x480 picture
class FakeImage {
  set src(_url) {
    this.width = 640;
    this.height = 480;
    queueMicrotask(() => this.onload());
  }
}

const STORAGE = {
  width: 800,
  height: 480,
  sdcard_inserted: true,
  has_flash_storage: false,
  storage_total: 4096 * 1024 * 1024,
  storage_used: 512 * 1024 * 1024,
  display_type: "spectra6",
};

async function mounted(routes = {}, systemInfo = STORAGE) {
  const fetch = fakeFetch({
    "POST /api/upload": { status: "success" },
    "POST /api/display-image": { status: "success" },
    "GET /api/system-info": systemInfo,
    "GET /api/images": [],
    ...routes,
  });
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(ImageUpload, {
    global: { stubs: { ImageProcessing: ImageProcessingStub, ProcessingControls: true } },
    attachTo: document.body,
  });
  const app = useAppStore();
  app.systemInfo = { ...app.systemInfo, ...systemInfo };
  app.selectedAlbum = "Trips & Hikes";
  await vi.advanceTimersByTimeAsync(0);
  return { wrapper, fetch, app, settings: useSettingsStore() };
}

async function choosePhoto(wrapper, name = "IMG_1.jpg") {
  const input = wrapper.find('input[type="file"]');
  Object.defineProperty(input.element, "files", {
    value: [new File(["jpeg"], name, { type: "image/jpeg" })],
    configurable: true,
  });
  await input.trigger("change");
  await vi.advanceTimersByTimeAsync(0);
}

const button = (wrapper, text) => wrapper.findAll("button").find((b) => b.text() === text);
const snackbar = () => document.querySelector(".v-snackbar")?.textContent ?? "";

beforeEach(() => {
  vi.useFakeTimers();
  installFakeCanvas();
  vi.stubGlobal("Image", FakeImage);
  URL.createObjectURL = vi.fn(() => "blob:photo");
  vi.spyOn(console, "error").mockImplementation(() => {});
  vi.clearAllMocks();
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("storage gauge", () => {
  it.each([
    [512, "512.0 MB / 4096.0 MB", "13%", "bg-success"],
    [3200, "3200.0 MB / 4096.0 MB", "78%", "bg-warning"],
    [4000, "4000.0 MB / 4096.0 MB", "98%", "bg-error"],
  ])("%i MB used reads %s at %s", async (usedMb, text, percent, color) => {
    const { wrapper } = await mounted({}, { ...STORAGE, storage_used: usedMb * 1024 * 1024 });
    expect(wrapper.find(".v-card-title").text()).toContain(text);
    const chip = wrapper.find(".v-card-title .v-chip");
    expect(chip.text()).toBe(percent);
    expect(chip.classes()).toContain(color);
  });

  it("is absent without storage", async () => {
    const { wrapper } = await mounted({}, { ...STORAGE, sdcard_inserted: false, storage_total: 0 });
    expect(wrapper.find(".v-card-title .v-chip").exists()).toBe(false);
  });
});

describe("uploading", () => {
  it("opens the photo in the editor and the processing settings", async () => {
    const { wrapper, settings } = await mounted();
    await choosePhoto(wrapper);
    expect(wrapper.find(".image-processing").exists()).toBe(true);
    expect(settings.activeSettingsTab).toBe("processing");
  });

  it("processes at the panel's size with the preview's layout and stores it in the album", async () => {
    const { wrapper, fetch, settings } = await mounted();
    settings.appliedOrientation = "portrait";
    await choosePhoto(wrapper);
    await button(wrapper, "Upload").trigger("click");
    await vi.advanceTimersByTimeAsync(0);

    expect(lib.processImage).toHaveBeenCalledWith(
      expect.anything(),
      expect.objectContaining({
        displayWidth: 800,
        displayHeight: 480,
        orientation: "portrait",
        palette: PREVIEW_PALETTE,
        scaleMode: "fit",
        backgroundColor: "black",
        zoom: 1.5,
        panX: 10,
        panY: 20,
        usePerceivedOutput: false,
      })
    );
    expect(lib.createEPDGZ).toHaveBeenCalledWith(expect.anything(), { grayscale: false });

    const [upload] = fetch.to("POST /api/upload");
    expect(upload.query).toEqual({ album: "Trips & Hikes" });
    const image = upload.body.get("image");
    const thumbnail = upload.body.get("thumbnail");
    expect(image.name).toMatch(/^[0-9a-f]{8}[0-9a-z]{4}\.epdgz$/);
    expect(thumbnail.name).toBe(image.name.replace(".epdgz", ".jpg"));
    expect(thumbnail.type).toBe("image/jpeg");

    // refreshes the gallery and storage, and goes back to the drop zone
    expect(fetch.to("GET /api/images")[0].query).toEqual({ album: "Trips & Hikes" });
    expect(fetch.to("GET /api/system-info")).toHaveLength(1);
    expect(wrapper.find(".image-processing").exists()).toBe(false);
    expect(settings.activeSettingsTab).toBe("general");
  });

  it("Display sends it to the panel and keeps the editor open", async () => {
    const { wrapper, fetch } = await mounted();
    await choosePhoto(wrapper);
    await button(wrapper, "Show now").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("POST /api/display-image")).toHaveLength(1);
    expect(fetch.to("POST /api/upload")).toHaveLength(0);
    expect(wrapper.find(".image-processing").exists()).toBe(true);
  });

  it("without storage its only button displays directly and resets", async () => {
    const { wrapper, fetch } = await mounted({}, { ...STORAGE, sdcard_inserted: false });
    await choosePhoto(wrapper);
    expect(button(wrapper, "Upload")).toBeUndefined();
    await button(wrapper, "Show now").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(fetch.to("POST /api/display-image")).toHaveLength(1);
    expect(wrapper.find(".image-processing").exists()).toBe(false);
  });

  it("writes grayscale levels for a grayscale panel", async () => {
    const { wrapper } = await mounted({}, { ...STORAGE, display_type: "gc4" });
    await choosePhoto(wrapper);
    await button(wrapper, "Upload").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(lib.createEPDGZ).toHaveBeenCalledWith(expect.anything(), { grayscale: true });
  });

  it("keeps the photo when the frame refuses it", async () => {
    const { wrapper, fetch } = await mounted({
      "POST /api/upload": textResponse("Upload incomplete - expected image and thumbnail", 400),
    });
    await choosePhoto(wrapper);
    await button(wrapper, "Upload").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(wrapper.find(".image-processing").exists()).toBe(true);
    expect(fetch.to("GET /api/images")).toHaveLength(0);
    expect(snackbar()).toContain("Could not upload the photo: Upload incomplete");
  });

  it("says why the frame would not show the photo", async () => {
    const { wrapper } = await mounted({
      "POST /api/display-image": jsonResponse(
        { status: "busy", message: "Installing a firmware update" },
        503
      ),
    });
    await choosePhoto(wrapper);
    await button(wrapper, "Show now").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(snackbar()).toContain("Could not show the photo: Installing a firmware update");
    expect(wrapper.find(".image-processing").exists()).toBe(true);
  });

  it.each([
    ["IMG_0001.HEIC", "This browser cannot read HEIC photos"],
    ["photo.heif", "This browser cannot read HEIC photos"],
    ["notes.jpg", "This file could not be read as an image"],
  ])("drops %s the preview cannot read and says why", async (name, message) => {
    const { wrapper } = await mounted();
    await choosePhoto(wrapper, name);
    wrapper.findComponent(ImageProcessingStub).vm.fail();
    await vi.advanceTimersByTimeAsync(0);
    expect(snackbar()).toContain(message);
    expect(wrapper.find(".image-processing").exists()).toBe(false);
  });
});

describe("format storage", () => {
  it.each([
    [{ status: "success" }, "Storage formatted successfully"],
    [textResponse("Format requires a persistent storage", 400), "Failed to format storage"],
    [new TypeError("Failed to fetch"), "Format failed: Failed to fetch"],
  ])("reports %j", async (answer, message) => {
    const { wrapper } = await mounted({ "POST /api/format-storage": answer });
    await wrapper.find('button[title="Format storage"]').trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    [...document.querySelectorAll(".v-dialog button")]
      .find((b) => b.textContent.trim() === "Format")
      .click();
    await vi.advanceTimersByTimeAsync(0);
    expect(snackbar()).toContain(message);
  });
});

describe("AI generation", () => {
  const PNG = "iVBORw0KGgo=";

  async function generate(routes, keys, systemInfo = STORAGE, model) {
    const ctx = await mounted(routes, systemInfo);
    Object.assign(ctx.settings.deviceSettings.aiCredentials, keys);
    await button(ctx.wrapper, "Generate with AI").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    const setup = ctx.wrapper.vm.$.setupState;
    setup.aiPrompt = "a fox";
    if (model) setup.aiModel = model;
    await setup.generateAiImage();
    await vi.advanceTimersByTimeAsync(0);
    return { ...ctx, setup };
  }

  it("sends a user without keys to the AI tab", async () => {
    const { wrapper, settings } = await mounted();
    await button(wrapper, "Generate with AI").trigger("click");
    expect(snackbar()).toContain("Please configure an API key");
    expect(settings.activeSettingsTab).toBe("ai");
  });

  it("offers only the providers that have a key, OpenAI first", async () => {
    const { wrapper, settings } = await mounted();
    settings.deviceSettings.aiCredentials.googleApiKey = "g";
    await button(wrapper, "Generate with AI").trigger("click");
    const setup = wrapper.vm.$.setupState;
    expect(setup.aiProviderOptions).toEqual([{ title: "Google Gemini", value: 1 }]);
    expect(setup.aiModel).toBe("gemini-nano-banana-3");

    settings.deviceSettings.aiCredentials.openaiApiKey = "sk";
    expect(setup.aiProviderOptions.map((o) => o.title)).toEqual(["OpenAI", "Google Gemini"]);
  });

  it("follows an OpenAI answer that links to the picture", async () => {
    const { fetch, wrapper } = await generate(
      {
        "POST /v1/images/generations": { data: [{ url: "https://cdn.example/x.png" }] },
        "GET /x.png": new Response("png"),
      },
      { openaiApiKey: "sk" }
    );
    expect(fetch.to("GET /x.png")).toHaveLength(1);
    expect(snackbar()).toContain("AI image generated successfully!");
    expect(wrapper.find(".image-processing").exists()).toBe(true);
  });

  it.each([
    [{ data: [{}] }, "Invalid response from AI API: missing image data"],
    [jsonResponse({ error: "quota" }, 429), 'API error: 429 - {"error":"quota"}'],
  ])("explains an OpenAI answer it cannot use", async (answer, message) => {
    await generate({ "POST /v1/images/generations": answer }, { openaiApiKey: "sk" });
    expect(snackbar()).toContain(`Generation failed: ${message}`);
  });

  it.each([
    [800, "1K"],
    [1600, "2K"],
    [3000, "4K"],
  ])("asks Gemini for a size that fits a %i px panel", async (width, size) => {
    const { fetch } = await generate(
      {
        "POST /v1beta/models/gemini-nano-banana-3:generateContent": {
          candidates: [{ content: { parts: [{ inlineData: { data: PNG } }] } }],
        },
      },
      { googleApiKey: "g" },
      { ...STORAGE, width }
    );
    const [request] = fetch.calls.filter((c) => c.path.includes("generateContent"));
    expect(request.body.generationConfig.imageConfig).toEqual({
      aspectRatio: "4:3",
      background: "OPAQUE",
      imageSize: size,
    });
  });

  // They answer an error to a field they don't know
  it.each(["gemini-nano-banana-2.1", "gemini-3-pro-image"])(
    "asks %s for no background",
    async (model) => {
      const path = `POST /v1beta/models/${model}:generateContent`;
      const { fetch } = await generate(
        { [path]: { candidates: [{ content: { parts: [{ inlineData: { data: PNG } }] } }] } },
        { googleApiKey: "g" },
        STORAGE,
        model
      );
      const [request] = fetch.calls.filter((c) => c.path.includes("generateContent"));
      expect(request.body.generationConfig.imageConfig).toEqual({
        aspectRatio: "4:3",
        imageSize: "1K",
      });
    }
  );

  it("a Gemini answer without a picture is an error", async () => {
    await generate(
      {
        "POST /v1beta/models/gemini-nano-banana-3:generateContent": {
          candidates: [{ content: { parts: [{ text: "I can't draw that" }] } }],
        },
      },
      { googleApiKey: "g" }
    );
    expect(snackbar()).toContain("missing inlineData");
  });
});
