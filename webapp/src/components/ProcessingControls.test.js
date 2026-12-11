// @vitest-environment jsdom
import { describe, expect, it } from "vitest";
import { getDefaultParams } from "@aitjcize/epaper-image-convert";
import ProcessingControls from "./ProcessingControls.vue";
import { useAppStore } from "../stores";
import { mountApp } from "../test/mount.js";

function mounted(params = {}, { preset = "balanced", displayType = "spectra6" } = {}) {
  const wrapper = mountApp(ProcessingControls, {
    props: { params: { ...getDefaultParams(), ...params }, preset },
  });
  useAppStore().systemInfo.display_type = displayType;
  return wrapper;
}

const labels = (wrapper) => wrapper.findAll(".v-label").map((l) => l.text());

describe("ProcessingControls", () => {
  it("offers every preset plus Custom, the current one active", async () => {
    const wrapper = mounted({}, { preset: "vivid" });
    const buttons = wrapper.find(".v-btn-group").findAll("button");
    expect(buttons.map((b) => b.text())).toEqual([
      "Balanced (Default)",
      "Dynamic",
      "Vivid",
      "Soft",
      "Grayscale",
      "Custom",
    ]);
    expect(buttons[2].classes()).toContain("v-btn--active");
  });

  it("picking a preset emits it twice: as the model and as a change", async () => {
    const wrapper = mounted();
    await wrapper.find(".v-btn-group").findAll("button")[3].trigger("click");
    expect(wrapper.emitted("update:preset")).toEqual([["soft"]]);
    expect(wrapper.emitted("preset-change")).toEqual([["soft"]]);
  });

  it("an edit emits a new params object and leaves the prop alone", async () => {
    const params = { ...getDefaultParams(), scaleMode: "cover" };
    const wrapper = mountApp(ProcessingControls, { props: { params } });
    await wrapper.find('input[type="checkbox"]').setValue(false);
    const [[emitted]] = wrapper.emitted("update:params");
    expect(emitted).toEqual({ ...params, compressDynamicRange: false });
    expect(params.compressDynamicRange).toBe(true);
  });

  it.each([
    ["contrast", ["Contrast"], ["Strength", "Shadow Boost"]],
    ["scurve", ["Strength", "Shadow Boost", "Highlight Compress", "Midpoint"], ["Contrast"]],
  ])("tone mode %s shows its own sliders", async (toneMode, shown, hidden) => {
    const wrapper = mounted({ toneMode });
    for (const l of shown) expect(labels(wrapper)).toContain(l);
    for (const l of hidden) expect(labels(wrapper)).not.toContain(l);
  });

  it.each([
    ["cover", false],
    ["fit", true],
    [undefined, false],
  ])("scale mode %s shows the background: %s", (scaleMode, shown) => {
    const wrapper = mounted({ scaleMode });
    expect(labels(wrapper).includes("Background Color")).toBe(shown);
  });

  it.each([
    ["spectra6", true],
    ["gc16", false],
    ["gc4", false],
  ])("%s panel shows saturation: %s", async (displayType, shown) => {
    const wrapper = mounted({}, { displayType });
    await wrapper.vm.$nextTick();
    expect(labels(wrapper).includes("Saturation")).toBe(shown);
  });

  it("shadow boost goes from -1 (compress) to 1 (lift)", () => {
    const wrapper = mounted({ toneMode: "scurve" });
    const slider = wrapper
      .findAll(".v-slider")
      .find((s) => s.find(".v-label").text() === "Shadow Boost");
    const thumb = slider.find('[role="slider"]');
    expect(thumb.attributes("aria-valuemin")).toBe("-1");
    expect(thumb.attributes("aria-valuemax")).toBe("1");
  });

  it("shows slider values to two places", () => {
    const wrapper = mounted({ exposure: 1.234 });
    expect(wrapper.text()).toContain("1.23");
  });
});
