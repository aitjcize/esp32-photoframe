import {
  expect,
  nextConfigPatch,
  openApp,
  saveSettings,
  selectOption,
  test,
} from "./support/fixtures.js";

const saveButton = (page) => page.getByRole("button", { name: "Save Settings" });
const openAdvanced = (page) => page.getByRole("button", { name: "Advanced", exact: true }).click();

test.describe("settings: General", () => {
  test("shows what the frame has configured", async ({ page, frame }) => {
    const config = await frame.config();
    await openApp(page);

    await expect(page.getByLabel("Device Name")).toHaveValue(config.device_name);
    await expect(page.getByLabel("WiFi SSID")).toHaveValue(config.wifi_ssid);
    // never filled in from the frame
    await expect(page.getByLabel("WiFi Password")).toHaveValue("");
    await expect(page.getByText(`POSIX TZ rule: ${config.timezone}`)).toBeVisible();
    await expect(page.getByLabel("Device Time")).toHaveValue(/^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d$/);
  });

  test("sends only the changed field and the frame keeps it", async ({ page, frame }) => {
    const before = await frame.config();
    await openApp(page);
    await openAdvanced(page);

    const ntp = before.ntp_server === "time.google.com" ? "pool.ntp.org" : "time.google.com";
    await page.getByLabel("NTP Server").fill(ntp);
    const patch = nextConfigPatch(page);
    try {
      await saveSettings(page);
      expect(await patch).toEqual({ ntp_server: ntp });
      await expect(page.getByText("Settings saved successfully")).toBeVisible();
      expect((await frame.config()).ntp_server).toBe(ntp);
    } finally {
      await frame.patchConfig({ ntp_server: before.ntp_server });
    }
  });

  test("saving with no edits sends nothing @mock", async ({ page, mock }) => {
    await openApp(page);
    await saveButton(page).click();
    await expect(page.getByText("No changes to save")).toBeVisible();
    expect(await mock.requests({ method: "PATCH", path: "/api/config" })).toEqual([]);
  });

  test("renames the frame @mock", async ({ page, mock }) => {
    await openApp(page);
    await page.getByLabel("Device Name").fill("Hallway");
    await saveSettings(page);
    await expect(page.getByText("Settings saved successfully")).toBeVisible();
    await expect(page).toHaveTitle("Hallway");
    expect((await mock.state()).config.device_name).toBe("Hallway");
  });

  test("picks a time zone by name and stores its POSIX rule @mock", async ({ page, mock }) => {
    await openApp(page);
    const zone = page.getByRole("combobox", { name: "Time zone" });
    await zone.focus();
    await zone.press("ControlOrMeta+a");
    await zone.pressSequentially("Europe/Berl");
    await page.getByRole("option", { name: "Europe/Berlin" }).click();
    await expect(page.getByText("POSIX TZ rule: CET-1CEST,M3.5.0,M10.5.0/3")).toBeVisible();

    await saveSettings(page);
    await expect
      .poll(async () => (await mock.state()).config.timezone)
      .toBe("CET-1CEST,M3.5.0,M10.5.0/3");
  });

  test("a hand-written rule the frame cannot store blocks saving @mock", async ({ page }) => {
    await openApp(page);
    await page.getByRole("button", { name: "Advanced: POSIX TZ rule" }).click();
    await page.getByLabel("POSIX TZ rule").fill("CET-1CEST,M3.5.0,M10.5.0/3 ☀");
    await expect(page.getByText("Time zone rule must be printable ASCII")).toBeVisible();
    await expect(saveButton(page)).toBeDisabled();

    await page.getByLabel("POSIX TZ rule").fill("UTC-8");
    await expect(saveButton(page)).toBeEnabled();
    await expect(page.getByText("Fixed offset UTC+8")).toBeAttached();
  });

  test("syncs the clock from NTP and shows the frame's time @mock", async ({ page, mock }) => {
    await mock.patch({ time: { wallClock: "2031-01-02 03:04:05", timestamp: 1925089445 } });
    await openApp(page);
    await page.locator(".v-field", { hasText: "Device Time" }).getByRole("button").click();

    await expect(page.getByLabel("Device Time")).toHaveValue(/^2031-01-02 03:04:0\d$/);
    expect(await mock.requests({ method: "POST", path: "/api/time/sync" })).toHaveLength(1);
  });

  test("sets a static address under Advanced @mock", async ({ page, mock }) => {
    await openApp(page);
    await openAdvanced(page);
    await selectOption(page, "IP Configuration", "Static IP");
    await page.getByLabel("IP Address").fill("192.168.1.50");
    await page.getByLabel("Gateway").fill("192.168.1.1");
    await page.getByLabel("DNS Server").fill("1.1.1.1");
    await saveSettings(page);

    await expect(page.getByText("Settings saved successfully")).toBeVisible();
    const { config } = await mock.state();
    expect(config).toMatchObject({
      ip_mode: "static",
      static_ip: "192.168.1.50",
      static_netmask: "255.255.255.0",
      static_gateway: "192.168.1.1",
      dns_server: "1.1.1.1",
    });
  });

  test("shows the frame's reason when it refuses a value @mock", async ({ page, mock }) => {
    await openApp(page);
    await openAdvanced(page);
    await selectOption(page, "IP Configuration", "Static IP");
    await page.getByLabel("IP Address").fill("192.168.1.300");
    await page.getByLabel("Gateway").fill("192.168.1.1");
    await saveSettings(page);

    await expect(page.getByText("Invalid static IP address")).toBeVisible();
    expect((await mock.state()).config.ip_mode).toBe("dhcp");
  });

  test("orientation, rotation and mirroring are saved together @mock", async ({ page, mock }) => {
    await openApp(page);
    await selectOption(page, "Display Orientation", "Portrait (480×800)");
    await selectOption(page, "Display Rotation (deg)", "0°");
    await openAdvanced(page);
    await page.getByLabel("Mirror the picture left to right").check();
    const patch = nextConfigPatch(page);
    await saveSettings(page);

    expect(await patch).toEqual({
      display_orientation: "portrait",
      display_rotation_deg: 0,
      display_mirror: true,
    });
    const { config } = await mock.state();
    expect([
      config.display_orientation,
      config.display_rotation_deg,
      config.display_mirror,
    ]).toEqual(["portrait", 0, true]);
  });
});

test.describe("settings: device password @mock", () => {
  test("switching it on without a password is refused before anything is sent", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openAdvanced(page);
    await page.getByLabel("Require a password for this device's web interface").check();
    await saveButton(page).click();

    await expect(page.getByText("Enter a password to require one for this device")).toBeVisible();
    expect(await mock.requests({ method: "PATCH" })).toEqual([]);
  });

  test("a password over 63 bytes is refused in the browser", async ({ page, mock }) => {
    await openApp(page);
    await openAdvanced(page);
    await page.getByLabel("Require a password for this device's web interface").check();
    // 16 characters, 64 bytes of UTF-8
    await page.getByLabel("Password", { exact: true }).fill("🔒".repeat(16));
    await saveButton(page).click();

    await expect(page.getByText("Device password is too long (max 63 bytes)")).toBeVisible();
    expect(await mock.requests({ method: "PATCH" })).toEqual([]);
  });

  test("once set, the frame wants it on every request", async ({ page, mock, browser }) => {
    await openApp(page);
    await openAdvanced(page);
    await page.getByLabel("Require a password for this device's web interface").check();
    await page.getByLabel("Password", { exact: true }).fill("s3cret");
    const patch = nextConfigPatch(page);
    await saveSettings(page);
    expect(await patch).toEqual({ http_password: "s3cret" });
    expect((await mock.state()).httpPassword).toBe("s3cret");

    const anonymous = await page.request.get("/api/config");
    expect(anonymous.status()).toBe(401);
    expect(anonymous.headers()["www-authenticate"]).toBe('Basic realm="ESP32 PhotoFrame"');
    expect(await anonymous.json()).toEqual({ error: "authentication required" });

    // Any user name: the password is the whole credential
    const context = await browser.newContext({
      httpCredentials: { username: "anyone", password: "s3cret" },
    });
    const authed = await context.newPage();
    await openApp(authed);
    await openAdvanced(authed);
    await expect(authed.getByLabel("Password (set — leave blank to keep)")).toBeVisible();

    // Turning it off again clears it on the frame
    await authed.getByLabel("Require a password for this device's web interface").uncheck();
    const cleared = nextConfigPatch(authed);
    await saveSettings(authed);
    expect(await cleared).toEqual({ http_password: "" });
    expect((await mock.state()).httpPassword).toBe("");
    await context.close();
  });

  test("WiFi and the password cannot change in one save", async ({ page, mock }) => {
    await openApp(page);
    await page.getByLabel("WiFi SSID").fill("OfficeNet");
    await openAdvanced(page);
    await page.getByLabel("Require a password for this device's web interface").check();
    await page.getByLabel("Password", { exact: true }).fill("s3cret");
    await saveButton(page).click();

    await expect(
      page.getByText("Change WiFi and the device password in separate saves")
    ).toBeVisible();
    expect(await mock.requests({ method: "PATCH" })).toEqual([]);
  });
});

test.describe("settings: WiFi network @mock @destructive", () => {
  test("moves to a network the frame can join", async ({ page, mock }) => {
    await openApp(page);
    await page.getByLabel("WiFi SSID").fill("OfficeNet");
    await page.getByLabel("WiFi Password").fill("office-pass");
    const patch = nextConfigPatch(page);
    await saveButton(page).click();

    expect(await patch).toEqual({ wifi_ssid: "OfficeNet", wifi_password: "office-pass" });
    await expect(page.getByText("WiFi settings updated successfully")).toBeVisible({
      timeout: 15_000,
    });
    expect((await mock.state()).config.wifi_ssid).toBe("OfficeNet");
  });

  test("reports that the frame went back to its old network", async ({ page, mock }) => {
    await openApp(page);
    await page.getByLabel("WiFi SSID").fill("OfficeNet");
    await page.getByLabel("WiFi Password").fill("wrong");
    await saveButton(page).click();

    await expect(page.getByText("Device reverted to previous network")).toBeVisible({
      timeout: 15_000,
    });
    expect((await mock.state()).config.wifi_ssid).toBe("HomeNet");
    await expect(page.getByLabel("WiFi SSID")).toHaveValue("HomeNet");
  });
});
