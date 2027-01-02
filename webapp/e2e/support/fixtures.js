// Shared fixtures: every spec imports `test` and `expect` from here.
//
// In mock mode each test starts from a fresh fake frame (the `profile` option
// picks the board). In device mode there is nothing to reset: specs that run
// there must leave the frame as they found it.
import { test as base, expect } from "@playwright/test";

export { expect };

export const isDevice = process.env.E2E_MODE === "device";
const MOCK_URL = `http://127.0.0.1:${Number(process.env.MOCK_PORT || 4810)}`;
// The frame itself, not through the dev server's proxy
export const FRAME_URL = isDevice
  ? /^https?:\/\//.test(process.env.FRAME_HOST)
    ? process.env.FRAME_HOST
    : `http://${process.env.FRAME_HOST}`
  : MOCK_URL;

class MockControl {
  constructor(request) {
    this.request = request;
  }

  async state() {
    const res = await this.request.get(`${MOCK_URL}/__mock/state`);
    return res.json();
  }

  async patch(patch) {
    const res = await this.request.patch(`${MOCK_URL}/__mock/state`, { data: patch });
    expect(res.ok()).toBeTruthy();
  }

  // The /api requests the frame saw, optionally only those matching
  async requests({ method, path } = {}) {
    const res = await this.request.get(`${MOCK_URL}/__mock/requests`);
    return (await res.json()).filter(
      (r) => (!method || r.method === method) && (!path || r.path === path)
    );
  }
}

// The frame's API as the web UI reaches it (through the dev server's proxy)
class FrameApi {
  constructor(request) {
    this.request = request;
  }

  // maxRetries: a frame that restarted resets the connections from before
  async get(path) {
    const res = await this.request.get(path, { maxRetries: 2 });
    expect(res.ok(), `GET ${path} -> ${res.status()}`).toBeTruthy();
    return res.json();
  }

  config() {
    return this.get("/api/config");
  }

  async patchConfig(fields) {
    const res = await this.request.patch("/api/config", { data: fields, maxRetries: 2 });
    expect(res.ok(), `PATCH /api/config -> ${res.status()}`).toBeTruthy();
  }
}

export const test = base.extend({
  // Mock mode runs destructive specs (factory reset, format, WiFi, OTA). Locally
  // Playwright reuses a dev server already on the UI port, which could proxy to
  // a real frame: before any test, prove a request through it reaches the mock.
  mockGuard: [
    async ({ playwright }, use) => {
      if (!isDevice) {
        const ui = await playwright.request.newContext({
          baseURL: `http://127.0.0.1:${Number(process.env.UI_PORT || 5199)}`,
        });
        const marker = `/api/system-info?e2e-guard=${Date.now()}`;
        await ui.get(marker);
        await ui.dispose();
        const direct = await playwright.request.newContext();
        const seen = await (await direct.get(`${MOCK_URL}/__mock/requests`)).json();
        await direct.dispose();
        if (!seen.some((r) => `${r.path}?e2e-guard=${r.query?.["e2e-guard"]}` === marker)) {
          throw new Error(
            "The dev server on the UI port does not proxy to the mock frame; refusing to run mock-mode tests"
          );
        }
      }
      await use(null);
    },
    { scope: "worker", auto: true },
  ],

  profile: ["e1002", { option: true }],
  // "normal", or "provision" for the setup hotspot
  frameMode: ["normal", { option: true }],
  // Deep-merged into the fake frame's state after the reset
  framePatch: [null, { option: true }],

  mock: [
    async ({ request, profile, frameMode, framePatch }, use) => {
      if (isDevice) {
        await use(null);
        return;
      }
      const res = await request.post(`${MOCK_URL}/__mock/reset`, {
        data: { profile, mode: frameMode, patch: framePatch },
      });
      expect(res.ok()).toBeTruthy();
      await use(new MockControl(request));
    },
    { auto: true },
  ],

  frame: async ({ request }, use) => {
    await use(new FrameApi(request));
  },

  // The AI tab talks to OpenAI and Gemini from the browser. Those calls never
  // leave the test: a spec that needs one answers it with page.route, which
  // takes precedence over this catch-all.
  page: async ({ page }, use) => {
    await page.route(AI_SERVICES, (route) => route.abort("blockedbyclient"));
    await page.addInitScript(recordShownText);
    await use(page);
  },
});

// Some messages hide themselves after 2-4 s (snackbars, calibration status).
// On a busy machine the page can be blocked for that long re-dithering its
// preview, and the overdue hide timer then runs before a visibility check
// does. A MutationObserver callback runs right after the DOM change, before
// any timer, so this record of the text the page showed misses nothing.
function recordShownText() {
  const shown = (window.__e2eShown = []);
  const note = (node) => {
    const el = node.nodeType === Node.ELEMENT_NODE ? node : node.parentElement;
    const text = el?.textContent?.trim();
    if (text && text.length < 500) shown.push(text);
  };
  new MutationObserver((mutations) => {
    for (const m of mutations) {
      if (m.type === "characterData") note(m.target);
      m.addedNodes.forEach(note);
    }
  }).observe(document, { subtree: true, childList: true, characterData: true });
}

// The page showed `text` at some point since it loaded, however briefly
export async function expectShown(page, text) {
  await expect
    .poll(() => page.evaluate((t) => window.__e2eShown.some((s) => s.includes(t)), text), {
      message: `the page showed "${text}"`,
    })
    .toBe(true);
}

// Whether the frame holds a certificate pin or an HTTPS source in any schedule
// (#180): a test that rewrites the URLs couldn't put the pin back
export const pinAtRisk = (config) =>
  !!config.ca_cert_set ||
  (config.image_url || "").startsWith("https://") ||
  (config.rotate_schedules || []).some((s) => (s.url || "").startsWith("https://"));

export const AI_SERVICES = /^https:\/\/(api\.openai\.com|generativelanguage\.googleapis\.com)\//;

// The JSON body of the next PATCH /api/config the page sends
export function nextConfigPatch(page) {
  return page
    .waitForRequest((r) => new URL(r.url()).pathname === "/api/config" && r.method() === "PATCH")
    .then((r) => r.postDataJSON());
}

// Open the main app and wait until it has loaded what the frame reported
export async function openApp(page) {
  const loaded = ["/api/system-info", "/api/config", "/api/settings/processing"].map((path) =>
    page.waitForResponse((r) => new URL(r.url()).pathname === path)
  );
  await page.goto("/");
  await Promise.all(loaded);
  await expect(page.getByRole("tab", { name: "General" })).toBeVisible();
}

export async function openSettingsTab(page, name) {
  const tab = page.getByRole("tab", { name });
  await tab.click();
  await expect(tab).toHaveAttribute("aria-selected", "true");
  // The tab's content slides in over the old one; a click that lands while
  // both are on screen can hit the outgoing content. Give the transition a
  // couple of frames to start, then wait for it to finish.
  await page.evaluate(
    () => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))
  );
  await expect(
    page.locator(
      '.v-window [class*="-transition-enter-active"], .v-window [class*="-transition-leave-active"]'
    )
  ).toHaveCount(0);
}

// Pick an entry of a Vuetify v-select by its label. Opened from the keyboard:
// the app's fixed header and footer can sit over a field a click would aim at.
export async function selectOption(page, label, option) {
  const field = page.getByRole("combobox", { name: label, exact: true });
  await field.focus();
  await field.press("Enter");
  await page.getByRole("option", { name: option, exact: true }).click();
  await expect(page.getByRole("listbox")).toHaveCount(0);
}

// Click Save Settings and wait for its verdict (processing settings first,
// then the changed config fields, as the app sends them)
export async function saveSettings(page) {
  const button = page.getByRole("button", { name: "Save Settings" });
  await button.click();
  await expect(page.locator(".v-card-actions .v-chip")).toBeVisible({ timeout: 15_000 });
}
