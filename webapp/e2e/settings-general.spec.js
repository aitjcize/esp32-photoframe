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
// The Network tab's WiFi card (#90)
const wifiCard = (page) => page.locator(".wifi-settings");
const openNetwork = (page) => openSettingsTab(page, "Network");

test.describe("settings: General", () => {
  test("shows what the frame has configured", async ({ page, frame }) => {
    const config = await frame.config();
    await openApp(page);

    await expect(page.getByLabel("Frame name")).toHaveValue(config.device_name);
    await expect(page.getByText(`POSIX TZ rule: ${config.timezone}`)).toBeVisible();
    await expect(page.getByLabel("Frame time")).toHaveValue(/^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d$/);

    await openNetwork(page);
    const wifi = wifiCard(page);
    await expect(wifi.getByText("Home WiFi")).toBeVisible();
    await expect(wifi.getByText(config.wifi_ssid, { exact: true })).toBeVisible();
    await expect(page.getByLabel("NTP server")).toHaveValue(config.ntp_server);
    await expect(page.getByLabel("Home Assistant URL")).toHaveValue(config.ha_url);
  });

  test("sends only the changed field and the frame keeps it", async ({ page, frame }) => {
    const before = await frame.config();
    await openApp(page);
    await openNetwork(page);

    const ntp = before.ntp_server === "time.google.com" ? "pool.ntp.org" : "time.google.com";
    await page.getByLabel("NTP server").fill(ntp);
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

  test("Save works only while something is changed @mock", async ({ page, mock }) => {
    await openApp(page);
    const name = page.getByLabel("Frame name");
    const before = await name.inputValue();
    await expect(saveButton(page)).toBeDisabled();
    await name.fill("Hallway");
    await expect(saveButton(page)).toBeEnabled();
    await name.fill(before);
    await expect(saveButton(page)).toBeDisabled();
    expect(await mock.requests({ method: "PATCH", path: "/api/config" })).toEqual([]);
    await name.fill("Hallway");
    await saveSettings(page);
    await expect(saveButton(page)).toBeDisabled();
  });

  test("renames the frame @mock", async ({ page, mock }) => {
    await openApp(page);
    await page.getByLabel("Frame name").fill("Hallway");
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
    await page.getByLabel("POSIX TZ rule", { exact: true }).fill("CET-1CEST,M3.5.0,M10.5.0/3 ☀");
    await expect(page.getByText("Time zone rule must be printable ASCII")).toBeVisible();
    await expect(saveButton(page)).toBeDisabled();

    await page.getByLabel("POSIX TZ rule", { exact: true }).fill("UTC-8");
    await expect(saveButton(page)).toBeEnabled();
    await expect(page.getByText("Fixed offset UTC+8")).toBeAttached();
  });

  test("syncs the clock from NTP and shows the frame's time @mock", async ({ page, mock }) => {
    await mock.patch({ time: { wallClock: "2031-01-02 03:04:05", timestamp: 1925089445 } });
    await openApp(page);
    await page.locator(".v-field", { hasText: "Frame time" }).getByRole("button").click();

    await expect(page.getByLabel("Frame time")).toHaveValue(/^2031-01-02 03:04:0\d$/);
    expect(await mock.requests({ method: "POST", path: "/api/time/sync" })).toHaveLength(1);
  });

  test("scans for WiFi networks only once asked to change it @mock", async ({ page, mock }) => {
    await openApp(page);
    await openNetwork(page);
    await expect(wifiCard(page).getByText("Home WiFi")).toBeVisible();
    expect(await mock.requests({ path: "/api/wifi/scan" })).toEqual([]);

    await wifiCard(page).getByRole("button", { name: "Change" }).click();
    const picker = wifiCard(page).getByRole("combobox", { name: "WiFi network name (SSID)" });
    await picker.click();
    await page.getByRole("option", { name: /^CafeOpen/ }).click();
    await expect(picker).toHaveValue("CafeOpen");
    // never filled in from the frame
    await expect(wifiCard(page).getByLabel("WiFi password")).toHaveValue("");
  });

  test("switches the frame to a standalone hotspot once confirmed (#90) @mock", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openNetwork(page);
    await wifiCard(page).getByRole("button", { name: "Change" }).click();
    await wifiCard(page).getByRole("button", { name: "Hotspot", exact: true }).click();
    await page.getByRole("button", { name: "Switch to hotspot" }).click();
    await page.getByRole("dialog").getByRole("button", { name: "Switch" }).click();
    await expect(page.getByText("restarting in hotspot mode")).toBeVisible();
    await expect(page.getByText("mockhotspot2")).toBeVisible();
    await expect(page.getByAltText("QR code to join the frame's hotspot")).toBeVisible();
    expect((await mock.state()).config.wifi_mode).toBe("hotspot");
  });

  test("a hotspot frame joins a network only when it can (#90) @mock", async ({ page, mock }) => {
    await mock.patch({ config: { wifi_mode: "hotspot" } });
    await openApp(page);
    await openNetwork(page);
    const card = wifiCard(page);
    await expect(card.getByText(/^PhotoFrame - /)).toBeVisible();
    await card.getByRole("button", { name: "Change" }).click();
    await card.getByRole("button", { name: "Home WiFi" }).click();
    await card.getByRole("combobox", { name: "WiFi network name (SSID)" }).fill("HomeNet");
    await card.getByLabel("WiFi password").fill("wrong");
    await card.getByRole("button", { name: "Switch to home WiFi" }).click();
    await expect(card.getByText("Could not join that network.")).toBeVisible();
    expect((await mock.state()).config.wifi_mode).toBe("hotspot");

    await card.getByLabel("WiFi password").fill("hunter22");
    await card.getByRole("button", { name: "Switch to home WiFi" }).click();
    await expect(card.getByText('Joined "HomeNet"')).toBeVisible();
    const { config } = await mock.state();
    expect(config.wifi_mode).toBe("sta");
    expect(config.wifi_ssid).toBe("HomeNet");
  });

  test("a hotspot frame takes this device's clock (#90) @mock", async ({ page, mock }) => {
    await mock.patch({ config: { wifi_mode: "hotspot" } });
    await openApp(page);
    await expect
      .poll(async () => (await mock.requests({ method: "POST", path: "/api/time" })).length)
      .toBe(1);
    const now = Math.floor(Date.now() / 1000);
    expect(Math.abs((await mock.state()).time.timestamp - now)).toBeLessThan(120);
  });

  test("sets a static address @mock", async ({ page, mock }) => {
    await openApp(page);
    await openNetwork(page);
    await selectOption(page, "IP configuration", "Static");
    await page.getByLabel("IP address").fill("192.168.1.50");
    await page.getByLabel("Gateway").fill("192.168.1.1");
    await page.getByLabel("DNS server").fill("1.1.1.1");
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
    await openNetwork(page);
    await selectOption(page, "IP configuration", "Static");
    await page.getByLabel("IP address").fill("192.168.1.300");
    await page.getByLabel("Gateway").fill("192.168.1.1");
    await saveSettings(page);

    await expect(page.getByText("Invalid static IP address")).toBeVisible();
    expect((await mock.state()).config.ip_mode).toBe("dhcp");
  });

  test("orientation and rotation are saved together @mock", async ({ page, mock }) => {
    await openApp(page);
    await selectOption(page, "Orientation", "Portrait (480×800)");
    await page.getByLabel("Upside down").click();
    const patch = nextConfigPatch(page);
    await saveSettings(page);

    expect(await patch).toEqual({
      display_orientation: "portrait",
      display_rotation_deg: 0,
    });
    const { config } = await mock.state();
    expect([config.display_orientation, config.display_rotation_deg]).toEqual(["portrait", 0]);
  });
});

test.describe("settings: device password @mock", () => {
  test("switching it on without a password is refused before anything is sent", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openNetwork(page);
    await page.getByLabel("Password protection").check();
    await saveButton(page).click();

    await expect(page.getByText("Enter a password to require one for this frame")).toBeVisible();
    expect(await mock.requests({ method: "PATCH" })).toEqual([]);
  });

  test("a password over 63 bytes is refused in the browser", async ({ page, mock }) => {
    await openApp(page);
    await openNetwork(page);
    await page.getByLabel("Password protection").check();
    // 16 characters, 64 bytes of UTF-8
    await page.getByLabel("Password", { exact: true }).fill("🔒".repeat(16));
    await saveButton(page).click();

    await expect(page.getByText("Frame password is too long (max 63 bytes)")).toBeVisible();
    expect(await mock.requests({ method: "PATCH" })).toEqual([]);
  });

  test("once set, the frame wants it on every request", async ({ page, mock, browser }) => {
    await openApp(page);
    await openNetwork(page);
    await page.getByLabel("Password protection").check();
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
    await openNetwork(authed);
    await expect(authed.getByLabel("Password (set — leave blank to keep)")).toBeVisible();

    // Turning it off again clears it on the frame
    await authed.getByLabel("Password protection").uncheck();
    const cleared = nextConfigPatch(authed);
    await saveSettings(authed);
    expect(await cleared).toEqual({ http_password: "" });
    expect((await mock.state()).httpPassword).toBe("");
    await context.close();
  });
});

test.describe("settings: WiFi network @mock @destructive", () => {
  test("moves to a network the frame can join", async ({ page, mock }) => {
    await openApp(page);
    await openNetwork(page);
    const card = wifiCard(page);
    await card.getByRole("button", { name: "Change" }).click();
    await card.getByRole("combobox", { name: "WiFi network name (SSID)" }).fill("OfficeNet");
    await card.getByLabel("WiFi password").fill("office-pass");
    const patch = nextConfigPatch(page);
    await card.getByRole("button", { name: "Connect" }).click();

    expect(await patch).toEqual({ wifi_ssid: "OfficeNet", wifi_password: "office-pass" });
    await expect(card.getByText('The frame is on "OfficeNet"')).toBeVisible({
      timeout: 15_000,
    });
    expect((await mock.state()).config.wifi_ssid).toBe("OfficeNet");
  });

  test("reports that the frame went back to its old network", async ({ page, mock }) => {
    await openApp(page);
    await openNetwork(page);
    const card = wifiCard(page);
    await card.getByRole("button", { name: "Change" }).click();
    await card.getByRole("combobox", { name: "WiFi network name (SSID)" }).fill("OfficeNet");
    await card.getByLabel("WiFi password").fill("wrong");
    await card.getByRole("button", { name: "Connect" }).click();

    await expect(card.getByText("The frame went back to its previous network")).toBeVisible({
      timeout: 15_000,
    });
    expect((await mock.state()).config.wifi_ssid).toBe("HomeNet");
    await expect(card.getByText("HomeNet", { exact: true })).toBeVisible();
  });
});

test.describe("settings: the panel of the EE02 @mock", () => {
  test.use({ profile: "ee02-flash" });

  test("switches to 7.09 inches without a jumper warning", async ({ page, mock }) => {
    await openApp(page);
    const label = '7.09" Spectra 6 (GDEB0709E01, 1200x1600)';
    await selectOption(page, "Panel", label);
    await expect(page.getByText("jumper")).toHaveCount(0);
    await page.getByRole("button", { name: "Restart with this panel" }).click();
    await expect(page.getByText(`Driving the ${label}.`)).toBeVisible({ timeout: 10_000 });
    expect((await mock.state()).system.panel).toBe("7in09_spectra6");
  });
});

test.describe("settings: the panel of the EE04 @mock", () => {
  test.use({ profile: "ee04" });

  test("restarts the frame with the panel chosen, and the UI follows it", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    // a color panel calibrates its inks
    await expect(page.getByRole("tab", { name: "Palette" })).toBeVisible();
    await selectOption(page, "Panel", '7.5" black and white (800x480), 24-pin');
    await expect(page.getByText("Set the board's jumper to the panel's connector")).toBeVisible();
    await page.getByRole("button", { name: "Restart with this panel" }).click();

    await expect(page.getByText('Driving the 7.5" black and white (800x480).')).toBeVisible({
      timeout: 10_000,
    });
    const state = await mock.state();
    expect(state.panelChanges).toBe(1);
    expect(state.system).toMatchObject({ panel: "7in5_bw", display_type: "bw" });
    // black and white is grayscale: the gray calibration and preset
    await expect(page.getByRole("tab", { name: "Grayscale" })).toBeVisible();
    expect(Object.keys(await (await page.request.get("/api/settings/palette")).json())).toEqual([
      "black_y",
      "white_y",
      "gamma",
    ]);
    const processing = await (await page.request.get("/api/settings/processing")).json();
    expect(processing.saturation).toBe(0);
  });
});

test.describe("settings: the panel of the EE03 @mock", () => {
  test.use({ profile: "ee03" });

  test("offers the ES103TC1 that scans the other way (#161)", async ({ page, mock }) => {
    await openApp(page);
    const field = page.getByRole("combobox", { name: "Panel" });
    await field.focus();
    await field.press("Enter");
    await expect(page.getByRole("option")).toHaveText([
      '10.3" ED103TC2 (1872x1404)',
      '10.3" ES103TC1 (1872x1404)',
    ]);
    await page.getByRole("option", { name: '10.3" ES103TC1 (1872x1404)' }).click();
    // no connector to set on this board
    await expect(page.getByText("jumper")).toHaveCount(0);
    await page.getByRole("button", { name: "Restart with this panel" }).click();
    await expect(page.getByText('Driving the 10.3" ES103TC1 (1872x1404).')).toBeVisible({
      timeout: 10_000,
    });
    expect((await mock.state()).system.panel).toBe("10in3_es103tc1");
  });
});

test.describe("settings: a board built around one panel @mock", () => {
  test.use({ profile: "e1002" });

  test("asks nothing about the panel", async ({ page }) => {
    await openApp(page);
    await expect(page.getByLabel("Orientation")).toBeVisible();
    await expect(page.getByRole("combobox", { name: "Panel" })).toHaveCount(0);
  });
});

test("Tailscale enrollment stays outside generic settings @mock", async ({ page, mock }) => {
  await mock.patch({ system: { tailscale_supported: true } });
  let state = "off";
  const writes = [];
  await page.route("**/api/tailscale", (route) => {
    if (route.request().method() === "PUT") {
      writes.push(route.request().postDataJSON());
      state = "login";
      return route.fulfill({ json: { restart: true } });
    }
    return route.fulfill({ json: { state, login_url: "https://login.tailscale.com/a/example" } });
  });
  await openApp(page);
  await openNetwork(page);
  await page.getByRole("button", { name: "Enable Tailscale" }).click();
  await page.getByRole("button", { name: "Confirm and restart" }).click();
  const login = page.getByRole("link", { name: "Sign in to Tailscale" });
  await expect(login).toHaveAttribute("href", "https://login.tailscale.com/a/example", {
    timeout: 10000,
  });
  expect(writes).toEqual([{ action: "enable" }]);
  expect(await mock.requests({ method: "PATCH" })).toEqual([]);
});
