// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import LastCrash from "./LastCrash.vue";
import { useAppStore } from "../stores";
import { fakeFetch, textResponse } from "../test/fakeFetch.js";
import { flushPromises, mountApp } from "../test/mount.js";

const CRASH = {
  summary: "LoadProhibited | task httpd | fw v2.20.1",
  reason: "LoadProhibited, vaddr 0x00000000",
  task: "httpd",
  pc: "0x4201a2b3",
  backtrace: ["0x4201a2b3", "0x4201c3d4"],
  backtrace_corrupted: false,
  firmware: "v2.20.1",
  elf_sha256: "1a2b3c4d",
  time: 1790000000,
  dump_size: 23456,
};

function mountWith(crash) {
  const wrapper = mountApp(LastCrash);
  const store = useAppStore();
  store.systemInfo = { ...store.systemInfo, last_crash: crash };
  return { wrapper, store };
}

beforeEach(() => {
  vi.spyOn(console, "error").mockImplementation(() => {});
});
afterEach(() => {
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe("LastCrash", () => {
  it("shows nothing without a crash", async () => {
    const { wrapper } = mountWith(null);
    await flushPromises();
    expect(wrapper.text()).toBe("");
  });

  it("shows when, which build and the trace", async () => {
    const { wrapper } = mountWith(CRASH);
    await flushPromises();
    const text = wrapper.text();
    expect(text).toContain(new Date(1790000000 * 1000).toLocaleString());
    expect(text).toContain("v2.20.1 (ELF 1a2b3c4d)");
    expect(wrapper.find("pre").text()).toBe(
      "task httpd\npc   0x4201a2b3\nbt   0x4201a2b3 0x4201c3d4"
    );
  });

  it.each([
    [{ time: null }, "Unknown (the frame's clock was not set)"],
    [{ firmware: null }, "Unknown build (ELF 1a2b3c4d)"],
    [{ firmware: null, elf_sha256: null }, "Firmware: Unknown build"],
    [{ backtrace_corrupted: true }, "0x4201c3d4 (corrupted)"],
  ])("explains missing details %j", async (patch, expected) => {
    const { wrapper } = mountWith({ ...CRASH, ...patch });
    await flushPromises();
    expect(wrapper.text()).toContain(expected);
  });

  it("copies the summary and says so for three seconds", async () => {
    vi.useFakeTimers();
    const writeText = vi.fn().mockResolvedValue();
    vi.stubGlobal("isSecureContext", true);
    vi.stubGlobal("navigator", { clipboard: { writeText } });
    const { wrapper } = mountWith(CRASH);
    await vi.advanceTimersByTimeAsync(0);

    await wrapper.findAll("button")[0].trigger("click");
    await vi.advanceTimersByTimeAsync(0);
    expect(writeText).toHaveBeenCalledWith(CRASH.summary);
    expect(wrapper.text()).toContain("Copied");

    await vi.advanceTimersByTimeAsync(3000);
    expect(wrapper.text()).toContain("Copy Report");
  });

  it("clears the record on the frame and hides", async () => {
    vi.stubGlobal("fetch", fakeFetch({ "POST /api/crash/clear": { status: "success" } }));
    const { wrapper, store } = mountWith(CRASH);
    await flushPromises();
    await wrapper.findAll("button")[1].trigger("click");
    await flushPromises();
    expect(store.systemInfo.last_crash).toBeNull();
    expect(wrapper.text()).toBe("");
  });

  it("keeps the record and says so when clearing fails", async () => {
    vi.stubGlobal("fetch", fakeFetch({ "POST /api/crash/clear": textResponse("", 500) }));
    const { wrapper, store } = mountWith(CRASH);
    await flushPromises();
    await wrapper.findAll("button")[1].trigger("click");
    await flushPromises();
    expect(store.systemInfo.last_crash).toEqual(CRASH);
    expect(wrapper.text()).toContain("Failed to clear the crash report");
  });
});
