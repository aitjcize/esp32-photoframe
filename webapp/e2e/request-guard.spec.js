import { request as playwrightRequest } from "@playwright/test";
import { FRAME_URL, expect, isDevice, test } from "./support/fixtures.js";

// What the frame refuses before any handler runs (docs/API.md, "Requests
// from web pages"). Sent straight to the frame, not through the dev server.
test.describe("request guard", () => {
  let frame;
  test.beforeAll(async () => {
    frame = await playwrightRequest.newContext({ baseURL: FRAME_URL });
  });
  test.afterAll(async () => {
    await frame.dispose();
  });

  test("refuses a Host name a web page could own (DNS rebinding)", async () => {
    const res = await frame.get("/api/system-info", {
      headers: { Host: "photos.attacker.example" },
    });
    expect(res.status()).toBe(403);
    expect(res.headers()["content-type"]).toContain("application/json");
    expect((await res.json()).error).toMatch(/IP address or local name/);
  });

  const allowedHosts = ["photoframe", "photoframe.local", "photoframe.lan", "photoframe.home.arpa"];
  for (const host of allowedHosts) {
    test(`answers a request addressed to ${host}`, async () => {
      const res = await frame.get("/api/system-info", { headers: { Host: host } });
      expect(res.status()).not.toBe(403);
    });
  }

  test("refuses a write from another site", async () => {
    const res = await frame.post("/api/keep_alive", {
      headers: { Origin: "http://evil.example" },
    });
    expect(res.status()).toBe(403);
    expect(await res.json()).toEqual({ error: "requests from other sites are not allowed" });
  });

  test("refuses a write from a sandboxed page (Origin: null)", async () => {
    const res = await frame.post("/api/keep_alive", { headers: { Origin: "null" } });
    expect(res.status()).toBe(403);
  });

  test("accepts a write from its own page and from scripts without an Origin", async () => {
    const own = new URL(FRAME_URL).origin;
    expect((await frame.post("/api/keep_alive", { headers: { Origin: own } })).ok()).toBe(true);
    expect((await frame.post("/api/keep_alive")).ok()).toBe(true);
  });

  test("lets a page from another site read, but not write", async () => {
    const res = await frame.get("/api/system-info", { headers: { Origin: "http://evil.example" } });
    expect(res.ok()).toBe(true);
  });
});

test("a patch can't reach the mock frame's other objects @mock", async () => {
  test.skip(isDevice, "tests the mock itself");
  const frame = await playwrightRequest.newContext({ baseURL: FRAME_URL });
  const headers = { "Content-Type": "application/json" };
  const data = Buffer.from('{"__proto__": {"GET /nope": 1}}');
  expect((await frame.patch("/__mock/state", { headers, data })).ok()).toBe(true);
  // Every object would now have that route, and calling it is a 500
  expect((await frame.get("/nope")).status()).toBe(404);
  await frame.dispose();
});

test.describe("device password @mock", () => {
  test.skip(isDevice, "needs a password set on the frame");
  test.use({ framePatch: { httpPassword: "s3cret" } });

  let frame;
  test.beforeAll(async () => {
    frame = await playwrightRequest.newContext({ baseURL: FRAME_URL });
  });
  test.afterAll(async () => {
    await frame.dispose();
  });
  const basic = (user, password) =>
    `Basic ${Buffer.from(`${user}:${password}`).toString("base64")}`;

  test("asks for it with a Basic challenge", async () => {
    const res = await frame.get("/api/config");
    expect(res.status()).toBe(401);
    expect(res.headers()["www-authenticate"]).toBe('Basic realm="ESP32 PhotoFrame"');
    expect(await res.json()).toEqual({ error: "authentication required" });
  });

  test("takes the password with any user name", async () => {
    for (const user of ["", "admin", "anyone"]) {
      const res = await frame.get("/api/config", {
        headers: { Authorization: basic(user, "s3cret") },
      });
      expect(res.ok(), user).toBe(true);
      expect((await res.json()).http_auth_enabled).toBe(true);
    }
  });

  test("locks a guessing client out after five wrong passwords", async () => {
    const wrong = { headers: { Authorization: basic("", "guess") } };
    for (let i = 0; i < 6; i++) {
      expect((await frame.get("/api/config", wrong)).status()).toBe(401);
    }
    const locked = await frame.get("/api/config", wrong);
    expect(locked.status()).toBe(429);
    expect(Number(locked.headers()["retry-after"])).toBeGreaterThan(0);
    // even the right password waits out the lockout
    const right = await frame.get("/api/config", {
      headers: { Authorization: basic("", "s3cret") },
    });
    expect(right.status()).toBe(429);
  });

  test("the Host and Origin checks come before the password", async () => {
    const res = await frame.post("/api/keep_alive", {
      headers: { Origin: "http://evil.example" },
    });
    expect(res.status()).toBe(403);
  });
});
