// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { nextTick } from "vue";
import RotationSchedule from "./RotationSchedule.vue";
import { mountApp } from "../test/mount.js";
import { SCHEDULE_SETTINGS } from "../utils/cron.js";

let wrapper;
afterEach(() => {
  wrapper?.unmount();
  wrapper = undefined;
});

// A schedule per rule unless given as objects
const sched = (cron, extra = {}) => ({
  ...SCHEDULE_SETTINGS,
  ...extra,
  id: extra.id ?? "",
  cron: Array.isArray(cron) ? cron : [cron],
});
// The frame's key order
const frameForm = (s) => {
  const out = { id: s.id, cron: s.cron };
  for (const key of Object.keys(SCHEDULE_SETTINGS)) out[key] = s[key];
  return out;
};
function mounted(schedules, props = {}) {
  const value = schedules.map((s) => (typeof s === "string" || Array.isArray(s) ? sched(s) : s));
  wrapper = mountApp(RotationSchedule, {
    props: { modelValue: value, ...props },
    attachTo: document.body,
  });
  return wrapper;
}

const lastEmitted = (w) => w.emitted("update:modelValue")?.at(-1)?.[0];
const rules = (w) => lastEmitted(w).flatMap((s) => s.cron);
const BOTH = [
  { title: "Frame storage", value: "storage" },
  { title: "URL", value: "url" },
];
// The dialog is teleported to the body
const bodyButton = (text) =>
  [...document.querySelectorAll("button")].find((b) => b.textContent.trim() === text);
const dialogText = () => document.querySelector('[data-testid="schedule-dialog"]')?.textContent;
const state = (w) => w.vm.$.setupState;
async function click(text) {
  bodyButton(text).click();
  await nextTick();
}

describe("RotationSchedule", () => {
  it("shows a row per schedule with its description", () => {
    const w = mounted(["0 */12 *", "*/30 8-22 1-5"]);
    const rows = w.findAll('[data-testid="schedule-row"]');
    expect(rows).toHaveLength(2);
    expect(rows[0].text()).toContain("Schedule 1");
    expect(rows[1].text()).toContain("Rotate every 30 minutes, 8 AM–10 PM, weekdays");
  });

  it("loading a rule the builder would write differently emits nothing", async () => {
    const w = mounted(["0 */12 *"]);
    await w.setProps({ modelValue: [sched("0 0,12 *")] });
    await nextTick();
    expect(w.emitted("update:modelValue")).toBeUndefined();
  });

  it("a schedule of several rules is one row, and keeps them together", () => {
    const w = mounted([sched(["0 7 *", "30 12 *"], { id: "3f9a12c4" })]);
    expect(w.findAll('[data-testid="schedule-row"]')).toHaveLength(1);
    expect(w.text()).toContain("Rotate at 7:00 AM, 12:30 PM, every day");
  });

  it("adds a schedule from the dialog with an id of its own, or nothing on Cancel", async () => {
    const w = mounted([sched("0 */12 *", { id: "3f9a12c4" })]);
    await click("Add schedule");
    expect(dialogText()).toContain("New schedule");
    await click("Cancel");
    expect(w.emitted("update:modelValue")).toBeUndefined();

    await click("Add schedule");
    await click("Done");
    const out = lastEmitted(w);
    expect(out).toHaveLength(2);
    expect(out[0]).toEqual(frameForm(sched("0 */12 *", { id: "3f9a12c4" })));
    expect(out[1].id).toMatch(/^[0-9a-f]{8}$/);
    expect(out[1].cron).toEqual(["0 */12 *"]);
  });

  it("edits a schedule in the dialog and keeps its id", async () => {
    const w = mounted([sched("0 */12 *", { id: "3f9a12c4" })]);
    await w.find('[data-testid="schedule-row"]').trigger("click");
    expect(dialogText()).toContain("Schedule 1");
    state(w).draft.every = 6;
    await nextTick();
    // Nothing changes until Done
    expect(w.emitted("update:modelValue")).toBeUndefined();
    await click("Done");
    expect(lastEmitted(w)).toEqual([frameForm(sched("0 */6 *", { id: "3f9a12c4" }))]);
  });

  it("removing the last schedule leaves a fresh one", async () => {
    const w = mounted(["0 8 *", "0 20 *"]);
    await w.findAll('button[aria-label="Delete schedule"]')[0].trigger("click");
    expect(rules(w)).toEqual(["0 20 *"]);
    expect(w.findAll('button[aria-label="Delete schedule"]')).toHaveLength(0);
  });

  it("advanced mode takes a rule per line (or ;) and flags a bad one", async () => {
    const w = mounted(["0 */12 *"]);
    await w.find('[data-testid="schedule-row"]').trigger("click");
    await click("Advanced (cron)");
    const draft = state(w).draft;
    draft.raw = "*/30 8-22 1-5\n0 20 0,6";
    await nextTick();
    expect(dialogText()).not.toContain("Invalid cron expression");
    expect(state(w).draftValid).toBe(true);

    draft.raw = "*/30 8-22 1-5\n61 * *";
    await nextTick();
    expect(dialogText()).toContain("Invalid cron expression");
    expect(bodyButton("Done").disabled).toBe(true);

    draft.raw = "*/30 8-22 1-5\n0 20 0,6; 0 9 0,6";
    await nextTick();
    await click("Done");
    expect(rules(w)).toEqual(["*/30 8-22 1-5", "0 20 0,6", "0 9 0,6"]);
  });

  it("going back to the builder keeps the rules' meaning", async () => {
    const w = mounted(["0 */12 *"]);
    await w.find('[data-testid="schedule-row"]').trigger("click");
    await click("Advanced (cron)");
    state(w).draft.raw = "0 7 *\n30 12 *";
    await nextTick();
    await click("Use builder");
    expect(state(w).draft.raw).toBeNull();
    expect(state(w).draft.times).toEqual(["07:00", "12:30"]);
    await click("Done");
    expect(rules(w)).toEqual(["0 7 *", "30 12 *"]);
    expect(lastEmitted(w)).toHaveLength(1);
  });

  it("warns past the frame's seven rules and stops offering more", async () => {
    const eight = Array.from({ length: 8 }, (_, h) => `0 ${h} *`);
    const w = mounted(eight);
    expect(w.text()).toContain("This uses 8 rules, but the device supports at most 7");
    const add = w.findAll("button").find((b) => b.text() === "Add schedule");
    expect(add.attributes("disabled")).toBeDefined();

    // A schedule that would go past them can't be saved
    const six = mounted(Array.from({ length: 6 }, (_, h) => `0 ${h} *`));
    await six.find('[data-testid="schedule-row"]').trigger("click");
    state(six).draft.mode = "times";
    state(six).draft.times = ["08:00", "09:15"];
    await nextTick();
    expect(state(six).draftValid).toBe(true);
    state(six).draft.times = ["08:00", "09:15", "10:30"];
    await nextTick();
    expect(dialogText()).toContain("would use more than 7 rules");
    expect(state(six).draftValid).toBe(false);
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
      wrapper.unmount();
      const none = mounted(["61 * *"]);
      // an unparsable rule has no runs
      expect(none.text()).toContain("No upcoming rotations");
      expect(none.findAll(".v-chip--variant-tonal")).toHaveLength(0);
    } finally {
      vi.useRealTimers();
    }
  });

  it("asks for a source only when the frame has two, and a URL for URL schedules", async () => {
    const one = mounted([sched("0 8 *", { source: "url" })], { sourceOptions: BOTH.slice(1) });
    await one.find('[data-testid="schedule-row"]').trigger("click");
    expect(document.querySelector('[data-testid="schedule-dialog"] .v-select')).toBeNull();
    expect(dialogText()).toContain("Image URL");
    // A URL schedule needs its URL
    expect(state(one).draftValid).toBe(false);
    state(one).draft.url = " http://ha.local/dash.png ";
    await nextTick();
    await click("Done");
    expect(lastEmitted(one)[0]).toMatchObject({ source: "url", url: "http://ha.local/dash.png" });
    one.unmount();

    const w = mounted([sched("0 8 *", { source: "url", url: "http://a/" }), sched("0 */2 *")], {
      sourceOptions: BOTH,
    });
    // Named as the image server's dashboard names them
    expect(w.text()).toContain("every day · URL: a");
    expect(w.text()).toContain("· Storage");
    await w.findAll('[data-testid="schedule-row"]')[1].trigger("click");
    expect(dialogText()).toContain("Order");
    expect(dialogText()).not.toContain("Image URL");
    state(w).draft.source = "url";
    await nextTick();
    expect(dialogText()).toContain("Access token");
    expect(dialogText()).toContain("Let this server manage the frame's settings");
    state(w).draft.url = "ftp://x/";
    await nextTick();
    expect(dialogText()).toContain("Enter an http:// or https:// URL");
    expect(state(w).draftValid).toBe(false);
    // Switched back to storage, a valid URL stays for later; one the frame
    // would refuse goes
    state(w).draft.source = "storage";
    await nextTick();
    expect(state(w).draftValid).toBe(true);
    await click("Done");
    expect(lastEmitted(w)[1]).toMatchObject({ source: "storage", url: "" });
    await w.findAll('[data-testid="schedule-row"]')[0].trigger("click");
    state(w).draft.source = "storage";
    await nextTick();
    await click("Done");
    expect(lastEmitted(w)[0]).toMatchObject({ source: "storage", url: "http://a/" });
  });

  it("moves a schedule off a source the frame no longer has", async () => {
    // A storage schedule, and the SD card is gone
    const w = mounted([sched("0 8 *")], { sourceOptions: BOTH.slice(1) });
    await w.find('[data-testid="schedule-row"]').trigger("click");
    expect(document.querySelector('[data-testid="schedule-dialog"] .v-select')).not.toBeNull();
    expect(dialogText()).toContain("This frame can't rotate from this now");
    expect(state(w).draftValid).toBe(false);
    state(w).draft.source = "url";
    state(w).draft.url = "http://a/";
    await nextTick();
    expect(state(w).draftValid).toBe(true);
  });

  it("edits every setting of a URL schedule", async () => {
    const w = mounted([sched("0 8 *", { id: "3f9a12c4", source: "url", url: "http://a/" })], {
      sourceOptions: BOTH,
    });
    await w.find('[data-testid="schedule-row"]').trigger("click");
    Object.assign(state(w).draft, {
      access_token: "tok",
      http_header_key: "X-Key",
      http_header_value: "v",
      save_downloaded_images: true,
      manage_config: true,
    });
    await nextTick();
    await click("Done");
    expect(lastEmitted(w)).toEqual([
      frameForm(
        sched("0 8 *", {
          id: "3f9a12c4",
          source: "url",
          url: "http://a/",
          access_token: "tok",
          http_header_key: "X-Key",
          http_header_value: "v",
          save_downloaded_images: true,
          manage_config: true,
        })
      ),
    ]);
  });

  it("one switch lets a server manage the frame, for all its schedules", async () => {
    const w = mounted(
      [
        sched("0 8 *", { id: "00000001", source: "url", url: "http://srv:9607/image/a" }),
        sched("0 9 *", { id: "00000002", source: "url", url: "http://srv:9607/image/b" }),
        sched("0 10 *", { id: "00000003", source: "url", url: "http://ha/dash.png" }),
      ],
      { sourceOptions: BOTH }
    );
    await w.findAll('[data-testid="schedule-row"]')[1].trigger("click");
    expect(dialogText()).toContain("Applies to every schedule using this server.");
    state(w).draft.manage_config = true;
    await nextTick();
    await click("Done");
    expect(lastEmitted(w).map((s) => s.manage_config)).toEqual([true, true, false]);

    // The other schedule on it shows the same, and turns it off for both
    await w.findAll('[data-testid="schedule-row"]')[0].trigger("click");
    expect(state(w).draft.manage_config).toBe(true);
    state(w).draft.manage_config = false;
    await nextTick();
    await click("Done");
    expect(lastEmitted(w).map((s) => s.manage_config)).toEqual([false, false, false]);

    // Alone on its server: no note
    await w.findAll('[data-testid="schedule-row"]')[2].trigger("click");
    expect(dialogText()).not.toContain("Applies to every schedule using this server.");
  });

  it("a new schedule starts from the last one's settings", async () => {
    const w = mounted(
      [sched("0 8 *", { id: "3f9a12c4", source: "url", url: "http://a/", access_token: "tok" })],
      { sourceOptions: BOTH }
    );
    await click("Add schedule");
    expect(state(w).draft).toMatchObject({ source: "url", url: "http://a/", access_token: "tok" });
    await click("Done");
    const out = lastEmitted(w);
    expect(out[1]).toMatchObject({ source: "url", url: "http://a/", access_token: "tok" });
    expect(out[1].id).not.toBe("3f9a12c4");
  });

  it("trusts a saved HTTPS URL, and shows the pin that covers it", async () => {
    const trust = vi.fn(async () => ({ ok: true, text: "Certificate pinned." }));
    const w = mounted([sched("0 8 *", { source: "url", url: "https://srv:8443/image" })], {
      sourceOptions: BOTH,
      // A pin per server
      caCertServers: ["https://nas.lan/photo", "https://SRV:8443/image"],
      savedUrls: ["https://srv:8443/image"],
      trust,
    });
    await w.find('[data-testid="schedule-row"]').trigger("click");
    expect(dialogText()).toContain("Certificate Pinned");
    await click("Trust certificate");
    await vi.waitFor(() => expect(dialogText()).toContain("Certificate pinned."));
    expect(trust).toHaveBeenCalledWith("https://srv:8443/image");

    // Another server: no pin, and an unsaved URL must be saved first
    state(w).draft.url = "https://other/image";
    await nextTick();
    expect(dialogText()).not.toContain("Certificate Pinned");
    expect(dialogText()).toContain("Save the URL first.");
    expect(bodyButton("Trust certificate").disabled).toBe(true);
    state(w).draft.url = "https://nas.lan/other";
    await nextTick();
    expect(dialogText()).toContain("Certificate Pinned");
  });

  it("says that a short name does not use Tailscale, on frames that have it", async () => {
    const schedules = [sched("0 8 *", { source: "url", url: "http://nas:8080/image" })];
    for (const tailscale of [false, true]) {
      const w = mounted(schedules, { sourceOptions: BOTH, tailscale });
      await w.find('[data-testid="schedule-row"]').trigger("click");
      expect(dialogText().includes("“nas” is looked up on your home network")).toBe(tailscale);
      w.unmount();
    }
  });

  it("a frame without schedule settings gets no source or URL fields", async () => {
    const w = mounted(["0 8 *"], { sourceOptions: BOTH, scheduleSettings: false });
    expect(w.text()).not.toContain("· Storage");
    await w.find('[data-testid="schedule-row"]').trigger("click");
    expect(document.querySelector('[data-testid="schedule-dialog"] .v-select')).toBeNull();
    expect(dialogText()).not.toContain("Image URL");
  });

  it("says which schedule wins a minute two sources share, and tags upcoming rotations", () => {
    vi.useFakeTimers({ toFake: ["Date"] });
    try {
      vi.setSystemTime(new Date(2026, 0, 5, 7, 50)); // a Monday morning
      const w = mounted(
        [sched("*/15 7-9 1-5", { source: "url", url: "http://ha.local/a.png" }), sched("0 */2 *")],
        { sourceOptions: BOTH }
      );
      expect(w.text()).toContain(
        "Schedules 1 and 2 both rotate at Mon 08:00 AM with different sources; Schedule 1 wins."
      );
      const chips = w.findAll(".v-chip--variant-tonal").map((c) => c.text());
      expect(chips[0]).toMatch(/ · URL: ha\.local$/);
      w.unmount();

      // Two URLs are two sources too
      const urls = mounted(
        [
          sched("*/15 7-9 1-5", { source: "url", url: "http://ha.local/a.png" }),
          sched("0 */2 *", { source: "url", url: "http://srv/image" }),
        ],
        { sourceOptions: BOTH }
      );
      expect(urls.text()).toContain("Schedule 1 wins");
      urls.unmount();

      const same = mounted(["*/15 7-9 1-5", "0 */2 *"], { sourceOptions: BOTH });
      expect(same.text()).not.toContain("Schedule 1 wins");
      expect(same.findAll(".v-chip--variant-tonal")[0].text()).not.toContain(" · ");
    } finally {
      vi.useRealTimers();
    }
  });

  it("is greyed out when auto-rotate is off", () => {
    const w = mounted(["0 */12 *"], { disabled: true });
    expect(w.find(".v-card").classes()).toContain("v-card--disabled");
    expect(
      w
        .findAll("button")
        .find((b) => b.text() === "Add schedule")
        .attributes("disabled")
    ).toBeDefined();
  });
});
