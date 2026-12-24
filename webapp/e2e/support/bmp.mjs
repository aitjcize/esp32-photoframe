// A 24-bit bottom-up BMP, the kind the frame reads: a gradient
export function bmp24(width, height) {
  const stride = Math.ceil((width * 3) / 4) * 4;
  const buf = Buffer.alloc(54 + stride * height);
  buf.write("BM", 0);
  buf.writeUInt32LE(buf.length, 2);
  buf.writeUInt32LE(54, 10);
  buf.writeUInt32LE(40, 14);
  buf.writeInt32LE(width, 18);
  buf.writeInt32LE(height, 22);
  buf.writeUInt16LE(1, 26);
  buf.writeUInt16LE(24, 28);
  buf.writeUInt32LE(stride * height, 34);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const o = 54 + y * stride + x * 3;
      buf[o] = (x * 255) / width; // blue
      buf[o + 1] = (y * 255) / height; // green
      buf[o + 2] = 128; // red
    }
  }
  return buf;
}

// The frame takes at most 5 MB in one push (UPLOAD_MAX_RAW_SIZE); a
// full-panel BMP of the 13.3" panels is 5.6 MB, so a smaller one is sent
export function bmpThatUploads(width, height) {
  while (54 + Math.ceil((width * 3) / 4) * 4 * height > 5 * 1024 * 1024) {
    width = Math.floor(width / 2);
    height = Math.floor(height / 2);
  }
  return bmp24(width, height);
}
