import { describe, expect, it } from "vitest";
import { looksLikeConfigExport, sameValue, settingsNotTakenIn } from "./configImport.js";

describe("looksLikeConfigExport", () => {
  it.each([
    [{ config: {} }, true],
    [{ processing: { exposure: 1 } }, true],
    [{ palette: {}, system_info: {} }, true],
    [{ system_info: {} }, false],
    [{ config: [] }, false],
    [{ config: "x" }, false],
    [[{ config: {} }], false],
    [null, false],
    [42, false],
    ["config", false],
  ])("%j -> %s", (data, expected) => {
    expect(looksLikeConfigExport(data)).toBe(expected);
  });
});

describe("sameValue", () => {
  it.each([
    [1, 1, true],
    ["a", "b", false],
    [["0 8 *"], ["0 8 *"], true],
    [["0 8 *"], ["0 8 *", "0 9 *"], false],
    [{ a: { b: 1 } }, { a: { b: 1 } }, true],
    [{ a: 1 }, { a: 1, b: 2 }, false],
    [null, {}, false],
    [true, "true", false],
  ])("%j vs %j -> %s", (a, b, expected) => {
    expect(sameValue(a, b)).toBe(expected);
  });
});

describe("settingsNotTakenIn", () => {
  const now = {
    auto_rotate: true,
    rotate_cron: ["0 8 *"],
    http_auth_enabled: true,
    ca_cert_set: false,
    last_fetch_error: "x",
    sd_card_available: false,
    ai_configured: false,
  };

  it("names imported settings the frame reports differently", () => {
    expect(settingsNotTakenIn({ auto_rotate: "yes", rotate_cron: ["0 8 *"] }, now)).toEqual([
      "auto_rotate",
    ]);
  });

  it("ignores read-only status and keys the frame does not report", () => {
    const imported = {
      http_auth_enabled: false,
      ca_cert_set: true,
      last_fetch_error: "",
      // reported by the frame, but status rather than a setting
      sd_card_available: true,
      ai_configured: true,
      field_from_a_newer_firmware: 1,
    };
    expect(settingsNotTakenIn(imported, now)).toEqual([]);
  });
});
