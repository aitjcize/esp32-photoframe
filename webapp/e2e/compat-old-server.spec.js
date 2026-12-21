// The image server v1.24.0, released before per-schedule rotation (#180),
// against a frame with schedules: what it does to them. Opt-in, it needs that
// server built (see e2e/README.md):
//   OLD_SERVER_BIN=<binary> [OLD_SERVER_DIR=<its backend dir>] \
//     npm run test:e2e -- e2e/compat-old-server.spec.js
import { spawn } from "node:child_process";
import { existsSync, mkdtempSync, rmSync } from "node:fs";
import { createServer } from "node:net";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { FRAME_URL, test as base, expect } from "./support/fixtures.js";

const BIN = process.env.OLD_SERVER_BIN;
// golang-migrate reads db/migrations from the working directory
const DIR = process.env.OLD_SERVER_DIR || (BIN && dirname(BIN));
const HOST = FRAME_URL.replace(/^http:\/\//, "");
const DEAD_PROXY = "http://127.0.0.1:9";

const PHOTOS = "http://photos.lan/a.jpg";
const S1 = {
  id: "3f9a12c4",
  cron: ["0 8 *"],
  source: "url",
  url: PHOTOS,
  access_token: "tok-a",
  http_header_key: "X-Key",
  http_header_value: "key-a",
  save_downloaded_images: true,
};
const S2 = { id: "b71e0a55", cron: ["0 20 *"], source: "storage", order: "sequential" };

function freePort() {
  return new Promise((resolve, reject) => {
    const srv = createServer();
    srv.once("error", reject);
    srv.listen(0, "127.0.0.1", () => {
      const { port } = srv.address();
      srv.close(() => resolve(port));
    });
  });
}

// As the server repo's e2e/support/server.ts starts one; nothing leaves the
// machine
async function startOldServer() {
  if (!existsSync(join(DIR, "db", "migrations"))) {
    throw new Error(`${DIR} has no db/migrations: set OLD_SERVER_DIR to v1.24.0's backend dir`);
  }
  const dir = mkdtempSync(join(tmpdir(), "pf-compat-"));
  const port = await freePort();
  const url = `http://127.0.0.1:${port}`;
  const logs = [];
  const proc = spawn(BIN, [], {
    cwd: DIR,
    env: {
      ...process.env,
      PORT: String(port),
      DATA_DIR: join(dir, "data"),
      DB_PATH: join(dir, "photoframe.db"),
      STATIC_DIR: join(dir, "static"),
      HTTP_PROXY: DEAD_PROXY,
      HTTPS_PROXY: DEAD_PROXY,
      http_proxy: DEAD_PROXY,
      https_proxy: DEAD_PROXY,
      NO_PROXY: "127.0.0.1,localhost",
      no_proxy: "127.0.0.1,localhost",
    },
    stdio: ["ignore", "pipe", "pipe"],
  });
  proc.stdout.on("data", (d) => logs.push(String(d)));
  proc.stderr.on("data", (d) => logs.push(String(d)));
  const exited = new Promise((r) => proc.once("exit", r));
  for (const deadline = Date.now() + 20_000; ; ) {
    if (proc.exitCode !== null) throw new Error(`old server exited:\n${logs.join("")}`);
    const up = await fetch(`${url}/api/status`).then(
      (r) => r.ok,
      () => false
    );
    if (up) break;
    if (Date.now() > deadline) throw new Error(`old server did not start:\n${logs.join("")}`);
    await new Promise((r) => setTimeout(r, 100));
  }
  let token = "";
  const api = async (method, path, body) => {
    const res = await fetch(`${url}/api/${path}`, {
      method,
      headers: {
        ...(token ? { Authorization: `Bearer ${token}` } : {}),
        ...(body !== undefined ? { "Content-Type": "application/json" } : {}),
      },
      body: body !== undefined ? JSON.stringify(body) : undefined,
    });
    const text = await res.text();
    if (!res.ok) throw new Error(`${method} ${path}: ${res.status} ${text}`);
    return text ? JSON.parse(text) : undefined;
  };
  token = (await api("POST", "auth/register", { username: "admin", password: "correct-horse-1" }))
    .token;
  return {
    url,
    logs,
    api,
    async stop() {
      proc.kill("SIGTERM");
      await Promise.race([exited, new Promise((r) => setTimeout(r, 3000))]);
      if (proc.exitCode === null) proc.kill("SIGKILL");
      rmSync(dir, { recursive: true, force: true });
    },
  };
}

const test = base.extend({
  oldServer: async ({}, use, testInfo) => {
    const server = await startOldServer();
    await use(server);
    if (testInfo.status !== testInfo.expectedStatus) {
      await testInfo.attach("old-server.log", { body: server.logs.join("") });
    }
    await server.stop();
  },
});

// The body v1.24.0's device dialog (Settings.vue saveDevice) PUTs for a frame
// whose stored config is cfg, with the owner's edits
function dashboardSave(stored, edits) {
  const cfg = stored.config;
  return {
    config: {
      device_name: cfg.device_name,
      auto_rotate: cfg.auto_rotate ?? false,
      rotate_cron: cfg.rotate_cron,
      rotation_mode: cfg.rotation_mode ?? "storage",
      image_url: cfg.image_url ?? "",
      save_downloaded_images: cfg.save_downloaded_images ?? true,
      display_orientation: cfg.display_orientation,
      display_rotation_deg: cfg.display_rotation_deg ?? 180,
      ...("auto_update" in cfg ? { auto_update: cfg.auto_update === true } : {}),
      timezone: cfg.timezone,
      deep_sleep_enabled: cfg.deep_sleep_enabled ?? true,
      low_battery_indicator: cfg.low_battery_indicator ?? true,
      low_battery_threshold: cfg.low_battery_threshold ?? 10,
      openai_api_key: cfg.openai_api_key ?? "",
      google_api_key: cfg.google_api_key ?? "",
      ...edits,
    },
    processing_settings: stored.processing_settings,
    color_palette: stored.color_palette,
  };
}

async function frameConfig(request) {
  const res = await request.get(`${FRAME_URL}/api/config`);
  expect(res.ok()).toBeTruthy();
  return res.json();
}

async function setSchedules(request, list) {
  const res = await request.patch(`${FRAME_URL}/api/config`, { data: { rotate_schedules: list } });
  expect(res.ok(), await res.text()).toBeTruthy();
}

const writes = (reqs) => reqs.filter((r) => r.method !== "GET").map((r) => `${r.method} ${r.path}`);

test.describe("image server v1.24.0 against a frame with schedules @mock", () => {
  test.skip(!BIN, "set OLD_SERVER_BIN to an image server v1.24.0 binary (e2e/README.md)");

  test.beforeEach(async ({ request }) => {
    await setSchedules(request, [S1, S2]);
  });

  test("adding the frame and refreshing it only reads it", async ({ oldServer, mock, request }) => {
    const before = await frameConfig(request);
    const device = await oldServer.api("POST", "devices", { host: HOST });
    await oldServer.api("POST", `devices/${device.id}/refresh`);

    // It stores the config whole, rotate_schedules as an opaque field
    const stored = await oldServer.api("GET", `devices/${device.id}/config`);
    expect(stored.config.rotate_schedules).toEqual(before.rotate_schedules);
    expect(writes(await mock.requests())).toEqual(["PATCH /api/config"]);
    expect(await frameConfig(request)).toEqual(before);
  });

  test("a dashboard save changes only the older keys it changed", async ({
    oldServer,
    mock,
    request,
  }) => {
    const device = await oldServer.api("POST", "devices", { host: HOST });
    const save = async (edits) => {
      const stored = await oldServer.api("GET", `devices/${device.id}/config`);
      const res = await oldServer.api(
        "PUT",
        `devices/${device.id}/config`,
        dashboardSave(stored, edits)
      );
      expect(res.push_result).toBe("synced");
      return frameConfig(request);
    };

    // A rename resends schedule 1's settings unchanged: no schedule changes
    const schedulesBefore = (await frameConfig(request)).rotate_schedules;
    let cfg = await save({ device_name: "Hallway" });
    expect(cfg.device_name).toBe("Hallway");
    expect(cfg.rotate_schedules).toEqual(schedulesBefore);

    // "Use this server": every schedule gets its URL and the device token;
    // schedule 1 already fetches, so schedule 2 keeps its source
    const image = `${oldServer.url}/image`;
    cfg = await save({ rotation_mode: "url", image_url: image });
    const token = (await oldServer.api("GET", `devices/${device.id}/config`)).config.access_token;
    expect(token).toBeTruthy();
    expect(
      cfg.rotate_schedules.map((s) => [s.id, s.cron, s.source, s.url, s.access_token])
    ).toEqual([
      [S1.id, S1.cron, "url", image, token],
      [S2.id, S2.cron, "storage", image, token],
    ]);
    expect(cfg.rotate_schedules[0].http_header_key).toBe("X-Key");

    // Rules keep their schedule by text, a new one joins the first, and a
    // schedule left without rules goes
    cfg = await save({ rotate_cron: ["30 12 *", "0 8 *"] });
    expect(cfg.rotate_schedules.map((s) => [s.id, s.cron])).toEqual([
      [S1.id, ["0 8 *", "30 12 *"]],
    ]);
    const posts = await mock.requests({ method: "POST", path: "/api/config" });
    expect(posts).toHaveLength(3);
  });

  test("its image response serves the frame; its config push is refused for rotation", async ({
    oldServer,
    mock,
    request,
  }, testInfo) => {
    const device = await oldServer.api("POST", "devices", { host: HOST });
    await oldServer.api("PUT", `devices/${device.id}`, { ...device, source: "fractal" });

    // An edit saved while the frame sleeps waits for its next fetch
    const image = `${oldServer.url}/image`;
    await mock.patch({ asleep: true });
    const stored = await oldServer.api("GET", `devices/${device.id}/config`);
    const saved = await oldServer.api(
      "PUT",
      `devices/${device.id}/config`,
      dashboardSave(stored, { device_name: "Hallway", rotation_mode: "url", image_url: image })
    );
    expect(saved.push_result).toBe("offline");
    await mock.patch({ asleep: false });
    const token = (await oldServer.api("GET", `devices/${device.id}/config`)).config.access_token;

    // The owner points schedule 1 at the server, letting it manage the frame
    const s1 = { ...S1, url: image, access_token: token, manage_config: true };
    await setSchedules(request, [s1, S2]);
    const before = await frameConfig(request);

    // A fetch with the firmware's headers (fetch_image_from_url in utils.c)
    const compact = async (path) =>
      JSON.stringify(await (await request.get(`${FRAME_URL}${path}`)).json());
    const processing = await compact("/api/settings/processing");
    const palette = await compact("/api/settings/palette");
    const res = await fetch(image, {
      headers: {
        Authorization: `Bearer ${token}`,
        "X-Rotation-Trigger": "timer",
        "X-Rotation-Schedule": s1.id,
        "X-Display-Width": "800",
        "X-Display-Height": "480",
        "X-Display-Type": "spectra6",
        "X-Display-Orientation": "landscape",
        "X-Firmware-Version": "2.26.0",
        "X-Config-Last-Updated": String(saved.config_last_updated - 1),
        "X-Config-Format": "2",
        "X-Processing-Settings": processing,
        "X-Color-Palette": palette,
        "X-Battery-Percentage": "80",
      },
    });
    expect(res.status).toBe(200);
    expect(res.headers.get("content-type")).toBe("image/png");
    const body = Buffer.from(await res.arrayBuffer());
    expect(body.subarray(1, 4).toString()).toBe("PNG");

    // It pushes its stored edit in the older form
    const payload = res.headers.get("x-config-payload");
    await testInfo.attach("x-config-payload.json", { body: payload });
    const pushed = JSON.parse(payload).config;
    expect(pushed).not.toHaveProperty("rotate_schedules");
    expect(pushed).toMatchObject({
      device_name: "Hallway",
      rotation_mode: "url",
      image_url: image,
      access_token: token,
    });

    // The frame takes the rest and refuses the rotation keys
    const push = async () =>
      (
        await request.post(`${FRAME_URL}/__mock/server-push`, { data: { url: image, payload } })
      ).json();
    expect(await push()).toEqual({
      applied: true,
      error: "The image server must send rotate_schedules",
    });
    const after = await frameConfig(request);
    expect(after.device_name).toBe("Hallway");
    expect(after.rotate_schedules).toEqual(before.rotate_schedules);

    // A schedule on that server without manage_config: nothing applies
    await request.patch(`${FRAME_URL}/api/config`, { data: { device_name: "Frame" } });
    await setSchedules(request, [s1, { ...S2, source: "url", url: `${image}?b` }]);
    expect(await push()).toEqual({ applied: false, error: "" });
    expect((await frameConfig(request)).device_name).toBe("Frame");
  });
});
