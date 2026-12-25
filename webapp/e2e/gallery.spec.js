import { expect, openApp, test } from "./support/fixtures.js";

const albumChip = (page, name) =>
  page.locator(".album-chip").filter({ has: page.getByText(name, { exact: true }) });
const imageCard = (page, filename) =>
  page
    .locator(".image-card")
    .filter({ has: page.locator(`[alt="${filename}"], :text("${filename}")`) });

test.describe("albums and gallery @mock", () => {
  test.beforeEach(async ({ page }) => {
    await openApp(page);
  });

  test("lists Default first and shows its pictures with thumbnails", async ({ page }) => {
    await expect(page.locator(".album-name")).toHaveText(["Default", "Vacation"]);
    await expect(page.locator("h3")).toHaveText("Default");

    const thumb = page.locator('img[alt="sunset.epdgz"]');
    await expect(thumb).toBeVisible();
    // the thumbnail really loaded from the frame
    await expect
      .poll(() => thumb.evaluate((img) => img.complete && img.naturalWidth))
      .toBeGreaterThan(0);
    await expect(page.locator('img[alt="beach.png"]')).toBeVisible();
  });

  test("shows the file name for a picture without a thumbnail", async ({ page }) => {
    await page.locator(".album-name", { hasText: "Vacation" }).click();
    await expect(page.locator("h3")).toHaveText("Vacation");
    await expect(page.getByText("mountain.png")).toBeVisible();
  });

  test("an empty album says so", async ({ page, frame }) => {
    await page.request.post("/api/albums", { data: { name: "Empty" } });
    await page.reload();
    await page.locator(".album-name", { hasText: "Empty" }).click();
    await expect(page.getByText("No images in this album.")).toBeVisible();
    expect((await frame.get("/api/images?album=Empty")).length).toBe(0);
  });

  test("creates an album", async ({ page, mock }) => {
    await page.getByRole("button", { name: "New album" }).click();
    const dialog = page.getByRole("dialog");
    await expect(dialog.getByRole("button", { name: "Create" })).toBeDisabled();
    await dialog.getByLabel("Album name").fill("  Family  ");
    await dialog.getByRole("button", { name: "Create" }).click();

    await expect(dialog).toBeHidden();
    await expect(page.locator(".album-name")).toHaveText(["Default", "Family", "Vacation"]);
    // the name is trimmed before it reaches the frame
    expect(Object.keys((await mock.state()).albums)).toContain("Family");
  });

  const rejectedNames = [
    { name: "a/b", why: "a slash" },
    { name: "Vacation", why: "an existing album's name" },
  ];
  for (const { name, why } of rejectedNames) {
    test(`keeps the dialog open when the frame refuses ${why}`, async ({ page }) => {
      await page.getByRole("button", { name: "New album" }).click();
      const dialog = page.getByRole("dialog");
      await dialog.getByLabel("Album name").fill(name);
      await dialog.getByRole("button", { name: "Create" }).click();

      await expect(page.getByText("Could not create the album")).toBeVisible();
      await expect(dialog.getByLabel("Album name")).toHaveValue(name);
    });
  }

  test("turns auto-rotation off and on for an album", async ({ page, mock }) => {
    const checkbox = albumChip(page, "Vacation").getByRole("checkbox");
    await expect(checkbox).not.toBeChecked();

    await checkbox.check();
    await expect.poll(async () => (await mock.state()).albums.Vacation.enabled).toBe(true);
    await expect(checkbox).toBeChecked();

    await albumChip(page, "Default").getByRole("checkbox").uncheck();
    await expect.poll(async () => (await mock.state()).albums.Default.enabled).toBe(false);
  });

  test("offers no delete for the Default album", async ({ page }) => {
    await expect(albumChip(page, "Default").getByRole("button")).toHaveCount(0);
    await expect(albumChip(page, "Vacation").getByRole("button")).toHaveCount(1);
  });

  test("deletes the selected album and falls back to Default", async ({ page, mock }) => {
    await page.locator(".album-name", { hasText: "Vacation" }).click();
    await expect(page.locator("h3")).toHaveText("Vacation");

    await albumChip(page, "Vacation").getByRole("button").click();
    const dialog = page.getByRole("dialog");
    await expect(dialog).toContainText('delete "Vacation"');
    await dialog.getByRole("button", { name: "Delete" }).click();

    await expect(page.locator(".album-name")).toHaveText(["Default"]);
    await expect(page.locator("h3")).toHaveText("Default");
    expect((await mock.state()).albums.Vacation).toBeUndefined();
  });

  test("cancelling the album delete keeps it", async ({ page, mock }) => {
    await albumChip(page, "Vacation").getByRole("button").click();
    await page.getByRole("dialog").getByRole("button", { name: "Cancel" }).click();
    await expect(page.locator(".album-name")).toHaveText(["Default", "Vacation"]);
    expect((await mock.state()).albums.Vacation).toBeDefined();
  });

  test("shows a picture on the panel after confirming", async ({ page, mock }) => {
    await page.locator('img[alt="beach.png"]').click();
    const dialog = page.getByRole("dialog");
    await expect(dialog).toContainText("Show this image now?");
    await dialog.getByRole("button", { name: "Show now" }).click();

    await expect
      .poll(async () => (await mock.state()).displayed)
      .toEqual({ source: "album", filepath: "Default/beach.png" });
    await expect(page.getByText("Could not show the image")).toHaveCount(0);
  });

  test("says so when the panel is busy refreshing", async ({ page, mock }) => {
    await mock.patch({ displayBusy: true });
    await page.locator('img[alt="beach.png"]').click();
    await page.getByRole("dialog").getByRole("button", { name: "Show now" }).click();

    await expect(page.getByText("Could not show the image on the display")).toBeVisible();
    expect((await mock.state()).displayed).toBeNull();
  });

  test("deletes a picture after confirming", async ({ page, mock }) => {
    await imageCard(page, "sunset.epdgz").getByRole("button", { name: "Delete image" }).click();
    const dialog = page.getByRole("dialog");
    await expect(dialog).toContainText("Delete image?");
    await dialog.getByRole("button", { name: "Delete" }).click();

    await expect(page.locator('img[alt="sunset.epdgz"]')).toHaveCount(0);
    await expect(page.locator('img[alt="beach.png"]')).toBeVisible();
    const names = (await mock.state()).albums.Default.images.map((i) => i.filename);
    expect(names).toEqual(["beach.png"]);
  });

  test("reports a picture that could not be deleted", async ({ page }) => {
    // Another client deletes it first
    await page.request.post("/api/delete", { data: { filepath: "Default/sunset.epdgz" } });
    await imageCard(page, "sunset.epdgz").getByRole("button", { name: "Delete image" }).click();
    await page.getByRole("dialog").getByRole("button", { name: "Delete" }).click();

    await expect(page.getByText("Could not delete the image")).toBeVisible();
  });

  test("moves a picture to another album", async ({ page, mock }) => {
    await imageCard(page, "beach.png").getByRole("button", { name: "Move to album" }).click();
    const dialog = page.getByRole("dialog");
    await expect(dialog).toContainText("Move to album");
    // only the other albums are offered
    await expect(dialog.getByRole("radio")).toHaveCount(1);
    await expect(dialog.getByRole("button", { name: "Move" })).toBeDisabled();
    await dialog.getByLabel("Vacation").check();
    await dialog.getByRole("button", { name: "Move" }).click();

    await expect(dialog).toBeHidden();
    await expect(page.locator('img[alt="beach.png"]')).toHaveCount(0);
    const state = await mock.state();
    expect(state.albums.Default.images.map((i) => i.filename)).toEqual(["sunset.epdgz"]);
    expect(state.albums.Vacation.images.map((i) => i.filename)).toContain("beach.png");

    await page.locator(".album-name", { hasText: "Vacation" }).click();
    await expect(page.locator('img[alt="beach.png"]')).toBeVisible();
  });

  test("moves and deletes several pictures together", async ({ page, mock }) => {
    const bar = page.getByRole("toolbar", { name: "Selected images" });
    const dialog = page.getByRole("dialog");
    await page.getByRole("button", { name: "Select", exact: true }).click();
    await page.locator('img[alt="beach.png"]').click();
    await page.getByLabel("Select sunset.epdgz").check();
    await expect(bar).toContainText("2 selected");
    // It stays below the title bar while the pictures scroll
    await page.setViewportSize({ width: 800, height: 400 });
    await page
      .locator(".image-card")
      .first()
      .evaluate((card) => window.scrollBy(0, card.getBoundingClientRect().top - 20));
    await expect.poll(async () => (await bar.boundingBox()).y).toBe(56);
    await bar.getByRole("button", { name: "Move to album" }).click();
    await dialog.getByLabel("Vacation").check();
    await dialog.getByRole("button", { name: "Move" }).click();
    await expect(dialog).toBeHidden();
    await expect(bar).toHaveCount(0);
    await expect(page.getByText("No images in this album.")).toBeVisible();
    expect((await mock.state()).albums.Vacation.images).toHaveLength(3);

    await page.locator(".album-name", { hasText: "Vacation" }).click();
    await page.getByRole("button", { name: "Select", exact: true }).click();
    await bar.getByRole("button", { name: "Select all" }).click();
    await bar.getByRole("button", { name: "Delete" }).click();
    await expect(dialog).toContainText("Delete 3 images?");
    await dialog.getByRole("button", { name: "Delete" }).click();
    await expect(page.getByText("No images in this album.")).toBeVisible();
    expect((await mock.state()).albums.Vacation.images).toEqual([]);
  });

  test("says why a move was refused", async ({ page }) => {
    // Another client moves it first
    await page.request.post("/api/move", {
      data: { filepath: "Default/beach.png", album: "Vacation" },
    });
    await imageCard(page, "beach.png").getByRole("button", { name: "Move to album" }).click();
    const dialog = page.getByRole("dialog");
    await dialog.getByLabel("Vacation").check();
    await dialog.getByRole("button", { name: "Move" }).click();

    await expect(page.getByText("Could not move the image: Image not found")).toBeVisible();
    await expect(dialog).toBeVisible();
  });
});
