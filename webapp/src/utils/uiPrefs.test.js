// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { nextTick } from "vue";

const KEY = "photoframe.wideEdit";

beforeEach(() => {
  vi.resetModules();
  localStorage.clear();
});
afterEach(() => {
  vi.restoreAllMocks();
});

describe("wideEdit", () => {
  it.each([
    [null, false],
    ["true", true],
    ["false", false],
    ["yes", false],
  ])("stored %j starts as %s", async (stored, expected) => {
    if (stored !== null) localStorage.setItem(KEY, stored);
    const { wideEdit } = await import("./uiPrefs.js");
    expect(wideEdit.value).toBe(expected);
  });

  it("remembers a change", async () => {
    const { wideEdit } = await import("./uiPrefs.js");
    wideEdit.value = true;
    await nextTick();
    expect(localStorage.getItem(KEY)).toBe("true");
  });

  it("works without storage (private mode)", async () => {
    vi.spyOn(Storage.prototype, "getItem").mockImplementation(() => {
      throw new Error("SecurityError");
    });
    vi.spyOn(Storage.prototype, "setItem").mockImplementation(() => {
      throw new Error("SecurityError");
    });
    const { wideEdit } = await import("./uiPrefs.js");
    expect(wideEdit.value).toBe(false);
    wideEdit.value = true;
    await nextTick();
    expect(wideEdit.value).toBe(true);
  });
});
