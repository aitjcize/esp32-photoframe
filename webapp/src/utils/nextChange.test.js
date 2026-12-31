import { describe, expect, it } from "vitest";
import { describeChange, nextChange } from "./nextChange";

// A Thursday
const NOW = new Date(2026, 11, 31, 11, 0);
const storage = { id: "a", source: "storage", cron: ["0 9 *"] };
const server = { id: "b", source: "url", url: "http://nas:9607/image", cron: ["0 18 *", "0 13 *"] };

describe("nextChange", () => {
  it("finds the next slot and the schedule it belongs to", () => {
    const next = nextChange({ on: true, schedules: [storage, server] }, NOW);
    expect(next.at).toEqual(new Date(2026, 11, 31, 13, 0));
    expect(next.schedule).toBe(server);
  });

  it("is nothing with auto rotate off, or without a rule that matches", () => {
    expect(nextChange({ on: false, schedules: [storage] }, NOW)).toBeNull();
    expect(nextChange({ on: true, schedules: [{ cron: ["nonsense"] }] }, NOW)).toBeNull();
  });
});

describe("describeChange", () => {
  it.each([
    [new Date(2026, 11, 31, 13, 0), /^today at .*1:00|^today at 13:00/],
    [new Date(2027, 0, 1, 9, 0), /^tomorrow at 0?9:00/],
    [new Date(2027, 0, 2, 9, 0), /^on Saturday at 0?9:00/],
  ])("%s", (at, text) => {
    expect(describeChange(at, NOW)).toMatch(text);
  });
});
