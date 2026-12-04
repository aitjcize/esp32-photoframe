import { describe, expect, it } from "vitest";
import { grayLevelsOf, isGrayDisplayType } from "./displayType";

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
});
