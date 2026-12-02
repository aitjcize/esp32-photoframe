import {
  expect,
  nextConfigPatch,
  openApp,
  openSettingsTab,
  saveSettings,
  selectOption,
  test,
} from "./support/fixtures.js";

const saveButton = (page) => page.getByRole("button", { name: "Save Settings" });
// The slider's label is not tied to it for assistive tech; find it by its row
const thresholdSlider = (page) =>
  page.locator(".v-slider", { hasText: "Low battery threshold" }).getByRole("slider");

test.describe("settings: Auto Rotate", () => {
  test("loading the frame's schedule does not count as an edit", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await expect(page.getByText("Schedule 1", { exact: true })).toBeVisible();
    await expect(page.getByText("Upcoming rotations")).toBeVisible();

    // A rule the builder would write differently must not be re-sent
    await saveButton(page).click();
    await expect(page.getByText("No changes to save")).toBeVisible();
  });

  test("saves a hand-written cron rule @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await page.getByRole("button", { name: "Advanced (cron)" }).click();
    await page.getByLabel("Cron expression").fill("*/30 8-22 1-5");
    const patch = nextConfigPatch(page);
    await saveSettings(page);

    expect(await patch).toEqual({ rotate_cron: ["*/30 8-22 1-5"] });
    expect((await mock.state()).config.rotate_cron).toEqual(["*/30 8-22 1-5"]);
  });

  test("an invalid cron rule blocks saving @mock", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await page.getByRole("button", { name: "Advanced (cron)" }).click();
    await page.getByLabel("Cron expression").fill("61 * *");

    await expect(page.getByText("Invalid cron expression")).toBeVisible();
    await expect(saveButton(page)).toBeDisabled();
  });

  test("a second schedule adds a rule @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await page.getByRole("button", { name: "Add another schedule" }).click();
    await expect(page.getByText("Schedule 2")).toBeVisible();
    await saveSettings(page);

    await expect.poll(async () => (await mock.state()).config.rotate_cron.length).toBe(2);
  });

  test("turning it off saves auto_rotate false @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await page.getByLabel("Enable Auto-Rotate").uncheck();
    await expect(page.getByRole("combobox", { name: "Rotation Mode" })).toBeDisabled();
    await saveSettings(page);

    await expect.poll(async () => (await mock.state()).config.auto_rotate).toBe(false);
  });

  test("URL mode stores the URL and its request headers @mock", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await selectOption(page, "Rotation Mode", "URL - Fetch image from URL");
    await page.getByLabel("Image URL").fill("http://server.lan:9607/image/immich");
    await page.getByLabel("Access Token (Optional)").fill("tok");
    await page.getByLabel("Custom Header Name").fill("X-API-Key");
    await page.getByLabel("Custom Header Value").fill("abc");
    await page.getByLabel("Save downloaded images to Downloads album").uncheck();
    const patch = nextConfigPatch(page);
    await saveSettings(page);

    expect(await patch).toEqual({
      rotation_mode: "url",
      image_url: "http://server.lan:9607/image/immich",
      access_token: "tok",
      http_header_key: "X-API-Key",
      http_header_value: "abc",
      save_downloaded_images: false,
    });
    // plain HTTP: nothing to trust
    await expect(page.getByRole("button", { name: "Trust certificate" })).toHaveCount(0);
  });

  test("a self-signed HTTPS server is pinned and can be trusted again @mock", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await selectOption(page, "Rotation Mode", "URL - Fetch image from URL");
    await page.getByLabel("Image URL").fill("https://self-signed.lan/photo");
    await expect(page.getByText("Save the URL first.")).toBeVisible();
    await expect(page.getByRole("button", { name: "Trust certificate" })).toBeDisabled();
    await saveSettings(page);
    expect((await mock.state()).config.ca_cert_set).toBe(true);

    // The pin shows after the next load
    await mock.patch({ config: { last_fetch_error: "Server certificate not trusted" } });
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await expect(page.getByText("Certificate Pinned")).toBeVisible();
    await expect(page.getByText("Last fetch error: Server certificate not trusted")).toBeVisible();

    await page.getByRole("button", { name: "Trust certificate" }).click();
    await expect(page.getByText("Certificate pinned.")).toBeVisible();
    await expect(page.getByText("Last fetch error:")).toHaveCount(0);
    expect((await mock.state()).config.last_fetch_error).toBe("");
  });

  test("an HTTPS server the frame cannot reach is refused with the reason @mock", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    await selectOption(page, "Rotation Mode", "URL - Fetch image from URL");
    await page.getByLabel("Image URL").fill("https://unreachable.example/photo");
    await saveSettings(page);

    await expect(page.getByText("Failed to pin TLS certificate for image URL")).toBeVisible();
    // every other field of the same save still applies, as on the frame
    expect((await mock.state()).config).toMatchObject({
      rotation_mode: "url",
      image_url: "https://loremflickr.com/800/480",
    });
  });
});

test.describe("settings: Auto Rotate without storage @mock", () => {
  test.use({ profile: "photopainter-nosd" });

  test("only offers URL rotation", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto Rotate");
    const field = page.getByRole("combobox", { name: "Rotation Mode" });
    await field.focus();
    await field.press("Enter");
    await expect(page.getByRole("option")).toHaveText(["URL - Fetch image from URL"]);
  });
});

test.describe("settings: Power", () => {
  test("the low battery threshold round-trips", async ({ page, frame }) => {
    const before = await frame.config();
    await openApp(page);
    await openSettingsTab(page, "Power");
    const slider = thresholdSlider(page);
    await expect(slider).toHaveAttribute("aria-valuenow", String(before.low_battery_threshold));
    test.skip(!before.low_battery_indicator, "the frame has the badge turned off");

    const target = before.low_battery_threshold >= 50 ? 45 : before.low_battery_threshold + 5;
    await slider.focus();
    await slider.press(target > before.low_battery_threshold ? "ArrowRight" : "ArrowLeft");
    await expect(slider).toHaveAttribute("aria-valuenow", String(target));
    const patch = nextConfigPatch(page);
    try {
      await saveSettings(page);
      expect(await patch).toEqual({ low_battery_threshold: target });
      expect((await frame.config()).low_battery_threshold).toBe(target);
    } finally {
      await frame.patchConfig({ low_battery_threshold: before.low_battery_threshold });
    }
  });

  test("turning deep sleep off warns about power and saves @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Power");
    await page.getByLabel("Enable Deep Sleep").uncheck();
    await expect(page.getByText("Power Consumption Notice")).toBeVisible();
    await page.getByLabel("Show a low battery badge on the picture").uncheck();
    await expect(page.locator(".v-slider", { hasText: "Low battery threshold" })).toHaveClass(
      /v-input--disabled/
    );
    const patch = nextConfigPatch(page);
    await saveSettings(page);

    expect(await patch).toEqual({ deep_sleep_enabled: false, low_battery_indicator: false });
    expect((await mock.state()).config.deep_sleep_enabled).toBe(false);
  });
});

test.describe("settings: Home Assistant", () => {
  test("the Home Assistant URL round-trips", async ({ page, frame }) => {
    const before = await frame.config();
    await openApp(page);
    await openSettingsTab(page, "Home Assistant");
    const field = page.getByLabel("Home Assistant URL");
    await expect(field).toHaveValue(before.ha_url);

    const url = "http://homeassistant.local:8123";
    const target = before.ha_url === url ? "http://ha.lan:8123" : url;
    await field.fill(target);
    const patch = nextConfigPatch(page);
    try {
      await saveSettings(page);
      expect(await patch).toEqual({ ha_url: target });
      expect((await frame.config()).ha_url).toBe(target);
    } finally {
      await frame.patchConfig({ ha_url: before.ha_url });
    }
  });
});
