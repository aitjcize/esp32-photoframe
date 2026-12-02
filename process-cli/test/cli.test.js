/**
 * Jest suite for cli.js (photoframe-process), run as a subprocess against a
 * temp dir. Device-facing paths (--device-parameters, --host, --upload,
 * --direct) talk to a fake device on 127.0.0.1, never a real frame.
 */

import fs from "fs";
import os from "os";
import path from "path";
import net from "net";
import { spawn } from "child_process";
import { gunzipSync } from "zlib";
import { createCanvas, loadImage } from "canvas";
import fetch from "node-fetch";
import { SPECTRA6 } from "@aitjcize/epaper-image-convert";
import { CLI, runCli, startFakeDevice } from "./helpers/fake-device.js";
import {
  gradientCanvas,
  solidCanvas,
  colorSet,
  paletteColorSet,
  unpackNibbles,
} from "./helpers/images.js";

let tmpDir;
let image; // 160x100 landscape gradient
let portrait; // 80x140 portrait gradient

const tmp = (...p) => path.join(tmpDir, ...p);
const cli = (args, opts = {}) => runCli(args, { cwd: tmpDir, ...opts });

async function decode(file) {
  const img = await loadImage(fs.readFileSync(file));
  const c = createCanvas(img.width, img.height);
  c.getContext("2d").drawImage(img, 0, 0);
  return c;
}

function makeAlbums(root, albums) {
  for (const [album, files] of Object.entries(albums)) {
    fs.mkdirSync(path.join(root, album), { recursive: true });
    for (const [name, buf] of Object.entries(files)) {
      fs.writeFileSync(path.join(root, album, name), buf);
    }
  }
}

const DEVICE_SETTINGS = {
  exposure: 1.2,
  saturation: 1.3,
  toneMode: "scurve",
  contrast: 1,
  strength: 0.7,
  shadowBoost: 0.2,
  highlightCompress: 1.8,
  midpoint: 0.45,
  colorMethod: "lab",
  ditherAlgorithm: "burkes",
  compressDynamicRange: true,
  scaleMode: "fit",
  backgroundColor: "black",
};

const deviceRoutes = (overrides = {}) => ({
  "GET /api/system-info": { width: 200, height: 120, version: "2.7.0" },
  "GET /api/settings/processing": DEVICE_SETTINGS,
  "GET /api/settings/palette": SPECTRA6.perceived,
  "GET /api/config": { display_orientation: "landscape" },
  "POST /api/upload": { filepath: "/sdcard/images/Default/x.epdgz" },
  "POST /api/display-image": { status: "ok" },
  ...overrides,
});

beforeAll(() => {
  tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "photoframe-cli-test-"));
  image = tmp("photo.png");
  fs.writeFileSync(image, gradientCanvas(160, 100).toBuffer("image/png"));
  portrait = tmp("tall.png");
  fs.writeFileSync(portrait, gradientCanvas(80, 140).toBuffer("image/png"));
});

afterAll(() => {
  fs.rmSync(tmpDir, { recursive: true, force: true });
});

describe("argument validation", () => {
  test("prints its version", async () => {
    const r = await cli(["--version"]);
    expect(r.status).toBe(0);
    expect(r.stdout.trim()).toBe("1.0.0");
  });

  test.each([
    [["missing.png"], "Input path not found"],
    [["photo.png", "-d", "200by120"], 'Invalid dimension format "200by120"'],
    [["photo.png", "--preset", "nope"], 'Unknown preset "nope"'],
    [
      ["photo.png", "--direct", "--upload"],
      "--direct and --upload cannot be used together",
    ],
    [["photo.png", "--serve"], "--serve mode requires a directory"],
  ])("rejects %j", async (args, message) => {
    const r = await cli(args);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain(message);
  });

  test("rejects --direct on a directory", async () => {
    fs.mkdirSync(tmp("dir-direct", "A"), { recursive: true });
    const r = await cli(["dir-direct", "--direct"]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain("requires a single file input");
  });

  test.each(["0", "70000", "http"])("rejects --serve-port %s", async (port) => {
    fs.mkdirSync(tmp("dir-serve", "A"), { recursive: true });
    const r = await cli(["dir-serve", "--serve", "--serve-port", port]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain(`Invalid port number: ${port}`);
  });

  test("reports an unsupported --format after processing", async () => {
    const r = await cli(["photo.png", "-d", "40x24", "--format", "tiff"]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain("Unsupported format: tiff");
  });
});

describe("single-file conversion", () => {
  test("defaults to an EPDGZ plus a JPEG thumbnail in the output dir", async () => {
    const r = await cli(["photo.png", "-d", "200x120", "-o", "out-default"]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain("Using preset: balanced");
    const raw = gunzipSync(fs.readFileSync(tmp("out-default", "photo.epdgz")));
    expect(raw.length).toBe((200 * 120) / 2);
    for (const n of new Set(unpackNibbles(raw, 200, 120))) {
      expect([0, 1, 2, 3, 5, 6]).toContain(n);
    }
    const thumb = await decode(tmp("out-default", "photo.jpg"));
    expect([thumb.width, thumb.height]).toEqual([400, 240]);
  });

  test("--format png --suffix names the output and keeps to the palette", async () => {
    const r = await cli([
      "photo.png",
      "-d",
      "120x80",
      "--format",
      "png",
      "--suffix",
      "_x",
      "-o",
      "out-png",
    ]);
    expect(r.status).toBe(0);
    const out = await decode(tmp("out-png", "photo_x.png"));
    expect([out.width, out.height]).toEqual([120, 80]);
    const spectra = paletteColorSet(SPECTRA6.theoretical);
    for (const c of colorSet(out)) expect(spectra.has(c)).toBe(true);
    expect(fs.existsSync(tmp("out-png", "photo_x.jpg"))).toBe(true);
  });

  // KNOWN BUG: --display-width/--display-height pass bare parseInt to
  // Commander, which calls it as parseInt(value, previousValue), so the
  // default (800/480) becomes the radix and the size parses to NaN; the run
  // then dies with "The source width is 0". Drop `.failing` once the option
  // parsers are (v) => parseInt(v, 10).
  test.failing(
    "--display-width/--display-height set the panel size",
    async () => {
      const r = await cli([
        "photo.png",
        "--display-width",
        "120",
        "--display-height",
        "80",
        "--format",
        "png",
        "-o",
        "out-wh",
      ]);
      expect(r.status).toBe(0);
      const out = await decode(tmp("out-wh", "photo.png"));
      expect([out.width, out.height]).toEqual([120, 80]);
    },
  );

  test("--format bmp writes a 24-bit BMP of the panel size", async () => {
    const r = await cli([
      "photo.png",
      "-d",
      "45x30", // 135-byte rows pad to 136
      "--format",
      "bmp",
      "-o",
      "out-bmp",
    ]);
    expect(r.status).toBe(0);
    const buf = fs.readFileSync(tmp("out-bmp", "photo.bmp"));
    expect(buf.toString("latin1", 0, 2)).toBe("BM");
    expect(buf.readUInt32LE(2)).toBe(54 + 136 * 30);
    expect(buf.readUInt16LE(28)).toBe(24);
    const out = await decode(tmp("out-bmp", "photo.bmp"));
    expect([out.width, out.height]).toEqual([45, 30]);
    const spectra = paletteColorSet(SPECTRA6.theoretical);
    for (const c of colorSet(out)) expect(spectra.has(c)).toBe(true);
  });

  test("--grayscale --gray-levels 4 packs the four gray nibbles", async () => {
    const r = await cli([
      "photo.png",
      "-d",
      "40x24",
      "--grayscale",
      "--gray-levels",
      "4",
      "-o",
      "out-gray",
    ]);
    expect(r.status).toBe(0);
    const raw = gunzipSync(fs.readFileSync(tmp("out-gray", "photo.epdgz")));
    const nibbles = new Set(unpackNibbles(raw, 40, 24));
    for (const n of nibbles) expect([0, 5, 10, 15]).toContain(n);
    expect(nibbles.size).toBeGreaterThan(1);
  });

  test("--orientation portrait lays out portrait and rotates to the panel", async () => {
    const r = await cli([
      "photo.png",
      "-d",
      "200x120",
      "--orientation",
      "portrait",
      "--format",
      "png",
      "-o",
      "out-portrait",
    ]);
    expect(r.status).toBe(0);
    const out = await decode(tmp("out-portrait", "photo.png"));
    expect([out.width, out.height]).toEqual([200, 120]);
    // The thumbnail is the pre-rotation (portrait) layout
    const thumb = await decode(tmp("out-portrait", "photo.jpg"));
    expect([thumb.width, thumb.height]).toEqual([240, 400]);
  });

  test("--auto-orient turns a portrait photo to a landscape panel", async () => {
    const r = await cli([
      "tall.png",
      "-d",
      "40x24",
      "--auto-orient",
      "-o",
      "out-auto",
    ]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain(
      "Auto-oriented: rotated 90° to match landscape target",
    );
    const plain = await cli(["tall.png", "-d", "40x24", "-o", "out-auto2"]);
    expect(plain.stdout).not.toContain("Auto-oriented");
  });

  test("--scale-mode fit letterboxes with --background-color", async () => {
    fs.writeFileSync(
      tmp("square.png"),
      solidCanvas(40, 40, "#ff0000").toBuffer("image/png"),
    );
    const r = await cli([
      "square.png",
      "-d",
      "120x40",
      "--scale-mode",
      "fit",
      "--background-color",
      "black",
      "--format",
      "png",
      "-o",
      "out-fit",
    ]);
    expect(r.status).toBe(0);
    const out = await decode(tmp("out-fit", "square.png"));
    const px = (x, y) =>
      Array.from(
        out.getContext("2d").getImageData(x, y, 1, 1).data.slice(0, 3),
      );
    expect(px(5, 20)).toEqual([0, 0, 0]);
    expect(px(60, 20)).toEqual([255, 0, 0]);
    expect(px(115, 20)).toEqual([0, 0, 0]);
  });

  test("--use-perceived-output writes the perceived palette", async () => {
    const r = await cli([
      "photo.png",
      "-d",
      "40x24",
      "--use-perceived-output",
      "--format",
      "png",
      "-o",
      "out-perceived",
    ]);
    expect(r.status).toBe(0);
    const perceived = paletteColorSet(SPECTRA6.perceived);
    for (const c of colorSet(await decode(tmp("out-perceived", "photo.png")))) {
      expect(perceived.has(c)).toBe(true);
    }
  });

  test("individual tone flags override the preset", async () => {
    const r = await cli([
      "photo.png",
      "-d",
      "40x24",
      "--preset",
      "vivid",
      "--exposure",
      "1.3",
      "--saturation",
      "0.6",
      "--tone-mode",
      "scurve",
      "--scurve-strength",
      "0.4",
      "--scurve-shadow",
      "0.3",
      "--scurve-highlight",
      "2.2",
      "--scurve-midpoint",
      "0.45",
      "--color-method",
      "lab",
      "--dither-algorithm",
      "sierra",
      "--no-compress-dynamic-range",
      "-o",
      "out-flags",
    ]);
    expect(r.status).toBe(0);
    for (const s of [
      "Using preset: vivid",
      "Exposure: 1.3",
      "Saturation: 0.6",
      "Tone mode: scurve",
      "S-curve strength: 0.4",
      "S-curve shadow boost: 0.3",
      "S-curve highlight compress: 2.2",
      "S-curve midpoint: 0.45",
      "Color method: lab",
      "Dither algorithm: sierra",
      "Compress dynamic range: false",
    ]) {
      expect(r.stdout).toContain(s);
    }
  });

  // Only the log is checked here: the library ignores exposure 0 (a
  // truthiness check in processImage), so the output does not change.
  test("logs --contrast, --exposure 0 and --compress-dynamic-range over the preset", async () => {
    const r = await cli([
      "photo.png",
      "-d",
      "40x24",
      "--tone-mode",
      "contrast",
      "--contrast",
      "1.5",
      "--exposure",
      "0",
      "--compress-dynamic-range",
      "-o",
      "out-contrast",
    ]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain("Contrast: 1.5");
    expect(r.stdout).toContain("Exposure: 0");
    expect(r.stdout).toContain("Compress dynamic range: true");
  });
});

test("--exposure reaches the processing, not just the log", async () => {
  // Near-zero exposure with no range compression dithers to solid black
  const r = await cli([
    "photo.png",
    "-d",
    "40x24",
    "--exposure",
    "0.01",
    "--no-compress-dynamic-range",
    "--format",
    "png",
    "-o",
    "out-dark",
  ]);
  expect(r.status).toBe(0);
  expect(colorSet(await decode(tmp("out-dark", "photo.png")))).toEqual(
    new Set(["0,0,0"]),
  );
});

describe("album directory conversion", () => {
  test("converts every album, skips non-images, and counts failures", async () => {
    makeAlbums(tmp("albums"), {
      Travel: {
        "a.png": fs.readFileSync(image),
        "b.jpg": gradientCanvas(90, 60).toBuffer("image/jpeg"),
        "notes.txt": "skip me",
        "broken.png": "not an image",
      },
      Family: { "c.png": fs.readFileSync(portrait) },
      Empty: { "readme.md": "nothing" },
    });
    fs.writeFileSync(tmp("albums", "loose.png"), fs.readFileSync(image));
    const r = await cli([
      "albums",
      "-d",
      "40x24",
      "--format",
      "png",
      "-o",
      "albums-out",
    ]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain("Found 3 album(s)");
    expect(r.stdout).toContain("No images found in album: Empty");
    expect(r.stdout).toContain("Total images processed: 3");
    expect(r.stdout).toContain("Total errors: 1");
    expect(r.stderr).toContain("ERROR processing broken.png");
    expect(fs.readdirSync(tmp("albums-out", "Travel")).sort()).toEqual([
      "a.jpg",
      "a.png",
      "b.jpg",
      "b.png",
    ]);
    expect(fs.readdirSync(tmp("albums-out", "Family")).sort()).toEqual([
      "c.jpg",
      "c.png",
    ]);
    // Loose files at the top level are not an album
    expect(fs.existsSync(tmp("albums-out", "loose.png"))).toBe(false);
  });

  test.each([
    ["bmp", "a.bmp"],
    ["epdgz", "a.epdgz"],
  ])("writes --format %s files per album", async (format, name) => {
    makeAlbums(tmp(`albums-${format}`), {
      A: { "a.png": fs.readFileSync(image) },
    });
    const r = await cli([
      `albums-${format}`,
      "-d",
      "40x24",
      "--format",
      format,
      "-o",
      `albums-${format}-out`,
    ]);
    expect(r.status).toBe(0);
    expect(fs.existsSync(tmp(`albums-${format}-out`, "A", name))).toBe(true);
  });

  test("reports a directory with no album subdirectories", async () => {
    fs.mkdirSync(tmp("flat"), { recursive: true });
    fs.writeFileSync(tmp("flat", "x.png"), fs.readFileSync(image));
    const r = await cli(["flat", "-o", "flat-out"]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain("No subdirectories (albums) found");
  });
});

describe("--device-config variants", () => {
  const writeConfig = (name, cfg) => {
    fs.writeFileSync(tmp(name), JSON.stringify(cfg));
    return name;
  };
  const sysInfo = (display_type) => ({
    board_name: "test_board",
    display_type,
    width: 60,
    height: 40,
    version: "2.9.0",
  });

  test.each([
    ["gc4", [], [0, 5, 10, 15]],
    ["gc16", ["--gray-levels", "4"], [0, 5, 10, 15]],
  ])(
    "a %s export with %j packs grayscale nibbles",
    async (displayType, extra, allowed) => {
      const cfg = writeConfig(`cfg-${displayType}.json`, {
        palette: { black_y: 0.01, white_y: 0.6, gamma: 1.4 },
        system_info: sysInfo(displayType),
      });
      const out = `out-cfg-${displayType}`;
      const r = await cli([
        "photo.png",
        "--device-config",
        cfg,
        "-o",
        out,
        ...extra,
      ]);
      expect(r.status).toBe(0);
      expect(r.stdout).toContain("display=60x40 (grayscale)");
      expect(r.stdout).toContain("firmware=2.9.0");
      const raw = gunzipSync(fs.readFileSync(tmp(out, "photo.epdgz")));
      const nibbles = new Set(unpackNibbles(raw, 60, 40));
      for (const n of nibbles) expect(allowed).toContain(n);
      expect(nibbles.size).toBeGreaterThan(1);
    },
  );

  test("a gc16 export without --gray-levels uses more than four levels", async () => {
    const cfg = writeConfig("cfg-gc16-only.json", {
      palette: { black_y: 0.01, white_y: 0.6, gamma: 1.4 },
      system_info: sysInfo("gc16"),
    });
    const r = await cli([
      "photo.png",
      "--device-config",
      cfg,
      "-o",
      "out-gc16",
    ]);
    expect(r.status).toBe(0);
    const raw = gunzipSync(fs.readFileSync(tmp("out-gc16", "photo.epdgz")));
    expect(new Set(unpackNibbles(raw, 60, 40)).size).toBeGreaterThan(4);
  });

  test("an export without processing or palette falls back to the preset", async () => {
    const cfg = writeConfig("cfg-bare.json", {
      config: { display_orientation: "landscape" },
      system_info: sysInfo("spectra6"),
    });
    const r = await cli([
      "photo.png",
      "--device-config",
      cfg,
      "--preset",
      "vivid",
      "-o",
      "out-bare",
    ]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain(
      "no processing settings in file; using CLI/preset",
    );
    expect(r.stdout).toContain("no palette in file; using the default palette");
    expect(r.stdout).toContain("Using preset: vivid");
  });
});

describe("--device-parameters against a fake device", () => {
  let device;
  afterEach(async () => {
    if (device) await device.close();
    device = null;
  });

  test("uses the device's settings, palette, orientation and size", async () => {
    device = await startFakeDevice(
      deviceRoutes({ "GET /api/config": { display_orientation: "portrait" } }),
    );
    const r = await cli([
      "photo.png",
      "--device-parameters",
      "--host",
      device.host,
      "--format",
      "png",
      "-o",
      "out-devparams",
    ]);
    expect(r.status).toBe(0);
    expect(device.paths()).toEqual([
      "GET /api/settings/processing",
      "GET /api/settings/palette",
      "GET /api/config",
      "GET /api/system-info",
    ]);
    for (const s of [
      "Device settings loaded successfully",
      "exposure=1.2, saturation=1.3, tone_mode=scurve",
      "scurve: strength=0.7, shadow=0.2, highlight=1.8, midpoint=0.45",
      "dither_algorithm=burkes",
      "Device display orientation: portrait",
      "Device display resolution: 200x120",
      "Device firmware version: 2.7.0",
      "Dither algorithm: burkes",
      "Color method: lab",
      "Scale mode: fit",
      "Background color: black",
    ]) {
      expect(r.stdout).toContain(s);
    }
    const out = await decode(tmp("out-devparams", "photo.png"));
    expect([out.width, out.height]).toEqual([200, 120]);
    const thumb = await decode(tmp("out-devparams", "photo.jpg"));
    expect(thumb.height).toBeGreaterThan(thumb.width); // portrait layout
  });

  test("logs contrast settings and falls back to landscape on a bad /api/config", async () => {
    device = await startFakeDevice(
      deviceRoutes({
        "GET /api/settings/processing": {
          exposure: 1,
          saturation: 1,
          toneMode: "contrast",
          contrast: 1.4,
        },
        "GET /api/config": "{not json",
      }),
    );
    const r = await cli([
      "photo.png",
      "--device-parameters",
      "--host",
      device.host,
      "-o",
      "out-devcontrast",
    ]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain("contrast=1.4");
    expect(r.stdout).toContain("dither_algorithm=floyd-steinberg");
    expect(r.stdout).toContain("Orientation: landscape (native)");
  });

  test("falls back to landscape when /api/config fails", async () => {
    device = await startFakeDevice(
      deviceRoutes({ "GET /api/config": { status: 500, body: "boom" } }),
    );
    const r = await cli([
      "photo.png",
      "--device-parameters",
      "--host",
      device.host,
      "-o",
      "out-devcfg500",
    ]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain("Orientation: landscape (native)");
    expect(r.stdout).not.toContain("Device display orientation");
  });

  test.each([
    [
      { "GET /api/settings/processing": { status: 500, body: "x" } },
      "HTTP 500: Failed to fetch settings from device",
    ],
    [
      { "GET /api/settings/processing": "{bad" },
      "Failed to parse device settings",
    ],
    [
      { "GET /api/settings/palette": { status: 404, body: "x" } },
      "HTTP 404: Failed to fetch palette from device",
    ],
    [{ "GET /api/settings/palette": "{bad" }, "Failed to parse device palette"],
  ])("exits 1 when the device answers %j", async (overrides, message) => {
    device = await startFakeDevice(deviceRoutes(overrides));
    const r = await cli([
      "photo.png",
      "--device-parameters",
      "--host",
      device.host,
    ]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain(message);
  });

  test("exits 1 when the device refuses the connection", async () => {
    const r = await cli([
      "photo.png",
      "--device-parameters",
      "--host",
      "127.0.0.1:1",
    ]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain("Failed to connect to device at 127.0.0.1:1");
  });
});

describe("--host system info", () => {
  let device;
  afterEach(async () => {
    if (device) await device.close();
    device = null;
  });

  test.each([
    [{ version: "2.7.0" }, "does not contain width/height"],
    ["{bad", "Failed to parse device system info"],
    [{ status: 503, body: "x" }, "HTTP 503: Failed to fetch system info"],
  ])("warns and keeps -d when system-info is %j", async (info, warning) => {
    device = await startFakeDevice({ "GET /api/system-info": info });
    const r = await cli([
      "photo.png",
      "--host",
      device.host,
      "-d",
      "60x40",
      "--format",
      "png",
      "-o",
      "out-sysinfo",
    ]);
    expect(r.status).toBe(0);
    expect(r.stderr).toContain(warning);
    expect(r.stderr).toContain("Using default resolution: 60x40");
    const out = await decode(tmp("out-sysinfo", "photo.png"));
    expect([out.width, out.height]).toEqual([60, 40]);
  });
});

describe("--upload and --direct against a fake device", () => {
  let device;
  afterEach(async () => {
    if (device) await device.close();
    device = null;
  });

  test("uploads an EPDGZ and its thumbnail under one hashed name, then cleans up", async () => {
    device = await startFakeDevice(deviceRoutes());
    const r = await cli(["photo.png", "--upload", "--host", device.host]);
    expect(r.status).toBe(0);
    const upload = device.requests.find((q) => q.url === "/api/upload");
    expect(upload.method).toBe("POST");
    const [img, thumb] = upload.parts;
    expect(img.name).toBe("image");
    expect(img.contentType).toBe("application/octet-stream");
    expect(img.filename).toMatch(/^[0-9a-f]{8}[0-9a-z]{4}\.epdgz$/);
    expect(gunzipSync(img.data).length).toBe((200 * 120) / 2);
    expect(thumb.name).toBe("thumbnail");
    expect(thumb.contentType).toBe("image/jpeg");
    expect(thumb.filename).toBe(img.filename.replace(".epdgz", ".jpg"));
    const t = await loadImage(thumb.data);
    expect([t.width, t.height]).toEqual([400, 240]);
    expect(r.stdout).toContain(
      "Upload successful: /sdcard/images/Default/x.epdgz",
    );
    expect(r.stdout).toContain("Temporary files cleaned up");
    // The temp dir it used is gone
    const used = /Using temporary directory: (\S+)/.exec(r.stdout)[1];
    expect(fs.existsSync(used)).toBe(false);
  });

  test.each([
    ["2.6.1", "png"], // epdgz needs newer than 2.6.1
    ["v2.6.2", "epdgz"],
    ["2.10.0", "epdgz"],
    ["dev-abc123", "png"],
    ["", "png"],
  ])("firmware %j gets %s", async (version, format) => {
    device = await startFakeDevice(
      deviceRoutes({
        "GET /api/system-info": { width: 40, height: 24, version },
      }),
    );
    const r = await cli(["photo.png", "--upload", "--host", device.host]);
    expect(r.status).toBe(0);
    const img = device.requests.find((q) => q.url === "/api/upload").parts[0];
    expect(img.filename.endsWith(`.${format}`)).toBe(true);
    expect(img.contentType).toBe(
      format === "png" ? "image/png" : "application/octet-stream",
    );
    if (format === "png") {
      expect(r.stdout).toContain("does not support epdgz, using PNG");
      const decoded = await loadImage(img.data);
      expect([decoded.width, decoded.height]).toEqual([40, 24]);
    }
  });

  test("an explicit --format is kept regardless of firmware", async () => {
    device = await startFakeDevice(
      deviceRoutes({
        "GET /api/system-info": { width: 40, height: 24, version: "2.0.0" },
      }),
    );
    const r = await cli([
      "photo.png",
      "--upload",
      "--host",
      device.host,
      "--format",
      "epdgz",
    ]);
    expect(r.status).toBe(0);
    const img = device.requests.find((q) => q.url === "/api/upload").parts[0];
    expect(img.filename.endsWith(".epdgz")).toBe(true);
  });

  test("refuses to upload a BMP", async () => {
    device = await startFakeDevice(deviceRoutes());
    const r = await cli([
      "photo.png",
      "--upload",
      "--host",
      device.host,
      "--format",
      "bmp",
    ]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain("does not support BMP format");
    expect(device.paths()).not.toContain("POST /api/upload");
  });

  test("retries a failed upload and succeeds on the next attempt", async () => {
    device = await startFakeDevice(
      deviceRoutes({
        "POST /api/upload": [
          { status: 500, body: "card busy" },
          { filepath: "/sdcard/images/ok.epdgz" },
        ],
      }),
    );
    const r = await cli(["photo.png", "--upload", "--host", device.host]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain(
      "Upload failed: HTTP 500: Upload failed - card busy",
    );
    expect(r.stdout).toContain("Retry attempt 2/3");
    const uploads = device.requests.filter((q) => q.url === "/api/upload");
    expect(uploads).toHaveLength(2);
    // The retry keeps the same device-side name
    expect(uploads[1].parts[0].filename).toBe(uploads[0].parts[0].filename);
  });

  test.each([
    [{ status: 500, body: "" }, "HTTP 500: Upload failed - Unknown error"],
    ["not json", "Failed to parse response"],
  ])("gives up after three attempts on %j", async (reply, message) => {
    device = await startFakeDevice(deviceRoutes({ "POST /api/upload": reply }));
    const r = await cli(["photo.png", "--upload", "--host", device.host]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain(`Upload failed: ${message}`);
    expect(device.requests.filter((q) => q.url === "/api/upload")).toHaveLength(
      3,
    );
  });

  // KNOWN BUG: uploadToDeviceOnce() attaches no "error" listener to the
  // form.submit() request (displayDirectlyOnce() does), so on a refused
  // connection the CLI sometimes dies on an unhandled 'error' event instead of
  // retrying and printing "Upload failed: ...". Both ways it exits 1 naming
  // ECONNREFUSED, which is all this asserts until the listener is added.
  test("exits 1 when the upload target refuses the connection", async () => {
    const r = await cli([
      "photo.png",
      "--upload",
      "--host",
      "127.0.0.1:1",
      "-d",
      "40x24",
    ]);
    expect(r.status).toBe(1);
    expect(r.stdout).toContain("Uploading to device: 127.0.0.1:1");
    expect(r.stderr).toContain("ECONNREFUSED");
  });

  test("removes its temp dir when processing fails mid-upload", async () => {
    device = await startFakeDevice(deviceRoutes());
    const r = await cli([
      "photo.png",
      "--upload",
      "--host",
      device.host,
      "--format",
      "tiff",
    ]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain("Error processing: Unsupported format: tiff");
    const used = /Using temporary directory: (\S+)/.exec(r.stdout)[1];
    expect(fs.existsSync(used)).toBe(false);
    expect(device.paths()).not.toContain("POST /api/upload");
  });

  test("uploads each album's images with the album name", async () => {
    makeAlbums(tmp("up-albums"), {
      "Summer 2026": { "a.png": fs.readFileSync(image) },
      Kids: {
        "b.png": fs.readFileSync(portrait),
        "c.png": fs.readFileSync(image),
      },
    });
    device = await startFakeDevice(
      deviceRoutes({
        // The second Kids upload fails every attempt
        "POST /api/upload": (req) =>
          req.url.includes("Kids") &&
          device.requests.filter((q) => q.url.includes("Kids")).length > 1
            ? { status: 507, body: "full" }
            : { filepath: "/x" },
      }),
    );
    const r = await cli(["up-albums", "--upload", "--host", device.host]);
    expect(r.status).toBe(0);
    const urls = device.requests
      .filter((q) => q.method === "POST")
      .map((q) => q.url);
    expect(urls).toContain("/api/upload?album=Summer%202026");
    expect(urls.filter((u) => u === "/api/upload?album=Kids")).toHaveLength(4);
    expect(r.stdout).toContain("Total images processed: 3");
    expect(r.stdout).toContain("Total images uploaded: 2");
    expect(r.stdout).toContain("Total errors: 1");
    expect(r.stderr).toContain("ERROR uploading");
  });

  test("--direct posts the image to /api/display-image", async () => {
    device = await startFakeDevice(deviceRoutes());
    const r = await cli(["photo.png", "--direct", "--host", device.host]);
    expect(r.status).toBe(0);
    expect(r.stdout).toContain("Image displayed successfully");
    const post = device.requests.find((q) => q.url === "/api/display-image");
    expect(post.parts.map((p) => p.name)).toEqual(["image", "thumbnail"]);
    expect(post.parts[0].filename).toBe("photo.epdgz");
    expect(post.parts[0].contentType).toBe("application/octet-stream");
    expect(post.parts[1].filename).toBe("photo.jpg");
  });

  test("--direct sends PNG to firmware without EPDGZ support", async () => {
    device = await startFakeDevice(
      deviceRoutes({
        "GET /api/system-info": { width: 40, height: 24, version: "2.5.0" },
      }),
    );
    const r = await cli(["photo.png", "--direct", "--host", device.host]);
    expect(r.status).toBe(0);
    const post = device.requests.find((q) => q.url === "/api/display-image");
    expect(post.parts[0].filename).toBe("photo.png");
    expect(post.parts[0].contentType).toBe("image/png");
  });

  test("--direct retries, then reports the last failure", async () => {
    device = await startFakeDevice(
      deviceRoutes({
        "POST /api/display-image": { status: 409, body: "busy" },
      }),
    );
    const r = await cli(["photo.png", "--direct", "--host", device.host]);
    expect(r.status).toBe(1);
    expect(r.stdout).toContain(
      "Display failed: Server returned status 409: busy",
    );
    expect(r.stdout).toContain("Retry attempt 3/3");
    expect(r.stderr).toContain(
      "Display failed: Server returned status 409: busy",
    );
    expect(
      device.requests.filter((q) => q.url === "/api/display-image"),
    ).toHaveLength(3);
  });

  test("--direct reports an unreachable device", async () => {
    const r = await cli(["photo.png", "--direct", "--host", "127.0.0.1:1"]);
    expect(r.status).toBe(1);
    expect(r.stderr).toContain("Could not fetch system info");
    expect(r.stderr).toMatch(
      /Display failed: Failed to connect to device at 127\.0\.0\.1:1: .*ECONNREFUSED/,
    );
  });
});

describe("--serve", () => {
  const freePort = () =>
    new Promise((resolve) => {
      const s = net.createServer();
      s.listen(0, "127.0.0.1", () => {
        const { port } = s.address();
        s.close(() => resolve(port));
      });
    });

  async function waitFor(url, timeoutMs = 20000) {
    const deadline = Date.now() + timeoutMs;
    for (;;) {
      try {
        return await fetch(url);
      } catch (e) {
        if (Date.now() > deadline) throw e;
        await new Promise((r) => setImmediate(r));
      }
    }
  }

  test("serves the album directory with the resolved settings", async () => {
    makeAlbums(tmp("serve-albums"), { A: { "a.png": fs.readFileSync(image) } });
    const port = await freePort();
    // A signal kill skips V8's coverage flush; exit cleanly on SIGTERM
    // instead so the coverage run measures the --serve path too.
    const child = spawn(
      process.execPath,
      [
        "--import",
        "data:text/javascript,process.on('SIGTERM',()=>process.exit(0))",
        CLI,
        "serve-albums",
        "--serve",
        "--serve-port",
        String(port),
        "--serve-format",
        "png",
        "-d",
        "60x40",
      ],
      { cwd: tmpDir },
    );
    let stdout = "";
    child.stdout.on("data", (d) => (stdout += d));
    try {
      const status = await (
        await waitFor(`http://127.0.0.1:${port}/status`)
      ).json();
      expect(status).toEqual({ totalImages: 1, albums: 1, serveFormat: "png" });
      const res = await fetch(`http://127.0.0.1:${port}/image`);
      expect(res.headers.get("content-type")).toBe("image/png");
      const img = await loadImage(Buffer.from(await res.arrayBuffer()));
      // -d reaches the server as its default panel size
      expect([img.width, img.height]).toEqual([60, 40]);
      expect(stdout).toContain(
        `Image server running on http://localhost:${port}`,
      );
    } finally {
      const exited = new Promise((r) => child.on("exit", r));
      child.kill("SIGTERM");
      await exited;
    }
  });
});
