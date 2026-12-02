// Regenerates the PNG fixtures (node e2e/fixtures/make-fixtures.mjs). The
// JPEGs are the same pictures converted once with `sips -s format jpeg`.
import { writeFileSync } from "node:fs";
import UPNG from "upng-js";

function png(width, height, pixel) {
  const rgba = new Uint8Array(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const [r, g, b] = pixel(x, y);
      rgba.set([r, g, b, 255], (y * width + x) * 4);
    }
  }
  return Buffer.from(UPNG.encode([rgba.buffer], width, height, 0));
}

const dir = new URL(".", import.meta.url);

// A landscape photo stand-in: a gradient sky over two coloured blocks
writeFileSync(
  new URL("photo.png", dir),
  png(480, 320, (x, y) => {
    if (y > 200 && x < 240) return [180, 40, 30];
    if (y > 200) return [40, 120, 60];
    return [60 + y / 2, 120 + y / 4, 230 - x / 4];
  })
);

// What a phone sees of the calibration pattern: the six Spectra 6 colours as
// a 3x2 grid (black white yellow / red blue green), the colours the firmware
// ships as its default measured palette
const SWATCHES = [
  [2, 2, 2],
  [190, 200, 200],
  [205, 202, 0],
  [135, 19, 0],
  [5, 64, 158],
  [39, 102, 60],
];
writeFileSync(
  new URL("calibration-photo.png", dir),
  png(300, 200, (x, y) => SWATCHES[Math.floor(y / 100) * 3 + Math.floor(x / 100)])
);
