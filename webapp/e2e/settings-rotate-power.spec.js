import {
  expect,
  nextConfigPatch,
  openApp,
  openSettingsTab,
  saveSettings,
  selectOption,
  test,
} from "./support/fixtures.js";

const saveButton = (page) => page.getByRole("button", { name: "Save settings" });
const thresholdSlider = (page) => page.getByRole("slider", { name: "Low battery threshold" });

test.describe("settings: Auto rotate", () => {
  test("loading the frame's schedule does not count as an edit", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await expect(page.getByText("Schedule 1", { exact: true })).toBeVisible();
    await expect(page.getByText("Upcoming rotations")).toBeVisible();

    // A rule the builder would write differently must not be re-sent
    await saveButton(page).click();
    await expect(page.getByText("No changes to save")).toBeVisible();
  });

  test("saves a hand-written cron rule @mock", async ({ page, mock }) => {
    const [before] = (await mock.state()).config.rotate_schedules;
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await page.getByRole("button", { name: "Edit schedule" }).click();
    await page.getByRole("button", { name: "Advanced (cron)" }).click();
    await page.getByLabel("Cron expressions").fill("*/30 8-22 1-5");
    await page.getByRole("button", { name: "Done" }).click();
    const patch = nextConfigPatch(page);
    await saveSettings(page);

    expect(await patch).toEqual({
      rotate_schedules: [{ ...before, cron: ["*/30 8-22 1-5"] }],
    });
    expect((await mock.state()).config.rotate_cron).toEqual(["*/30 8-22 1-5"]);
  });

  test("a schedule of its own URL keeps its settings in the schedule @mock", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    // No device-wide image source: every setting is a schedule's
    await expect(page.getByText("Pictures")).toHaveCount(0);
    await page.getByRole("button", { name: "Add schedule" }).click();
    const dialog = page.getByTestId("schedule-dialog");
    const source = dialog.getByRole("combobox", { name: "Source", exact: true });
    await source.focus();
    await source.press("Enter");
    await page.getByRole("option", { name: "URL", exact: true }).click();
    await dialog.getByLabel("Image URL").fill("http://ha.local/dash.png");
    await dialog.getByLabel("Access token").fill("tok");
    await dialog.getByLabel("Custom header name").fill("X-API-Key");
    await dialog.getByLabel("Custom header value").fill("abc");
    await dialog.getByLabel("Save downloaded images to Downloads album").uncheck();
    await dialog.getByRole("button", { name: "Done" }).click();
    await expect(page.getByText("· URL: ha.local")).toBeVisible();
    const patch = nextConfigPatch(page);
    await saveSettings(page);

    const sent = (await patch).rotate_schedules;
    expect(Object.keys(await patch)).toEqual(["rotate_schedules"]);
    expect(sent).toHaveLength(2);
    expect(sent[1]).toMatchObject({
      source: "url",
      url: "http://ha.local/dash.png",
      access_token: "tok",
      http_header_key: "X-API-Key",
      http_header_value: "abc",
      save_downloaded_images: false,
      manage_config: false,
    });
    expect(sent[1].id).toMatch(/^[0-9a-f]{8}$/);
    // The frame keeps the id the page chose
    const config = (await mock.state()).config;
    expect(config.rotate_schedules[1]).toEqual(sent[1]);
    expect(config.rotate_cron).toHaveLength(2);
    // The first schedule's settings stay what older clients read
    expect(config.rotation_mode).toBe("storage");
  });

  test("an invalid cron rule can't be saved @mock", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await page.getByRole("button", { name: "Edit schedule" }).click();
    await page.getByRole("button", { name: "Advanced (cron)" }).click();
    await page.getByLabel("Cron expressions").fill("61 * *");

    await expect(page.getByText("Invalid cron expression")).toBeVisible();
    await expect(page.getByRole("button", { name: "Done" })).toBeDisabled();
  });

  test("a second schedule adds a rule @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await page.getByRole("button", { name: "Add schedule" }).click();
    await page.getByRole("button", { name: "Done" }).click();
    await expect(page.getByText("Schedule 2")).toBeVisible();
    await saveSettings(page);

    await expect.poll(async () => (await mock.state()).config.rotate_cron.length).toBe(2);
  });

  test("turning it off saves auto_rotate false @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await page.getByLabel("Auto rotate").uncheck();
    // Nothing under it applies while it's off
    await expect(page.getByText("Schedule 1")).toHaveCount(0);
    await saveSettings(page);

    await expect.poll(async () => (await mock.state()).config.auto_rotate).toBe(false);
  });

  // Edits the first schedule into a URL one
  async function urlSchedule(page, url) {
    await page.getByRole("button", { name: "Edit schedule" }).click();
    const dialog = page.getByTestId("schedule-dialog");
    const source = dialog.getByRole("combobox", { name: "Source", exact: true });
    await source.focus();
    await source.press("Enter");
    await page.getByRole("option", { name: "URL", exact: true }).click();
    await dialog.getByLabel("Image URL").fill(url);
    return dialog;
  }

  test("schedules on one server share its manage switch @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    const dialog = await urlSchedule(page, "http://srv:9607/image/a");
    await dialog.getByRole("button", { name: "Done" }).click();
    // A second schedule on the same server lets it manage the frame
    await page.getByRole("button", { name: "Add schedule" }).click();
    await dialog.getByLabel("Image URL").fill("http://srv:9607/image/b");
    const manage = dialog.getByLabel("Let this server manage the frame's settings");
    await expect(dialog.getByText("Applies to every schedule using this server.")).toBeVisible();
    await manage.check();
    await dialog.getByRole("button", { name: "Done" }).click();

    await page.getByRole("button", { name: "Edit schedule" }).first().click();
    await expect(manage).toBeChecked();
    await dialog.getByRole("button", { name: "Done" }).click();
    await saveSettings(page);
    await expect
      .poll(async () => (await mock.state()).config.rotate_schedules.map((s) => s.manage_config))
      .toEqual([true, true]);
  });

  test("a self-signed HTTPS server is pinned and can be trusted again @mock", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    const dialog = await urlSchedule(page, "https://self-signed.lan/photo");
    await expect(dialog.getByText("Save the URL first.")).toBeVisible();
    await expect(dialog.getByRole("button", { name: "Trust certificate" })).toBeDisabled();
    await dialog.getByRole("button", { name: "Done" }).click();
    await saveSettings(page);
    expect((await mock.state()).config).toMatchObject({
      ca_cert_set: true,
      ca_cert_server: "https://self-signed.lan/photo",
    });

    // The pin shows after the next load
    await mock.patch({ config: { last_fetch_error: "Server certificate not trusted" } });
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await expect(page.getByText("Last fetch error: Server certificate not trusted")).toBeVisible();
    await page.getByRole("button", { name: "Edit schedule" }).click();
    await expect(page.getByText("Certificate pinned")).toBeVisible();

    await page.getByRole("button", { name: "Trust certificate" }).click();
    await expect(page.getByText("Certificate pinned.")).toBeVisible();
    expect((await mock.state()).config.last_fetch_error).toBe("");
    await page.getByRole("button", { name: "Cancel" }).click();
    await expect(page.getByText("Last fetch error:")).toHaveCount(0);
  });

  test("two self-signed servers each keep their own pin @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    const dialog = await urlSchedule(page, "https://a.self-signed.lan/photo");
    await dialog.getByRole("button", { name: "Done" }).click();
    await page.getByRole("button", { name: "Add schedule" }).click();
    await dialog.getByLabel("Image URL").fill("https://b.self-signed.lan/photo");
    await dialog.getByRole("button", { name: "Done" }).click();
    await saveSettings(page);
    await expect
      .poll(async () => (await mock.state()).config.ca_cert_servers)
      .toEqual(["https://a.self-signed.lan/photo", "https://b.self-signed.lan/photo"]);

    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    for (const i of [0, 1]) {
      await page.getByRole("button", { name: "Edit schedule" }).nth(i).click();
      await expect(dialog.getByText("Certificate pinned")).toBeVisible();
      await dialog.getByRole("button", { name: "Cancel" }).click();
    }
  });

  test("an HTTPS server the frame cannot reach is refused with the reason @mock", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    const dialog = await urlSchedule(page, "https://unreachable.example/photo");
    await dialog.getByRole("button", { name: "Done" }).click();
    await saveSettings(page);

    await expect(page.getByText("Failed to pin TLS certificate for image URL")).toBeVisible();
    // The schedules change as one: none of it applied
    expect((await mock.state()).config.rotate_schedules[0]).toMatchObject({
      source: "storage",
      url: "",
    });
  });
});

// Firmware before #180: one image source for every rule
test.describe("settings: Auto rotate on a frame before schedules @mock", () => {
  test("URL mode stores the URL and its request headers", async ({ page, mock }) => {
    await mock.patch({ legacyFirmware: true });
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await selectOption(page, "Source", "URL");
    await page.getByLabel("Image URL").fill("http://server.lan:9607/image/immich");
    await page.getByLabel("Access token").fill("tok");
    await page.getByLabel("Custom header name").fill("X-API-Key");
    await page.getByLabel("Custom header value").fill("abc");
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

  test("a schedule edit is sent as rotate_cron", async ({ page, mock }) => {
    await mock.patch({ legacyFirmware: true });
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await page.getByRole("button", { name: "Edit schedule" }).click();
    // No per-schedule source on this frame
    await expect(page.getByTestId("schedule-dialog").getByLabel("Image URL")).toHaveCount(0);
    await page.getByRole("button", { name: "Advanced (cron)" }).click();
    await page.getByLabel("Cron expressions").fill("0 7 *");
    await page.getByRole("button", { name: "Done" }).click();
    const patch = nextConfigPatch(page);
    await saveSettings(page);

    expect((await patch).rotate_cron).toEqual(["0 7 *"]);
  });
});

test.describe("settings: Auto rotate without storage @mock", () => {
  test.use({ profile: "photopainter-nosd" });

  test("only offers URL rotation", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Auto rotate");
    await page.getByRole("button", { name: "Edit schedule" }).click();
    const dialog = page.getByTestId("schedule-dialog");
    // Nothing to choose: the schedule fetches its URL
    await expect(dialog.getByRole("combobox", { name: "Source", exact: true })).toHaveCount(0);
    await expect(dialog.getByLabel("Image URL")).toBeVisible();
    await expect(dialog.getByLabel("Save downloaded images to Downloads album")).toHaveCount(0);
  });
});

test.describe("settings: Power", () => {
  test("a built-in Bluetooth radio has no external wiring options @mock", async ({
    page,
    mock,
  }) => {
    await mock.patch({
      config: {
        bt_wake_builtin: true,
        bt_wake_enabled: false,
        bt_wake_gpio: 3,
        bt_wake_pins: [3],
        bt_wake_mac: "",
      },
    });
    await openApp(page);
    await openSettingsTab(page, "Power");
    await page.getByLabel("Bluetooth wake", { exact: true }).check();
    await expect(page.getByText(/built-in Bluetooth radio/)).toBeVisible();
    await expect(page.getByText("Wake GPIO")).toHaveCount(0);
    await expect(page.getByText("Bluetooth module", { exact: true })).toHaveCount(0);
    await expect(page.getByText(/open-drain inverter/)).toHaveCount(0);
    await page.getByLabel("Module Bluetooth address (optional)").fill("AA:BB:CC:DD:EE:FF");
    const patch = nextConfigPatch(page);
    await saveSettings(page);
    expect(await patch).toEqual({ bt_wake_enabled: true, bt_wake_mac: "AA:BB:CC:DD:EE:FF" });
  });

  test("Bluetooth wake defaults to the board button and accepts a dedicated GPIO @mock", async ({
    page,
    mock,
  }) => {
    await mock.patch({
      config: { bt_wake_enabled: false, bt_wake_gpio: 5, bt_wake_mac: "", bt_wake_pins: [5, 14] },
    });
    await openApp(page);
    await openSettingsTab(page, "Power");
    await page.getByLabel("Bluetooth wake", { exact: true }).check();
    await expect(page.getByText("Wake button (GPIO 5)")).toBeVisible();
    await selectOption(page, "Wake GPIO", "GPIO 14");
    await page.getByLabel("Module Bluetooth address (optional)").fill("aa:bb:cc:dd:ee:ff");
    await expect(page.getByText(/short high pulse/)).toBeVisible();
    const patch = nextConfigPatch(page);
    await saveSettings(page);
    expect(await patch).toEqual({
      bt_wake_enabled: true,
      bt_wake_gpio: 14,
      bt_wake_mac: "AA:BB:CC:DD:EE:FF",
    });
    expect((await mock.state()).config.bt_wake_gpio).toBe(14);
  });

  test("switching to a LINK module clears the previous target and survives reload @mock", async ({
    page,
    mock,
  }) => {
    await mock.patch({
      config: {
        bt_wake_enabled: true,
        bt_wake_mode: "pulse",
        bt_wake_gpio: 5,
        bt_wake_mac: "AA:BB:CC:DD:EE:FF",
        bt_wake_pins: [5, 14],
      },
    });
    await openApp(page);
    await openSettingsTab(page, "Power");
    await selectOption(page, "Bluetooth module", "Newbit XY-MBO6BA · LINK");
    await expect(page.getByText(/Any Bluetooth connection/)).toBeVisible();
    await expect(page.getByText(/Never connect LINK directly/)).toBeVisible();
    await expect(page.getByLabel("Module Bluetooth address (optional)")).toHaveValue("");
    const patch = nextConfigPatch(page);
    await saveSettings(page);
    expect(await patch).toEqual({ bt_wake_mode: "link", bt_wake_mac: "" });
    await page.reload();
    await openSettingsTab(page, "Power");
    await expect(page.getByText(/Any Bluetooth connection/)).toBeVisible();
  });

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
    await page.getByLabel("Deep sleep").uncheck();
    await expect(page.getByText("Power consumption notice")).toBeVisible();
    await page.getByLabel("Low battery badge").uncheck();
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
    await openSettingsTab(page, "Network");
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

  test("the status update URL round-trips, and must be a web address", async ({ page, frame }) => {
    const before = await frame.config();
    test.skip(!("status_url" in before), "firmware without status updates");
    await openApp(page);
    await openSettingsTab(page, "Network");
    const field = page.getByLabel("Status update URL");
    await expect(field).toHaveValue(before.status_url);

    const target = "http://nas.lan:9607/api/frame-status?key=1";
    try {
      await field.fill(` ${target} `);
      const patch = nextConfigPatch(page);
      await saveSettings(page);
      expect(await patch).toEqual({ status_url: target });
      expect((await frame.config()).status_url).toBe(target);
      const refused = await page.request.patch("/api/config", { data: { status_url: "nas/x" } });
      expect(refused.ok()).toBe(false);
      expect((await frame.config()).status_url).toBe(target);
    } finally {
      await frame.patchConfig({ status_url: before.status_url });
    }
  });
});
