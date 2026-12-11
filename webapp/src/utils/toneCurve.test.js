import { describe, expect, it } from "vitest";
import { dynamicRange, rgbToL, toneCurveAt } from "./toneCurve.js";

const contrast = (c) => ({ toneMode: "contrast", contrast: c });
const scurve = (p) => ({
  toneMode: "scurve",
  strength: 0.9,
  midpoint: 0.5,
  shadowBoost: 0,
  highlightCompress: 1.5,
  ...p,
});

describe("rgbToL", () => {
  it.each([
    [0, 0, 0, 0],
    [255, 255, 255, 100],
    [119, 119, 119, 50],
  ])("L* of (%i, %i, %i) is about %i", (r, g, b, l) => {
    expect(rgbToL(r, g, b)).toBeCloseTo(l, 0);
  });

  it("weights green over red over blue", () => {
    expect(rgbToL(0, 255, 0)).toBeGreaterThan(rgbToL(255, 0, 0));
    expect(rgbToL(255, 0, 0)).toBeGreaterThan(rgbToL(0, 0, 255));
  });
});

describe("toneCurveAt, contrast mode", () => {
  it("is the identity at contrast 1 (up to the 128 pivot)", () => {
    for (const x of [0.25, 0.5, 0.75]) expect(toneCurveAt(x, contrast(1))).toBeCloseTo(x, 10);
  });

  it("steepens around mid-gray and clamps the ends", () => {
    expect(toneCurveAt(0.75, contrast(2))).toBeGreaterThan(0.75);
    expect(toneCurveAt(0.25, contrast(2))).toBeLessThan(0.25);
    expect(toneCurveAt(0, contrast(2))).toBe(0);
    expect(toneCurveAt(1, contrast(2))).toBe(1);
  });
});

describe("toneCurveAt, S-curve mode", () => {
  it("is the identity at strength 0", () => {
    expect(toneCurveAt(0.3, scurve({ strength: 0 }))).toBe(0.3);
  });

  it("keeps the midpoint and the ends fixed", () => {
    expect(toneCurveAt(0, scurve())).toBe(0);
    expect(toneCurveAt(0.5, scurve())).toBe(0.5);
    expect(toneCurveAt(1, scurve())).toBe(1);
  });

  it("highlight compression darkens the highlights, shadow boost lifts the shadows", () => {
    expect(toneCurveAt(0.75, scurve())).toBeLessThan(0.75);
    expect(toneCurveAt(0.25, scurve({ shadowBoost: 0.5 }))).toBeGreaterThan(0.25);
  });

  it("a negative shadow boost compresses the shadows and leaves the highlights", () => {
    expect(toneCurveAt(0.25, scurve({ shadowBoost: -0.5 }))).toBeLessThan(0.25);
    expect(toneCurveAt(0.75, scurve({ shadowBoost: -0.5 }))).toBe(toneCurveAt(0.75, scurve()));
  });

  it("follows the midpoint", () => {
    expect(toneCurveAt(0.3, scurve({ midpoint: 0.3 }))).toBeCloseTo(0.3, 10);
  });
});

describe("dynamic range compression", () => {
  const palette = { black: { r: 2, g: 2, b: 2 }, white: { r: 190, g: 200, b: 200 } };

  it("is off unless enabled and a palette is known", () => {
    expect(dynamicRange({ compressDynamicRange: false }, palette)).toBeNull();
    expect(dynamicRange({ compressDynamicRange: true }, null)).toBeNull();
  });

  it("maps the curve into the panel's black..white", () => {
    const range = dynamicRange({ compressDynamicRange: true }, palette);
    expect(range.blackL).toBeCloseTo(rgbToL(2, 2, 2), 10);
    expect(toneCurveAt(0, contrast(1), range)).toBeCloseTo(range.blackL / 100, 10);
    expect(toneCurveAt(1, contrast(1), range)).toBeCloseTo(range.whiteL / 100, 10);
  });

  it("clamps the curve before compressing it, so the panel's white is the top", () => {
    const range = dynamicRange({ compressDynamicRange: true }, palette);
    // contrast 2 pushes 0.9 past 1 and 0.1 below 0: both end at the panel's limits
    expect(toneCurveAt(0.9, contrast(2), range)).toBeCloseTo(range.whiteL / 100, 10);
    expect(toneCurveAt(0.1, contrast(2), range)).toBeCloseTo(range.blackL / 100, 10);
  });

  it("assumes pure black and white for a palette without them", () => {
    const range = dynamicRange({ compressDynamicRange: true }, { black_y: 0.01 });
    expect(range.blackL).toBe(0);
    expect(range.whiteL).toBeCloseTo(100, 6);
  });
});
