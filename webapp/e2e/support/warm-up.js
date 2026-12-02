// Global setup: load the app once before any test runs.
//
// The dev server compiles on demand. On its first page load it pre-bundles
// the dependencies and transforms every module the app imports (with a cold
// cache, several seconds locally and more on a CI runner), which the first
// test would otherwise pay inside its own timeouts. The web servers are up
// before global setup runs.
import { chromium } from "@playwright/test";

const WARM_UP_TIMEOUT = 120_000;

export default async function warmUp(config) {
  const { baseURL } = config.projects[0].use;
  const browser = await chromium.launch();
  try {
    const page = await browser.newPage();
    await page.goto(baseURL, { timeout: WARM_UP_TIMEOUT });
    await page.getByRole("tab", { name: "General" }).waitFor({ timeout: WARM_UP_TIMEOUT });
    // The dev server reloads the page if this load found dependencies it
    // hadn't pre-bundled; let that settle too
    await page.waitForLoadState("networkidle", { timeout: WARM_UP_TIMEOUT });
  } finally {
    await browser.close();
  }
}
