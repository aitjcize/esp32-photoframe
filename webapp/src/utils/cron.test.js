import { describe, it, expect } from "vitest";
import {
  parseCron,
  isValidCron,
  nextRuns,
  nextRunsByRule,
  sourceConflict,
  compileCard,
  compileCardSourceKeys,
  cardFromCron,
  cardsFromSchedules,
  schedulesFromCards,
  newCard,
  cardFromRules,
  SCHEDULE_SETTINGS,
  serverOf,
  shareManageConfig,
} from "./cron.js";

const dow = (e) => [...parseCron(e).dow].sort((a, b) => a - b);
const hour = (e) => [...parseCron(e).hour].sort((a, b) => a - b);
const minute = (e) => [...parseCron(e).minute].sort((a, b) => a - b);

// Seconds until the first run, computed from a local wall-clock time. The delta
// between two instants is timezone-independent, so these assertions don't
// depend on the runner's TZ.
function secsUntil(exprs, [y, mo, d, h, mi, s]) {
  const from = new Date(y, mo - 1, d, h, mi, s);
  const runs = nextRuns(exprs, from, 1);
  return runs.length ? Math.round((runs[0].getTime() - from.getTime()) / 1000) : null;
}

describe("parseCron — valid", () => {
  it.each([
    "0 */12 *",
    "*/30 8-22 1-5",
    "0,15,30,45 * *",
    "0 0 *",
    "0 9,12,18 0,6",
    "0 0 7", // 7 = Sunday alias
    "  0   *  *  ", // extra whitespace
    "5/10 * *", // step from bare value
    "0 0 5-7", // Vixie: Fri-Sun
    "0 0 0-7", // Vixie: every day
  ])("accepts %s", (e) => expect(isValidCron(e)).toBe(true));
});

describe("parseCron — invalid", () => {
  it.each([
    "", // empty
    "* *", // too few fields
    "* * * *", // too many fields
    "60 * *", // minute out of range
    "* 24 *", // hour out of range
    "* * 8", // dow out of range
    "5-2 * *", // inverted range
    "a * *", // non-numeric
    "*/0 * *", // zero step
    "*-5 * *", // range after '*'
    "0 12\n*", // newline is not a field separator
    "0 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 *", // field > 31 chars
  ])("rejects %j", (e) => expect(isValidCron(e)).toBe(false));
});

describe("day-of-week Vixie semantics", () => {
  it("7 aliases Sunday", () => expect(dow("0 0 7")).toEqual([0]));
  it("5-7 is Fri-Sun", () => expect(dow("0 0 5-7")).toEqual([0, 5, 6]));
  it("0-7 is every day", () => expect(dow("0 0 0-7")).toEqual([0, 1, 2, 3, 4, 5, 6]));
});

describe("field expansion", () => {
  it("bare value with step means 'from a through hi'", () =>
    expect(minute("5/10 * *")).toEqual([5, 15, 25, 35, 45, 55]));
  it("single-hour range with step", () => expect(hour("0 8-8/2 *")).toEqual([8]));
  it("windowed hours with step", () => expect(hour("0 9-19/2 *")).toEqual([9, 11, 13, 15, 17, 19]));
});

describe("nextRuns", () => {
  it("hourly -> top of next hour", () =>
    expect(secsUntil(["0 * *"], [2026, 6, 27, 10, 0, 0])).toBe(3600));
  it("every 12 hours", () => expect(secsUntil(["0 */12 *"], [2026, 6, 27, 10, 0, 0])).toBe(7200));
  it("every 30 minutes", () => expect(secsUntil(["*/30 * *"], [2026, 6, 27, 10, 0, 0])).toBe(1800));
  it("earliest of multiple rules wins", () =>
    expect(secsUntil(["0 12 *", "30 10 *"], [2026, 6, 27, 10, 0, 0])).toBe(1800));
  it("honors an imminent match (no minimum-delay guard)", () =>
    expect(secsUntil(["0 * *"], [2026, 6, 27, 10, 59, 30])).toBe(30));
  it("rounds up a sub-minute start", () =>
    expect(secsUntil(["0 * *"], [2026, 6, 27, 10, 0, 30])).toBe(3570));
  it("returns nothing for no rules", () =>
    expect(nextRuns([], new Date(2026, 5, 27, 10, 0, 0), 4)).toEqual([]));
});

describe("compileCard", () => {
  const mk = (o) => Object.assign(newCard(), o);
  it("hours interval, all day", () =>
    expect(compileCard(mk({ mode: "interval", unit: "hours", every: 2 }))).toEqual(["0 */2 *"]));
  it("windowed hours emit explicit a-b/n", () =>
    expect(
      compileCard(mk({ mode: "interval", unit: "hours", every: 2, fromHour: 8, toHour: 20 }))
    ).toEqual(["0 8-20/2 *"]));
  it("single-hour window with step is not open-ended", () =>
    expect(
      compileCard(mk({ mode: "interval", unit: "hours", every: 2, fromHour: 8, toHour: 8 }))
    ).toEqual(["0 8-8/2 *"]));
  it("minutes interval", () =>
    expect(compileCard(mk({ mode: "interval", unit: "minutes", every: 30 }))).toEqual([
      "*/30 * *",
    ]));
  it("specific times group hours by minute", () =>
    expect(compileCard(mk({ mode: "times", times: ["08:30", "20:30"], days: "weekdays" }))).toEqual(
      ["30 8,20 1-5"]
    ));
  it("cleared/half-typed time inputs are skipped", () =>
    expect(compileCard(mk({ mode: "times", times: ["", "12"] }))).toEqual(["0 * *"]));
  it("emptied advanced field compiles to an invalid empty rule", () =>
    expect(compileCard(mk({ raw: "" }))).toEqual([""]));
});

describe("cardFromCron round-trip", () => {
  it.each([
    ["0 * *", "0 * *"],
    ["* 8-20 *", "* 8-20 *"],
    ["0 8-20 *", "0 8-20/1 *"],
    ["0 */5 *", "0 */5 *"],
    ["*/30 * *", "*/30 * *"],
    ["30 9,18 1-5", "30 9,18 1-5"],
  ])("%s stays a friendly card", (expr, recompiled) => {
    const card = cardFromCron(expr);
    expect(card.raw).toBeNull();
    expect(compileCard(card)).toEqual([recompiled]);
  });
  it("an unmappable expression falls back to a raw card", () => {
    const card = cardFromCron("15 8-20 *");
    expect(card.raw).toBe("15 8-20 *");
  });
});

// Each schedule's own source (#180)
describe("schedule sources", () => {
  // The frame's form of a schedule, every setting
  const sched = (o) => ({ id: "", cron: ["0 */12 *"], ...SCHEDULE_SETTINGS, ...o });

  it("a schedule is a card, and back the same", () => {
    const schedules = [
      sched({
        id: "3f9a12c4",
        cron: ["*/15 7-9 1-5"],
        source: "url",
        url: "http://ha.local/d.png",
        access_token: "tok",
        http_header_key: "X-Key",
        http_header_value: "v",
        save_downloaded_images: true,
        manage_config: true,
      }),
      // A storage schedule keeps the URL it had, as the frame does
      sched({ id: "b71e0a55", cron: ["0 7 *", "30 12 *"], order: "sequential", url: "http://x/" }),
      sched({ cron: ["15 8-20 *", "0 9 0"] }),
    ];
    const cards = cardsFromSchedules(schedules);
    expect(cards).toHaveLength(3);
    // Times with different minutes are one builder card; anything else is advanced
    expect(cards[1].times).toEqual(["07:00", "12:30"]);
    expect(cards[2].raw).toBe("15 8-20 *\n0 9 0");
    expect(schedulesFromCards(cards)).toEqual(schedules);
    expect(cardsFromSchedules([])).toHaveLength(1);
    // What an older firmware leaves out gets the defaults
    expect(schedulesFromCards(cardsFromSchedules([{ id: "", cron: ["0 8 *"] }]))).toEqual([
      sched({ cron: ["0 8 *"] }),
    ]);
  });

  it("lets a server manage the frame only as all its schedules do", () => {
    expect(serverOf(" HTTP://Srv:9607/image?x")).toBe("http://srv:9607");
    expect(serverOf("")).toBe("");
    const cards = cardsFromSchedules([
      sched({ cron: ["0 7 *"], source: "url", url: "http://srv:9607/a", manage_config: true }),
      sched({ cron: ["0 8 *"], source: "url", url: "http://SRV:9607/b" }), // says no
      sched({ cron: ["0 9 *"], source: "url", url: "http://ha/", manage_config: true }),
      sched({ cron: ["0 10 *"], url: "http://ha/old", manage_config: false }), // dormant
    ]);
    // The frame refuses a mixed server, and a dormant URL has no say
    expect(cards.map((c) => c.manage_config)).toEqual([false, false, true, true]);

    cards[1].manage_config = true;
    shareManageConfig(cards, cards[1]);
    expect(cards.map((c) => c.manage_config)).toEqual([true, true, true, true]);
    cards[0].manage_config = false;
    shareManageConfig(cards, cards[0]);
    expect(cards.map((c) => c.manage_config)).toEqual([false, false, true, true]);
  });

  it("keeps rules apart when merging them would be too long for the frame", () => {
    const a = "5 0,1,2,3,4,5,6,7,8,9 *";
    const b = "5 10,11,12,13,14,15,16,17,18,19 *";
    expect(isValidCron(a) && isValidCron(b)).toBe(true);
    // cron_parse() takes fields of up to 31 characters
    expect(isValidCron("0,1,2,3,4,5,6,7,8,9,10,11,12,13 * *")).toBe(true);
    expect(isValidCron("0,1,2,3,4,5,6,7,8,9,10,11,12,134 * *")).toBe(false);
    const card = cardFromRules([a, b]);
    expect(card.raw).toBe(`${a}\n${b}`);
    expect(compileCard(card)).toEqual([a, b]);
  });

  it("a new schedule takes the settings it is given, and a fresh id", () => {
    expect(newCard().source).toBe("storage");
    expect(newCard().id).toMatch(/^[0-9a-f]{8}$/);
    expect(newCard().id).not.toBe(newCard().id);
    const from = { id: "3f9a12c4", source: "url", url: "http://a/", access_token: "t", days: [1] };
    const card = newCard(from);
    expect(card).toMatchObject({ source: "url", url: "http://a/", access_token: "t" });
    expect(card.id).not.toBe("3f9a12c4");
    expect(card.days).toBe("everyday");
  });

  it("names each rule's source, a URL apart from another", () => {
    const cards = cardsFromSchedules([
      sched({ cron: ["0 7 *", "30 12 *"], source: "url", url: "http://a/" }),
      sched({ cron: ["0 9 *"], url: "http://ignored/" }),
      sched({ cron: ["0 10 *"], source: "url", url: "http://b/" }),
    ]);
    expect(compileCardSourceKeys(cards)).toEqual([
      "url http://a/",
      "url http://a/",
      "storage",
      "url http://b/",
    ]);
  });

  it("names the rule whose slot each run is, the first one on a shared minute", () => {
    const from = new Date(2026, 0, 5, 7, 50); // Monday
    const runs = nextRunsByRule(["0 8 *", "0 */2 *"], from, 3);
    expect(runs.map((r) => [r.date.getHours(), r.rule])).toEqual([
      [8, 0],
      [10, 1],
      [12, 1],
    ]);
    expect(nextRunsByRule(["61 * *"], from, 3)).toEqual([]);
  });

  it("finds two rules of different sources on the same minute", () => {
    // Monday 08:00 is in both
    expect(sourceConflict(["*/15 7-9 1-5", "0 */2 *"], ["url", "storage"])).toEqual({
      rules: [0, 1],
      day: 1,
      hour: 8,
      minute: 0,
    });
    // The same source is no conflict
    expect(sourceConflict(["*/15 7-9 1-5", "0 */2 *"], ["url", "url"])).toBeNull();
    // Rules that never meet
    expect(sourceConflict(["15 7-9 1-5", "0 */2 *"], ["url", "storage"])).toBeNull();
  });
});
