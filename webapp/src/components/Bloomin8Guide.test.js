// @vitest-environment jsdom
import { mount } from "@vue/test-utils";
import { describe, expect, it } from "vitest";
import Bloomin8Guide from "./Bloomin8Guide.vue";

describe("Bloomin8Guide", () => {
  it("turns on USB and backs up before it flashes, then says how to go back", async () => {
    const wrapper = mount(Bloomin8Guide);
    const steps = wrapper.findAll("[data-test=gen2] > li h3").map((h) => h.text());
    expect(steps).toEqual([
      "Press the power button 4 times to turn on USB",
      "Back up your frame",
      "Install PhotoFrame",
      "Go back to the Bloomin8 firmware",
    ]);
    // the flash command waits for the owner to confirm the backup
    expect(wrapper.text()).not.toContain("@flash_args");
    await wrapper.get("[data-test=ask]").trigger("click");
    expect(wrapper.text()).toContain("Have you backed up this Bloomin8 Canvas?");
    expect(wrapper.text()).not.toContain("@flash_args");
    await wrapper.get("[data-test=confirm]").trigger("click");
    expect(wrapper.text()).toContain("@flash_args");
    const commands = wrapper
      .findAll("pre")
      .flatMap((pre) => pre.text().split("\n"))
      .filter((line) => line.startsWith("esptool"));
    expect(commands).toHaveLength(4);
    for (const line of commands) expect(line).toContain("--chip esp32c5");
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
