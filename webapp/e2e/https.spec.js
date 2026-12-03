import { readFileSync } from "node:fs";
import { expect, FRAME_URL, test } from "./support/fixtures.js";
import { CertFactory, localAddressFacing, startServer } from "./support/tls.mjs";

// The frame fetching over HTTPS from servers on this machine: self-signed and
// private-CA certificates for the image URL (pinned when the URL is saved),
// and Home Assistant on the LAN (trusted like the rest of it). Each test
// carries on from the one before. Home Assistant is the fake on this machine
// from the start, since every rotation notifies it, and downloaded pictures
// aren't saved to the frame's albums; the settings the suite changes go back
// at the end, and the frame fetches its own picture again so the panel isn't
// left on the test's.
test.describe("HTTPS from the real frame @device", () => {
  test.describe.configure({ mode: "serial" });
  // Every rotation repaints the panel
  test.setTimeout(180_000);

  const image = readFileSync(new URL("./fixtures/photo.jpg", import.meta.url));
  let certs;
  let server;
  let original;
  let keepAlive;
  let heartbeat;
  // What the suite changes, and puts back
  const SETTINGS = ["image_url", "ha_url", "rotation_mode", "save_downloaded_images"];

  async function rotate(request) {
    const res = await request.post("/api/rotate", { timeout: 150_000 });
    return { status: res.status(), body: await res.json() };
  }

  test.beforeAll(async ({ request, playwright }) => {
    const res = await request.get("/api/config");
    original = await res.json();
    test.skip(
      original.image_url.startsWith("https://"),
      "the frame's own image URL is HTTPS: its pinned certificate couldn't be put back"
    );
    // Auto-sleep would take the frame away between tests. Its own request
    // context: the one beforeAll gets is gone when it returns.
    heartbeat = await playwright.request.newContext({ baseURL: FRAME_URL });
    keepAlive = setInterval(() => heartbeat.post("/api/keep_alive").catch(() => {}), 20_000);

    const ip = await localAddressFacing(new URL(FRAME_URL).hostname);
    certs = new CertFactory(ip);
    server = await startServer({ image, tls: certs.selfSigned() });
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
    await frame.patchConfig({ rotation_mode: "url", image_url: server.url("/self-signed") });
    expect((await frame.config()).ca_cert_set).toBe(true);

    const { status, body } = await rotate(request);
    expect(status, JSON.stringify(body)).toBe(200);
    expect(server.requests.map((r) => `${r.method} ${r.path}`)).toContain("GET /self-signed");
  });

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
});
