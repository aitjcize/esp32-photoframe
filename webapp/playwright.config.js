import { defineConfig, devices } from "@playwright/test";

// Two ways to run the same specs (see e2e/README.md):
//   mock   (default) the dev server proxies /api to the fake frame in e2e/mock-frame
//   device E2E_MODE=device FRAME_HOST=192.168.0.125: the dev server proxies to a
//          real frame. Specs tagged @mock (they need the fake frame's controls)
//          are skipped, and so are @destructive ones unless E2E_DESTRUCTIVE=1.
const device = process.env.E2E_MODE === "device";
if (device && !process.env.FRAME_HOST) {
  throw new Error("E2E_MODE=device needs FRAME_HOST, e.g. FRAME_HOST=192.168.0.125");
}
if (device && process.env.E2E_RELEASE === "1" && !process.env.FRAME_SERIAL) {
  throw new Error("Release tests need FRAME_SERIAL for BLE setup and scheduled wakes");
}

const MOCK_PORT = Number(process.env.MOCK_PORT || 4810);
const UI_PORT = Number(process.env.UI_PORT || 5199);
const mockUrl = `http://127.0.0.1:${MOCK_PORT}`;
const frameHost = device ? process.env.FRAME_HOST : `127.0.0.1:${MOCK_PORT}`;

const grepInvert = device
  ? process.env.E2E_DESTRUCTIVE === "1"
    ? /@mock/
    : /@mock|@destructive/
  : /@device/;

const webServer = [
  {
    command: `npx vite --host 127.0.0.1 --port ${UI_PORT} --strictPort`,
    url: `http://127.0.0.1:${UI_PORT}`,
    env: { FRAME_HOST: frameHost },
    reuseExistingServer: !process.env.CI,
    timeout: 120_000,
  },
];
if (!device) {
  webServer.unshift({
    command: `node e2e/mock-frame/server.mjs --port ${MOCK_PORT}`,
    url: `${mockUrl}/__mock/health`,
    reuseExistingServer: !process.env.CI,
  });
}

export default defineConfig({
  testDir: "e2e",
  testIgnore:
    device && process.env.E2E_RELEASE !== "1" && process.env.E2E_EXTRA_WAKES === "1"
      ? []
      : ["**/scheduled-wake-optional.spec.js"],
  // Loads the app once so the dev server's first compile isn't timed by a test
  globalSetup: "./e2e/support/warm-up.js",
  // The fake frame is one shared, stateful server, and a real frame is one
  // device: tests take turns
  workers: 1,
  fullyParallel: false,
  forbidOnly: !!process.env.CI,
  retries: process.env.CI ? 1 : 0,
  timeout: device ? 90_000 : 30_000,
  expect: { timeout: device ? 15_000 : 5_000 },
  grepInvert,
  reporter: process.env.CI ? [["list"], ["html", { open: "never" }]] : "list",
  use: {
    baseURL: `http://127.0.0.1:${UI_PORT}`,
    trace: "retain-on-failure",
    actionTimeout: device ? 30_000 : 10_000,
    viewport: { width: 1280, height: 900 },
  },
  metadata: { mode: device ? "device" : "mock", mockUrl, frameHost },
  projects: [{ name: "chromium", use: { ...devices["Desktop Chrome"] } }],
  webServer,
});
