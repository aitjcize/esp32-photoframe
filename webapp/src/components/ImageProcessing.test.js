// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import ImageProcessing from "./ImageProcessing.vue";
import { useAppStore, useSettingsStore } from "../stores";
import { installFakeCanvas } from "../test/canvas.js";
import { mountApp } from "../test/mount.js";

// The dithering runs in the browser (e2e/upload.spec.js); here the library
// hands back canvases of the size it was asked for
vi.mock("@aitjcize/epaper-image-convert", async (importOriginal) => {
  const canvas = (w, h) => Object.assign(document.createElement("canvas"), { width: w, height: h });
  return {
    ...(await importOriginal()),
    processImage: vi.fn((_src, opts) => ({
      canvas: canvas(opts.displayWidth, opts.displayHeight),
      originalCanvas: canvas(opts.displayWidth, opts.displayHeight),
    })),
    makeGrayscale: vi.fn(({ levels }) => ({
      levels,
      perceived: { black: { r: 5, g: 5, b: 5 }, white: { r: 200, g: 200, b: 200 } },
    })),
  };
});
const lib = await import("@aitjcize/epaper-image-convert");

let decodes = true;
class FakeImage {
  set src(_url) {
    this.width = 640;
    this.height = 480;
    queueMicrotask(() => (decodes ? this.onload() : this.onerror(new Error("bad image"))));
  }
}

const PARAMS = {
  exposure: 1,
  saturation: 1,
  toneMode: "contrast",
  contrast: 1,
  strength: 0.5,
  shadowBoost: 0,
  highlightCompress: 0,
  midpoint: 0.5,
  colorMethod: "rgb",
  ditherAlgorithm: "floyd-steinberg",
  compressDynamicRange: true,
};

async function mounted(props = {}, { displayType = "spectra6", orientation = "landscape" } = {}) {
  const wrapper = mountApp(ImageProcessing, {
    props: { params: PARAMS, imageFile: null, ...props },
  });
  const app = useAppStore();
  app.systemInfo = { ...app.systemInfo, width: 800, height: 480, display_type: displayType };
  useSettingsStore().appliedOrientation = orientation;
  await vi.advanceTimersByTimeAsync(0);
  return wrapper;
}

async function withPhoto(props, options) {
  const wrapper = await mounted(props, options);
  await wrapper.setProps({ imageFile: new File(["jpeg"], "a.jpg") });
  await vi.advanceTimersByTimeAsync(0);
  return wrapper;
}

const lastPreview = () =>
  lib.processImage.mock.calls.filter(([, o]) => o.usePerceivedOutput).at(-1)[1];
const exposed = (wrapper) => wrapper.vm;

beforeEach(() => {
  vi.useFakeTimers();
  installFakeCanvas();
  vi.stubGlobal("Image", FakeImage);
  URL.createObjectURL = vi.fn(() => "blob:photo");
  vi.spyOn(console, "error").mockImplementation(() => {});
  vi.clearAllMocks();
  decodes = true;
});
afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

describe("ImageProcessing preview", () => {
  it.each([
    ["landscape", 800, 480],
    ["portrait", 480, 800],
  ])("lays a %s frame out at %ix%i", async (orientation, width, height) => {
    await withPhoto({}, { orientation });
    expect(lastPreview()).toMatchObject({ displayWidth: width, displayHeight: height });
  });

  it("dithers once for the preview and once undithered for the histogram", async () => {
    const wrapper = await withPhoto();
    const kinds = lib.processImage.mock.calls.map(([, o]) =>
      o.usePerceivedOutput ? "preview" : o.skipDithering ? "histogram" : "other"
    );
    expect(kinds).toEqual(["preview", "histogram"]);
    expect(wrapper.emitted("processed")).toHaveLength(1);
  });

  it("starts from the configured scale mode and background", async () => {
    const wrapper = await withPhoto({
      params: { ...PARAMS, scaleMode: "fit", backgroundColor: "black" },
    });
    expect(lastPreview()).toMatchObject({ scaleMode: "fit", backgroundColor: "black" });
    expect(exposed(wrapper).getUploadParams().backgroundColorName).toBe("black");
  });

  it("re-renders once after the parameters settle", async () => {
    const wrapper = await withPhoto();
    const before = lib.processImage.mock.calls.length;
    await wrapper.setProps({ params: { ...PARAMS, exposure: 1.1 } });
    await wrapper.setProps({ params: { ...PARAMS, exposure: 1.2 } });
    await vi.advanceTimersByTimeAsync(299);
    expect(lib.processImage.mock.calls.length).toBe(before);
    await vi.advanceTimersByTimeAsync(1);
    expect(lib.processImage.mock.calls.length).toBe(before + 2);
    expect(lastPreview().params.exposure).toBe(1.2);
  });

  it("reports a file it cannot decode", async () => {
    decodes = false;
    const wrapper = await withPhoto();
    expect(wrapper.emitted("error")).toHaveLength(1);
    expect(lib.processImage).not.toHaveBeenCalled();
  });
});

describe("ImageProcessing palette", () => {
  it("uses the calibrated colours of a colour panel", async () => {
    const palette = { black: { r: 1, g: 1, b: 1 } };
    const wrapper = await mounted({ palette });
    expect(exposed(wrapper).getPalette()).toEqual({ ...lib.SPECTRA6, perceived: palette });
  });

  it("falls back to the stock palette without a calibration", async () => {
    const wrapper = await mounted({ palette: {} });
    expect(exposed(wrapper).getPalette()).toBe(lib.SPECTRA6);
  });

  it.each([
    ["gc16", 16],
    ["gc4", 4],
  ])("builds a %s panel's %i gray levels from its measured luminance", async (type, levels) => {
    const wrapper = await mounted({}, { displayType: type });
    useSettingsStore().palette = { black_y: 0.02, white_y: 0.7, gamma: 1.3 };
    exposed(wrapper).getPalette();
    expect(lib.makeGrayscale).toHaveBeenLastCalledWith({
      levels,
      blackY: 0.02,
      whiteY: 0.7,
      gamma: 1.3,
    });
  });
});

describe("ImageProcessing rotate, mirror and custom layout", () => {
  const button = (wrapper, title) => wrapper.find(`button[title="${title}"]`);

  it("rotate and mirror change only the transform the upload gets", async () => {
    const wrapper = await withPhoto();
    await button(wrapper, "Rotate right").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(exposed(wrapper).getUploadParams().transform).toEqual({ rotation: 90, flipH: false });
    await button(wrapper, "Mirror").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(exposed(wrapper).getUploadParams().transform).toEqual({ rotation: 90, flipH: true });
    // a turn of a mirrored picture turns it the way it looks on screen
    await button(wrapper, "Rotate right").trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(exposed(wrapper).getUploadParams().transform).toEqual({ rotation: 0, flipH: true });
  });

  it("custom mode starts where fit would put the picture", async () => {
    const wrapper = await withPhoto();
    exposed(wrapper).scaleMode = "custom";
    await vi.advanceTimersByTimeAsync(0);
    // 640x480 fitted into 800x480: scale 1, 80 px bars left and right
    expect(exposed(wrapper).getUploadParams()).toMatchObject({ zoom: 1, panX: 80, panY: 0 });
  });

  it("a new photo starts unrotated", async () => {
    const wrapper = await withPhoto();
    await button(wrapper, "Rotate right").trigger("click");
    await wrapper.setProps({ imageFile: new File(["jpeg"], "b.jpg") });
    await vi.advanceTimersByTimeAsync(0);
    expect(exposed(wrapper).getUploadParams().transform).toEqual({ rotation: 0, flipH: false });
  });
});
