import { describe, expect, it } from "vitest";
import { uploadBaseName } from "./uploadName.js";

describe("uploadBaseName", () => {
  const ts = Date.UTC(2026, 11, 2, 9, 30);

  it("is 8 hex digits of hash and 4 base-36 digits of the time", () => {
    expect(uploadBaseName("IMG_1234.jpg", ts)).toMatch(/^[0-9a-f]{8}[0-9a-z]{4}$/);
    expect(uploadBaseName("IMG_1234.jpg", ts).slice(8)).toBe(ts.toString(36).slice(-4));
  });

  it("is the same for the same name and time", () => {
    expect(uploadBaseName("a.jpg", ts)).toBe(uploadBaseName("a.jpg", ts));
  });

  it("ignores the extension", () => {
    expect(uploadBaseName("a.jpg", ts)).toBe(uploadBaseName("a.png", ts));
  });

  it("differs for two photos with one name taken at different times", () => {
    expect(uploadBaseName("IMG_1.jpg", ts)).not.toBe(uploadBaseName("IMG_1.jpg", ts + 1));
    expect(uploadBaseName("IMG_1.jpg", ts)).not.toBe(uploadBaseName("IMG_2.jpg", ts));
  });

  it("never contains characters the frame refuses in a file name", () => {
    for (const name of ["../../etc/passwd", "a/b.jpg", "ü ö.heic", ".hidden"]) {
      expect(uploadBaseName(name, ts)).toMatch(/^[0-9a-z]{12}$/);
    }
  });
});
