import { describe, expect, it } from "vitest";
import { grayLevelsOf, inksOf, isGrayDisplayType, withoutMissingInks } from "./displayType";

describe("display types", () => {
  it("counts the gray levels of a grayscale panel", () => {
    expect(grayLevelsOf("gc16")).toBe(16);
    expect(grayLevelsOf("gc4")).toBe(4);
    expect(grayLevelsOf("bw")).toBe(2);
    expect(grayLevelsOf("spectra6")).toBe(0);
    expect(grayLevelsOf(undefined)).toBe(0);
  });

  it("tells grayscale panels from color ones", () => {
    expect(isGrayDisplayType("bw")).toBe(true);
    expect(isGrayDisplayType("gc4")).toBe(true);
    expect(isGrayDisplayType("spectra6")).toBe(false);
    // "gc" alone is no panel
    expect(isGrayDisplayType("gc")).toBe(false);
  });

  it("knows the panels without blue and green, and keeps those black", () => {
    expect(inksOf("spectra6")).toHaveLength(6);
    expect(inksOf(undefined)).toHaveLength(6);
    expect(inksOf("bwry")).toEqual(["black", "white", "yellow", "red"]);
    const palette = {
      black: { r: 1, g: 2, b: 3 },
      red: { r: 200, g: 0, b: 0 },
      blue: { r: 0, g: 0, b: 200 },
      green: { r: 0, g: 200, b: 0 },
      gamma: 1.4,
    };
    expect(withoutMissingInks(palette, "spectra6")).toEqual(palette);
    expect(withoutMissingInks(palette, "bwry")).toEqual({
      ...palette,
      blue: palette.black,
      green: palette.black,
    });
  });
});
