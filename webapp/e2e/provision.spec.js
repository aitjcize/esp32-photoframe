import { expect, selectOption, test } from "./support/fixtures.js";

// The setup page the frame serves from its own hotspot
test.use({ timezoneId: "Asia/Taipei" });

test.describe("WiFi setup page @mock", () => {
  test.use({ frameMode: "provision" });

  async function openSetup(page) {
    const scanned = page.waitForResponse((r) => r.url().endsWith("/api/wifi/scan"));
    const info = page.waitForResponse((r) => r.url().endsWith("/api/provision/info"));
    await page.goto("/provision");
    await Promise.all([scanned, info]);
  }

  const ssidField = (page) => page.getByRole("combobox", { name: "WiFi Network Name (SSID)" });

  async function chooseNetwork(page, name) {
    await ssidField(page).click();
    await page.getByRole("option", { name: new RegExp(`^${name}`) }).click();
  }

  test("lists nearby networks strongest first, each once, without hidden ones", async ({
    page,
  }) => {
    await openSetup(page);
    await ssidField(page).click();
    const options = page.getByRole("option");
    await expect(options).toHaveCount(3);
    await expect(options.nth(0)).toContainText("HomeNet");
    await expect(options.nth(0)).toContainText("-48 dBm · WPA2_PSK");
    await expect(options.nth(1)).toContainText("CafeOpen");
    await expect(options.nth(2)).toContainText("Neighbour");
  });

  test("starts from the frame's current name", async ({ page, mock }) => {
    await mock.patch({ provision: { info: { device_name: "Kitchen" } } });
    await openSetup(page);
    await expect(page.getByLabel("Device Name")).toHaveValue("Kitchen");
    // DHCP without a DNS override keeps the advanced section closed
    await expect(page.getByLabel("DNS Server (optional)")).toHaveCount(0);
  });

  test("opens the advanced section for a static address", async ({ page, mock }) => {
    await mock.patch({
      provision: {
        info: {
          ip_mode: "static",
          static_ip: "10.0.0.9",
          static_gateway: "10.0.0.1",
          dns_server: "10.0.0.2",
        },
      },
    });
    await openSetup(page);
    await expect(page.getByLabel("IP Address")).toHaveValue("10.0.0.9");
    await expect(page.getByLabel("Gateway")).toHaveValue("10.0.0.1");
    await expect(page.getByLabel("DNS Server (optional)")).toHaveValue("10.0.0.2");
  });

  test("saves the network and says where to find the frame next", async ({ page, mock }) => {
    await page.clock.install();
    await openSetup(page);
    await chooseNetwork(page, "HomeNet");
    await page.getByLabel("WiFi Password").fill("hunter22");
    await page.getByLabel("Device Name").fill("Living Room");
    await page.getByRole("button", { name: "Connect to WiFi" }).click();

    await expect(page.getByText('attempt to connect to "HomeNet"')).toBeVisible();
    expect((await mock.state()).provision.saved).toMatchObject({
      ssid: "HomeNet",
      password: "hunter22",
      deviceName: "Living Room",
      ipMode: "dhcp",
      dnsServer: "",
      timezone: "CST-8",
    });
    // the page adds the next step once the frame has had time to restart
    await page.clock.fastForward(3_000);
    await expect(page.getByText("http://living-room.local")).toBeVisible();
  });

  test("standalone hotspot asks only for a name and saves the mode (#90)", async ({
    page,
    mock,
  }) => {
    await openSetup(page);
    await page.getByRole("button", { name: "Hotspot", exact: true }).click();
    await expect(ssidField(page)).toHaveCount(0);
    await expect(page.getByLabel("WiFi Password")).toHaveCount(0);
    await page.getByLabel("Device Name").fill("Booth");
    await page.getByRole("button", { name: "Use Hotspot" }).click();

    await expect(page.getByText("Hotspot mode set!")).toBeVisible();
    expect((await mock.state()).provision.saved).toEqual({
      mode: "hotspot",
      deviceName: "Booth",
      timezone: "CST-8",
    });
  });

  test("a typed network name works as well as a picked one", async ({ page, mock }) => {
    await openSetup(page);
    await ssidField(page).fill("CafeOpen");
    await page.getByRole("button", { name: "Connect to WiFi" }).click();
    await expect(page.getByText("Credentials saved!")).toBeVisible();
    expect((await mock.state()).provision.saved.ssid).toBe("CafeOpen");
  });

  test("a wrong password says the connection failed", async ({ page, mock }) => {
    await openSetup(page);
    await chooseNetwork(page, "HomeNet");
    await page.getByLabel("WiFi Password").fill("nope");
    await page.getByRole("button", { name: "Connect to WiFi" }).click();

    await expect(
      page.getByText("WiFi Connection Failed. Please check your password")
    ).toBeVisible();
    expect((await mock.state()).provision.saved).toBeNull();
    // the form can be used again
    await expect(page.getByLabel("WiFi Password")).toBeEnabled();
  });

  test("a static address the frame cannot parse is an error", async ({ page, mock }) => {
    await openSetup(page);
    await chooseNetwork(page, "HomeNet");
    await page.getByLabel("WiFi Password").fill("hunter22");
    await page.getByRole("button", { name: /Advanced network settings/ }).click();
    await selectOption(page, "IP Configuration", "Static IP");
    await page.getByLabel("IP Address").fill("10.0.0.300");
    await page.getByLabel("Gateway").fill("10.0.0.1");
    await page.getByRole("button", { name: "Connect to WiFi" }).click();

    await expect(page.getByText("An error occurred. Please try again.")).toBeVisible();
    expect((await mock.state()).provision.saved).toBeNull();
  });

  test("rescans on request", async ({ page, mock }) => {
    await openSetup(page);
    await mock.patch({
      provision: { aps: [{ ssid: "NewRouter", rssi: -30, auth: "WPA3_PSK" }] },
    });
    const rescanned = page.waitForResponse((r) => r.url().endsWith("/api/wifi/scan"));
    await page.locator(".v-combobox").getByRole("button").click();
    await rescanned;
    await ssidField(page).click();
    await expect(page.getByRole("option")).toHaveText([/NewRouter/]);
  });

  test("keeps the hotspot alive while the page is open", async ({ page, mock }) => {
    await page.clock.install();
    await openSetup(page);
    await page.clock.runFor(61_000);
    await expect
      .poll(async () => (await mock.requests({ method: "GET", path: "/api/keep_alive" })).length)
      .toBe(1);
  });

  test.describe("on a board that takes more than one panel", () => {
    test.use({ profile: "ee04" });

    test("asks nothing about the panel: the web flasher chose it", async ({ page }) => {
      await openSetup(page);
      await expect(page.getByLabel("Device Name")).toBeVisible();
      await expect(page.getByRole("combobox", { name: "Panel" })).toHaveCount(0);
      await chooseNetwork(page, "HomeNet");
      await page.getByLabel("WiFi Password").fill("hunter22");
      const save = page.waitForRequest((r) => r.method() === "POST" && r.url().endsWith("/save"));
      await page.getByRole("button", { name: "Connect to WiFi" }).click();
      const sent = new URLSearchParams((await save).postData());
      expect(sent.get("ssid")).toBe("HomeNet");
      expect(sent.has("panel")).toBe(false);
    });
  });
});
