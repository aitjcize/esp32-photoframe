import { expect, openApp, test } from "./support/fixtures.js";

test.describe("main app", () => {
  test("loads the frame's state into every card", async ({ page, frame }) => {
    const info = await frame.get("/api/system-info");
    await openApp(page);

    await expect(page.locator("footer")).toContainText(`${info.project_name} ${info.version}`);
    await expect(page.getByRole("tab", { name: "Firmware" })).toBeVisible();
    // The Firmware tab replaces its placeholder with the running version
    await expect(page.getByText("Loading...", { exact: true })).toHaveCount(0);
    const hasStorage = info.sdcard_inserted || info.has_flash_storage;
    await expect(page.getByText("Albums & gallery")).toBeVisible({ visible: hasStorage });
  });

  test("names the tab and header after the device @mock", async ({ page, frame }) => {
    await frame.patchConfig({ device_name: "Living Room" });
    await openApp(page);

    await expect(page).toHaveTitle("Living Room");
    await expect(page.locator("header")).toContainText("Living Room");
  });

  test.describe("battery chip @mock", () => {
    const cases = [
      {
        name: "level while discharging",
        battery: { battery_connected: true, battery_level: 42, charging: false },
        text: /42%/,
        absent: "Charging",
      },
      {
        name: "level and charging",
        battery: { battery_connected: true, battery_level: 90, charging: true },
        text: /90%\s*Charging/,
      },
      {
        name: "no battery on USB power",
        battery: { battery_connected: false, battery_level: 0, charging: false },
        text: /No battery/,
      },
    ];
    for (const { name, battery, text, absent } of cases) {
      test(`shows the ${name}`, async ({ page, mock }) => {
        await mock.patch({ battery });
        await openApp(page);
        const header = page.locator("header");
        await expect(header).toContainText(text);
        if (absent) await expect(header).not.toContainText(absent);
      });
    }
  });

  test("rotate button shows the next picture @mock", async ({ page, mock }) => {
    await openApp(page);
    await page.getByTitle("Rotate to next image").click();

    await expect
      .poll(async () => (await mock.state()).displayed)
      .toEqual({
        source: "album",
        filepath: "Default/sunset.epdgz",
      });
  });

  test("shows the picture on the frame, and the next one when asked @mock", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    const card = page.locator(".now-showing");
    await expect(card).toContainText("No preview of this picture");
    await expect(card).toContainText(/Changes (today|tomorrow) at/);

    await card.getByRole("button", { name: "Next picture" }).click();
    const picture = card.getByAltText("The picture on the frame now");
    await expect(picture).toBeVisible();
    // Decoded, not a broken image
    await expect.poll(() => picture.evaluate((img) => img.naturalWidth)).toBe(160);
    expect((await mock.state()).displayed.filepath).toBe("Default/sunset.epdgz");
  });

  test("sleep asks first and only sleeps when confirmed @mock", async ({ page, mock }) => {
    await openApp(page);

    await page.getByTitle("Enter deep sleep").click();
    await page.getByRole("button", { name: "Cancel" }).click();
    expect((await mock.state()).sleeps).toBe(0);

    await page.getByTitle("Enter deep sleep").click();
    await page.getByRole("button", { name: "Sleep", exact: true }).click();
    await expect.poll(async () => (await mock.state()).sleeps).toBe(1);
  });

  test("tells the user which button wakes a sleeping frame @mock", async ({ page, mock }) => {
    await page.clock.install();
    await openApp(page);
    await expect(page.getByText("The frame is asleep")).toHaveCount(0);

    await mock.patch({ asleep: true });
    // The next keep-alive ping (every 30 s) goes unanswered
    await page.clock.fastForward(31_000);
    const dialog = page.getByRole("dialog");
    await expect(dialog).toContainText("The frame is asleep");
    await expect(dialog).toContainText("Press the Green Button");

    await mock.patch({ asleep: false });
    await dialog.getByRole("button", { name: "Try again" }).click();
    await expect(page.getByText("The frame is asleep")).toHaveCount(0);
  });

  test("keeps the frame awake while the page is open @mock", async ({ page, mock }) => {
    await page.clock.install();
    await openApp(page);
    await expect.poll(async () => (await mock.state()).keepAlives).toBe(1);
    await page.clock.runFor(60_000);
    await expect.poll(async () => (await mock.state()).keepAlives).toBe(3);
  });
});

test.describe("board without storage @mock", () => {
  test.use({ profile: "photopainter-nosd" });

  test("asks for an SD card and offers display-only uploads", async ({ page, mock }) => {
    await openApp(page);

    await expect(page.getByText("SD card not detected")).toBeVisible();
    await expect(page.getByText("Albums & gallery")).toHaveCount(0);
    // Without storage the frame is never asked for albums
    expect(await mock.requests({ path: "/api/albums" })).toEqual([]);
  });
});

test.describe("board with flash storage @mock", () => {
  test.use({ profile: "ee02-flash" });

  test("shows the gallery and how full the storage is", async ({ page }) => {
    await openApp(page);

    await expect(page.getByText("Albums & gallery")).toBeVisible();
    await expect(page.getByText("SD card not detected")).toHaveCount(0);
    await expect(page.getByText("512.0 MB / 4096.0 MB")).toBeVisible();
    await expect(page.getByText("13%", { exact: true })).toBeVisible();
  });
});
