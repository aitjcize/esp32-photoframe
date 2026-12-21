// Cron schedule helpers shared by the rotation-schedule builder.
//
// Mirrors the firmware engine (main/cron.{c,h}): simplified 3-field expressions
// "minute hour day-of-week", with *, a, a-b, */n, a-b/n and comma lists;
// day-of-week 0/7 = Sunday. Kept dependency free so it can be embedded in device
// flash and copied to the server webapp.

const FIELD_RANGES = [
  [0, 59], // minute
  [0, 23], // hour
  [0, 7], // day of week (0 and 7 both mean Sunday, as in Vixie cron)
];

// Parse one field into a Set of integers, or return null if malformed.
function parseField(field, lo, hi, isDow) {
  // The firmware caps each field at 31 chars (cron.c fields[3][32]).
  if (field === "" || field.length > 31) return null;
  const out = new Set();
  for (const term of field.split(",")) {
    // A range may only follow a number, never '*' (the firmware rejects "*-5").
    const m = term.match(/^(?:\*|(\d+)(?:-(\d+))?)(?:\/(\d+))?$/);
    if (!m) return null;
    let start;
    let end;
    let step = 1;
    if (m[1] === undefined) {
      // '*'
      start = lo;
      end = hi;
    } else {
      start = parseInt(m[1], 10);
      end = m[2] !== undefined ? parseInt(m[2], 10) : start;
      // bare value with a step ("5/10") means "from 5 through hi"
      if (m[2] === undefined && m[3] !== undefined) end = hi;
    }
    if (m[3] !== undefined) {
      step = parseInt(m[3], 10);
      if (step <= 0) return null;
    }
    if (start < lo || end > hi || start > end) return null;
    for (let v = start; v <= end; v += step) out.add(v);
  }
  // Day-of-week: 7 is an alias for Sunday (Vixie semantics), valid anywhere
  // including range ends, so "5-7" = Fri-Sun and "0-7" = every day.
  if (isDow && out.has(7)) {
    out.delete(7);
    out.add(0);
  }
  return out;
}

// Parse a 3-field cron expression ("minute hour day-of-week") into compiled
// field sets, or null if invalid.
export function parseCron(expr) {
  if (typeof expr !== "string") return null;
  // The firmware rejects rules of 64+ chars (CRON_RULE_MAX_LEN) and splits
  // fields only on spaces/tabs — mirror both so "valid here" means "valid
  // on the device".
  if (expr.length >= 64) return null;
  const fields = expr.replace(/^[ \t]+|[ \t]+$/g, "").split(/[ \t]+/);
  if (fields.length !== 3) return null;
  // cron_parse() takes fields of at most 31 characters
  if (fields.some((f) => f.length > 31)) return null;
  const sets = [];
  for (let i = 0; i < 3; i++) {
    const s = parseField(fields[i], FIELD_RANGES[i][0], FIELD_RANGES[i][1], i === 2);
    if (!s) return null;
    sets.push(s);
  }
  return { minute: sets[0], hour: sets[1], dow: sets[2] };
}

export function isValidCron(expr) {
  return parseCron(expr) !== null;
}

// Does the local time `d` (a Date) satisfy compiled rule `r`?
function matches(r, d) {
  if (!r.minute.has(d.getMinutes())) return false;
  if (!r.hour.has(d.getHours())) return false;
  return r.dow.has(d.getDay());
}

const HORIZON_MIN = 8 * 24 * 60;

// Next `count` rotation times from `from` (Date), across all cron rules.
// Mirrors the firmware scan (minute granularity).
export function nextRuns(exprs, from = new Date(), count = 5) {
  const rules = exprs.map(parseCron).filter(Boolean);
  if (!rules.length) return [];
  const t0 = from.getTime();
  // start at the next whole minute
  const startMs = Math.ceil((t0 + 1) / 60000) * 60000;
  const runs = [];
  for (let i = 0; i < HORIZON_MIN && runs.length < count; i++) {
    const d = new Date(startMs + i * 60000);
    if (!rules.some((r) => matches(r, d))) continue;
    runs.push(d);
  }
  return runs;
}

// Like nextRuns, each with the index of the rule whose slot it is: the first
// rule matching that minute, as on the frame.
export function nextRunsByRule(exprs, from = new Date(), count = 5) {
  const rules = exprs.map(parseCron);
  if (!rules.some(Boolean)) return [];
  const startMs = Math.ceil((from.getTime() + 1) / 60000) * 60000;
  const runs = [];
  for (let i = 0; i < HORIZON_MIN && runs.length < count; i++) {
    const d = new Date(startMs + i * 60000);
    const rule = rules.findIndex((r) => r && matches(r, d));
    if (rule >= 0) runs.push({ date: d, rule });
  }
  return runs;
}

// The first minute of the week where two rules of different sources (keys[i]
// names rule i's) both fall, as { rules: [i, j], day, hour, minute }, or
// null. The first rule wins such a minute on the frame.
export function sourceConflict(exprs, keys) {
  const rules = exprs.map(parseCron);
  const sourceOf = (i) => keys[i];
  for (let day = 0; day < 7; day++) {
    for (let hour = 0; hour < 24; hour++) {
      for (let minute = 0; minute < 60; minute++) {
        const hit = [];
        rules.forEach((r, i) => {
          if (r && r.dow.has(day) && r.hour.has(hour) && r.minute.has(minute)) hit.push(i);
        });
        const other = hit.find((i) => sourceOf(i) !== sourceOf(hit[0]));
        if (other !== undefined) return { rules: [hit[0], other], day, hour, minute };
      }
    }
  }
  return null;
}

// ----------------------------------------------------------------------------
// Structured builder model  <->  cron strings
//
// A "card" is one friendly rule editor, one schedule on the frame (#180).
// days + mode compile to one or more cron strings (specific-times with
// differing minutes split into several).
// ----------------------------------------------------------------------------

export const DAY_LABELS = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];

// A fresh schedule id: 8 lowercase hex digits, as the frame assigns them
export function newScheduleId() {
  const v = new Uint32Array(1);
  crypto.getRandomValues(v);
  return v[0].toString(16).padStart(8, "0");
}

// Where a schedule's pictures come from (#180), as rotate_schedules names it
export const SCHEDULE_SETTINGS = {
  source: "storage", // "storage" | "url"
  order: "random", // "random" | "sequential"
  url: "",
  access_token: "",
  http_header_key: "",
  http_header_value: "",
  save_downloaded_images: false,
  manage_config: false, // the URL's server may change the frame's settings
};

// A new schedule, with `settings` (another schedule's, say) over the defaults
export function newCard(settings = {}) {
  const own = {};
  for (const key of Object.keys(SCHEDULE_SETTINGS)) {
    own[key] = settings[key] ?? SCHEDULE_SETTINGS[key];
  }
  return {
    id: newScheduleId(),
    days: "everyday", // "everyday" | "weekdays" | "weekends" | number[]
    mode: "interval", // "interval" | "times"
    every: 12,
    unit: "hours", // "hours" | "minutes"
    fromHour: 0,
    toHour: 23,
    times: ["08:00"],
    raw: null, // advanced override: a rule per line (or separated by ';')
    ...own,
  };
}

function daysToCron(days) {
  if (days === "everyday") return "*";
  if (days === "weekdays") return "1-5";
  if (days === "weekends") return "0,6";
  if (Array.isArray(days)) {
    if (days.length === 0 || days.length === 7) return "*";
    return [...days].sort((a, b) => a - b).join(",");
  }
  return "*";
}

function hourRange(fromHour, toHour) {
  if (fromHour <= 0 && toHour >= 23) return "*";
  return fromHour === toHour ? `${fromHour}` : `${fromHour}-${toHour}`;
}

// Compile a single card to an array of cron strings.
export function compileCard(card) {
  // Advanced mode owns the card whenever raw is non-null — an emptied field
  // must compile to an (invalid) empty rule, not the hidden builder state.
  if (card.raw !== null) {
    const lines = card.raw
      .split(/[\n;]/)
      .map((l) => l.trim())
      .filter(Boolean);
    return lines.length ? lines : [""];
  }
  const dow = daysToCron(card.days);

  if (card.mode === "interval") {
    if (card.unit === "minutes") {
      const min = card.every > 1 ? `*/${card.every}` : "*";
      return [`${min} ${hourRange(card.fromHour, card.toHour)} ${dow}`];
    }
    // hours — always emit an explicit "a-b/n" range with a step: a bare
    // "8/2" means "8 through 23 step 2" to cron, not the single hour 8.
    const hr =
      card.fromHour <= 0 && card.toHour >= 23
        ? card.every > 1
          ? `*/${card.every}`
          : "*"
        : `${card.fromHour}-${card.toHour}/${card.every}`;
    return [`0 ${hr} ${dow}`];
  }

  // specific times: group hours by minute
  const byMinute = new Map();
  for (const t of card.times) {
    const [h, m] = t.split(":").map(Number);
    // Guard against cleared/half-typed time inputs ("" or "12" leave m
    // undefined, and Number.isNaN(undefined) is false).
    if (!Number.isInteger(h) || !Number.isInteger(m)) continue;
    if (h < 0 || h > 23 || m < 0 || m > 59) continue;
    if (!byMinute.has(m)) byMinute.set(m, []);
    byMinute.get(m).push(h);
  }
  const rules = [];
  for (const [m, hours] of byMinute) {
    const uniq = [...new Set(hours)].sort((a, b) => a - b);
    rules.push(`${m} ${uniq.join(",")} ${dow}`);
  }
  return rules.length ? rules : [`0 * ${dow}`];
}

// Compile all cards to the flat cron-rule array sent to the device.
export function compileCards(cards) {
  return cards.flatMap(compileCard);
}

// The schedules sent to the frame as rotate_schedules
// The schedules as the frame takes them, keys in its order
export function schedulesFromCards(cards) {
  return cards.map((card) => {
    const out = { id: card.id || "", cron: compileCard(card) };
    for (const key of Object.keys(SCHEDULE_SETTINGS)) {
      out[key] = card[key] ?? SCHEDULE_SETTINGS[key];
    }
    return out;
  });
}

// Each compiled rule's source in step with compileCards: "storage" or
// "url <its URL>"
export function compileCardSourceKeys(cards) {
  return cards.flatMap((card) => {
    const key = card.source === "url" ? `url ${(card.url || "").trim()}` : "storage";
    return compileCard(card).map(() => key);
  });
}

// ----------------------------------------------------------------------------
// cron string -> structured card (best-effort, for loading saved config)
// ----------------------------------------------------------------------------

function cronDowToDays(field) {
  if (field === "*") return "everyday";
  if (field === "1-5") return "weekdays";
  if (field === "0,6" || field === "6,0") return "weekends";
  const set = parseField(field, 0, 7, true);
  if (!set) return "everyday";
  if (set.size === 7) return "everyday";
  return [...set].sort((a, b) => a - b);
}

// Convert a single stored cron expression into a builder card. Falls back to
// raw (advanced) mode when the expression doesn't map to a friendly shape.
export function cardFromCron(expr) {
  const card = newCard();
  const fields = expr.trim().split(/\s+/);
  if (fields.length !== 3 || !parseCron(expr)) {
    card.raw = expr.trim();
    return card;
  }
  const [minF, hourF, dowF] = fields;
  card.days = cronDowToDays(dowF);

  const stepMin = minF.match(/^\*\/(\d+)$/);
  const stepHour = hourF.match(/^(?:\*|(\d+)-(\d+))\/(\d+)$/);
  const rangeHour = hourF.match(/^(\d+)-(\d+)$/);

  // Minutes interval: "*/n" (or plain "*" = every minute) with an hour window
  if ((stepMin || minF === "*") && (hourF === "*" || rangeHour)) {
    card.mode = "interval";
    card.unit = "minutes";
    card.every = stepMin ? parseInt(stepMin[1], 10) : 1;
    if (rangeHour) {
      card.fromHour = parseInt(rangeHour[1], 10);
      card.toHour = parseInt(rangeHour[2], 10);
    } else {
      card.fromHour = 0;
      card.toHour = 23;
    }
    return card;
  }

  // Hours interval: "0 * *" (hourly), "0 */n *", "0 a-b/n *" or "0 a-b *"
  if (minF === "0" && (hourF === "*" || stepHour || rangeHour)) {
    card.mode = "interval";
    card.unit = "hours";
    if (stepHour) {
      card.every = parseInt(stepHour[3], 10);
      card.fromHour = stepHour[1] !== undefined ? parseInt(stepHour[1], 10) : 0;
      card.toHour = stepHour[2] !== undefined ? parseInt(stepHour[2], 10) : 23;
    } else {
      card.every = 1;
      if (rangeHour) {
        card.fromHour = parseInt(rangeHour[1], 10);
        card.toHour = parseInt(rangeHour[2], 10);
      } else {
        card.fromHour = 0;
        card.toHour = 23;
      }
    }
    return card;
  }

  if (/^\d+$/.test(minF) && /^[\d,]+$/.test(hourF)) {
    card.mode = "times";
    const m = minF.padStart(2, "0");
    card.times = hourF
      .split(",")
      .map((h) => `${h.padStart(2, "0")}:${m}`)
      .sort();
    return card;
  }

  card.raw = expr.trim();
  return card;
}

// One schedule's rules as a card: a builder card when they come from one
// (times with different minutes), else advanced with a rule per line
export function cardFromRules(rules) {
  if (rules.length <= 1) return cardFromCron(rules[0] || "0 */12 *");
  const cards = rules.map(cardFromCron);
  const days = JSON.stringify(cards[0].days);
  if (cards.every((c) => c.raw === null && c.mode === "times" && JSON.stringify(c.days) === days)) {
    const merged = { ...cards[0], times: cards.flatMap((c) => c.times).sort() };
    // Merged times may make a rule too long for the frame
    if (compileCard(merged).every(isValidCron)) return merged;
  }
  return { ...cards[0], raw: rules.join("\n") };
}

// A card per schedule, with its id and settings
export function cardsFromSchedules(schedules) {
  if (!schedules || !schedules.length) return [newCard()];
  const cards = schedules.map((s) => {
    const card = cardFromRules(s.cron || []);
    for (const key of Object.keys(SCHEDULE_SETTINGS)) {
      card[key] = s[key] ?? SCHEDULE_SETTINGS[key];
    }
    card.id = s.id || "";
    return card;
  });
  // Shown as the frame decides it: on only if every URL schedule on the server is
  for (const card of cards) {
    const server = serverOf(card.url);
    const fetching = cards.filter((c) => c.source === "url" && serverOf(c.url) === server);
    if (server && fetching.length) card.manage_config = fetching.every((c) => c.manage_config);
  }
  return cards;
}

// url_same_server(): scheme, host and port; "" for no URL
export const serverOf = (url) =>
  (/^[a-z]+:\/\/[^/?#]*/i.exec((url || "").trim())?.[0] || "").toLowerCase();

// manage_config belongs to a server: `card`'s applies to every card on it
export function shareManageConfig(cards, card) {
  const server = serverOf(card.url);
  if (!server) return;
  for (const c of cards) {
    if (serverOf(c.url) === server) c.manage_config = card.manage_config;
  }
}

// ----------------------------------------------------------------------------
// Human-readable summary (from structured state — no reverse parsing)
// ----------------------------------------------------------------------------

function daysLabel(days) {
  if (days === "everyday") return "every day";
  if (days === "weekdays") return "weekdays";
  if (days === "weekends") return "weekends";
  if (Array.isArray(days)) {
    if (days.length === 0 || days.length === 7) return "every day";
    return days
      .slice()
      .sort((a, b) => a - b)
      .map((d) => DAY_LABELS[d])
      .join(", ");
  }
  return "every day";
}

function hour12(h) {
  const ampm = h < 12 ? "AM" : "PM";
  const hr = h % 12 === 0 ? 12 : h % 12;
  return `${hr} ${ampm}`;
}

function timeLabel(hhmm) {
  const [h, m] = hhmm.split(":").map(Number);
  const ampm = h < 12 ? "AM" : "PM";
  const hr = h % 12 === 0 ? 12 : h % 12;
  return `${hr}:${String(m).padStart(2, "0")} ${ampm}`;
}

export function describeCard(card) {
  if (card.raw) return `Custom: ${compileCard(card).join("; ")}`;
  const days = daysLabel(card.days);
  if (card.mode === "interval") {
    const unit = card.unit === "hours" ? "hours" : "minutes";
    const every =
      card.every === 1
        ? `every ${card.unit === "hours" ? "hour" : "minute"}`
        : `every ${card.every} ${unit}`;
    const window =
      card.fromHour <= 0 && card.toHour >= 23
        ? ""
        : `, ${hour12(card.fromHour)}–${hour12(card.toHour)}`;
    return `Rotate ${every}${window}, ${days}`;
  }
  const times = card.times.map(timeLabel).join(", ");
  return `Rotate at ${times}, ${days}`;
}
