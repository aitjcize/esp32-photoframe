#!/usr/bin/env node
// Renders scripts/social_preview.html to .img/social_preview.png, which the
// website's link previews use and the repository's settings take by hand.
//
//   node scripts/social_preview.mjs <screenshot of the app>
import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync } from "node:fs";
import { createRequire } from "node:module";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

const root = resolve(import.meta.dirname, "..");
const webapp = join(root, "webapp");
const { chromium } = createRequire(join(webapp, "package.json"))(
  "@playwright/test",
);

const phone = process.argv[2];
if (!phone) {
  console.error(
    "usage: node scripts/social_preview.mjs <screenshot of the app>",
  );
  process.exit(2);
}
const dir = mkdtempSync(join(tmpdir(), "social-preview-"));
try {
  // As the website's: the colors the panel really shows
  const picture = join(dir, "picture.png");
  const converter = "node_modules/@aitjcize/epaper-image-convert/src/cli.js";
  const options =
    "-d 800x480 -f png -p balanced --orientation landscape --scale-mode cover " +
    "--use-perceived-output --dither-algorithm stucki";
  execFileSync("node", [
    join(webapp, converter),
    ...options.split(" "),
    join(root, ".img/taipei101.jpg"),
    picture,
  ]);

  const data = (path, type) =>
    `data:image/${type};base64,${readFileSync(path).toString("base64")}`;
  const html = readFileSync(join(root, "scripts/social_preview.html"), "utf8")
    .replace("ICON", data(join(webapp, "public/icon.svg"), "svg+xml"))
    .replace("PICTURE", data(picture, "png"))
    .replace("PHONE", data(phone, "png"));

  const browser = await chromium.launch();
  try {
    const page = await browser.newPage({
      viewport: { width: 1280, height: 640 },
    });
    await page.setContent(html, { waitUntil: "networkidle" });
    await page.evaluate(() => document.fonts.ready);
    await page.screenshot({ path: join(root, ".img/social_preview.png") });
  } finally {
    await browser.close();
  }
} finally {
  rmSync(dir, { recursive: true });
}
