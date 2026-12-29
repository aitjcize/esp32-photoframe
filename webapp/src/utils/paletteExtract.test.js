import { describe, expect, it } from "vitest";
import { rgbToLab } from "@aitjcize/epaper-image-convert";
import {
  clusterColors,
  extractColorBoxes,
  labToRgb,
  validateExtractedColors,
} from "./paletteExtract.js";

const DEFAULT_PALETTE = {
  black: { r: 2, g: 2, b: 2 },
  white: { r: 190, g: 200, b: 200 },
  yellow: { r: 205, g: 202, b: 0 },
  red: { r: 135, g: 19, b: 0 },
  blue: { r: 5, g: 64, b: 158 },
  green: { r: 39, g: 102, b: 60 },
};
const ORDER = ["black", "white", "yellow", "red", "blue", "green"];

// A 2D context over an image whose pixels come from pixel(x, y) -> [r, g, b]
function fakeContext(width, height, pixel) {
  const data = new Uint8ClampedArray(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      data.set([...pixel(x, y), 255], (y * width + x) * 4);
    }
  }
  const strokes = [];
  return {
    getImageData: () => ({ data, width, height }),
    strokeRect: (...rect) => strokes.push(rect),
    strokes,
  };
}

const rgb = ({ r, g, b }) => [r, g, b];

describe("labToRgb", () => {
  it.each([
    [0, 0, 0],
    [255, 255, 255],
    [135, 19, 0],
    [5, 64, 158],
    [128, 128, 128],
  ])("undoes rgbToLab for (%i, %i, %i) to within one step", (r, g, b) => {
    const back = labToRgb(...rgbToLab(r, g, b));
    back.forEach((v, i) => expect(Math.abs(v - [r, g, b][i])).toBeLessThanOrEqual(1));
  });

  it("clamps colours outside sRGB", () => {
    expect(labToRgb(100, 128, -128).every((v) => v >= 0 && v <= 255)).toBe(true);
    expect(labToRgb(-20, 0, 0)).toEqual([0, 0, 0]);
  });
});

describe("validateExtractedColors", () => {
  it("accepts the panel's typical measured colours", () => {
    expect(validateExtractedColors(DEFAULT_PALETTE)).toEqual({ valid: true });
  });

  it.each([
    ["black", { r: 90, g: 90, b: 90 }, "Black is too bright (90). Expected < 70."],
    ["white", { r: 100, g: 100, b: 100 }, "White is too dark (100). Expected > 150."],
    ["yellow", { r: 120, g: 200, b: 0 }, "Yellow doesn't have enough red/green."],
    ["red", { r: 60, g: 10, b: 10 }, "Red is not red enough."],
    ["blue", { r: 0, g: 0, b: 60 }, "Blue is not blue enough."],
    ["green", { r: 0, g: 50, b: 0 }, "Green is not green enough."],
  ])("names a %s that is off", (name, color, message) => {
    const result = validateExtractedColors({ ...DEFAULT_PALETTE, [name]: color });
    expect(result.valid).toBe(false);
    expect(result.message).toContain(message);
    expect(result.message).toMatch(/^Color validation failed:/);
  });

  it("doesn't ask for inks the panel lacks", () => {
    const { black } = DEFAULT_PALETTE;
    const palette = { ...DEFAULT_PALETTE, blue: black, green: black };
    expect(validateExtractedColors(palette).valid).toBe(false);
    expect(validateExtractedColors(palette, ["black", "white", "yellow", "red"])).toEqual({
      valid: true,
    });
  });

  it("lists every problem at once", () => {
    const result = validateExtractedColors({
      ...DEFAULT_PALETTE,
      black: { r: 200, g: 200, b: 200 },
      green: { r: 0, g: 0, b: 0 },
    });
    expect(result.message.match(/•/g)).toHaveLength(2);
  });
});

describe("clusterColors", () => {
  it("groups close colours and gives each group its median", () => {
    const samples = [
      { r: 10, g: 10, b: 10 },
      { r: 12, g: 11, b: 9 },
      { r: 11, g: 10, b: 12 },
      { r: 200, g: 0, b: 0 },
    ];
    const groups = clusterColors(samples);
    expect(groups).toHaveLength(2);
    expect(groups[0].points).toHaveLength(3);
    expect(groups[0].medianColor).toEqual({ r: 11, g: 10, b: 10 });
    expect(groups[1].medianColor).toEqual({ r: 200, g: 0, b: 0 });
  });

  it("keeps colours 40 or more apart in separate groups", () => {
    expect(
      clusterColors([
        { r: 0, g: 0, b: 0 },
        { r: 40, g: 0, b: 0 },
      ])
    ).toHaveLength(2);
    expect(
      clusterColors([
        { r: 0, g: 0, b: 0 },
        { r: 39, g: 0, b: 0 },
      ])
    ).toHaveLength(1);
  });
});

describe("extractColorBoxes", () => {
  it("reads a landscape photo row by row: black white yellow / red blue green", () => {
    const ctx = fakeContext(120, 80, (x, y) =>
      rgb(DEFAULT_PALETTE[ORDER[Math.floor(y / 40) * 3 + Math.floor(x / 40)]])
    );
    expect(extractColorBoxes(ctx, 120, 80)).toEqual(DEFAULT_PALETTE);
    // and outlines the six regions it found
    expect(ctx.strokes).toHaveLength(6);
  });

  it("reads a portrait photo as the pattern turned clockwise", () => {
    // red black / blue white / green yellow
    const grid = [
      ["red", "black"],
      ["blue", "white"],
      ["green", "yellow"],
    ];
    const ctx = fakeContext(80, 120, (x, y) =>
      rgb(DEFAULT_PALETTE[grid[Math.floor(y / 40)][Math.floor(x / 40)]])
    );
    expect(extractColorBoxes(ctx, 80, 120)).toEqual(DEFAULT_PALETTE);
  });

  it("takes each cell's dominant colour, ignoring a grid line and glare", () => {
    const ctx = fakeContext(120, 80, (x, y) => {
      if (x % 40 < 2 || y % 40 < 2) return [255, 255, 255]; // grid lines
      if (x % 40 > 30 && y % 40 > 30) return [250, 250, 250]; // a glare spot
      return rgb(DEFAULT_PALETTE[ORDER[Math.floor(y / 40) * 3 + Math.floor(x / 40)]]);
    });
    expect(extractColorBoxes(ctx, 120, 80).red).toEqual(DEFAULT_PALETTE.red);
  });
});
