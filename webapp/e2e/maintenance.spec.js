import { readFile } from "node:fs/promises";
import {
  expect,
  expectShown,
  openApp,
  openSettingsTab,
  saveSettings,
  test,
} from "./support/fixtures.js";

// What the page changed on the frame (the keep-alive ping aside)
const writes = async (mock) =>
  (await mock.requests()).filter((r) => r.method !== "GET" && r.path !== "/api/keep_alive");

const importInput = (page) => page.locator('input[type="file"][accept=".json"]');

async function importFile(page, content, name = "frame-config.json") {
  await importInput(page).setInputFiles({
    name,
    mimeType: "application/json",
    buffer: Buffer.from(typeof content === "string" ? content : JSON.stringify(content)),
  });
}

async function confirmImport(page) {
  const dialog = page.getByRole("dialog");
  await dialog.getByRole("button", { name: "Import" }).click();
  await expect(dialog).toBeHidden();
}

test.describe("settings: Maintenance", () => {
  test("exports the config with what the panel is", async ({ page, frame }) => {
    const [config, info] = await Promise.all([frame.config(), frame.get("/api/system-info")]);
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    const download = page.waitForEvent("download");
    await page.getByRole("button", { name: "Export Config" }).click();

    const file = await download;
    const slug = config.device_name.toLowerCase().replace(/\s+/g, "-");
    expect(file.suggestedFilename()).toBe(`${slug}-config.json`);
    const exported = JSON.parse(await readFile(await file.path(), "utf8"));
    expect(Object.keys(exported).sort()).toEqual([
      "config",
      "palette",
      "processing",
      "system_info",
    ]);
    expect(exported.config.wifi_password).toBeUndefined();
    expect(exported.config.device_name).toBe(config.device_name);
    expect(exported.system_info).toEqual({
      board_name: info.board_name,
      display_type: info.display_type,
      width: info.width,
      height: info.height,
      version: info.version,
    });
  });

  test("imports a config export, one section after another @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    await importFile(page, {
      config: { device_name: "Imported", rotate_cron: ["0 8 *"] },
      processing: { exposure: 1.2, toneMode: "scurve" },
      palette: { red: { r: 140, g: 20, b: 5 } },
    });
    const dialog = page.getByRole("dialog");
    await expect(dialog).toContainText("frame-config.json");
    await expect(dialog.getByRole("listitem")).toHaveText([
      "Device settings",
      "Processing settings",
      "Palette calibration",
    ]);
    await confirmImport(page);

    await expect(page.getByText("Config imported successfully!")).toBeVisible();
    const state = await mock.state();
    expect(state.config).toMatchObject({ device_name: "Imported", rotate_cron: ["0 8 *"] });
    expect(state.processing.exposure).toBeCloseTo(1.2, 5);
    expect(state.palette.red).toEqual({ r: 140, g: 20, b: 5 });
    // config last: a password in it must not lock out the other two
    const order = (await writes(mock)).map((r) => r.path);
    expect(order).toEqual(["/api/settings/processing", "/api/settings/palette", "/api/config"]);
  });

  const notExports = [
    {
      name: "JSON that is not an export",
      content: { hello: "world" },
      message: "not a config export",
    },
    { name: "a JSON list", content: [1, 2], message: "not a config export" },
    { name: "a file that is not JSON", content: "{oops", message: "Invalid JSON file" },
  ];
  for (const { name, content, message } of notExports) {
    test(`refuses ${name} @mock`, async ({ page, mock }) => {
      await openApp(page);
      await openSettingsTab(page, "Maintenance");
      await importFile(page, content);
      await expect(page.getByText(message)).toBeVisible();
      await expect(page.getByRole("dialog")).toHaveCount(0);
      expect(await writes(mock)).toEqual([]);
    });
  }

  test("shows the frame's reason when it refuses the import @mock", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    await importFile(page, { config: { rotate_cron: ["99 * *"] } });
    await confirmImport(page);
    await expect(
      page.getByText("Failed to import config: Invalid cron expression: 99 * *")
    ).toBeVisible();
  });

  test("names the settings the frame did not take @mock", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    // wrong type: the frame skips it and still answers success
    await importFile(page, { config: { auto_rotate: "yes", ha_url: "http://ha.lan" } });
    await confirmImport(page);
    await expect(
      page.getByText(/does not report these as imported.*: auto_rotate\./)
    ).toBeVisible();
  });

  test("warns that a password is never part of an export @mock", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    await importFile(page, { config: { http_auth_enabled: true } });
    await confirmImport(page);
    await expect(page.getByText("Exports never include the device password")).toBeVisible();
  });

  test("downloads and clears the debug log @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    const download = page.waitForEvent("download");
    await page.getByRole("button", { name: "Download Logs" }).click();
    const file = await download;
    expect(file.suggestedFilename()).toBe("photoframe-debug.log");
    expect(await readFile(await file.path(), "utf8")).toBe((await mock.state()).debugLog);

    await page.getByRole("button", { name: "Clear Logs" }).click();
    await expect(page.getByText("Debug logs cleared")).toBeVisible();
    expect((await mock.state()).debugLog).toBe("");

    await page.getByRole("button", { name: "Download Logs" }).click();
    await expect(page.getByText("No debug logs available")).toBeVisible();
  });

  test("saves the debug logging switch @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    await page.getByLabel("Save console logs to storage").check();
    await expect(page.getByText("Serial console output is mirrored")).toBeVisible();
    await saveSettings(page);
    expect((await mock.state()).config.debug_log_enabled).toBe(true);
  });

  test("factory reset asks first, then resets the frame @destructive", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    await page.getByRole("button", { name: "Factory Reset Device" }).click();
    await page.getByRole("dialog").getByRole("button", { name: "Cancel" }).click();
    if (mock) expect((await mock.state()).factoryResets).toBe(0);

    await page.getByRole("button", { name: "Factory Reset Device" }).click();
    await page.getByRole("dialog").getByRole("button", { name: "Reset Device" }).click();
    await expect(page.getByText("Factory reset successful")).toBeVisible();
    if (mock) expect((await mock.state()).factoryResets).toBe(1);
  });
});

test.describe("settings: Maintenance, last crash @mock", () => {
  const crash = {
    summary:
      "LoadProhibited, vaddr 0x00000000 | task httpd, pc 0x4201a2b3, bt 0x4201a2b3 0x4201c3d4 | fw v2.20.1",
    reason: "LoadProhibited, vaddr 0x00000000",
    task: "httpd",
    pc: "0x4201a2b3",
    backtrace: ["0x4201a2b3", "0x4201c3d4"],
    backtrace_corrupted: true,
    firmware: null,
    elf_sha256: "1a2b3c4d",
    time: null,
    dump_size: 23456,
  };
  test.use({ framePatch: { system: { last_crash: crash } } });

  test("shows the crash and copies its one-line report", async ({ page, context }) => {
    await context.grantPermissions(["clipboard-read", "clipboard-write"]);
    await openApp(page);
    await openSettingsTab(page, "Maintenance");

    await expect(page.getByText("Unknown (the frame's clock was not set)")).toBeVisible();
    await expect(page.getByText("Unknown build (ELF 1a2b3c4d)")).toBeVisible();
    await expect(page.getByText("Reason: LoadProhibited, vaddr 0x00000000")).toBeVisible();
    await expect(page.locator("pre.crash-trace")).toHaveText(
      "task httpd\npc   0x4201a2b3\nbt   0x4201a2b3 0x4201c3d4 (corrupted)"
    );

    await page.getByRole("button", { name: "Copy Report" }).click();
    await expectShown(page, "Copied");
    expect(await page.evaluate(() => navigator.clipboard.readText())).toBe(crash.summary);
  });

  test("clearing forgets it on the frame", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Maintenance");
    await page.getByRole("button", { name: "Clear", exact: true }).click();
    await expect(page.getByText("Last Crash")).toHaveCount(0);
    expect((await mock.state()).system.last_crash).toBeNull();
  });
});
