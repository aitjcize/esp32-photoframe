import { expect, openApp, test } from "./support/fixtures.js";

// The README's picture of the web interface: SCREENSHOTS=1 npx playwright test screenshots
const IMG = new URL("../../.img/", import.meta.url).pathname;

test.skip(!process.env.SCREENSHOTS, "takes the README's picture; needs SCREENSHOTS=1");
test.use({
  viewport: { width: 1280, height: 1112 },
  deviceScaleFactor: 2,
  framePatch: { config: { device_name: "Living room" }, system: { version: "v2.27.0" } },
});

test("the web interface with a photo to upload @mock", async ({ page }) => {
  await openApp(page);
  await page
    .locator('input[type="file"][accept="image/*"]')
    .first()
    .setInputFiles(`${IMG}taipei101.jpg`);
  await expect(page.getByText("Processed →")).toBeVisible();
  await expect(page.locator(".v-progress-linear--active")).toHaveCount(0);
  await page.waitForTimeout(500);
  // The upload and its settings, right below the page's header
  await page
    .locator(".v-card-title", { hasText: "Upload image" })
    .evaluate((title) => window.scrollBy(0, title.getBoundingClientRect().top - 84));
  await page.waitForTimeout(300);
  await page.screenshot({ path: `${IMG}web_interface.jpg`, type: "jpeg", quality: 82 });
});
