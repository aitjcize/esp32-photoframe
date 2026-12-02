import { expect, expectShown, openApp, openSettingsTab, test } from "./support/fixtures.js";

const CALIBRATION_PHOTO = new URL("./fixtures/calibration-photo.png", import.meta.url).pathname;
const PHOTO = new URL("./fixtures/photo.jpg", import.meta.url).pathname;

// One colour's R/G/B inputs on the palette tab
const swatch = (page, name) => {
  const title = page.locator(".text-subtitle-2", { hasText: new RegExp(`^\\s*${name}\\s*$`) });
  // the innermost card holding the title: the swatch's own
  const column = page.locator(".v-card").filter({ has: title }).last();
  // R, G and B, in that order
  return { getByLabel: (channel) => column.locator("input").nth("RGB".indexOf(channel)) };
};
const calibrationPhotoInput = (page) => page.locator('.v-file-input input[type="file"]');

test.describe("settings: Palette (colour panel)", () => {
  test("shows the frame's measured palette", async ({ page, frame }) => {
    const palette = await frame.get("/api/settings/palette");
    test.skip(!palette.red, "a grayscale frame has no colour palette");
    await openApp(page);
    await openSettingsTab(page, "Palette");
    for (const name of ["black", "white", "yellow", "red", "blue", "green"]) {
      await expect(swatch(page, name).getByLabel("R")).toHaveValue(String(palette[name].r));
    }
  });

  test("saves an edited colour and resets to the defaults @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Palette");
    await swatch(page, "red").getByLabel("R").fill("150");
    await page.getByRole("button", { name: "Save Palette" }).click();
    await expectShown(page, "Palette saved successfully");
    expect((await mock.state()).palette.red).toEqual({ r: 150, g: 19, b: 0 });

    await page.getByRole("button", { name: "Reset to Defaults" }).click();
    await page.getByRole("dialog").getByRole("button", { name: "Reset" }).click();
    await expectShown(page, "Palette reset to defaults");
    await expect(swatch(page, "red").getByLabel("R")).toHaveValue("135");
    expect((await mock.state()).palette.red).toEqual({ r: 135, g: 19, b: 0 });
  });

  test("measures the palette from a photo of the pattern @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Palette");
    await page.getByRole("button", { name: "Start Calibration" }).click();
    await page.getByRole("button", { name: "Display Calibration Pattern" }).click();
    await expect(page.getByText("Step 2: Take Photo")).toBeVisible();
    expect((await mock.state()).displayed).toEqual({ source: "calibration" });

    await page.getByRole("button", { name: "Continue to Upload" }).click();
    await calibrationPhotoInput(page).setInputFiles(CALIBRATION_PHOTO);
    await expect(page.getByText("Step 4: Review & Save")).toBeVisible();
    await expect(swatch(page, "blue").getByLabel("B")).toHaveValue("158");

    await page.getByRole("button", { name: "Save Calibration" }).click();
    await expectShown(page, "Calibration saved successfully");
    expect((await mock.state()).palette).toMatchObject({
      black: { r: 2, g: 2, b: 2 },
      white: { r: 190, g: 200, b: 200 },
      yellow: { r: 205, g: 202, b: 0 },
      red: { r: 135, g: 19, b: 0 },
      blue: { r: 5, g: 64, b: 158 },
      green: { r: 39, g: 102, b: 60 },
    });
    await expect(page.getByText("Current Palette")).toBeVisible();
  });

  test("rejects a photo whose colours are not the pattern @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Palette");
    await page.getByRole("button", { name: "Start Calibration" }).click();
    await page.getByRole("button", { name: "Skip (Already Displayed)" }).click();
    await page.getByRole("button", { name: "Continue to Upload" }).click();
    await calibrationPhotoInput(page).setInputFiles(PHOTO);

    await expect(page.getByText("Color validation failed")).toBeVisible();
    await expect(page.getByText("Step 3: Crop & Upload Photo")).toBeVisible();
    expect(await mock.requests({ method: "POST", path: "/api/settings/palette" })).toEqual([]);
  });

  test("cancelling restores the palette it started from @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Palette");
    await page.getByRole("button", { name: "Start Calibration" }).click();
    await page.getByRole("button", { name: "Cancel" }).click();
    await expect(page.getByText("Current Palette")).toBeVisible();
    await expect(swatch(page, "red").getByLabel("R")).toHaveValue("135");
    expect(await mock.requests({ method: "POST", path: "/api/settings/palette" })).toEqual([]);
  });

  test("says so when the pattern cannot be shown @mock", async ({ page, mock }) => {
    await mock.patch({ calibrationFails: true });
    await openApp(page);
    await openSettingsTab(page, "Palette");
    await page.getByRole("button", { name: "Start Calibration" }).click();
    await page.getByRole("button", { name: "Display Calibration Pattern" }).click();
    await expect(page.getByText("Error: Failed to display calibration pattern")).toBeVisible();
  });
});

for (const { profile, levels } of [
  { profile: "e1003", levels: 16 },
  { profile: "e1001", levels: 4 },
]) {
  test.describe(`settings: Grayscale (${levels} levels) @mock`, () => {
    test.use({ profile });

    test("edits and saves the luminance calibration", async ({ page, mock }) => {
      await openApp(page);
      await openSettingsTab(page, "Grayscale");
      await expect(page.getByText(`all ${levels} raw gray levels`)).toBeVisible();
      // float32 noise from the frame is rounded away for display
      await expect(page.getByLabel("Black luminance (Y)")).toHaveValue("0.009");
      await expect(page.getByLabel("White luminance (Y)")).toHaveValue("0.65");
      await expect(page.getByLabel("Mid-tone gamma")).toHaveValue("1.42");

      await page.getByLabel("White luminance (Y)").fill("0.7");
      await page.getByLabel("Mid-tone gamma").fill("1.2");
      await page.getByRole("button", { name: "Save Calibration" }).click();
      await expectShown(page, "Calibration saved successfully");

      const { palette } = await mock.state();
      expect(palette.white_y).toBeCloseTo(0.7, 6);
      expect(palette.gamma).toBeCloseTo(1.2, 6);
      expect(palette.black_y).toBeCloseTo(0.009, 6);
    });

    test("shows the step wedge on the panel", async ({ page, mock }) => {
      await openApp(page);
      await openSettingsTab(page, "Grayscale");
      await page.getByRole("button", { name: "Show Step Wedge" }).click();
      await expectShown(page, "Step wedge displayed on the panel");
      expect((await mock.state()).displayed).toEqual({ source: "calibration" });

      await mock.patch({ calibrationFails: true });
      await page.getByRole("button", { name: "Show Step Wedge" }).click();
      await expectShown(page, "Failed to display step wedge");
    });
  });
}
