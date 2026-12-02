// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { copyText } from "./clipboard.js";

afterEach(() => {
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

describe("copyText", () => {
  it("uses the clipboard API in a secure context", async () => {
    const writeText = vi.fn().mockResolvedValue();
    vi.stubGlobal("isSecureContext", true);
    vi.stubGlobal("navigator", { clipboard: { writeText } });
    await copyText("report");
    expect(writeText).toHaveBeenCalledWith("report");
  });

  it("falls back to the copy command over plain http, and tidies up", async () => {
    vi.stubGlobal("isSecureContext", false);
    let copied;
    document.execCommand = vi.fn(() => {
      copied = document.activeElement?.value ?? document.querySelector("textarea")?.value;
      return true;
    });
    await copyText("report");
    expect(document.execCommand).toHaveBeenCalledWith("copy");
    expect(copied).toBe("report");
    expect(document.querySelector("textarea")).toBeNull();
  });

  it("fails when the browser rejects the copy command", async () => {
    vi.stubGlobal("isSecureContext", false);
    document.execCommand = vi.fn(() => false);
    await expect(copyText("report")).rejects.toThrow("copy command was rejected");
    expect(document.querySelector("textarea")).toBeNull();
  });
});
