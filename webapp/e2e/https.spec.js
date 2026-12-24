import { readFileSync } from "node:fs";
import { expect, FRAME_URL, pinAtRisk, test } from "./support/fixtures.js";
import { bmpThatUploads } from "./support/bmp.mjs";
import { startDns, TEST_DOMAIN } from "./support/dns.mjs";
import {
  bootUpdateCheckDone,
  FRAME_SERIAL,
  frameAnswers,
  isNativeUsb,
  resetFrame,
  waitForFrame,
} from "./support/serial.mjs";
import { CertFactory, localAddressFacing, startServer } from "./support/tls.mjs";

// The frame fetching over HTTPS from servers on this machine: self-signed and
// private-CA certificates for the image URL (pinned when the URL is saved),
// and Home Assistant on the LAN (trusted like the rest of it). Each test
// carries on from the one before. Home Assistant is the fake on this machine
// from the start, since every rotation notifies it, and downloaded pictures
// aren't saved to the frame's albums; the settings the suite changes go back
// at the end, and the frame fetches its own picture again so the panel isn't
// left on the test's. The last test puts the frame to sleep, so it runs only
// with FRAME_SERIAL, the port that resets the frame awake again.
test.describe("HTTPS from the real frame @device", () => {
  test.describe.configure({ mode: "serial" });
  // Every rotation repaints the panel
  test.setTimeout(180_000);

  const image = readFileSync(new URL("./fixtures/photo.jpg", import.meta.url));
  const pictures = {
    "/photo.png": {
      type: "image/png",
      body: readFileSync(new URL("./fixtures/photo.png", import.meta.url)),
    },
  };
  let certs;
  let server;
  let original;
  let keepAlive;
  let heartbeat;
  // What the suite changes, and puts back
  // rotate_schedules holds each schedule's own source settings (#180)
  const SETTINGS = [
    "image_url",
    "ha_url",
    "rotation_mode",
    "save_downloaded_images",
    "rotate_schedules",
  ];

  async function rotate(request) {
    const res = await request.post("/api/rotate", { timeout: 150_000 });
    return { status: res.status(), body: await res.json() };
  }

  test.beforeAll(async ({ request, playwright }) => {
    const res = await request.get("/api/config");
    original = await res.json();
    test.skip(
      pinAtRisk(original),
      "the frame has an HTTPS source or a pin: its certificate couldn't be put back"
    );
    // Auto-sleep would take the frame away between tests. Its own request
    // context: the one beforeAll gets is gone when it returns.
    heartbeat = await playwright.request.newContext({ baseURL: FRAME_URL });
    keepAlive = setInterval(() => heartbeat.post("/api/keep_alive").catch(() => {}), 20_000);

    const ip = await localAddressFacing(new URL(FRAME_URL).hostname);
    certs = new CertFactory(ip);
    server = await startServer({ image, tls: certs.selfSigned(), pictures });
    server.url = (path) => `https://${ip}:${server.port}${path}`;
    server.ip = ip;

    // No Home Assistant LAN check needs a pin: the fake is trusted as it is
    const isolate = await request.patch("/api/config", {
      data: { ha_url: `https://${ip}:${server.port}`, save_downloaded_images: false },
    });
    expect(isolate.ok(), await isolate.text()).toBe(true);
  });

  test.afterAll(async ({ request }) => {
    clearInterval(keepAlive);
    await heartbeat?.dispose();
    if (original && !original.image_url.startsWith("https://")) {
      await request.patch("/api/config", {
        data: Object.fromEntries(SETTINGS.map((key) => [key, original[key]])),
      });
      // Back to one of the owner's pictures; a frame with nothing to rotate
      // to keeps the test's
      await request.post("/api/rotate", { timeout: 150_000 }).catch(() => {});
    }
    await server?.close();
    certs?.dispose();
  });

  test("a self-signed server is pinned when its URL is saved, and serves the rotation", async ({
    request,
    frame,
  }) => {
    // No custom header: one named Accept would replace the frame's
    await frame.patchConfig({
      rotation_mode: "url",
      image_url: server.url("/self-signed"),
      http_header_key: "",
      http_header_value: "",
    });
    expect((await frame.config()).ca_cert_set).toBe(true);

    const { status, body } = await rotate(request);
    expect(status, JSON.stringify(body)).toBe(200);
    const fetched = server.requests.find((r) => r.method === "GET" && r.path === "/self-signed");
    expect(fetched, "the frame's image request").toBeTruthy();
    // what to dither for: it follows the panel the owner picked
    const info = await frame.get("/api/system-info");
    expect(fetched.headers["x-display-type"]).toBe(info.display_type);
    // the formats it takes, the same it reports for pushes
    expect(fetched.headers.accept).toBe(info.image_accept);
    expect(fetched.headers.accept).toMatch(/^application\/x-epdgz,/);
  });

  test("a schedule's own Accept header replaces the frame's", async ({ request, frame }) => {
    await frame.patchConfig({ http_header_key: "Accept", http_header_value: "image/png" });
    const sent = server.requests.length;
    const { status, body } = await rotate(request);
    expect(status, JSON.stringify(body)).toBe(200);
    const fetched = server.requests.slice(sent).find((r) => r.method === "GET");
    expect(fetched.headers.accept).toBe("image/png");
    await frame.patchConfig({ http_header_key: "", http_header_value: "" });
  });

  // With Tailscale on, this also needs a second TLS connection's memory
  for (const format of ["png", "bmp"]) {
    test(`a ${format.toUpperCase()} is fetched and shown`, async ({ request, frame }) => {
      const info = await frame.get("/api/system-info");
      pictures["/photo.bmp"] = { type: "image/bmp", body: bmpThatUploads(info.width, info.height) };
      await frame.patchConfig({ rotation_mode: "url", image_url: server.url(`/photo.${format}`) });
      const { status, body } = await rotate(request);
      expect(status, JSON.stringify(body)).toBe(200);
      expect(server.requests.some((r) => r.path === `/photo.${format}`)).toBe(true);
      // MemFS keeps nothing full-size
      if (info.sdcard_inserted || info.has_flash_storage) {
        const shown = await request.get("/api/current_image");
        expect(Buffer.compare(await shown.body(), pictures[`/photo.${format}`].body)).toBe(0);
      }
      // The tests after this one carry on from the first
      await frame.patchConfig({ image_url: server.url("/self-signed") });
    });
  }

  test("a new certificate is refused until it is trusted", async ({ request, frame }) => {
    server.use(certs.selfSigned());

    const refused = await rotate(request);
    expect(refused.status).toBe(502);
    expect(refused.body.message).toContain("Server certificate not trusted");
    // Trust is only ever given from the owner's request
    expect((await frame.config()).ca_cert_set).toBe(true);

    const trust = await request.post("/api/trust-certificate");
    expect(trust.status(), await trust.text()).toBe(200);
    const { status, body } = await rotate(request);
    expect(status, JSON.stringify(body)).toBe(200);
  });

  test("a private CA is pinned, so a renewed certificate from it still works", async ({
    request,
  }) => {
    server.use(certs.withChain(certs.caSigned()));
    const trust = await request.post("/api/trust-certificate");
    expect(trust.status(), await trust.text()).toBe(200);
    let rotated = await rotate(request);
    expect(rotated.status, JSON.stringify(rotated.body)).toBe(200);

    server.use(certs.withChain(certs.caSigned()));
    rotated = await rotate(request);
    expect(rotated.status, JSON.stringify(rotated.body)).toBe(200);
  });

  test("a CA-issued certificate sent without its CA can't be pinned", async ({
    request,
    frame,
  }) => {
    const bare = await startServer({ image, tls: certs.caSigned() });
    try {
      const url = `https://${server.ip}:${bare.port}/bare`;
      const res = await request.patch("/api/config", { data: { image_url: url } });
      expect(res.status()).toBe(400);
      expect((await res.json()).message).toContain("pinning needs the issuing CA in the chain");
      // the URL before stays, with its pin
      const config = await frame.config();
      expect(config.image_url).toBe(server.url("/self-signed"));
      expect(config.ca_cert_set).toBe(true);
    } finally {
      await bare.close();
    }
  });

  test("Home Assistant on the LAN over HTTPS hears about the rotation", async ({
    request,
    frame,
  }) => {
    // Home Assistant is the fake since beforeAll; with a certificate nothing
    // pinned, as a LAN address is trusted as it is
    server.use(certs.selfSigned());
    const plain = await startServer({ image });
    try {
      await frame.patchConfig({ image_url: `http://${server.ip}:${plain.port}/plain` });
      // Plain HTTP needs no pin: the old one goes
      expect((await frame.config()).ca_cert_set).toBe(false);

      const before = server.requests.length;
      const { status, body } = await rotate(request);
      expect(status, JSON.stringify(body)).toBe(200);
      expect(plain.requests.map((r) => `${r.method} ${r.path}`)).toContain("GET /plain");
      const notify = server.requests
        .slice(before)
        .find((r) => r.method === "POST" && r.path === "/api/esp32_photoframe/notify");
      expect(notify, "the frame's notification to Home Assistant").toBeTruthy();
      expect(JSON.parse(notify.body).state).toBe("update");
    } finally {
      await plain.close();
    }
  });

  // #179: the CA bundle check for a public Home Assistant overflowed the
  // sleep task's stack. The name resolves through a DNS server here.
  test("Home Assistant on a public name over HTTPS doesn't crash the frame going to sleep", async ({
    request,
    frame,
  }) => {
    test.skip(!FRAME_SERIAL, "needs FRAME_SERIAL: only a reset wakes the frame again");
    // Four cold boots, a sleep and the last boot's update check
    test.setTimeout(480_000);
    const name = `ha.${TEST_DOMAIN}`;
    let dns;
    try {
      dns = await startDns(server.ip);
    } catch (err) {
      test.skip(true, `can't serve DNS on port 53 here: ${err.message}`);
    }
    const ha = await startServer({ image, tls: certs.publicLookalike(name) });
    const before = await frame.config();
    // The owner's crash record stays: a crash here would replace it
    const crashBefore = (await frame.get("/api/system-info")).last_crash;
    let changed = false;
    try {
      // A reset's update check mustn't install anything
      await frame.patchConfig({ auto_update: false });
      // A reset through the chip's own USB can't wake it
      const report = resetFrame();
      await waitForFrame(FRAME_URL);
      test.skip(
        isNativeUsb(report),
        "FRAME_SERIAL is the chip's own USB, off in deep sleep: use a USB-to-UART bridge"
      );

      // No scheduled wake: it would bring the frame back up as a crash does
      changed = true;
      await frame.patchConfig({
        dns_server: server.ip,
        ha_url: `https://${name}:${ha.port}`,
        auto_rotate: false,
      });
      // The DNS server applies from the next connection
      resetFrame();
      await waitForFrame(FRAME_URL);
      expect((await frame.get("/api/system-info")).last_crash).toEqual(crashBefore);
      // The boot's "online" notice is refused the same way: let it pass first
      await expect.poll(() => ha.tlsErrors.length, { timeout: 30_000 }).toBeGreaterThan(0);

      const refusedBefore = ha.tlsErrors.length;
      const sleep = await request.post("/api/sleep");
      expect(sleep.ok(), await sleep.text()).toBe(true);
      // The frame got through the notify (and refused the certificate)
      await expect
        .poll(() => ha.tlsErrors.length, { timeout: 30_000 })
        .toBeGreaterThan(refusedBefore);
      expect(dns.queries).toContain(name);
      // and then slept rather than crashing back up
      await new Promise((resolve) => setTimeout(resolve, 15_000));
      expect(await frameAnswers(FRAME_URL), "a crash restarts the frame; sleep doesn't").toBe(
        false
      );

      resetFrame();
      await waitForFrame(FRAME_URL);
      expect((await frame.get("/api/system-info")).last_crash).toEqual(crashBefore);
    } finally {
      if (!(await frameAnswers(FRAME_URL))) {
        resetFrame();
        await waitForFrame(FRAME_URL);
      }
      if (changed) {
        // The reset drops this machine's DNS server
        await frame.patchConfig({
          dns_server: before.dns_server,
          ha_url: `https://${server.ip}:${server.port}`,
          auto_rotate: before.auto_rotate,
        });
        resetFrame();
        await waitForFrame(FRAME_URL);
      }
      // Restore auto_update only once the last boot's check is done
      const checked = await bootUpdateCheckDone(request);
      await ha.close();
      await dns.close();
      if (!checked && before.auto_update) {
        throw new Error("the frame's update check didn't finish: auto_update is left off");
      }
      await frame.patchConfig({ auto_update: before.auto_update });
    }
  });
});
