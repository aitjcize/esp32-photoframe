import { readFileSync } from "node:fs";
import {
  expect,
  nextConfigPatch,
  openApp,
  openSettingsTab,
  saveSettings,
  selectOption,
  test,
} from "./support/fixtures.js";

const PNG_BASE64 = readFileSync(new URL("./fixtures/photo.png", import.meta.url)).toString(
  "base64"
);

const presetButton = (page, title) =>
  page.locator(".processing-controls").getByRole("button", { name: title, exact: true });

test.describe("settings: Processing", () => {
  test("a preset is saved to the frame and survives the round trip", async ({ page, frame }) => {
    const before = await frame.get("/api/settings/processing");
    await openApp(page);
    await openSettingsTab(page, "Processing");

    const [title, expected] =
      before.toneMode === "scurve" && Math.abs(before.saturation - 1.6) < 1e-3
        ? ["Soft", { saturation: 1.1, contrast: 0.9, ditherAlgorithm: "stucki" }]
        : ["Vivid", { saturation: 1.6, toneMode: "scurve", strength: 0.7 }];
    await presetButton(page, title).click();
    try {
      await saveSettings(page);
      const after = await frame.get("/api/settings/processing");
      for (const [key, value] of Object.entries(expected)) {
        if (typeof value === "number") expect(after[key], key).toBeCloseTo(value, 5);
        else expect(after[key], key).toBe(value);
      }
      // Read back after a reload (float32 on the frame), it is still that preset
      await openApp(page);
      await openSettingsTab(page, "Processing");
      await expect(presetButton(page, title)).toHaveClass(/v-btn--active/);
    } finally {
      await page.request.post("/api/settings/processing", { data: before });
    }
  });

  test("moving a slider makes the settings Custom @mock", async ({ page, mock }) => {
    await openApp(page);
    await openSettingsTab(page, "Processing");
    await expect(presetButton(page, "Balanced (Default)")).toHaveClass(/v-btn--active/);

    const exposure = page.locator(".v-slider", { hasText: "Exposure" }).getByRole("slider");
    await exposure.focus();
    await exposure.press("ArrowRight");
    await expect(presetButton(page, "Custom")).toHaveClass(/v-btn--active/);
    await saveSettings(page);

    await expect.poll(async () => (await mock.state()).processing.exposure).toBeCloseTo(1.01, 5);
  });

  test("S-curve shows its own controls and fit mode its background @mock", async ({
    page,
    mock,
  }) => {
    await openApp(page);
    await openSettingsTab(page, "Processing");
    await expect(page.getByText("S-Curve Parameters")).toHaveCount(0);
    await selectOption(page, "Tone Mapping", "S-Curve");
    await expect(page.getByText("S-Curve Parameters")).toBeVisible();
    await selectOption(page, "Scale Mode", "Fit (letterbox)");
    await selectOption(page, "Background Color", "Black");
    await saveSettings(page);

    await expect
      .poll(async () => (await mock.state()).processing)
      .toMatchObject({ toneMode: "scurve", scaleMode: "fit", backgroundColor: "black" });
  });
});

test.describe("settings: Processing on a grayscale frame @mock", () => {
  test.use({ profile: "e1003" });

  test("hides saturation", async ({ page }) => {
    await openApp(page);
    await openSettingsTab(page, "Processing");
    await expect(page.locator(".v-slider", { hasText: "Exposure" })).toBeVisible();
    await expect(page.locator(".v-slider", { hasText: "Saturation" })).toHaveCount(0);
  });

  test.describe("whose settings are still the library defaults", () => {
    test.use({
      framePatch: { processing: { strength: 0.9, highlightCompress: 1.5 } },
    });

    test("starts on the Grayscale preset", async ({ page }) => {
      // Known bug: applyGrayscaleDefaultIfUntouched() compares the loaded
      // values with the library defaults exactly, but the frame stores them as
      // float32 (0.9 comes back as 0.8999999761581421), so a frame never counts
      // as untouched and stays on Balanced. Remove this line once it compares
      // with a tolerance like matchesPreset() does.
      test.fail();
      await openApp(page);
      await openSettingsTab(page, "Processing");
      await expect(presetButton(page, "Grayscale")).toHaveClass(/v-btn--active/);
    });
  });
});

test.describe("settings: AI Generation", () => {
  test("API keys round-trip", async ({ page, frame }) => {
    const before = await frame.config();
    await openApp(page);
    await openSettingsTab(page, "AI Generation");
    await expect(page.getByLabel("OpenAI API Key")).toHaveValue(before.openai_api_key);

    await page.getByLabel("OpenAI API Key").fill("sk-e2e-test");
    await page.getByLabel("Google Gemini API Key").fill("g-e2e-test");
    const patch = nextConfigPatch(page);
    try {
      await saveSettings(page);
      expect(await patch).toEqual({ openai_api_key: "sk-e2e-test", google_api_key: "g-e2e-test" });
      expect(await frame.config()).toMatchObject({
        openai_api_key: "sk-e2e-test",
        google_api_key: "g-e2e-test",
      });
    } finally {
      await frame.patchConfig({
        openai_api_key: before.openai_api_key,
        google_api_key: before.google_api_key,
      });
    }
  });
});

test.describe("generating a picture with AI @mock", () => {
  test("without a key it sends the user to the AI tab", async ({ page }) => {
    await openApp(page);
    await page.getByRole("button", { name: "Generate with AI" }).click();
    await expect(page.getByText("Please configure an API Key")).toBeVisible();
    await expect(page.getByRole("tab", { name: "AI Generation" })).toHaveAttribute(
      "aria-selected",
      "true"
    );
  });

  test.describe("with an OpenAI key", () => {
    test.use({ framePatch: { config: { openai_api_key: "sk-test" } } });

    test("asks OpenAI for a landscape picture and opens it for editing", async ({ page }) => {
      let sent;
      await page.route("https://api.openai.com/v1/images/generations", async (route) => {
        sent = { body: route.request().postDataJSON(), headers: route.request().headers() };
        await route.fulfill({ json: { data: [{ b64_json: PNG_BASE64 }] } });
      });
      await openApp(page);
      await page.getByRole("button", { name: "Generate with AI" }).click();
      const dialog = page.getByRole("dialog");
      await dialog.getByLabel("Prompt").fill("a lighthouse at dusk");
      await dialog.getByRole("button", { name: "Generate" }).click();

      await expect(page.getByText("AI image generated successfully!")).toBeVisible();
      await expect(page.getByText("Processed →")).toBeVisible();
      expect(sent.headers.authorization).toBe("Bearer sk-test");
      expect(sent.body).toEqual({
        model: "gpt-image-2.6-flare",
        prompt: "a lighthouse at dusk",
        n: 1,
        size: "1536x1024",
        quality: "medium",
      });
    });

    test("shows OpenAI's error", async ({ page }) => {
      await page.route("https://api.openai.com/v1/images/generations", (route) =>
        route.fulfill({ status: 401, body: "invalid api key" })
      );
      await openApp(page);
      await page.getByRole("button", { name: "Generate with AI" }).click();
      await page.getByRole("dialog").getByRole("button", { name: "Generate" }).click();

      await expect(
        page.getByText("Generation failed: API Error: 401 - invalid api key")
      ).toBeVisible();
      await expect(page.getByText("Click or drag image to upload")).toBeVisible();
    });
  });

  test.describe("with a Gemini key in portrait", () => {
    test.use({
      framePatch: { config: { google_api_key: "g-test", display_orientation: "portrait" } },
    });

    test("asks Gemini with the key in a header and finds the image part", async ({ page }) => {
      let sent;
      await page.route(/generativelanguage\.googleapis\.com/, async (route) => {
        sent = {
          url: route.request().url(),
          body: route.request().postDataJSON(),
          headers: route.request().headers(),
        };
        await route.fulfill({
          json: {
            candidates: [
              {
                content: {
                  parts: [{ text: "Here you go" }, { inlineData: { data: PNG_BASE64 } }],
                },
              },
            ],
          },
        });
      });
      await openApp(page);
      await page.getByRole("button", { name: "Generate with AI" }).click();
      const dialog = page.getByRole("dialog");
      await expect(dialog.getByRole("combobox", { name: "Provider" })).toHaveValue("Google Gemini");
      await dialog.getByLabel("Prompt").fill("a fox");
      await dialog.getByRole("button", { name: "Generate" }).click();

      await expect(page.getByText("AI image generated successfully!")).toBeVisible();
      expect(sent.url).toBe(
        "https://generativelanguage.googleapis.com/v1beta/models/gemini-nano-banana-2.1:generateContent"
      );
      // never in the URL
      expect(sent.url).not.toContain("g-test");
      expect(sent.headers["x-goog-api-key"]).toBe("g-test");
      expect(sent.body.generationConfig.imageConfig).toEqual({
        aspectRatio: "3:4",
        imageSize: "1K",
      });
    });
  });
});
