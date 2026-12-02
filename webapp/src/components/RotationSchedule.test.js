// @vitest-environment jsdom
import { describe, expect, it, vi } from "vitest";
import { nextTick } from "vue";
import RotationSchedule from "./RotationSchedule.vue";
import { mountApp } from "../test/mount.js";

function mounted(rules, props = {}) {
  return mountApp(RotationSchedule, { props: { modelValue: rules, ...props } });
}

const lastEmitted = (wrapper) => wrapper.emitted("update:modelValue")?.at(-1)?.[0];
const button = (wrapper, text) => wrapper.findAll("button").find((b) => b.text() === text);

describe("RotationSchedule", () => {
  it("shows one card per schedule with its description", () => {
    const wrapper = mounted(["0 */12 *", "*/30 8-22 1-5"]);
    expect(wrapper.text()).toContain("Schedule 1");
    expect(wrapper.text()).toContain("Schedule 2");
  });

  it("loading a rule the builder would write differently emits nothing", async () => {
    const wrapper = mounted(["0 */12 *"]);
    await wrapper.setProps({ modelValue: ["0 0,12 *"] });
    await nextTick();
    expect(wrapper.emitted("update:modelValue")).toBeUndefined();
  });

  it("adding a schedule emits one more rule", async () => {
    const wrapper = mounted(["0 */12 *"]);
    await button(wrapper, "Add another schedule").trigger("click");
    expect(lastEmitted(wrapper)).toHaveLength(2);
    expect(lastEmitted(wrapper)[0]).toBe("0 */12 *");
  });

  it("removing the last schedule leaves a fresh one", async () => {
    const wrapper = mounted(["0 8 *", "0 20 *"]);
    const deletes = wrapper.findAll("button").filter((b) => b.text() === "");
    await deletes[0].trigger("click");
    expect(lastEmitted(wrapper)).toEqual(["0 20 *"]);
    expect(wrapper.text()).not.toContain("Schedule 2");
  });

  it("an advanced card emits the rule as typed and flags a bad one", async () => {
    const wrapper = mounted(["0 */12 *"]);
    await button(wrapper, "Advanced (cron)").trigger("click");
    const input = wrapper.find('input[type="text"]');
    await input.setValue("*/30 8-22 1-5");
    expect(lastEmitted(wrapper)).toEqual(["*/30 8-22 1-5"]);
    expect(wrapper.text()).not.toContain("Invalid cron expression");

    await input.setValue("61 * *");
    expect(wrapper.text()).toContain("Invalid cron expression");
  });

  it("going back to the builder keeps the rule's meaning", async () => {
    const wrapper = mounted(["0 */12 *"]);
    await button(wrapper, "Advanced (cron)").trigger("click");
    await wrapper.find('input[type="text"]').setValue("0 */6 *");
    await button(wrapper, "Use builder").trigger("click");
    expect(lastEmitted(wrapper)).toEqual(["0 */6 *"]);
    expect(button(wrapper, "Advanced (cron)")).toBeDefined();
  });

  it("warns past the frame's seven rules and stops offering more", async () => {
    const eight = Array.from({ length: 8 }, (_, h) => `0 ${h} *`);
    const wrapper = mounted(eight);
    expect(wrapper.text()).toContain("This uses 8 rules, but the device supports at most 7");
    expect(button(wrapper, "Add another schedule").attributes("disabled")).toBeDefined();
  });

  it("lists the next four rotations, or says there are none", () => {
    vi.useFakeTimers({ toFake: ["Date"] });
    try {
      vi.setSystemTime(new Date(2026, 0, 5, 9, 30)); // a Monday morning, local time
      const label = (d) =>
        d.toLocaleString([], { weekday: "short", hour: "2-digit", minute: "2-digit" });
      const chips = mounted(["0 */12 *"]).findAll(".v-chip--variant-tonal");
      expect(chips.map((c) => c.text())).toEqual(
        [
          new Date(2026, 0, 5, 12, 0),
          new Date(2026, 0, 6, 0, 0),
          new Date(2026, 0, 6, 12, 0),
          new Date(2026, 0, 7, 0, 0),
        ].map(label)
      );
      const none = mounted(["61 * *"]);
      // an unparsable rule has no runs
      expect(none.text()).toContain("No upcoming rotations");
      expect(none.findAll(".v-chip--variant-tonal")).toHaveLength(0);
    } finally {
      vi.useRealTimers();
    }
  });

  it("is greyed out when auto-rotate is off", () => {
    const wrapper = mounted(["0 */12 *"], { disabled: true });
    expect(wrapper.find(".v-card").classes()).toContain("v-card--disabled");
    expect(button(wrapper, "Add another schedule").attributes("disabled")).toBeDefined();
  });
});
