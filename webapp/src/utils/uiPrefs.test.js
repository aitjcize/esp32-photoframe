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

  it.each([
    [true, true, true],
    [true, false, false],
    [false, true, false],
  ])("chosen %s, window wide enough %s: in effect %s", async (chosen, wide, on) => {
    localStorage.setItem(KEY, String(chosen));
    vi.spyOn(window, "matchMedia").mockReturnValue({ matches: wide, addEventListener() {} });
    const { wideEditFits, wideEditOn } = await import("./uiPrefs.js");
    expect(wideEditFits.value).toBe(wide);
    expect(wideEditOn.value).toBe(on);
  });

  it("follows the window width and keeps the choice", async () => {
    localStorage.setItem(KEY, "true");
    let onChange;
    vi.spyOn(window, "matchMedia").mockImplementation((query) => ({
      matches: true,
      media: query,
      addEventListener: (_, fn) => (onChange = fn),
    }));
    const { WIDE_EDIT_MIN_WIDTH, wideEdit, wideEditOn } = await import("./uiPrefs.js");
    expect(window.matchMedia).toHaveBeenCalledWith(`(min-width: ${WIDE_EDIT_MIN_WIDTH}px)`);
    onChange({ matches: false });
    expect(wideEditOn.value).toBe(false);
    expect(wideEdit.value).toBe(true);
    onChange({ matches: true });
    expect(wideEditOn.value).toBe(true);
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
