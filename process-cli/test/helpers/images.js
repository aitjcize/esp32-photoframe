// Shared image builders for the test suites.
import { createCanvas } from "canvas";

export function solidCanvas(width, height, color) {
  const canvas = createCanvas(width, height);
  const ctx = canvas.getContext("2d");
  ctx.fillStyle = color;
  ctx.fillRect(0, 0, width, height);
  return canvas;
}

// Left half `left`, right half `right`: rotations and flips move the halves,
// so where each color lands tells which transform ran.
export function splitCanvas(width, height, left, right) {
  const canvas = solidCanvas(width, height, left);
  const ctx = canvas.getContext("2d");
  ctx.fillStyle = right;
  ctx.fillRect(Math.floor(width / 2), 0, width - Math.floor(width / 2), height);
  return canvas;
}

export function gradientCanvas(width, height) {
  const canvas = createCanvas(width, height);
  const ctx = canvas.getContext("2d");
  const g = ctx.createLinearGradient(0, 0, width, height);
  g.addColorStop(0, "#ff4000");
  g.addColorStop(0.33, "#30c060");
  g.addColorStop(0.66, "#2050f0");
  g.addColorStop(1, "#f0f0a0");
  ctx.fillStyle = g;
  ctx.fillRect(0, 0, width, height);
  return canvas;
}

export function pixelAt(canvas, x, y) {
  const d = canvas.getContext("2d").getImageData(x, y, 1, 1).data;
  return [d[0], d[1], d[2], d[3]];
}

// Every distinct "r,g,b" in the canvas.
export function colorSet(canvas) {
  const { data } = canvas
    .getContext("2d")
    .getImageData(0, 0, canvas.width, canvas.height);
  const set = new Set();
  for (let i = 0; i < data.length; i += 4) {
    set.add(`${data[i]},${data[i + 1]},${data[i + 2]}`);
  }
  return set;
}

export function paletteColorSet(sub) {
  if (Array.isArray(sub.grays)) {
    return new Set(sub.grays.map((g) => g.join(",")));
  }
  return new Set(
    ["black", "white", "yellow", "red", "blue", "green"].map(
      (k) => `${sub[k].r},${sub[k].g},${sub[k].b}`,
    ),
  );
}

// Splice a minimal EXIF APP1 segment carrying only an Orientation tag right
// after the JPEG SOI marker (big-endian TIFF, one IFD entry).
export function withExifOrientation(jpeg, orientation) {
  // prettier-ignore
  const tiff = Buffer.from([
    0x4d, 0x4d, 0x00, 0x2a, 0x00, 0x00, 0x00, 0x08, // MM, 42, IFD0 at 8
    0x00, 0x01, // one entry
    0x01, 0x12, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01, // 0x0112 SHORT x1
    0x00, orientation, 0x00, 0x00, // value
    0x00, 0x00, 0x00, 0x00, // no next IFD
  ]);
  const payload = Buffer.concat([Buffer.from("Exif\0\0", "latin1"), tiff]);
  const header = Buffer.from([0xff, 0xe1, 0, 0]);
  header.writeUInt16BE(payload.length + 2, 2);
  return Buffer.concat([
    jpeg.subarray(0, 2),
    header,
    payload,
    jpeg.subarray(2),
  ]);
}

// Unpack an EPDGZ payload (already gunzipped) into one nibble per pixel.
export function unpackNibbles(raw, width, height) {
  const out = [];
  const bytesPerRow = Math.ceil(width / 2);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const byte = raw[y * bytesPerRow + (x >> 1)];
      out.push(x % 2 === 0 ? byte >> 4 : byte & 0x0f);
    }
  }
  return out;
}
