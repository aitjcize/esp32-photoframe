/**
 * Jest suite for the --serve image server (server.js): formats, request
 * headers, thumbnails and their cache, and error responses.
 */

import { jest } from "@jest/globals";
import fs from "fs";
import os from "os";
import path from "path";
import { gunzipSync } from "zlib";
import { createCanvas, loadImage } from "canvas";
import fetch from "node-fetch";
import { SPECTRA6, getDefaultParams } from "@aitjcize/epaper-image-convert";
import { BMP_DEPRECATION, createImageServer } from "../server.js";
import {
  gradientCanvas,
  solidCanvas,
  colorSet,
  paletteColorSet,
  unpackNibbles,
} from "./helpers/images.js";

let tmpDir;
const servers = [];

const png = (canvas) => canvas.toBuffer("image/png");

function makeAlbumDir(name, albums) {
  const root = path.join(tmpDir, name);
  for (const [album, files] of Object.entries(albums)) {
    fs.mkdirSync(path.join(root, album), { recursive: true });
    for (const [file, buf] of Object.entries(files)) {
      fs.writeFileSync(path.join(root, album, file), buf);
    }
  }
  return root;
}

// Start a server on an ephemeral port; returns its base URL and the server.
// `params` is merged over the library defaults, as the CLI resolves them.
async function serve(albumDir, format, palette = null, params = {}, opts = {}) {
  const server = await createImageServer(
    albumDir,
    0,
    format,
    palette,
    params === null ? null : { ...getDefaultParams(), ...params },
    { silent: true, ...opts },
  );
  servers.push(server);
  return { server, base: `http://127.0.0.1:${server.address().port}` };
}

async function decode(buf) {
  const img = await loadImage(buf);
  const c = createCanvas(img.width, img.height);
  c.getContext("2d").drawImage(img, 0, 0);
  return c;
}

const body = async (res) => Buffer.from(await res.arrayBuffer());

beforeAll(() => {
  tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "photoframe-serve-test-"));
});

afterAll(async () => {
  await Promise.all(servers.map((s) => new Promise((r) => s.close(r))));
  fs.rmSync(tmpDir, { recursive: true, force: true });
});

describe("createImageServer setup", () => {
  test("rejects an unknown serve format", async () => {
    await expect(
      createImageServer(tmpDir, 0, "gif", null, {}, { silent: true }),
    ).rejects.toThrow('Invalid serve format "gif"');
  });

  test("warns that bmp is deprecated, unless silent", async () => {
    const dir = makeAlbumDir("bmp-warning", {
      A: { "a.png": png(gradientCanvas(8, 8)) },
    });
    const warn = jest.spyOn(console, "warn").mockImplementation(() => {});
    const log = jest.spyOn(console, "log").mockImplementation(() => {});
    try {
      const loud = await createImageServer(dir, 0, "bmp", null, {}, {});
      servers.push(loud);
      expect(warn).toHaveBeenCalledWith(BMP_DEPRECATION);
      warn.mockClear();
      servers.push(await createImageServer(dir, 0, "epdgz", null, {}, {}));
      servers.push(
        await createImageServer(dir, 0, "bmp", null, {}, { silent: true }),
      );
      expect(warn).not.toHaveBeenCalled();
    } finally {
      warn.mockRestore();
      log.mockRestore();
    }
  });

  test("rejects an album directory without images", async () => {
    const dir = makeAlbumDir("no-images", {
      Empty: { "notes.txt": "x" },
    });
    fs.writeFileSync(path.join(dir, "loose.png"), png(gradientCanvas(8, 8)));
    await expect(
      createImageServer(dir, 0, "png", null, {}, { silent: true }),
    ).rejects.toThrow("No images found in album directory");
  });

  test("counts images per album and skips non-images and empty albums", async () => {
    const dir = makeAlbumDir("counted", {
      A: { "1.png": png(gradientCanvas(8, 8)), "2.JPG": "x", "x.txt": "x" },
      B: { "3.jpeg": "x", "4.heic": "x" },
      C: { "readme.md": "x" },
    });
    const log = jest.spyOn(console, "log").mockImplementation(() => {});
    try {
      const { base } = await serve(dir, "png", null, {}, { silent: false });
      const status = await (await fetch(`${base}/status`)).json();
      expect(status).toEqual({ totalImages: 4, albums: 2, serveFormat: "png" });
      const out = log.mock.calls.map((c) => c.join(" ")).join("\n");
      expect(out).toContain('Album "A": 2 images');
      expect(out).toContain('Album "B": 2 images');
      expect(out).not.toContain('Album "C"');
      expect(out).toContain("Total images: 4 across 2 albums");
      expect(out).toMatch(/Image server running on http:\/\/localhost:\d+/);
    } finally {
      log.mockRestore();
    }
  });

  test("rejects when the port is already in use", async () => {
    const dir = makeAlbumDir("busy", {
      A: { "a.png": png(gradientCanvas(8, 8)) },
    });
    const { server } = await serve(dir, "png");
    const err = jest.spyOn(console, "error").mockImplementation(() => {});
    try {
      await expect(
        createImageServer(dir, server.address().port, "png", null, {}, {}),
      ).rejects.toMatchObject({ code: "EADDRINUSE" });
      expect(err.mock.calls.flat().join("\n")).toContain(
        `Port ${server.address().port} is already in use`,
      );
    } finally {
      err.mockRestore();
    }
  });
});

describe("routing", () => {
  let base;
  beforeAll(async () => {
    const dir = makeAlbumDir("routing", {
      A: { "a.png": png(gradientCanvas(40, 30)) },
    });
    ({ base } = await serve(dir, "png"));
  });

  test("answers CORS preflight", async () => {
    const res = await fetch(`${base}/image`, { method: "OPTIONS" });
    expect(res.status).toBe(200);
    expect(res.headers.get("access-control-allow-origin")).toBe("*");
    expect(res.headers.get("access-control-allow-methods")).toBe(
      "GET, OPTIONS",
    );
  });

  test.each([
    ["GET", "/nope"],
    ["POST", "/image"],
    ["DELETE", "/status"],
  ])("%s %s is 404", async (method, p) => {
    const res = await fetch(`${base}${p}`, { method });
    expect(res.status).toBe(404);
    expect(res.headers.get("access-control-allow-origin")).toBe("*");
  });
});

describe("GET /image formats", () => {
  let dir;
  beforeAll(() => {
    dir = makeAlbumDir("formats", {
      A: { "a.png": png(gradientCanvas(160, 100)) },
    });
  });

  const get = (base, headers = {}) =>
    fetch(`${base}/image`, {
      headers: {
        "X-Display-Width": "200",
        "X-Display-Height": "120",
        ...headers,
      },
    });

  test("epdgz is gzip-packed palette indices of the requested size", async () => {
    const { base } = await serve(dir, "epdgz");
    const res = await get(base);
    expect(res.status).toBe(200);
    expect(res.headers.get("content-type")).toBe("application/octet-stream");
    const buf = await body(res);
    expect(Number(res.headers.get("content-length"))).toBe(buf.length);
    const raw = gunzipSync(buf);
    expect(raw.length).toBe((200 * 120) / 2);
    for (const n of new Set(unpackNibbles(raw, 200, 120))) {
      expect([0, 1, 2, 3, 5, 6]).toContain(n);
    }
  });

  test("epdgz for a 4-level grayscale panel uses the 4 gray nibbles", async () => {
    const { base } = await serve(dir, "epdgz", null, {
      grayscale: true,
      grayLevels: 4,
    });
    const raw = gunzipSync(await body(await get(base)));
    const nibbles = new Set(unpackNibbles(raw, 200, 120));
    for (const n of nibbles) expect([0, 5, 10, 15]).toContain(n);
    expect(nibbles.size).toBeGreaterThan(1);
  });

  test.each([
    ["png", "image/png"],
    ["bmp", "image/bmp"],
  ])("%s is dithered to the palette", async (format, type) => {
    const { base } = await serve(dir, format);
    const res = await get(base);
    expect(res.headers.get("content-type")).toBe(type);
    const img = await decode(await body(res));
    expect([img.width, img.height]).toEqual([200, 120]);
    const spectra = paletteColorSet(SPECTRA6.theoretical);
    for (const c of colorSet(img)) expect(spectra.has(c)).toBe(true);
  });

  test("jpg is served undithered", async () => {
    const { base } = await serve(dir, "jpg");
    const res = await get(base);
    expect(res.headers.get("content-type")).toBe("image/jpeg");
    const img = await decode(await body(res));
    expect([img.width, img.height]).toEqual([200, 120]);
    expect(colorSet(img).size).toBeGreaterThan(100);
  });

  test("falls back to the configured, then the 800x480 default size", async () => {
    const configured = await serve(dir, "png", null, {
      displayWidth: 120,
      displayHeight: 72,
    });
    let img = await decode(await body(await fetch(`${configured.base}/image`)));
    expect([img.width, img.height]).toEqual([120, 72]);

    const defaults = await serve(dir, "png", null, null);
    img = await decode(await body(await fetch(`${defaults.base}/image`)));
    expect([img.width, img.height]).toEqual([800, 480]);
  });
});

// The library's defaults fill in whatever processing options a caller leaves
// out (the library API, the serve-orientation test)
test.each([
  ["no processing options", null],
  ["partial processing options", { exposure: 1.1, saturation: undefined }],
])("a server with %s serves the default look", async (_label, params) => {
  const dir = makeAlbumDir(`no-params-${params ? "partial" : "none"}`, {
    A: { "a.png": png(gradientCanvas(80, 50)) },
  });
  const server = await createImageServer(dir, 0, "jpg", null, params, {
    silent: true,
  });
  servers.push(server);
  const base = `http://127.0.0.1:${server.address().port}`;
  const img = await decode(
    await body(
      await fetch(`${base}/image`, {
        headers: { "X-Display-Width": "80", "X-Display-Height": "50" },
      }),
    ),
  );
  expect(colorSet(img).size).toBeGreaterThan(100);
});

describe("GET /image request headers", () => {
  let base;
  let errorSpy;
  beforeAll(async () => {
    const dir = makeAlbumDir("headers", {
      A: { "sq.png": png(gradientCanvas(60, 60)) },
    });
    ({ base } = await serve(dir, "png"));
  });
  beforeEach(() => {
    errorSpy = jest.spyOn(console, "error").mockImplementation(() => {});
  });
  afterEach(() => errorSpy.mockRestore());

  const get = (headers) =>
    fetch(`${base}/image`, {
      headers: {
        "X-Display-Width": "120",
        "X-Display-Height": "60",
        ...headers,
      },
    });

  test("X-Processing-Settings sets the layout and the thumbnail signature", async () => {
    const res = await get({
      "X-Processing-Settings": JSON.stringify({
        scaleMode: "fit",
        backgroundColor: "black",
      }),
    });
    const img = await decode(await body(res));
    // A square photo letterboxed into 120x60 leaves black bars
    const px = (x) =>
      Array.from(
        img.getContext("2d").getImageData(x, 30, 1, 1).data.slice(0, 3),
      );
    expect(px(2)).toEqual([0, 0, 0]);
    expect(px(117)).toEqual([0, 0, 0]);
    const thumbUrl = new URL(res.headers.get("x-thumbnail-url"));
    expect(thumbUrl.searchParams.get("sig")).toBe("120x60|landscape|fit-black");
  });

  test("a bad X-Processing-Settings header is logged and ignored", async () => {
    const res = await get({ "X-Processing-Settings": "{nope" });
    expect(res.status).toBe(200);
    expect(errorSpy.mock.calls.flat().join("\n")).toContain(
      "Failed to parse X-Processing-Settings header",
    );
    const sig = new URL(res.headers.get("x-thumbnail-url")).searchParams.get(
      "sig",
    );
    expect(sig).toBe("120x60|landscape|cover-white");
  });

  test("X-Color-Palette changes the dithering; a bad one is ignored", async () => {
    const plain = await body(await get({}));
    // A device whose "red" reads as near-black pulls dark tones to red
    const custom = await body(
      await get({
        "X-Color-Palette": JSON.stringify({
          ...SPECTRA6.perceived,
          red: { r: 10, g: 10, b: 10 },
        }),
      }),
    );
    const bad = await body(await get({ "X-Color-Palette": "{nope" }));
    expect(Buffer.compare(plain, custom)).not.toBe(0);
    expect(Buffer.compare(plain, bad)).toBe(0);
    expect(errorSpy.mock.calls.flat().join("\n")).toContain(
      "Failed to parse X-Color-Palette header",
    );
  });

  test("X-Display-Orientation portrait keeps the panel size and a portrait thumbnail", async () => {
    const res = await get({ "X-Display-Orientation": "portrait" });
    const img = await decode(await body(res));
    expect([img.width, img.height]).toEqual([120, 60]);
    const thumbUrl = res.headers.get("x-thumbnail-url");
    expect(new URL(thumbUrl).searchParams.get("sig")).toBe(
      "120x60|portrait|cover-white",
    );
    const thumb = await decode(await body(await fetch(thumbUrl)));
    expect(thumb.height).toBeGreaterThan(thumb.width);
  });
});

describe("thumbnails", () => {
  let base;
  let dir;
  let log;
  beforeAll(async () => {
    // Same basename in two albums: the id must tell them apart
    dir = makeAlbumDir("thumbs", {
      Blue: { "same.png": png(solidCanvas(80, 50, "#0000ff")) },
      Red: { "same.png": png(solidCanvas(80, 50, "#ff0000")) },
    });
    ({ base } = await serve(dir, "png", null, {}, { silent: false }));
  });
  beforeEach(() => {
    log = jest.spyOn(console, "log").mockImplementation(() => {});
  });
  afterEach(() => log.mockRestore());

  const logged = () => log.mock.calls.map((c) => c.join(" ")).join("\n");
  const dominant = async (res) => {
    const c = await decode(await body(res));
    const [r, , b] = c.getContext("2d").getImageData(10, 10, 1, 1).data;
    return r > b ? "red" : "blue";
  };

  test("X-Thumbnail-URL is compact and serves the cached thumbnail", async () => {
    jest.spyOn(Math, "random").mockReturnValue(0.99); // the second image
    let res;
    try {
      res = await fetch(`${base}/image`, {
        headers: { "X-Display-Width": "200", "X-Display-Height": "120" },
      });
    } finally {
      Math.random.mockRestore();
    }
    const thumbUrl = res.headers.get("x-thumbnail-url");
    expect(thumbUrl).not.toContain(tmpDir);
    const u = new URL(thumbUrl);
    expect(u.pathname).toBe("/thumbnail");
    expect(u.searchParams.get("file")).toBe("same.png");
    expect(u.searchParams.get("id")).toBe("1");
    expect(logged()).toMatch(/Served: (Blue|Red)\/same\.png \(PNG\)/);

    log.mockClear();
    const thumb = await fetch(thumbUrl);
    expect(thumb.headers.get("content-type")).toBe("image/jpeg");
    expect(logged()).toContain("Served cached thumbnail: same.png");
    const img = await decode(await body(thumb));
    expect([img.width, img.height]).toEqual([400, 240]);
  });

  test("the id picks between identical basenames", async () => {
    const ids = {};
    for (const id of ["0", "1"]) {
      ids[id] = await dominant(
        await fetch(`${base}/thumbnail?file=same.png&id=${id}&sig=100x60`),
      );
    }
    expect(new Set(Object.values(ids))).toEqual(new Set(["red", "blue"]));
    expect(logged()).toContain("Generated and served thumbnail");
  });

  test("an out-of-range or missing id falls back to the file name", async () => {
    const byName = await dominant(
      await fetch(`${base}/thumbnail?file=same.png`),
    );
    const badId = await dominant(
      await fetch(`${base}/thumbnail?file=same.png&id=99`),
    );
    expect(badId).toBe(byName);
  });

  test.each([
    ["", [400, 240]], // no signature: 800x480 landscape
    ["100x200|portrait|fit-black", [200, 400]],
    ["300x100|sideways|stretch-pink", [400, 133]], // bad parts fall back
    ["5000x5000|landscape|cover-white", [400, 240]], // over 4096: default size
    ["9x9|landscape|cover-white", [400, 240]], // under 2 digits: default size
  ])("signature %j renders a %j thumbnail", async (sig, dims) => {
    const res = await fetch(
      `${base}/thumbnail?file=same.png&sig=${encodeURIComponent(sig)}`,
    );
    expect(res.status).toBe(200);
    const img = await decode(await body(res));
    expect([img.width, img.height]).toEqual(dims);
  });

  test.each([
    ["/thumbnail", 400, "Missing file parameter"],
    ["/thumbnail?file=nope.png", 404, "Image not found"],
  ])("GET %s is %i", async (p, status, text) => {
    const res = await fetch(`${base}${p}`);
    expect(res.status).toBe(status);
    expect(await res.text()).toBe(text);
  });
});

describe("processing failures", () => {
  test("a photo that disappears after startup gives 500s", async () => {
    const dir = makeAlbumDir("vanish", {
      A: { "gone.png": png(gradientCanvas(20, 20)) },
    });
    const { base } = await serve(dir, "png");
    fs.rmSync(path.join(dir, "A", "gone.png"));
    const err = jest.spyOn(console, "error").mockImplementation(() => {});
    try {
      const image = await fetch(`${base}/image`);
      expect(image.status).toBe(500);
      expect(await image.text()).toBe("Internal Server Error");
      const thumb = await fetch(`${base}/thumbnail?file=gone.png`);
      expect(thumb.status).toBe(500);
      const out = err.mock.calls.flat().join("\n");
      expect(out).toContain("Error processing image");
      expect(out).toContain("Error generating thumbnail");
    } finally {
      err.mockRestore();
    }
  });
});
