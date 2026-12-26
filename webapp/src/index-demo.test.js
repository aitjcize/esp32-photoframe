// @vitest-environment jsdom
import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { describe, expect, it } from "vitest";
import boards from "../../boards/boards.json";
import { groupByVendor } from "./utils/deviceCatalog";

const root = resolve(import.meta.dirname, "../..");
const page = new DOMParser().parseFromString(
  readFileSync(resolve(root, "webapp/index-demo.html"), "utf8"),
  "text/html"
);
const meta = (name) =>
  page.querySelector(`meta[name="${name}"], meta[property="${name}"]`)?.content;

// What search engines and link previews read, before any script runs
describe("the website's page", () => {
  it("has a title and description that fit a search result", () => {
    expect(page.title).toMatch(/ESP32 PhotoFrame.*e-paper photo frames/);
    expect(page.title.length).toBeLessThanOrEqual(75);
    expect(meta("description").length).toBeLessThanOrEqual(180);
  });

  it("names the maker of every device", () => {
    const text = page.querySelector("noscript").textContent.replace(/\s+/g, " ");
    for (const { id, name } of groupByVendor(boards)) {
      if (id === "diy") continue;
      expect(text, id).toContain(name);
      expect(meta("description"), id).toContain(name);
    }
  });

  it("has a preview image that is deployed, in the size it says", () => {
    const site = page.querySelector('link[rel="canonical"]').href;
    const image = meta("og:image");
    expect(image.startsWith(site)).toBe(true);
    const name = image.slice(site.length);
    const png = readFileSync(resolve(root, ".img", name));
    expect(png.readUInt32BE(16)).toBe(Number(meta("og:image:width")));
    expect(png.readUInt32BE(20)).toBe(Number(meta("og:image:height")));
    // GitHub takes no larger one
    expect(png.length).toBeLessThan(1_000_000);
    for (const deploys of [".github/workflows/build.yml", "scripts/launch_demo.py"]) {
      expect(readFileSync(resolve(root, deploys), "utf8"), deploys).toContain(name);
    }
  });

  it("describes the project in data that parses", () => {
    const data = JSON.parse(page.querySelector('script[type="application/ld+json"]').textContent);
    expect(data.url).toBe(page.querySelector('link[rel="canonical"]').href);
    expect(data.image).toBe(meta("og:image"));
  });
});
