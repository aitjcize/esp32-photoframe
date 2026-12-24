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
      "Takes around 11 minutes.",
      "Takes around 11 minutes.",
    ]);
  });

  it("tells Bloomin8 owners that the backup is their only way back", () => {
    const text = mounted(fakeEsptool(flashImage())).get(".who").text();
    expect(text).toContain("Bloomin8 Canvas: always back up first");
    expect(text).toContain("only the app");
  });

  it("saves the frame's flash to a file", async () => {
    const wrapper = mounted(fakeEsptool(flashImage()));
    await wrapper.get("[data-test=backup]").trigger("click");
    await flushPromises();
    expect(downloads).toEqual([expect.stringMatching(/^frame-backup-esp32-c5-aabbccddee01-/)]);
    expect(wrapper.text()).toContain("Backup complete and checked");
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
