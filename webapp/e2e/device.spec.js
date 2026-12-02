import { gunzipSync } from "node:zlib";
import { expect, openApp, selectOption, test } from "./support/fixtures.js";

// Checks only a real frame can answer: the firmware's own storage, decoder
// and panel. Everything here cleans up after itself.
test.describe("on the real frame @device", () => {
  const album = `e2e-${Date.now().toString(36)}`;

  test.afterAll(async ({ request }) => {
    // the album and whatever the test put in it
    await request.delete(`/api/albums?name=${encodeURIComponent(album)}`);
  });

  test("an uploaded photo is stored, listed with its thumbnail and shown", async ({
    page,
    frame,
  }) => {
    const info = await frame.get("/api/system-info");
    test.skip(
      !info.sdcard_inserted && !info.has_flash_storage,
      "the frame has no storage to upload to"
    );
    // The upload's own album, so nothing of the owner's is touched
    expect((await page.request.post("/api/albums", { data: { name: album } })).ok()).toBe(true);

    await openApp(page);
    await page
      .locator('input[type="file"][accept="image/*"]')
      .first()
      .setInputFiles(new URL("./fixtures/photo.jpg", import.meta.url).pathname);
    await expect(page.getByText("Processed →")).toBeVisible();
    await selectOption(page, "Album", album);
    const uploaded = page.waitForResponse((r) => r.url().includes("/api/upload"));
    await page.getByRole("button", { name: "Upload", exact: true }).click();
    const res = await uploaded;
    expect(res.status()).toBe(200);
    expect((await res.json()).filepath).toMatch(new RegExp(`/${album}/[0-9a-z]{12}\\.epdgz$`));

    const [image] = await frame.get(`/api/images?album=${encodeURIComponent(album)}`);
    expect(image.thumbnail).toBe(image.filename.replace(/\.epdgz$/, ".jpg"));

    // The stored file is the panel's full frame, 4 bits a pixel
    const stored = await page.request.get(
      `/api/image?filepath=${encodeURIComponent(`${album}/${image.filename}`)}`
    );
    // Firmware up to v2.21 stores each upload with the CRLF that precedes the
    // multipart boundary still on the end; gunzip refuses trailing bytes
    let body = await stored.body();
    if (body.length >= 2 && body[body.length - 2] === 0x0d && body[body.length - 1] === 0x0a) {
      body = body.subarray(0, body.length - 2);
    }
    expect(gunzipSync(body).length).toBe((info.width * info.height) / 2);
    const thumb = await page.request.get(
      `/api/image?filepath=${encodeURIComponent(`${album}/${image.thumbnail}`)}`
    );
    expect(thumb.headers()["content-type"]).toBe("image/jpeg");

    // and the panel shows it
    const shown = await page.request.post("/api/display", {
      data: { filepath: `${album}/${image.filename}` },
      timeout: 60_000,
    });
    expect(shown.status()).toBe(200);
    expect((await shown.json()).status).toBe("success");
  });
});

test.describe("routing", () => {
  test("answers an unknown route with 404 and a wrong method with 405", async ({ request }) => {
    expect((await request.get("/api/does-not-exist")).status()).toBe(404);
    expect((await request.delete("/api/system-info")).status()).toBe(405);
  });
});
