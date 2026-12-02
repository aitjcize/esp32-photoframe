// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { nextTick } from "vue";
import ToneCurve from "./ToneCurve.vue";
import { dynamicRange, toneCurveAt } from "../utils/toneCurve.js";
import { installFakeCanvas, pathPoints } from "../test/canvas.js";
import { mountApp } from "../test/mount.js";

const PARAMS = { toneMode: "contrast", contrast: 1.5, compressDynamicRange: false };
const PALETTE = { black: { r: 2, g: 2, b: 2 }, white: { r: 190, g: 200, b: 200 } };

beforeEach(() => {
  installFakeCanvas();
  vi.stubGlobal("requestAnimationFrame", (cb) => cb());
});
afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

async function drawn(props) {
  const wrapper = mountApp(ToneCurve, { props: { size: 100, ...props } });
  await nextTick();
  await nextTick();
  return wrapper;
}

// The curve is the last path stroked: grid lines and the diagonal come first
const curve = (wrapper) => pathPoints(wrapper.find("canvas").element).slice(-101);

describe("ToneCurve", () => {
  it("plots the curve point by point, y down from the top", async () => {
    const wrapper = await drawn({ params: PARAMS });
    const points = curve(wrapper);
    expect(points).toHaveLength(101);
    for (const [x, y] of points) {
      expect(y).toBeCloseTo(100 - toneCurveAt(x / 100, PARAMS) * 100, 10);
    }
  });

  it("compresses into the palette's range when asked", async () => {
    const params = { ...PARAMS, compressDynamicRange: true };
    const wrapper = await drawn({ params, palette: PALETTE });
    const range = dynamicRange(params, PALETTE);
    const [, y0] = curve(wrapper)[0];
    expect(y0).toBeCloseTo(100 - range.blackL, 10);
  });

  it("redraws when the parameters change", async () => {
    const wrapper = await drawn({ params: PARAMS });
    const next = { ...PARAMS, contrast: 0.5 };
    await wrapper.setProps({ params: next });
    await nextTick();
    const [, y] = curve(wrapper)[25];
    expect(y).toBeCloseTo(100 - toneCurveAt(0.25, next) * 100, 10);
  });

  it("draws a 256-bin histogram behind the curve, and ignores any other size", async () => {
    const histogram = Array.from({ length: 256 }, (_, i) => i / 255);
    const withHistogram = await drawn({ params: PARAMS, histogram });
    const fills = (w) => w.find("canvas").element.__ops.filter(([op]) => op === "fill");
    expect(fills(withHistogram)).toHaveLength(1);

    const wrongSize = await drawn({ params: PARAMS, histogram: [1, 2, 3] });
    expect(fills(wrongSize)).toHaveLength(0);
  });

  it("passes its attributes to the canvas", async () => {
    const wrapper = await drawn({ params: PARAMS, class: "curve" });
    expect(wrapper.find("canvas").classes()).toContain("curve");
  });
});
