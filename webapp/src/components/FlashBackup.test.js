// @vitest-environment jsdom
import { flushPromises, mount } from "@vue/test-utils";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import FlashBackup from "./FlashBackup.vue";
import { fakeEsptool, fakePort, flashImage, sameBytes } from "../test/fakeEsptool.js";

let requestPort;
let downloads;

beforeEach(() => {
  requestPort = vi.fn(async () => fakePort());
  Object.defineProperty(navigator, "serial", { configurable: true, value: { requestPort } });
  URL.createObjectURL = vi.fn(() => "blob:backup");
  URL.revokeObjectURL = vi.fn();
  downloads = [];
  vi.spyOn(HTMLAnchorElement.prototype, "click").mockImplementation(function () {
    downloads.push(this.download);
  });
});
afterEach(() => {
  delete navigator.serial;
  vi.restoreAllMocks();
});

const mounted = (esptool) => mount(FlashBackup, { props: { esptool: async () => esptool } });

async function choose(wrapper, image, name) {
  const input = wrapper.get("input[type=file]");
  const file = { name, arrayBuffer: async () => image.slice().buffer };
  Object.defineProperty(input.element, "files", { configurable: true, value: [file] });
  await input.trigger("change");
}

describe("FlashBackup", () => {
  it("says how long both take before they start", () => {
    const cards = mounted(fakeEsptool(flashImage())).findAll(".backup-card");
    expect(cards.map((c) => c.get(".time strong").text())).toEqual([
      "Takes around 5 to 10 minutes.",
      "Takes around 5 minutes.",
    ]);
  });

  it("tells Bloomin8 owners that the backup is their only way back", () => {
    const text = mounted(fakeEsptool(flashImage())).get(".who").text();
    expect(text).toContain("Bloomin8 Canvas: always back up first");
    expect(text).toContain("only the app");
  });

  it("says how to get a Canvas to show up as a port", () => {
    const steps = mounted(fakeEsptool(flashImage())).findAll(".who ol li");
    expect(steps.map((li) => li.text().replace(/\s+/g, " "))).toEqual([
      "Plug in the USB-C cable. To restore, choose your backup file and tick the box below now.",
      expect.stringContaining("power button 4 times"),
      expect.stringContaining("once more to wake the frame. You should hear the start-up sound"),
      expect.stringContaining("pick the port that has just appeared"),
    ]);
  });

  it("says to wake a Canvas that doesn't answer", async () => {
    const wrapper = mounted(fakeEsptool(flashImage(), { fail: { connect: "No serial data" } }));
    await wrapper.get("[data-test=backup]").trigger("click");
    await flushPromises();
    expect(wrapper.get("[role=alert]").text()).toContain("press its power button once");

    // one that answered is awake
    const locked = mounted(fakeEsptool(flashImage(), { security: { flashCryptCnt: 1 } }));
    await locked.get("[data-test=backup]").trigger("click");
    await flushPromises();
    expect(locked.get("[role=alert]").text()).toMatch(/locked or encrypted.*can't restore it\.$/);
  });

  it("saves the frame's flash to a file", async () => {
    const wrapper = mounted(fakeEsptool(flashImage()));
    await wrapper.get("[data-test=backup]").trigger("click");
    await flushPromises();
    expect(downloads).toEqual([expect.stringMatching(/^frame-backup-esp32-c5-aabbccddee01-/)]);
    expect(wrapper.text()).toContain("Backup complete and checked");
  });

  it("reads only what holds data, says so, and times that alone", async () => {
    vi.useFakeTimers();
    try {
      const esptool = fakeEsptool(flashImage().fill(0xff, 0x120000));
      const { ESPLoader } = esptool;
      esptool.ESPLoader = class extends ESPLoader {
        async flashMd5sum(at, length) {
          vi.advanceTimersByTime(60_000); // 16 minutes of checking
          return super.flashMd5sum(at, length);
        }
        async readFlash(at, length, onPacket) {
          vi.advanceTimersByTime(60_000);
          const data = await super.readFlash(at, length, onPacket);
          if (at === 0) await new Promise(() => {}); // stop after the first of 9
          return data;
        }
      };
      const wrapper = mounted(esptool);
      await wrapper.get("[data-test=backup]").trigger("click");
      await vi.waitFor(() => expect(wrapper.text()).toContain("min left"));
      expect(wrapper.get(".running").text()).toContain("Reading 1.1 MB of data");
      expect(wrapper.get(".running").text()).toContain("about 8 min left");
    } finally {
      vi.useRealTimers();
    }
  });

  it("restores only after a file is chosen and confirmed", async () => {
    const flash = flashImage(0x200000, 0x00);
    const esptool = fakeEsptool(flash);
    const wrapper = mounted(esptool);
    const button = wrapper.get("[data-test=restore]");
    expect(button.element.disabled).toBe(true);
    const image = flashImage(0x200000, 0x77);
    await choose(wrapper, image, "backup.bin");
    expect(button.element.disabled).toBe(true);
    await wrapper.get(".confirm input").setValue(true);
    expect(button.element.disabled).toBe(false);
    await button.trigger("click");
    await flushPromises();
    expect(sameBytes(flash, image)).toBe(true);
    expect(wrapper.text()).toContain("Restored and checked");
  });

  it("says why it refused a file, and writes nothing", async () => {
    const esptool = fakeEsptool(flashImage());
    const wrapper = mounted(esptool);
    await choose(wrapper, new Uint8Array(100), "firmware.bin");
    await wrapper.get(".confirm input").setValue(true);
    await wrapper.get("[data-test=restore]").trigger("click");
    await flushPromises();
    expect(wrapper.get("[role=alert]").text()).toContain("this file is 100");
    expect(wrapper.text()).not.toContain("stopped partway");
    expect(esptool.log).not.toContain("write");
  });

  it("warns when a restore fails, even before any progress", async () => {
    const wrapper = mounted(fakeEsptool(flashImage(), { fail: { write: "Port lost" } }));
    await choose(wrapper, flashImage(), "backup.bin");
    await wrapper.get(".confirm input").setValue(true);
    await wrapper.get("[data-test=restore]").trigger("click");
    await flushPromises();
    expect(wrapper.get("[role=alert]").text()).toContain("stopped partway: Port lost");
  });

  it("saves nothing and can be tried again when the read or the connection fails", async () => {
    for (const fail of [{ read: "Digest mismatch" }, { connect: "No serial data" }]) {
      const wrapper = mounted(fakeEsptool(flashImage(), { fail }));
      await wrapper.get("[data-test=backup]").trigger("click");
      await flushPromises();
      expect(wrapper.get("[role=alert]").text()).toContain(Object.values(fail)[0]);
      expect(wrapper.get("[data-test=backup]").element.disabled).toBe(false);
    }
    expect(downloads).toEqual([]);
  });

  it("does nothing when no port is picked", async () => {
    requestPort.mockRejectedValue(new Error("cancelled"));
    const wrapper = mounted(fakeEsptool(flashImage()));
    await wrapper.get("[data-test=backup]").trigger("click");
    await flushPromises();
    expect(wrapper.find("[role=alert]").exists()).toBe(false);
  });

  it("explains itself in a browser without Web Serial", () => {
    delete navigator.serial;
    const wrapper = mounted(fakeEsptool(flashImage()));
    expect(wrapper.get("[data-test=backup]").element.disabled).toBe(true);
    expect(wrapper.text()).toContain("Chrome, Edge or Opera");
  });
});
