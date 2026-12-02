// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { IDENTITY, orientCanvas } from "./orientation.js";
import { installFakeCanvas } from "../test/canvas.js";

const source = { width: 300, height: 200 };

beforeEach(() => installFakeCanvas());
afterEach(() => vi.restoreAllMocks());

describe("orientCanvas", () => {
  it("hands back the source itself when there is nothing to do", () => {
    expect(orientCanvas(source, IDENTITY)).toBe(source);
  });

  it.each([
    [{ rotation: 90, flipH: false }, 200, 300, false],
    [{ rotation: 180, flipH: false }, 300, 200, false],
    [{ rotation: 270, flipH: true }, 200, 300, true],
    [{ rotation: 0, flipH: true }, 300, 200, true],
  ])("%j draws onto a %ix%i canvas about its centre", (transform, width, height, flipped) => {
    const canvas = orientCanvas(source, transform);
    expect([canvas.width, canvas.height]).toEqual([width, height]);
    const ops = canvas.__ops;
    expect(ops[0]).toEqual(["translate", width / 2, height / 2]);
    expect(ops.some(([op, x]) => op === "scale" && x === -1)).toBe(flipped);
    expect(ops.find(([op]) => op === "rotate")[1]).toBeCloseTo(
      (transform.rotation * Math.PI) / 180,
      12
    );
    expect(ops.at(-1)).toEqual(["drawImage", source, -150, -100]);
  });
});
