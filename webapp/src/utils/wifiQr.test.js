import { describe, expect, it } from "vitest";
import { hotspotSsid, wifiQrDataUrl, wifiQrPayload } from "./wifiQr.js";

describe("wifiQrPayload", () => {
  it("is the WIFI: payload a phone camera joins from", () => {
    expect(wifiQrPayload("PhotoFrame - 15790", "3dv53jnpkpwx")).toBe(
      "WIFI:T:WPA;S:PhotoFrame - 15790;P:3dv53jnpkpwx;;"
    );
  });

  it("escapes the characters the format reserves, as the firmware does", () => {
    expect(wifiQrPayload(String.raw`a;b,c:d"e\f`, "p;w")).toBe(
      String.raw`WIFI:T:WPA;S:a\;b\,c\:d\"e\\f;P:p\;w;;`
    );
  });
});

describe("wifiQrDataUrl", () => {
  it("draws it as an image", () => {
    expect(wifiQrDataUrl("PhotoFrame - 15790", "3dv53jnpkpwx")).toMatch(/^data:image\/gif;base64,/);
  });
});

describe("hotspotSsid", () => {
  it("names the hotspot from the device id, as the firmware does", () => {
    expect(hotspotSsid("3c84271a2b3c")).toBe("PhotoFrame - A2B3C");
    expect(hotspotSsid("short")).toBe("");
    expect(hotspotSsid(undefined)).toBe("");
  });
});
