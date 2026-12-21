import { readFileSync } from "node:fs";
import { createServer } from "node:http";
import { gunzipSync, gzipSync } from "node:zlib";
import {
  expect,
  FRAME_URL,
  isDevice,
  openApp,
  pinAtRisk,
  selectOption,
  test,
} from "./support/fixtures.js";
import { waitForFrame } from "./support/serial.mjs";
import { localAddressFacing, startServer } from "./support/tls.mjs";

// Checks only a real frame can answer: the firmware's own storage, decoder
// and panel. Everything here cleans up after itself.
test.describe("on the real frame @device", () => {
  const album = `e2e-${Date.now().toString(36)}`;

  test.afterAll(async ({ request }) => {
    // the album and whatever the test put in it
    await request.delete(`/api/albums?name=${encodeURIComponent(album)}`);
  });

  test("an uploaded photo is stored, listed with its thumbnail and shown", async ({
    page,
    frame,
  }) => {
    const info = await frame.get("/api/system-info");
    test.skip(
      !info.sdcard_inserted && !info.has_flash_storage,
      "the frame has no storage to upload to"
    );
    // The upload's own album, so nothing of the owner's is touched
    expect((await page.request.post("/api/albums", { data: { name: album } })).ok()).toBe(true);

    await openApp(page);
    await page
      .locator('input[type="file"][accept="image/*"]')
      .first()
      .setInputFiles(new URL("./fixtures/photo.jpg", import.meta.url).pathname);
    await expect(page.getByText("Processed →")).toBeVisible();
    await selectOption(page, "Album", album);
    const uploaded = page.waitForResponse((r) => r.url().includes("/api/upload"));
    await page.getByRole("button", { name: "Upload", exact: true }).click();
    const res = await uploaded;
    expect(res.status()).toBe(200);
    expect((await res.json()).filepath).toMatch(new RegExp(`/${album}/[0-9a-z]{12}\\.epdgz$`));

    const [image] = await frame.get(`/api/images?album=${encodeURIComponent(album)}`);
    expect(image.thumbnail).toBe(image.filename.replace(/\.epdgz$/, ".jpg"));

    // The stored file is the panel's full frame, 4 bits a pixel
    const stored = await page.request.get(
      `/api/image?filepath=${encodeURIComponent(`${album}/${image.filename}`)}`
    );
    // Firmware up to v2.21 stores each upload with the CRLF that precedes the
    // multipart boundary still on the end; gunzip refuses trailing bytes
    let body = await stored.body();
    if (body.length >= 2 && body[body.length - 2] === 0x0d && body[body.length - 1] === 0x0a) {
      body = body.subarray(0, body.length - 2);
    }
    expect(gunzipSync(body).length).toBe((info.width * info.height) / 2);
    const thumb = await page.request.get(
      `/api/image?filepath=${encodeURIComponent(`${album}/${image.thumbnail}`)}`
    );
    expect(thumb.headers()["content-type"]).toBe("image/jpeg");

    // and the panel shows it
    const shown = await page.request.post("/api/display", {
      data: { filepath: `${album}/${image.filename}` },
      timeout: 60_000,
    });
    expect(shown.status()).toBe(200);
    expect((await shown.json()).status).toBe("success");
  });
});

function fixture(name) {
  return readFileSync(new URL(`./fixtures/${name}`, import.meta.url));
}

// A 24-bit bottom-up BMP, the kind the frame reads: a gradient
function bmp24(width, height) {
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
function bmpThatUploads(width, height) {
  while (54 + Math.ceil((width * 3) / 4) * 4 * height > 5 * 1024 * 1024) {
    width = Math.floor(width / 2);
    height = Math.floor(height / 2);
  }
  return bmp24(width, height);
}

// What the tests change, put back afterwards
// rotate_schedules holds each schedule's own source settings (#180); the
// older keys would set every schedule to the first one's
const SETTINGS = [
  "auto_rotate",
  "rotation_mode",
  "image_url",
  "ha_url",
  "save_downloaded_images",
  "rotate_schedules",
];
let original;
let fakeHa;
let heartbeat;
let keepAlive;

// The frame tells Home Assistant about every picture: a fake on this machine
// hears it instead of the owner's. Downloads aren't saved into an album, and
// no scheduled rotation replaces a picture under test.
test.beforeAll(async ({ request, playwright }) => {
  if (!isDevice) {
    return;
  }
  // Auto-sleep would take the frame away between tests. Its own request
  // context: the one beforeAll gets is gone when it returns.
  heartbeat = await playwright.request.newContext({ baseURL: FRAME_URL });
  keepAlive = setInterval(() => heartbeat.post("/api/keep_alive").catch(() => {}), 20_000);
  original = {
    config: await (await request.get("/api/config")).json(),
    // a frame with no storage has none (404)
    albums: await request.get("/api/albums").then((res) => (res.ok() ? res.json() : [])),
  };
  const ip = await localAddressFacing(new URL(FRAME_URL).hostname);
  fakeHa = await startServer({ image: fixture("photo.jpg") });
  const isolate = await request.patch("/api/config", {
    data: {
      ha_url: `http://${ip}:${fakeHa.port}`,
      save_downloaded_images: false,
      auto_rotate: false,
    },
  });
  expect(isolate.ok(), await isolate.text()).toBe(true);
});

test.afterAll(async ({ request }) => {
  if (!original) {
    return;
  }
  const back = (keys) => Object.fromEntries(keys.map((key) => [key, original.config[key]]));
  // What the frame runs now decides the form (the firmware install may have
  // changed it). Older firmware takes the older keys. A frame the run moved
  // onto rotate_schedules has one schedule from them, which they restore
  // exactly; with more they'd set every schedule, so those stay as they are.
  const now = await (await request.get("/api/config")).json();
  const older = SETTINGS.filter((k) => !["ha_url", "auto_rotate", "rotate_schedules"].includes(k));
  const keys = !("rotate_schedules" in now)
    ? ["auto_rotate", ...older]
    : "rotate_schedules" in original.config
      ? ["auto_rotate", "rotate_schedules"]
      : now.rotate_schedules.length === 1
        ? ["auto_rotate", ...older]
        : ["auto_rotate"];
  await request.patch("/api/config", { data: back(keys) });
  for (const album of original.albums) {
    await request.put(`/api/albums/enabled?name=${encodeURIComponent(album.name)}`, {
      data: { enabled: album.enabled },
    });
  }
  // Once, however the tests ended: one of the owner's pictures back, with
  // the fake still the one told
  await request.post("/api/rotate", { timeout: 120_000 }).catch(() => {});
  await request.patch("/api/config", { data: back(["ha_url"]) });
  await fakeHa?.close();
  clearInterval(keepAlive);
  await heartbeat?.dispose();
});

// A redraw takes the panel driver's whole path:
// a failed refresh would answer an error (DISPLAY_ERR_PANEL)
test.describe("the panel on the real frame @device", () => {
  // Every format /api/display-image takes. The originals of a JPEG, PNG or
  // BMP are served back; an EPDGZ is the panel's own data, never served.
  const FORMATS = [
    { kind: "JPEG", type: "image/jpeg", served: true, file: () => fixture("photo.jpg") },
    { kind: "PNG", type: "image/png", served: true, file: () => fixture("photo.png") },
    {
      kind: "BMP",
      type: "image/bmp",
      served: true,
      file: (info) => bmpThatUploads(info.width, info.height),
    },
    {
      kind: "EPDGZ",
      type: "application/octet-stream",
      served: false,
      // white, 4 bits a pixel
      file: (info) => gzipSync(Buffer.alloc((info.width * info.height) / 2, 0x11)),
    },
  ];

  test("the calibration pattern is shown", async ({ page }) => {
    const res = await page.request.post("/api/calibration/display", { timeout: 120_000 });
    expect(res.status()).toBe(200);
    expect((await res.json()).status).toBe("success");
  });

  for (const format of FORMATS) {
    test(`a ${format.kind} pushed to the panel is shown`, async ({ page, frame }) => {
      const info = await frame.get("/api/system-info");
      const body = format.file(info);
      const res = await page.request.post("/api/display-image", {
        headers: { "Content-Type": format.type },
        data: body,
        timeout: 120_000,
      });
      expect(res.status()).toBe(200);
      expect((await res.json()).status).toBe("success");

      // MemFS keeps nothing full-size
      if (info.sdcard_inserted || info.has_flash_storage) {
        const served = await page.request.get("/api/current_image");
        if (format.served) {
          expect(served.status()).toBe(200);
          expect(Buffer.compare(await served.body(), body)).toBe(0);
        } else {
          expect(served.status()).toBe(404);
        }
      }
    });
  }
});

// Auto-rotate's two sources, each through the panel
test.describe("rotation on the real frame @device", () => {
  test("from storage, the enabled album's picture is shown", async ({ page, frame }) => {
    const info = await frame.get("/api/system-info");
    test.skip(!info.sdcard_inserted && !info.has_flash_storage, "the frame has no storage");
    const album = `e2e-rot-${Date.now().toString(36)}`;
    const thumb = fixture("thumb.jpg");
    try {
      expect((await page.request.post("/api/albums", { data: { name: album } })).ok()).toBe(true);
      const uploaded = await page.request.post(`/api/upload?album=${encodeURIComponent(album)}`, {
        multipart: {
          image: {
            name: "e2e-rotation.epdgz",
            mimeType: "application/octet-stream",
            buffer: gzipSync(Buffer.alloc((info.width * info.height) / 2, 0x11)),
          },
          thumbnail: { name: "e2e-rotation.jpg", mimeType: "image/jpeg", buffer: thumb },
        },
        timeout: 60_000,
      });
      expect(uploaded.status()).toBe(200);
      // Only this album, so the rotation can only pick its picture
      for (const other of original.albums) {
        await page.request.put(`/api/albums/enabled?name=${encodeURIComponent(other.name)}`, {
          data: { enabled: false },
        });
      }
      await page.request.put(`/api/albums/enabled?name=${encodeURIComponent(album)}`, {
        data: { enabled: true },
      });
      await frame.patchConfig({ rotation_mode: "storage" });

      const res = await page.request.post("/api/rotate", { timeout: 120_000 });
      expect((await res.json()).status).toBe("success");
      // Storage rotation answers success whatever happened: the current image
      // says whether it drew the album's picture
      const current = await page.request.get("/api/current_image");
      expect(current.status()).toBe(200);
      expect(Buffer.compare(await current.body(), thumb)).toBe(0);
    } finally {
      await page.request.delete(`/api/albums?name=${encodeURIComponent(album)}`);
    }
  });

  // process-cli's image server, on this machine, in each format it serves
  for (const format of ["jpg", "png", "bmp", "epdgz"]) {
    test(`from a URL serving ${format}, the fetched picture is shown`, async ({ frame }) => {
      // A 5.6 MB BMP takes over two minutes to save to internal flash
      test.setTimeout(360_000);
      test.skip(
        pinAtRisk(original.config),
        "the frame has an HTTPS source or a pin: its certificate couldn't be put back"
      );
      // Loaded here: process-cli's dependencies are only needed on this run
      const { createImageServer } = await import("../../process-cli/server.js");
      const server = await createImageServer(
        new URL("../../process-cli/test/test-albums", import.meta.url).pathname,
        0,
        format,
        null,
        {},
        { silent: true }
      );
      let fetched = 0;
      server.on("request", () => fetched++);
      try {
        const host = await localAddressFacing(new URL(FRAME_URL).hostname);
        await frame.patchConfig({
          rotation_mode: "url",
          image_url: `http://${host}:${server.address().port}/image`,
        });
        const res = await frame.request.post("/api/rotate", { timeout: 300_000 });
        // A failed fetch or panel answers 502 with the reason
        expect(await res.json()).toMatchObject({ status: "success" });
        expect(fetched).toBeGreaterThan(0);
      } finally {
        await new Promise((resolve) => server.close(resolve));
      }
    });
  }
});

// The chime a server asks for with X-Photoframe-Chime. The frame's debug log
// tells what it did, so no microphone is needed: a new picture with the header
// chimes once the panel has refreshed; the 304 for that picture doesn't, even
// with the header. A board without a speaker only logs the ask.
const AUDIO_BOARDS = ["waveshare_photopainter_73"];

test.describe("the chime on the real frame @device", () => {
  test("a new picture asking for it chimes, its 304 doesn't", async ({ frame }) => {
    test.setTimeout(300_000);
    test.skip(
      pinAtRisk(original.config),
      "the frame has an HTTPS source or a pin: its certificate couldn't be put back"
    );
    const info = await frame.get("/api/system-info");
    test.skip(!info.sdcard_inserted && !info.has_flash_storage, "no storage for the debug log");
    const jpeg = fixture("photo.jpg");
    const etag = `"e2e-chime-${Date.now().toString(36)}"`;
    const answered = [];
    const server = createServer((req, res) => {
      const headers = { ETag: etag, "X-Photoframe-Chime": "1" };
      if (req.headers["if-none-match"] === etag) {
        answered.push(304);
        res.writeHead(304, headers).end();
        return;
      }
      answered.push(200);
      res.writeHead(200, { ...headers, "Content-Type": "image/jpeg" }).end(jpeg);
    });
    await new Promise((resolve) => server.listen(0, resolve));
    const before = await frame.config();
    // The log reaches storage in batches, at least every 5 s (FSYNC_TICK_INTERVAL)
    const SYNC_MS = 6_000;
    const logOnceItHas = async (line) => {
      let log = "";
      await expect
        .poll(async () => (log = await (await frame.request.get("/api/debug/log")).text()), {
          timeout: 30_000,
        })
        .toContain(line);
      return log;
    };
    const rotate = async () => {
      await frame.request.delete("/api/debug/log");
      const res = await frame.request.post("/api/rotate", { timeout: 240_000 });
      expect(await res.json()).toMatchObject({ status: "success" });
    };
    try {
      const host = await localAddressFacing(new URL(FRAME_URL).hostname);
      await frame.patchConfig({
        rotation_mode: "url",
        image_url: `http://${host}:${server.address().port}/chime.jpg`,
        debug_log_enabled: true,
        chime_volume: 20,
      });

      // The chime follows the refresh; the rotation answers once it has played
      await rotate();
      const speaker = AUDIO_BOARDS.includes(info.board_name);
      const first = await logOnceItHas(
        speaker ? "audio_chime: Playing" : "Server asks for the chime after this picture"
      );
      expect(first).toContain("Server asks for the chime after this picture");

      // A chime here would be logged right after this line: one more sync
      // would bring it in
      await rotate();
      await logOnceItHas("Image unchanged on server, skipping display refresh");
      await new Promise((resolve) => setTimeout(resolve, SYNC_MS));
      const second = await (await frame.request.get("/api/debug/log")).text();
      expect(second).toContain("Server asks for the chime after this picture");
      expect(second).not.toContain("audio_chime: Playing");
      expect(answered).toEqual([200, 304]);
    } finally {
      await frame.patchConfig({
        debug_log_enabled: before.debug_log_enabled,
        chime_volume: before.chime_volume,
      });
      await new Promise((resolve) => server.close(resolve));
    }
  });
});

// A frame whose storage can't hold the next picture beside the one it shows
// (a 13.3" board's internal flash and two full-panel BMPs) says so, promptly
// and without touching the panel, instead of grinding on a full filesystem
test.describe("storage on the real frame @device", () => {
  test("a URL picture the storage can't hold is refused", async ({ frame }) => {
    test.setTimeout(420_000);
    test.skip(
      pinAtRisk(original.config),
      "the frame has an HTTPS source or a pin: its certificate couldn't be put back"
    );
    const info = await frame.get("/api/system-info");
    const image = bmp24(info.width, info.height);
    test.skip(
      !info.has_flash_storage || info.storage_total > 2 * image.length + 1024 * 1024,
      "the frame's storage holds two of these"
    );
    const host = await localAddressFacing(new URL(FRAME_URL).hostname);
    const showFrom = async (server) => {
      await frame.patchConfig({
        rotation_mode: "url",
        image_url: `http://${host}:${server.port}/image`,
      });
      return frame.request.post("/api/rotate", { timeout: 300_000 });
    };
    // A small picture first: one large one may already be the current picture
    const small = await startServer({ image: fixture("photo.jpg") });
    try {
      expect(await (await showFrom(small)).json()).toMatchObject({ status: "success" });
    } finally {
      await small.close();
    }

    const server = await startServer({ image });
    try {
      // The first fits, and stays as the current picture
      const first = await showFrom(server);
      expect(await first.json()).toMatchObject({ status: "success" });

      const started = Date.now();
      const second = await showFrom(server);
      expect(second.status()).toBe(502);
      expect((await second.json()).message).toContain("too large for storage");
      expect(Date.now() - started).toBeLessThan(60_000);
    } finally {
      await server.close();
    }
  });
});

// FIRMWARE_BIN: a firmware file for the frame's board, such as a release's
// esp32-photoframe-<board>.bin; FIRMWARE_VERSION, the version it reports
test.describe("firmware on the real frame @device @destructive", () => {
  test("installs a firmware file and restarts into it", async ({ page }) => {
    const bin = process.env.FIRMWARE_BIN;
    test.skip(!bin, "set FIRMWARE_BIN to a firmware file for this frame's board");
    test.setTimeout(360_000);
    // The crash record survives an install; only a new one counts
    const crashBefore = (await (await fetch(`${FRAME_URL}/api/system-info`)).json()).last_crash;
    const res = await page.request.post("/api/ota/upload", {
      headers: { "Content-Type": "application/octet-stream" },
      data: readFileSync(bin),
      timeout: 240_000,
    });
    expect((await res.json()).message).toBe("Firmware installed, restarting");

    // Gone for the restart, then back on the new firmware
    await new Promise((resolve) => setTimeout(resolve, 5_000));
    await waitForFrame(FRAME_URL, 180_000);
    const info = await (await fetch(`${FRAME_URL}/api/system-info`)).json();
    if (process.env.FIRMWARE_VERSION) {
      expect(info.version).toBe(process.env.FIRMWARE_VERSION);
    }
    expect(info.last_crash).toEqual(crashBefore);
  });
});

test.describe("routing", () => {
  test("answers an unknown route with 404 and a wrong method with 405", async ({ request }) => {
    expect((await request.get("/api/does-not-exist")).status()).toBe(404);
    expect((await request.delete("/api/system-info")).status()).toBe(405);
  });
});
