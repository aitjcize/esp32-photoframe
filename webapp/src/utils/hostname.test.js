import { describe, expect, it } from "vitest";
import { mdnsHostname, shortNameHint } from "./hostname.js";

// The cases of the firmware's own test (host_tests/test_hostname.cpp)
describe("mdnsHostname", () => {
  it.each([
    ["Living Room PhotoFrame", "living-room-photoframe"],
    ["PhotoFrame", "photoframe"],
    ["frame-2", "frame-2"],
    ["A  &  B", "a-b"],
    ["  Leading", "leading"],
    ["Trailing!!", "trailing"],
    ["Café Frame", "caf-frame"],
    ["x_y.z", "x-y-z"],
    ["Living_Room", "living-room"],
    ["123", "123"],
  ])("%s -> %s", (name, host) => {
    expect(mdnsHostname(name)).toBe(host);
  });

  it("falls back to photoframe when nothing is left", () => {
    expect(mdnsHostname("")).toBe("photoframe");
    expect(mdnsHostname("!!!")).toBe("photoframe");
    expect(mdnsHostname("家")).toBe("photoframe");
  });

  it("stops at the length the frame's buffer holds", () => {
    expect(mdnsHostname("abcdefgh", 4)).toBe("abcd");
    expect(mdnsHostname("abc def", 4)).toBe("abc");
    expect(mdnsHostname("a".repeat(80))).toHaveLength(63);
  });
});

describe("shortNameHint", () => {
  it.each(["http://nas", "http://NAS:8080/image", " https://me:pw@nas/x ", "http://nas."])(
    "explains %s",
    (url) => expect(shortNameHint(url)).toContain("ending in .ts.net")
  );

  it.each([
    "http://nas.tail1.ts.net:8000",
    "http://homeassistant.local:8123",
    "http://100.85.10.3:8080",
    "http://[fd7a::1]/x",
    "http://",
    "nas",
    "",
    undefined,
  ])("says nothing for %s", (url) => expect(shortNameHint(url)).toBe(""));
});
