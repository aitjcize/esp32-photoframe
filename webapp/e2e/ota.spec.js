import { expect, nextConfigPatch, openApp, test } from "./support/fixtures.js";

const otaCard = (page) => page.locator(".v-card", { hasText: "Firmware Update (OTA)" });
const version = (card, label) =>
  card.locator(".v-list-item", { hasText: label }).locator(".v-list-item-subtitle");

test.describe("firmware update card", () => {
  test("shows the firmware the frame runs", async ({ page, frame }) => {
    const status = await frame.get("/api/ota/status");
    await openApp(page);
    await expect(version(otaCard(page), "Current Version")).toHaveText(status.current_version);
    await expect(version(otaCard(page), "Latest Version")).toHaveText(status.latest_version || "-");
  });

  test("a check that finds nothing says so and offers no install @mock", async ({ page, mock }) => {
    await openApp(page);
    const card = otaCard(page);
    await card.getByRole("button", { name: "Check" }).click();

    await expect(version(card, "Latest Version")).toHaveText("2.21.0");
    await expect(card.getByText("You're running the latest version.")).toBeVisible();
    await expect(card.getByRole("button", { name: "Install" })).toHaveCount(0);
    expect(await mock.requests({ method: "POST", path: "/api/ota/check" })).toHaveLength(1);
  });

  test("installs a newer release and follows its progress @mock @destructive", async ({
    page,
    mock,
  }) => {
    await mock.patch({ ota: { release: "2.22.0" } });
    await openApp(page);
    const card = otaCard(page);
    await card.getByRole("button", { name: "Check" }).click();
    await expect(card.getByText("Update available: 2.22.0")).toBeVisible();
    await expect(version(card, "Latest Version")).toHaveText("2.22.0");

    await card.getByRole("button", { name: "Install" }).click();
    await expect(card.getByText("Downloading firmware...")).toBeVisible();
    await expect(card.getByText("50%")).toBeVisible();
    await expect(card.getByText("Update successful! Device will reboot...")).toBeVisible({
      timeout: 10_000,
    });
    expect((await mock.state()).otaInstalls).toBe(1);
  });

  test("installs a firmware file from the hidden switch @mock @destructive", async ({
    page,
    mock,
  }) => {
    const image = Buffer.alloc(4096);
    image[0] = 0xe9;
    image.writeUInt32LE(0xabcd5432, 32);
    await openApp(page);
    const card = otaCard(page);
    const fileInput = card.locator('input[type="file"]');
    await expect(fileInput).toHaveCount(0);

    await card.getByLabel("Install firmware from a file").check();
    await fileInput.setInputFiles({
      name: "esp32-photoframe-merged.bin",
      mimeType: "application/octet-stream",
      buffer: Buffer.from("not an app image"),
    });
    await card.getByRole("button", { name: "Install file" }).click();
    await expect(card.getByText("Failed to install the file: Not an app image")).toBeVisible();

    await fileInput.setInputFiles({
      name: "esp32-photoframe-waveshare_photopainter_73.bin",
      mimeType: "application/octet-stream",
      buffer: image,
    });
    await card.getByRole("button", { name: "Install file" }).click();
    await expect(card.getByText("Update successful! Device will reboot...")).toBeVisible();
    expect((await mock.state()).otaUploads).toBe(1);
  });

  test("shows the reason of a failed update @mock", async ({ page, mock }) => {
    await mock.patch({ ota: { state: "error", error_message: "Download failed: HTTP 404" } });
    await openApp(page);
    await expect(otaCard(page).getByText("Download failed: HTTP 404")).toBeVisible();
  });

  test("explains a release the frame went back from @mock", async ({ page, mock }) => {
    await mock.patch({ ota: { rolled_back_version: "2.22.0" } });
    await openApp(page);
    await expect(otaCard(page)).toContainText(
      "Firmware 2.22.0 didn't start properly, so the frame went back to 2.21.0"
    );
  });

  test("auto update is saved as soon as it is switched @mock", async ({ page, mock }) => {
    await openApp(page);
    const toggle = page.getByLabel("Update firmware automatically");
    await expect(toggle).not.toBeChecked();
    await toggle.check();
    await expect.poll(async () => (await mock.state()).config.auto_update).toBe(true);
    await expect(toggle).toBeEnabled();

    await toggle.uncheck();
    await expect.poll(async () => (await mock.state()).config.auto_update).toBe(false);
  });

  test("auto update flips back when the frame refuses it @mock", async ({ page }) => {
    await openApp(page);
    await page.route("**/api/config", (route) =>
      route.request().method() === "PATCH" ? route.fulfill({ status: 500 }) : route.fallback()
    );
    const toggle = page.getByLabel("Update firmware automatically");
    // Not check(): that asserts the switch stayed on, and it may already be
    // back off by the time it looks
    const patch = nextConfigPatch(page);
    await toggle.click();

    expect(await patch).toEqual({ auto_update: true });
    await expect(page.getByText("Failed to save the auto update setting: HTTP 500")).toBeVisible();
    await expect(toggle).not.toBeChecked();
  });

  test.describe("loaded with auto update on @mock", () => {
    test.use({ framePatch: { config: { auto_update: true } } });

    test("shows the switch on", async ({ page }) => {
      await openApp(page);
      await expect(page.getByLabel("Update firmware automatically")).toBeChecked();
    });
  });
});
