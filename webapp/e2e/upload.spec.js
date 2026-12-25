import { gunzipSync } from "node:zlib";
import {
  expect,
  expectShown,
  openApp,
  openSettingsTab,
  selectOption,
  test,
} from "./support/fixtures.js";

const PHOTO = new URL("./fixtures/photo.jpg", import.meta.url).pathname;

const uploadInput = (page) => page.locator('input[type="file"][accept="image/*"]').first();

async function choosePhoto(page, file = PHOTO) {
  await uploadInput(page).setInputFiles(file);
  // The preview has rendered once the processed canvas has a size
  await expect(page.getByText("Processed →")).toBeVisible();
  await expect(page.locator(".v-progress-linear--active")).toHaveCount(0);
}

// The panel's 4-bit pixels from an uploaded .epdgz (two per byte, high nibble first)
async function uploadedPixels(request, filepath) {
  const res = await request.get(`/api/image?filepath=${encodeURIComponent(filepath)}`);
  expect(res.ok()).toBeTruthy();
  const raw = gunzipSync(await res.body());
  const pixels = new Uint8Array(raw.length * 2);
  raw.forEach((byte, i) => {
    pixels[2 * i] = byte >> 4;
    pixels[2 * i + 1] = byte & 0x0f;
  });
  return pixels;
}

async function uploadedImage(mock, album) {
  const images = (await mock.state()).albums[album].images;
  return images[images.length - 1];
}

test.describe("upload to an album @mock", () => {
  test.beforeEach(async ({ page }) => {
    await openApp(page);
  });

  test("dithers the photo for the Spectra 6 panel and stores it with a thumbnail", async ({
    page,
    mock,
  }) => {
    await choosePhoto(page);
    // Choosing a photo opens the processing controls
    await expect(page.getByRole("tab", { name: "Image processing" })).toHaveAttribute(
      "aria-selected",
      "true"
    );

    await page.getByRole("button", { name: "Upload", exact: true }).click();
    await expect(page.getByText("Click or drag image to upload")).toBeVisible();

    const image = await uploadedImage(mock, "Default");
    expect(image.filename).toMatch(/^[0-9a-f]{8}[0-9a-z]{4}\.epdgz$/);
    expect(image.thumbnail.filename).toBe(image.filename.replace(".epdgz", ".jpg"));

    const pixels = await uploadedPixels(page.request, `Default/${image.filename}`);
    expect(pixels.length).toBe(800 * 480);
    // Only Spectra 6 palette indices: black white yellow red blue green
    expect([...new Set(pixels)].every((p) => [0, 1, 2, 3, 5, 6].includes(p))).toBe(true);
    // The photo's red and green blocks survive the dithering
    expect(new Set(pixels).has(3)).toBe(true);
    expect(new Set(pixels).has(6)).toBe(true);

    // The gallery shows it, and the settings go back to General
    await expect(page.getByRole("img", { name: image.filename })).toBeVisible();
    const thumb = await page.request.get(
      `/api/image?filepath=${encodeURIComponent(`Default/${image.thumbnail.filename}`)}`
    );
    expect([...(await thumb.body()).subarray(0, 2)]).toEqual([0xff, 0xd8]);
    await expect(page.getByRole("tab", { name: "General" })).toHaveAttribute(
      "aria-selected",
      "true"
    );
  });

  test("uploads into the album picked on the card", async ({ page, mock }) => {
    await choosePhoto(page);
    await selectOption(page, "Album", "Vacation");
    // The gallery shows that album too, not the last one's pictures under its name
    await expect(page.locator("h3").first()).toHaveText("Vacation");
    await expect(page.getByText("mountain.png")).toBeVisible();
    await page.getByRole("button", { name: "Upload", exact: true }).click();

    await expect(page.getByText("Click or drag image to upload")).toBeVisible();
    const upload = (await mock.requests({ path: "/api/upload" }))[0];
    expect(upload.query).toEqual({ album: "Vacation" });
    expect((await mock.state()).albums.Vacation.images).toHaveLength(2);
  });

  test("Display shows the photo without storing it and keeps the editor open", async ({
    page,
    mock,
  }) => {
    await choosePhoto(page);
    await page.getByRole("button", { name: "Show now", exact: true }).click();

    await expect.poll(async () => (await mock.state()).displayed?.source).toBe("direct");
    const state = await mock.state();
    expect(state.displayed.bytes).toBeGreaterThan(0);
    expect(state.albums.Default.images).toHaveLength(2);
    await expect(page.getByText("Processed →")).toBeVisible();
  });

  test("Cancel drops the photo and returns to the drop zone", async ({ page, mock }) => {
    await choosePhoto(page);
    await page.getByRole("button", { name: "Cancel" }).click();
    await expect(page.getByText("Click or drag image to upload")).toBeVisible();
    expect(await mock.requests({ path: "/api/upload" })).toEqual([]);
  });

  test("fit mode letterboxes a rotated photo with the chosen background", async ({
    page,
    mock,
  }) => {
    await choosePhoto(page);
    // 480x320 turned upright is 320x480: fitted into 800x480 it leaves
    // 240 px bars left and right
    await page.getByTitle("Rotate right").click();
    await page.getByRole("button", { name: "Fit", exact: true }).click();
    await page.getByRole("button", { name: "Black", exact: true }).click();
    await page.getByRole("button", { name: "Upload", exact: true }).click();
    await expect(page.getByText("Click or drag image to upload")).toBeVisible();

    const image = await uploadedImage(mock, "Default");
    const pixels = await uploadedPixels(page.request, `Default/${image.filename}`);
    const at = (x, y) => pixels[y * 800 + x];
    for (const y of [0, 240, 479]) {
      expect([at(0, y), at(100, y), at(700, y), at(799, y)]).toEqual([0, 0, 0, 0]);
    }
    // the picture itself is in the middle
    const middle = new Set(Array.from({ length: 300 }, (_, i) => at(250 + i, 400)));
    expect(middle.size).toBeGreaterThan(1);
  });

  test("says why a file that is not an image is dropped", async ({ page }) => {
    await uploadInput(page).setInputFiles({
      name: "notes.jpg",
      mimeType: "image/jpeg",
      buffer: Buffer.from("not a picture"),
    });
    await expectShown(page, "This file could not be read as an image");
    await expect(page.getByText("Click or drag image to upload")).toBeVisible();
  });

  test("explains that HEIC photos need Safari", async ({ page }) => {
    await uploadInput(page).setInputFiles({
      name: "IMG_0001.HEIC",
      mimeType: "image/heic",
      buffer: Buffer.from("ftypheic"),
    });
    await expectShown(page, "This browser cannot read HEIC photos");
  });

  test("wide edit moves the processing controls beside the preview", async ({ page }) => {
    await page.setViewportSize({ width: 1500, height: 900 });
    await choosePhoto(page);
    await page.getByTitle("Wide edit — controls beside the preview").click();
    await expect(page.locator(".edit-controls")).toContainText("Processing preset");
    await openSettingsTab(page, "Image processing");
    await expect(page.getByText("Processing controls are shown next to the preview")).toBeVisible();

    // remembered by this browser
    await page.reload();
    expect(await page.evaluate(() => localStorage.getItem("photoframe.wideEdit"))).toBe("true");
  });

  test("a window too narrow for wide edit has no toggle and the normal layout", async ({
    page,
  }) => {
    await page.evaluate(() => localStorage.setItem("photoframe.wideEdit", "true"));
    await page.setViewportSize({ width: 1280, height: 900 });
    await page.reload();
    await choosePhoto(page);
    await expect(page.getByTitle("Exit wide edit")).toHaveCount(0);
    await expect(page.locator(".edit-controls")).toHaveCount(0);
    await expect(page.locator(".processing-controls")).toBeVisible();

    // wide again: the remembered choice applies
    await page.setViewportSize({ width: 1500, height: 900 });
    await expect(page.locator(".edit-controls")).toContainText("Processing preset");
  });
});

test.describe("storage", () => {
  test("format storage erases every picture @destructive", async ({ page, frame, mock }) => {
    const info = await frame.get("/api/system-info");
    test.skip(!info.sdcard_inserted && !info.has_flash_storage, "the frame has no storage");
    await openApp(page);
    await page.getByTitle("Format storage").click();
    const dialog = page.getByRole("dialog");
    await expect(dialog).toContainText(
      `erase all images ${info.sdcard_inserted ? "on the SD card" : "on internal storage"}`
    );
    await dialog.getByRole("button", { name: "Format" }).click();

    await expect(page.getByText("Storage formatted successfully")).toBeVisible();
    await expect(page.getByText("No images in this album.")).toBeVisible();
    if (mock) {
      const state = await mock.state();
      expect(Object.keys(state.albums)).toEqual(["Default"]);
      expect(state.albums.Default.images).toEqual([]);
    }
  });
});

test.describe("display-only board @mock", () => {
  test.use({ profile: "photopainter-nosd" });

  test("its only button displays the photo directly and resets", async ({ page, mock }) => {
    await openApp(page);
    await choosePhoto(page);
    await expect(page.getByRole("combobox", { name: "Album" })).toHaveCount(0);
    await page.getByRole("button", { name: "Show now", exact: true }).click();

    await expect(page.getByText("Click or drag image to upload")).toBeVisible();
    expect((await mock.state()).displayed.source).toBe("direct");
    expect(await mock.requests({ path: "/api/upload" })).toEqual([]);
  });
});

test.describe("4-level gray board @mock", () => {
  test.use({ profile: "e1001" });

  test("dithers to the panel's four gray levels", async ({ page, mock }) => {
    await openApp(page);
    await choosePhoto(page);
    await page.getByRole("button", { name: "Upload", exact: true }).click();
    await expect(page.getByText("Click or drag image to upload")).toBeVisible();

    const image = await uploadedImage(mock, "Default");
    const levels = new Set(await uploadedPixels(page.request, `Default/${image.filename}`));
    // 4-bit gray codes: the panel's four levels are 0, 5, 10 and 15 (white)
    expect([...levels].every((l) => [0, 5, 10, 15].includes(l))).toBe(true);
    expect(levels.size).toBeGreaterThan(1);
    expect(levels.has(15)).toBe(true);
  });
});
