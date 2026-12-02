/**
 * Jest suite for utils.js: palette selection and the load -> EXIF ->
 * auto-orient -> process pipeline.
 */

import { jest } from "@jest/globals";
import fs from "fs";
import os from "os";
import path from "path";
import {
  SPECTRA6,
  GRAYSCALE16,
  GRAYSCALE4,
  getDefaultParams,
  makeGrayscale,
} from "@aitjcize/epaper-image-convert";
import {
  buildPalette,
  processImagePipeline,
  withoutJpegExif,
} from "../utils.js";
import {
  splitCanvas,
  gradientCanvas,
  pixelAt,
  withApp2First,
  withXmpOrientation,
  withExifOrientation,
  withPngExifOrientation,
} from "./helpers/images.js";

let tmpDir;
const tmp = (name) => path.join(tmpDir, name);

beforeAll(() => {
  tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "photoframe-utils-test-"));
});
afterAll(() => {
  fs.rmSync(tmpDir, { recursive: true, force: true });
});

describe("buildPalette", () => {
  const calibration = { black_y: 0.02, white_y: 0.6, gamma: 1.2 };

  test.each([
    ["a colour panel without a device palette", null, false, 16, SPECTRA6],
    ["a GC16 panel without calibration", null, true, 16, GRAYSCALE16],
    ["a 4-gray panel without calibration", null, true, 4, GRAYSCALE4],
    [
      "a grayscale panel with colour data instead of a calibration",
      SPECTRA6.perceived,
      true,
      16,
      GRAYSCALE16,
    ],
  ])(
    "returns the built-in palette for %s",
    (_l, device, gray, levels, want) => {
      expect(buildPalette(device, gray, levels)).toBe(want);
    },
  );

  test.each([16, 4])(
    "derives a %i-level ramp from a device's luminance calibration",
    (levels) => {
      const p = buildPalette(calibration, true, levels);
      expect(p).toEqual(
        makeGrayscale({ levels, blackY: 0.02, whiteY: 0.6, gamma: 1.2 }),
      );
      expect(p.perceived.grays).toHaveLength(levels);
    },
  );

  test("defaults the level count to 16", () => {
    expect(buildPalette(null, true)).toBe(GRAYSCALE16);
    expect(buildPalette(calibration, true).perceived.grays).toHaveLength(16);
  });

  test("pairs a device's measured colours with the theoretical Spectra 6 output", () => {
    const perceived = { ...SPECTRA6.perceived, red: { r: 1, g: 2, b: 3 } };
    expect(buildPalette(perceived, false)).toEqual({
      theoretical: SPECTRA6.theoretical,
      perceived,
    });
  });
});

describe("processImagePipeline", () => {
  const params = { ...getDefaultParams(), compressDynamicRange: false };
  const isRed = ([r, g, b]) => r > 180 && g < 80 && b < 80;
  const isBlue = ([r, g, b]) => b > 180 && r < 80 && g < 80;

  // Left half red, right half blue, with the EXIF Orientation tag `o`.
  const splitJpeg = (o) => {
    const file = tmp(`split-${o}.jpg`);
    const jpeg = splitCanvas(120, 80, "#ff0000", "#0000ff").toBuffer(
      "image/jpeg",
      { quality: 0.95 },
    );
    fs.writeFileSync(file, withExifOrientation(jpeg, o));
    return file;
  };

  let log;
  beforeEach(() => {
    log = jest.spyOn(console, "log").mockImplementation(() => {});
  });
  afterEach(() => log.mockRestore());
  const logged = () => log.mock.calls.map((c) => c.join(" ")).join("\n");

  test("returns the panel-sized result and the pre-dither layout", async () => {
    const file = tmp("plain.png");
    fs.writeFileSync(file, gradientCanvas(160, 100).toBuffer("image/png"));
    const { canvas, originalCanvas } = await processImagePipeline(
      file,
      params,
      80,
      48,
    );
    expect([canvas.width, canvas.height]).toEqual([80, 48]);
    expect([originalCanvas.width, originalCanvas.height]).toEqual([80, 48]);
    expect(logged()).toBe(""); // quiet unless verbose
  });

  test("logs the EXIF orientation it applies when verbose", async () => {
    await processImagePipeline(splitJpeg(6), params, 60, 60, null, {
      verbose: true,
    });
    expect(logged()).toContain("Applying EXIF orientation: 6");
    expect(logged()).toMatch(/After EXIF correction: \d+x\d+/);
  });

  test("leaves an orientation-1 JPEG as stored", async () => {
    const { originalCanvas } = await processImagePipeline(
      splitJpeg(1),
      params,
      60,
      60,
      null,
      { skipDithering: true },
    );
    expect(isRed(pixelAt(originalCanvas, 2, 30))).toBe(true);
    expect(isBlue(pixelAt(originalCanvas, 57, 30))).toBe(true);
    expect(logged()).not.toContain("Applying EXIF orientation");
  });

  // node-canvas's loadImage() orients some JPEG layouts itself and not others
  // (nor PNG's eXIf): the pipeline decodes without the EXIF and applies the
  // orientation once, whatever the format and layout.
  const splitPng = (o) => {
    const file = tmp(`split-${o}.png`);
    const png = splitCanvas(120, 80, "#ff0000", "#0000ff").toBuffer(
      "image/png",
    );
    fs.writeFileSync(file, withPngExifOrientation(png, o));
    return file;
  };
  const splitJpegApp2First = (o) => {
    const file = tmp(`split-app2-${o}.jpg`);
    fs.writeFileSync(file, withApp2First(fs.readFileSync(splitJpeg(o))));
    return file;
  };
  const splitJpegWithXmp = (o) => {
    const file = tmp(`split-xmp-${o}.jpg`);
    fs.writeFileSync(
      file,
      withXmpOrientation(fs.readFileSync(splitJpeg(o)), o),
    );
    return file;
  };

  describe.each([
    ["a JPEG", splitJpeg],
    ["a JPEG with an ICC profile ahead of its EXIF", splitJpegApp2First],
    ["a JPEG whose XMP repeats the EXIF orientation", splitJpegWithXmp],
    ["a PNG with an eXIf chunk", splitPng],
  ])("%s", (_label, make) => {
    test.each([
      // [orientation, top-left is, top-right is]
      [3, "blue", "red"],
      [6, "red", "red"], // 90 CW: left half on top
      [8, "blue", "blue"], // 90 CCW: left half at the bottom
    ])(
      "gets EXIF orientation %i applied exactly once",
      async (o, topLeft, topRight) => {
        const { originalCanvas } = await processImagePipeline(
          make(o),
          params,
          60,
          60,
          null,
          { skipDithering: true },
        );
        const check = { red: isRed, blue: isBlue };
        expect(check[topLeft](pixelAt(originalCanvas, 2, 2))).toBe(true);
        expect(check[topRight](pixelAt(originalCanvas, 57, 2))).toBe(true);
      },
    );
  });

  test("withoutJpegExif drops only the EXIF segments of a JPEG", () => {
    const jpeg = splitCanvas(16, 16, "#ff0000", "#0000ff").toBuffer(
      "image/jpeg",
    );
    expect(withoutJpegExif(withExifOrientation(jpeg, 6))).toEqual(jpeg);
    const app2 = withApp2First(jpeg);
    expect(
      withoutJpegExif(withApp2First(withExifOrientation(jpeg, 3))),
    ).toEqual(app2);
    const png = splitCanvas(16, 16, "#ff0000", "#0000ff").toBuffer("image/png");
    expect(withoutJpegExif(png)).toBe(png);
  });

  test.each([
    // [source WxH, panel WxH, rotated]
    [[80, 140], [60, 40], true],
    [[140, 80], [40, 60], true],
    [[140, 80], [60, 40], false],
  ])(
    "autoOrient of a %j photo for a %j panel rotates: %s",
    async (src, panel, rotated) => {
      const file = tmp(`auto-${src.join("x")}.png`);
      fs.writeFileSync(file, gradientCanvas(...src).toBuffer("image/png"));
      const { canvas } = await processImagePipeline(
        file,
        params,
        panel[0],
        panel[1],
        null,
        {
          autoOrient: true,
          verbose: true,
          orientation: panel[1] > panel[0] ? "portrait" : "landscape",
        },
      );
      expect([canvas.width, canvas.height]).toEqual(panel);
      expect(logged().includes("Auto-oriented")).toBe(rotated);
    },
  );

  test("autoOrient turns a portrait photo a quarter clockwise for a landscape panel", async () => {
    // Top half red, bottom half blue. Unrotated, a cover crop to 60x40 keeps
    // red above blue; rotated 90 degrees clockwise, red ends up on the right.
    const file = tmp("top-bottom.png");
    const c = splitCanvas(80, 140, "#ff0000", "#ff0000");
    const ctx = c.getContext("2d");
    ctx.fillStyle = "#0000ff";
    ctx.fillRect(0, 70, 80, 70);
    fs.writeFileSync(file, c.toBuffer("image/png"));
    const opts = { skipDithering: true };
    const plain = await processImagePipeline(file, params, 60, 40, null, opts);
    expect(isRed(pixelAt(plain.originalCanvas, 30, 2))).toBe(true);
    expect(isBlue(pixelAt(plain.originalCanvas, 30, 37))).toBe(true);
    const turned = await processImagePipeline(file, params, 60, 40, null, {
      ...opts,
      autoOrient: true,
    });
    expect(isBlue(pixelAt(turned.originalCanvas, 2, 20))).toBe(true);
    expect(isRed(pixelAt(turned.originalCanvas, 57, 20))).toBe(true);
  });

  test("rejects a .heic file that is not HEIC", async () => {
    const file = tmp("fake.HEIC");
    fs.writeFileSync(file, "definitely not heic");
    // The error comes from the HEIC decoder, so the extension routed it there
    await expect(processImagePipeline(file, params, 40, 24)).rejects.toThrow(
      "input buffer is not a HEIC image",
    );
  });

  test("rejects a missing file", async () => {
    await expect(
      processImagePipeline(tmp("missing.png"), params, 40, 24),
    ).rejects.toThrow(/no such file or directory/i);
  });
});
