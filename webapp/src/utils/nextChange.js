import { nextRunsByRule } from "./cron";

// When the frame next changes its picture on schedule, and the schedule it
// follows: { at: Date, schedule }, or null when it won't.
export function nextChange({ on, schedules }, now = new Date()) {
  if (!on) return null;
  const rules = schedules.flatMap((schedule) => schedule.cron.map((cron) => ({ cron, schedule })));
  const [run] = nextRunsByRule(
    rules.map((r) => r.cron),
    now,
    1
  );
  return run ? { at: run.date, schedule: rules[run.rule].schedule } : null;
}

// "today at 13:00", "tomorrow at 09:00", "on Saturday at 09:00"
export function describeChange(at, now = new Date()) {
  const midnight = (d) => new Date(d.getFullYear(), d.getMonth(), d.getDate());
  // Rounded: a day with a clock change isn't 24 hours
  const days = Math.round((midnight(at) - midnight(now)) / 86400000);
  const day =
    ["today", "tomorrow"][days] ?? `on ${at.toLocaleDateString("en-US", { weekday: "long" })}`;
  return `${day} at ${at.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" })}`;
}
