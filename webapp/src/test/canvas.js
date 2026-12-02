// jsdom has no 2D canvas. installFakeCanvas() gives every <canvas> a context
// that records the drawing calls made on it (canvas.__ops), so a test can
// check what was drawn without a graphics backend.
import { vi } from "vitest";

const RECORDED = [
  "beginPath",
  "closePath",
  "moveTo",
  "lineTo",
  "stroke",
  "fill",
  "fillRect",
  "strokeRect",
  "drawImage",
  "translate",
  "scale",
  "rotate",
];

export function installFakeCanvas() {
  vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockImplementation(function () {
    const canvas = this;
    canvas.__ops ??= [];
    const ctx = { canvas };
    for (const name of RECORDED) {
      ctx[name] = (...args) => canvas.__ops.push([name, ...args]);
    }
    ctx.getImageData = (x, y, w, h) => ({
      width: w,
      height: h,
      data: new Uint8ClampedArray(w * h * 4),
    });
    return ctx;
  });
  vi.spyOn(HTMLCanvasElement.prototype, "toBlob").mockImplementation(function (callback, type) {
    callback(new Blob(["thumb"], { type }));
  });
}

// The (x, y) points of the path drawn on a canvas
export function pathPoints(canvas) {
  return (canvas.__ops ?? [])
    .filter(([op]) => op === "moveTo" || op === "lineTo")
    .map(([, x, y]) => [x, y]);
}
