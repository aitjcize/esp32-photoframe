// @vitest-environment jsdom
import { readFileSync } from "node:fs";
import { mount } from "@vue/test-utils";
import { describe, expect, it } from "vitest";
import Bloomin8Guide from "./Bloomin8Guide.vue";

describe("Bloomin8Guide", () => {
  it("turns on USB and backs up before it flashes, then says how to go back", () => {
    const wrapper = mount(Bloomin8Guide);
    const steps = wrapper.findAll("[data-test=gen2] > li h3").map((h) => h.text());
    expect(steps).toEqual([
      "Press the power button 4 times to turn on USB",
      "Press it once more to wake the frame",
      "Back up your frame",
      "Install PhotoFrame",
      "Go back to the Bloomin8 firmware",
    ]);
  });

  it("leaves the command line to the notes on GitHub", () => {
    const wrapper = mount(Bloomin8Guide);
    expect(wrapper.text()).not.toContain("esptool --port");
    const links = wrapper.findAll("a").filter((a) => a.text() === "use esptool");
    expect(links).toHaveLength(3);
    const heading = links[0].attributes("href").split("/docs/bloomin8.md#")[1];
    const notes = readFileSync("../docs/bloomin8.md", "utf8");
    expect(notes).toContain("\n## Back up, install and restore (Gen 2)\n");
    expect(heading).toBe("back-up-install-and-restore-gen-2");
  });

  it("opens the web installer", async () => {
    const wrapper = mount(Bloomin8Guide);
    await wrapper.get('a[href="#flash"]').trigger("click");
    expect(wrapper.emitted("install")).toHaveLength(1);
  });

  it("is for the Gen 2 only and says how to tell", () => {
    const text = mount(Bloomin8Guide).text();
    expect(text).toContain("bloomin8_c5_v2");
    expect(text).toContain("Any other answer: stop here");
    expect(text).not.toContain("Gen 1");
  });
});
