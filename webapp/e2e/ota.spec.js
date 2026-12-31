import {
  expect,
  nextConfigPatch,
  openApp as openMain,
  openSettingsTab,
  test,
} from "./support/fixtures.js";

const firmwareTab = (page) => page.getByRole("tab", { name: "Firmware" });
const openApp = async (page) => {
  await openMain(page);
  await openSettingsTab(page, "Firmware");
};
const otaCard = (page) => page.locator(".v-window-item--active");
const version = (card, label) =>
  card.locator(".v-list-item", { hasText: label }).locator(".v-list-item-subtitle");

test.describe("firmware tab", () => {
  test("shows the firmware the frame runs", async ({ page, frame }) => {
    const status = await frame.get("/api/ota/status");
    expect(status.device_id).toBe((await frame.get("/api/system-info")).device_id);
    await openApp(page);
    await expect(version(otaCard(page), "Current version")).toHaveText(status.current_version);
    await expect(version(otaCard(page), "Latest version")).toHaveText(status.latest_version || "-");
  });

  test("a check that finds nothing says so and offers no install @mock", async ({ page, mock }) => {
    await openApp(page);
    const card = otaCard(page);
    await card.getByRole("button", { name: "Check" }).click();

    await expect(version(card, "Latest version")).toHaveText("2.21.0");
    await expect(card.getByText("You're running the latest version.")).toBeVisible();
    await expect(card.getByRole("button", { name: "Install" })).toHaveCount(0);
    expect(await mock.requests({ method: "POST", path: "/api/ota/check" })).toHaveLength(1);
  });

  test("switching channels persists, clears the previous offer and never installs @mock", async ({
    page,
    mock,
  }) => {
    await mock.patch({ ota: { release: "2.22.0", devRelease: "dev-012abcd" } });
    await openApp(page);
    const card = otaCard(page);
    const check = card.getByRole("button", { name: "Check" });
    await check.click();
    await expect(version(card, "Latest version")).toHaveText("2.22.0");
    await card.getByText("Dev", { exact: true }).click();
    await expect(card.getByRole("button", { name: "Install" })).toHaveCount(0);
    await page.reload();
    await openSettingsTab(page, "Firmware");
    await expect(card.getByRole("radio", { name: "Dev" })).toBeChecked();
    await check.click();
    await expect(version(card, "Latest version")).toHaveText("dev-012abcd");
    await card.getByText("Stable", { exact: true }).click();
    await expect(version(card, "Latest version")).toHaveText("-");
    await check.click();
    await expect(version(card, "Latest version")).toHaveText("2.22.0");
    expect((await mock.state()).otaInstalls).toBe(0);
  });

  test("a stale tab cannot install another channel's offer @mock @destructive", async ({
    page,
    mock,
  }) => {
    await mock.patch({
      ota: { state: "update_available", channel: "stable", latest_version: "2.22.0" },
    });
    await openApp(page);
    const card = otaCard(page);
    const install = card.getByRole("button", { name: "Install" });
    await expect(install).toBeVisible();
    await mock.patch({ ota: { channel: "dev", latest_version: "dev-abcdef0" } });
    await install.click();
    await expect(card).toContainText("Check again.");
    expect((await mock.state()).otaInstalls).toBe(0);
  });

  test("pictures are refused while an update installs @mock", async ({ page, mock }) => {
    for (const state of ["downloading", "installing", "success"]) {
      await mock.patch({ ota: { state } });
      for (const path of ["display", "display-image", "rotate", "upload", "calibration/display"]) {
        const res = await page.request.post(`/api/${path}`);
        expect(res.status(), `${path} while ${state}`).toBe(503);
        expect((await res.json()).message).toContain("Installing a firmware update");
      }
    }
    await mock.patch({ ota: { state: "idle" } });
    expect((await page.request.post("/api/rotate")).status()).toBe(200);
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
    await expect(version(card, "Latest version")).toHaveText("2.22.0");

    await card.getByRole("button", { name: "Install" }).click();
    await expect(card.getByText("Downloading firmware...")).toBeVisible();
    await expect(card.getByText("50%")).toBeVisible();
    await expect(card.getByText("Update successful! The frame will restart...")).toBeVisible({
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
    await expect(card.getByText("Update successful! The frame will restart...")).toBeVisible();
    expect((await mock.state()).otaUploads).toBe(1);
  });

  test("an update shows on the tab, and an install goes on behind another @mock @destructive", async ({
    page,
    mock,
  }) => {
    await mock.patch({ ota: { state: "update_available", latest_version: "2.22.0" } });
    await openMain(page);
    const dot = firmwareTab(page).getByLabel("Update available");
    await expect(dot).toBeVisible();

    await openSettingsTab(page, "Firmware");
    // Each choice here is saved as it is made
    await expect(page.getByRole("button", { name: "Save settings" })).toHaveCount(0);
    await otaCard(page).getByRole("button", { name: "Install" }).click();
    await openSettingsTab(page, "Power");
    await expect(page.getByRole("button", { name: "Save settings" })).toBeVisible();
    await expect.poll(async () => (await mock.state()).ota.state).toBe("success");
    await openSettingsTab(page, "Firmware");
    await expect(otaCard(page).getByText("Update successful!")).toBeVisible();
    await expect(dot).toHaveCount(0);
  });

  test("says why an automatic update didn't go through @mock", async ({ page, frame, mock }) => {
    await frame.patchConfig({ auto_update: true });
    await mock.patch({ ota: { auto_update_error: "Battery too low to update (3510 mV)" } });
    await openMain(page);
    await expect(firmwareTab(page).getByLabel("didn't go through")).toBeVisible();
    await openSettingsTab(page, "Firmware");
    await expect(otaCard(page)).toContainText("Battery too low to update (3510 mV)");
  });

  test("shows the reason of a failed update @mock", async ({ page, mock }) => {
    await mock.patch({ ota: { state: "error", error_message: "Download failed: HTTP 404" } });
    await openApp(page);
    await expect(otaCard(page).getByText("Download failed: HTTP 404")).toBeVisible();
  });

  test("explains a release the frame went back from @mock", async ({ page, mock }) => {
    await mock.patch({
      ota: { rolled_back_version: "2.22.0", other_rolled_back_version: "dev-abcdef0" },
    });
    await openApp(page);
    const card = otaCard(page);
    await expect(version(card, "Current version")).toHaveText("2.21.0");
    for (const failed of ["2.22.0", "dev-abcdef0"]) {
      await expect(card).toContainText(
        "Firmware " + failed + " didn't start properly. The frame won't install it automatically."
      );
    }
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
