import { randomBytes } from "node:crypto";
import { readFileSync } from "node:fs";
import { setTimeout as delay } from "node:timers/promises";
import { expect, FRAME_URL, pinAtRisk, test } from "./fixtures.js";
import {
  bootUpdateCheckDone,
  FRAME_SERIAL,
  frameAnswers,
  isNativeUsb,
  resetFrame,
  waitForFrame,
} from "./serial.mjs";
import { CertFactory, localAddressFacing, startServer } from "./tls.mjs";

const photo = readFileSync(
  new URL("../../../main/resources/measurement_sample.jpg", import.meta.url)
);

// Only an ordinary development run may skip a missing prerequisite.
function skipIf(condition, reason) {
  if (process.env.E2E_RELEASE === "1" || process.env.E2E_EXTRA_WAKES === "1") {
    expect(condition, reason).toBeFalsy();
  } else {
    test.skip(condition, reason);
  }
}

// Keep private photos, config and logs out of traces.
export const wakeOptions = { baseURL: FRAME_URL, trace: "off" };

export function scheduledWake({ secure, debug, cycles = 1 }) {
  return async ({ frame, request }) => {
    test.setTimeout(900_000 + (cycles - 1) * 120_000);
    skipIf(!FRAME_SERIAL, "needs a USB-to-UART bridge to wake the sleeping frame");
    const info = await frame.get("/api/system-info");
    async function checkIdentity() {
      // Playwright can reuse a socket from before the reset. Retry only the read.
      const response = await request.get("/api/system-info", { maxRetries: 2 });
      expect(response.ok()).toBe(true);
      const current = await response.json();
      expect(current.device_id).toBe(info.device_id);
      return current;
    }
    const { channel } = await frame.get("/api/ota/status");
    expect(["stable", "dev"]).toContain(channel);
    const before = await frame.config();
    skipIf(
      !before.rotate_schedules?.length || !("debug_log_enabled" in before),
      "requires schedules and debug logging"
    );
    skipIf(pinAtRisk(before), "changing the URL could lose a certificate pin");
    skipIf(!info.sdcard_inserted && !info.has_flash_storage, "logging needs persistent storage");
    const preview = await request.get("/api/current_image");
    const type = preview.headers()["content-type"];
    skipIf(
      !preview.ok() || !["image/jpeg", "image/png"].includes(type),
      "need a picture to put back"
    );
    const original = await preview.body();
    // Raw POST /api/display-image is capped at UPLOAD_MAX_RAW_SIZE.
    skipIf(!original.length || original.length > 5 * 1024 * 1024, "cannot re-upload this picture");
    const ip = await localAddressFacing(new URL(FRAME_URL).hostname);
    const id = randomBytes(4).toString("hex");
    const certs = secure ? new CertFactory(ip) : null;
    const paths = Array.from({ length: cycles }, (_, i) => `/image/${id}/${i}`);
    // Advance the URL on every response. A stale config repeats the wrong path.
    const replies = new Map();
    let server;
    try {
      server = await startServer({
        image: photo,
        tls: certs?.selfSigned(),
        configPayload: (path) => replies.get(path),
      });
    } finally {
      certs?.dispose();
    }
    const ha = `${secure ? "https" : "http"}://${ip}:${server.port}`;
    const schedule = (path) => ({
      id,
      cron: ["* * *"],
      source: "url",
      url: ha + path,
      manage_config: true,
      access_token: id,
      http_header_key: "",
      http_header_value: "",
      save_downloaded_images: false,
    });
    for (const [i, path] of paths.entries()) {
      const next = paths[i + 1];
      replies.set(path, {
        config: { auto_rotate: !!next, rotate_schedules: [schedule(next ?? path)] },
      });
    }
    const fields = {
      auto_rotate: false,
      auto_update: false,
      deep_sleep_enabled: true,
      debug_log_enabled: debug,
      ha_url: ha,
      rotate_schedules: [schedule(paths[0])],
    };
    // On the schedule's server, which gets its token with them
    const statusPath = `/status/${id}`;
    const reports = "status_url" in before;
    if (reports) fields.status_url = ha + statusPath;
    const restore = Object.fromEntries(Object.keys(fields).map((k) => [k, before[k]]));
    let needsWake = false;
    try {
      await frame.patchConfig(fields);
      const report = resetFrame();
      // Without what the frame reported before the reset
      server.requests.length = 0;
      await waitForFrame(FRAME_URL);
      await checkIdentity();
      skipIf(isNativeUsb(report), "native USB cannot wake a sleeping frame");
      expect(report.toLowerCase().replaceAll(":", "")).toContain(info.device_id.toLowerCase());
      const ready = await frame.config();
      expect(ready.debug_log_enabled).toBe(debug);
      expect(ready.rotate_schedules[0].url).toBe(ha + paths[0]);
      if (secure) expect(ready.ca_cert_set).toBe(true);
      const events = () =>
        server.requests.map((r) => {
          if (r.method !== "POST") return r.path;
          const { state } = JSON.parse(r.body);
          return r.path === statusPath ? `status ${state}` : state;
        });
      // Wait for the cold boot's online notifications before counting wakes.
      await expect.poll(events, { timeout: 30_000 }).toContain("online");
      if (reports) await expect.poll(events, { timeout: 30_000 }).toContain("status online");
      // Leave time for the delayed sleep task before the next minute.
      const second = new Date().getSeconds();
      if (second >= 48) await delay((62 - second) * 1000);
      server.requests.length = 0;
      await frame.patchConfig({ auto_rotate: true });
      needsWake = true;
      expect((await request.post("/api/sleep")).ok()).toBe(true);
      const asleep = reports ? ["offline", "status offline"] : ["offline"];
      const expected = [...asleep];
      for (const path of paths) {
        const from = expected.length;
        expected.push("online", path, "update", ...asleep);
        await expect.poll(events, { timeout: 240_000 }).toEqual(expected);
        const [notice, fetch] = server.requests.slice(from);
        expect(JSON.parse(notice.body).ota_channel).toBe(channel);
        expect(notice.headers.authorization).toBeUndefined();
        if (reports) {
          const report = server.requests.at(-1);
          expect(report.headers.authorization).toBe(`Bearer ${id}`);
          expect(JSON.parse(report.body)).toMatchObject({
            device_id: info.device_id,
            firmware_version: info.version,
          });
        }
        expect(fetch.headers["x-ota-channel"]).toBe(channel);
        expect(fetch.headers["x-rotation-trigger"]).toBe("schedule");
        expect(fetch.headers["x-rotation-schedule"]).toBe(id);
      }
      await delay(3000);
      expect(await frameAnswers(FRAME_URL), "frame returned to sleep").toBe(false);
      resetFrame();
      await waitForFrame(FRAME_URL);
      needsWake = false;

      expect((await checkIdentity()).last_crash).toEqual(info.last_crash);
      const after = await frame.config();
      expect(after.auto_rotate).toBe(false);
      expect(after.last_fetch_error).toBeFalsy();
      expect(after.debug_log_enabled).toBe(debug);
      const shown = await request.get("/api/current_image");
      expect(shown.ok()).toBe(true);
      expect((await shown.body()).equals(photo)).toBe(true);
      if (debug) {
        const logs = await request.get("/api/debug/log");
        expect(logs.ok()).toBe(true);
        const log = await logs.text();
        let previous = -1;
        for (const path of paths) {
          const download = log.indexOf("Fetching image from URL: " + ha + path);
          const start = log.lastIndexOf("Wakeup caused by timer", download);
          expect(start).toBeGreaterThan(previous);
          expect(download).toBeGreaterThan(start);
          const end = log.indexOf("Preparing to enter deep sleep mode", download);
          expect(end).toBeGreaterThan(download);
          const wake = log.slice(download, end);
          expect(wake.includes("Remote config payload applied")).toBe(true);
          expect(wake.includes("Image displayed via stream")).toBe(true);
          if (secure) {
            const sleep = log.indexOf("Stack headroom at sleep", end);
            expect(sleep).toBeGreaterThan(end);
            const lines = log.slice(download, sleep).split("\n");
            for (const phase of ["before fetch", "after download", "after config", "at sleep"]) {
              const line = lines.find((l) => l.includes("Heap " + phase + ":"));
              expect(line, phase).toMatch(
                /internal \d+ free, \d+ largest, \d+ min; psram \d+ free, \d+ largest, \d+ min/
              );
            }
            expect(lines.some((l) => /Failed allocations this boot: 0\b/.test(l))).toBe(true);
          }
          previous = end;
        }
      }
    } finally {
      try {
        if (needsWake) {
          try {
            resetFrame();
          } catch {
            // USB can fail while the frame is already reachable over HTTP.
          }
        }
        await waitForFrame(FRAME_URL);
        await checkIdentity();
        try {
          if (server.requests.some((r) => paths.includes(r.path))) {
            const back = await request.post("/api/display-image", {
              headers: { "Content-Type": type },
              data: original,
              timeout: 120_000,
            });
            expect(back.ok(), "restoring previous picture").toBe(true);
          }
        } finally {
          // A boot check still in flight could install an update on its own.
          if (restore.auto_update && !(await bootUpdateCheckDone(request))) {
            await frame.patchConfig({ ...restore, auto_update: false });
            throw new Error("boot update check did not finish, auto_update left off");
          }
          await frame.patchConfig(restore);
          if (secure) expect((await frame.config()).ca_cert_set).toBe(false);
        }
      } finally {
        await server.close();
      }
    }
  };
}
