<script setup>
import { ref, computed, watch } from "vue";
import {
  newCard,
  cardsFromSchedules,
  cardFromCron,
  cardFromRules,
  compileCards,
  compileCardSourceKeys,
  compileCard,
  describeCard,
  nextRunsByRule,
  schedulesFromCards,
  sourceConflict,
  isValidCron,
  DAY_LABELS,
  SCHEDULE_SETTINGS,
  serverOf,
  shareManageConfig,
} from "../utils/cron";
import { shortNameHint } from "../utils/hostname";

const props = defineProps({
  // The frame's schedules (#180): { id, cron: [rules], source, url, ... }
  modelValue: { type: Array, default: () => [] },
  // The sources this frame can rotate from, as { value, title }
  sourceOptions: { type: Array, default: () => [] },
  // False for a frame that predates per-schedule settings: rules only
  scheduleSettings: { type: Boolean, default: true },
  // The frame has storage to save downloads to
  canSaveDownloads: { type: Boolean, default: true },
  // A URL on the server the frame's pinned certificate is for, "" for none
  caCertServers: { type: Array, default: () => [] },
  // The schedule URLs the frame has saved: a certificate is trusted for those
  savedUrls: { type: Array, default: () => [] },
  // (url) => Promise<{ ok, text }>: runs the frame's trust decision
  trust: { type: Function, default: null },
  disabled: { type: Boolean, default: false },
  // The frame can use Tailscale, so say which names go through it
  tailscale: { type: Boolean, default: false },
});
const emit = defineEmits(["update:modelValue"]);

const MAX_RULES = 7;
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const cards = ref(cardsFromSchedules(props.modelValue));

// Emit the schedules whenever the cards change; re-derive cards when the bound
// value changes externally (e.g. after loading config), guarding against loops.
// The syncing flag swallows the watcher firing caused by that re-derivation, so
// loading a non-canonical stored rule doesn't emit a normalized copy and flag
// the settings as modified with zero user edits.
let syncing = false;
watch(
  cards,
  () => {
    if (syncing) {
      syncing = false;
      return;
    }
    emit("update:modelValue", schedulesFromCards(cards.value));
  },
  { deep: true }
);
watch(
  () => props.modelValue,
  (val) => {
    if (!same(schedulesFromCards(cards.value), val || [])) {
      syncing = true;
      cards.value = cardsFromSchedules(val || []);
    }
  }
);

// A picker only when there is a choice to make
// No options known: no restriction
const sourceAvailable = (value) =>
  !props.sourceOptions.length || props.sourceOptions.some((o) => o.value === value);
// Also when the schedule's own source is gone (the SD card removed, say), to
// move it to one the frame has
const showSources = computed(
  () =>
    props.scheduleSettings &&
    (props.sourceOptions.length > 1 || !sourceAvailable(draft.value.source))
);
const sourceItems = [
  { value: "storage", title: "Frame storage" },
  { value: "url", title: "URL" },
];
const sourcePicks = computed(() =>
  sourceItems.filter((o) => sourceAvailable(o.value) || o.value === draft.value.source)
);
const orderItems = [
  { title: "Random", value: "random" },
  { title: "In order", value: "sequential" },
];
// As the image server's dashboard names them
function sourceLabel(card) {
  if (card.source !== "url") return "Storage";
  try {
    return `URL: ${new URL(card.url.trim()).host}`;
  } catch {
    return "URL";
  }
}
function summary(card) {
  const when = describeCard(card);
  return props.scheduleSettings ? `${when} · ${sourceLabel(card)}` : when;
}
// Whether the schedules rotate from more than one place
const mixedSources = computed(
  () => props.scheduleSettings && new Set(compileCardSourceKeys(cards.value)).size > 1
);

// The schedule (from 1) a compiled rule belongs to
function cardOf(rule) {
  let n = 0;
  return cards.value.findIndex((card) => (n += compileCard(card).length) > rule) + 1;
}

// Two schedules of different sources at the same minute: the first one wins
const conflict = computed(() => {
  if (!mixedSources.value) return null;
  const keys = compileCardSourceKeys(cards.value);
  const c = sourceConflict(compileCards(cards.value), keys);
  if (!c) return null;
  const clock = new Date(2000, 0, 1, c.hour, c.minute).toLocaleTimeString([], {
    hour: "2-digit",
    minute: "2-digit",
  });
  const time = `${DAY_LABELS[c.day]} ${clock}`;
  return { first: cardOf(c.rules[0]), second: cardOf(c.rules[1]), time };
});

const totalRules = computed(() => compileCards(cards.value).length);
const overBudget = computed(() => totalRules.value > MAX_RULES);

const upcoming = computed(() => {
  const rules = compileCards(cards.value);
  return nextRunsByRule(rules, new Date(), 4).map(({ date, rule }) => {
    const when = date.toLocaleString([], {
      weekday: "short",
      hour: "2-digit",
      minute: "2-digit",
    });
    if (!mixedSources.value) return when;
    const card = cards.value[cardOf(rule) - 1];
    return `${when} · ${sourceLabel(card)}`;
  });
});

// --- the edit dialog: works on a copy, applied on Done ----------------------

const dialog = ref(false);
const editIndex = ref(null); // null for a new schedule
const draft = ref(newCard());

function edit(idx) {
  editIndex.value = idx;
  draft.value = JSON.parse(JSON.stringify(cards.value[idx]));
  trustResult.value = null;
  dialog.value = true;
}
// A new schedule starts from the last one's settings, so a token isn't retyped
function addCard() {
  editIndex.value = null;
  draft.value = newCard(cards.value.at(-1) || {});
  trustResult.value = null;
  dialog.value = true;
}
function removeCard(idx) {
  cards.value.splice(idx, 1);
  if (cards.value.length === 0) cards.value.push(newCard());
}

const draftUsesUrl = computed(() => props.scheduleSettings && draft.value.source === "url");
function dormantUrlValid(url) {
  return !(url || "").trim() || urlValid(url);
}
function urlValid(url) {
  const u = (url || "").trim();
  return u.length < 256 && /^https?:\/\/\S+$/.test(u);
}

const draftHttps = computed(() => (draft.value.url || "").trim().startsWith("https://"));
const draftPinned = computed(() =>
  props.caCertServers.some((s) => serverOf(s) === serverOf(draft.value.url))
);
// Other schedules on the draft's server share its manage switch
const draftServerShared = computed(() => {
  const server = serverOf(draft.value.url);
  return (
    !!server && cards.value.some((c, i) => i !== editIndex.value && serverOf(c.url) === server)
  );
});
const draftUrlHint = computed(() => (props.tailscale ? shortNameHint(draft.value.url) : ""));
const draftUrlSaved = computed(() => props.savedUrls.includes((draft.value.url || "").trim()));
const trusting = ref(false);
const trustResult = ref(null); // { ok, text }
async function trustDraftUrl() {
  trusting.value = true;
  trustResult.value = null;
  try {
    trustResult.value = await props.trust((draft.value.url || "").trim());
  } finally {
    trusting.value = false;
  }
}
const draftRules = computed(() => compileCard(draft.value));
const draftOverBudget = computed(() => {
  const others = cards.value.filter((_, i) => i !== editIndex.value);
  return compileCards(others).length + draftRules.value.length > MAX_RULES;
});
const draftValid = computed(
  () =>
    rawValid(draft.value) &&
    draftRules.value.every(isValidCron) &&
    !draftOverBudget.value &&
    (!props.scheduleSettings || sourceAvailable(draft.value.source)) &&
    (!draftUsesUrl.value || urlValid(draft.value.url))
);

function saveDraft() {
  const card = draft.value;
  card.url = (card.url || "").trim();
  // A storage schedule keeps its URL for later, but the frame checks it too:
  // one it would refuse, out of sight here, goes
  if (!dormantUrlValid(card.url)) card.url = "";
  if (editIndex.value === null) cards.value.push(card);
  else cards.value.splice(editIndex.value, 1, card);
  shareManageConfig(cards.value, card);
  dialog.value = false;
}

// Day chips shown Monday-first; values are cron dow (0 = Sunday).
const dayChips = [1, 2, 3, 4, 5, 6, 0].map((v) => ({ value: v, label: DAY_LABELS[v] }));

const daysOptions = [
  { value: "everyday", title: "Every day" },
  { value: "weekdays", title: "Weekdays" },
  { value: "weekends", title: "Weekends" },
  { value: "custom", title: "Custom" },
];

const hourItems = Array.from({ length: 24 }, (_, h) => ({
  value: h,
  title: `${String(h).padStart(2, "0")}:00`,
}));

// The device can't express an hour window that wraps past midnight, so "To"
// never offers hours before "From" (use two schedules for overnight windows).
function toHourItems(card) {
  return hourItems.filter((h) => h.value >= card.fromHour);
}
function setFromHour(card, v) {
  card.fromHour = v;
  if (card.toHour < v) card.toHour = v;
}

function everyItems(unit, current) {
  const base = unit === "hours" ? [1, 2, 3, 4, 6, 8, 12] : [5, 10, 15, 20, 30];
  // A hand-entered rule may use a step that isn't a preset; keep it selectable.
  const vals = base.includes(current) ? base : [...base, current].sort((a, b) => a - b);
  return vals.map((v) => ({ value: v, title: `${v}` }));
}

function daysModel(card) {
  return Array.isArray(card.days) ? "custom" : card.days;
}
function setDaysMode(card, mode) {
  card.days = mode === "custom" ? (Array.isArray(card.days) ? card.days : [1, 2, 3, 4, 5]) : mode;
}
function toggleDay(card, value) {
  if (!Array.isArray(card.days)) card.days = [];
  const i = card.days.indexOf(value);
  if (i >= 0) {
    // Keep at least one day selected — an empty selection would compile to
    // "every day", the opposite of what deselecting everything suggests.
    if (card.days.length > 1) card.days.splice(i, 1);
  } else {
    card.days.push(value);
  }
}

function addTime(card) {
  card.times = [...card.times, "12:00"].sort();
}
function removeTime(card, idx) {
  card.times.splice(idx, 1);
  if (card.times.length === 0) card.times.push("12:00");
}

// Advanced raw editing: a rule per line
function toggleAdvanced(card) {
  const keep = { id: card.id };
  for (const key of Object.keys(SCHEDULE_SETTINGS)) keep[key] = card[key];
  if (card.raw === null) {
    card.raw = compileCard(card).join("\n");
  } else {
    // Re-derive the builder state from the edited rules when possible;
    // unmappable or invalid ones stay in advanced mode.
    const rules = compileCard(card);
    Object.assign(card, rules.length > 1 ? cardFromRules(rules) : cardFromCron(card.raw), keep);
  }
}
function rawValid(card) {
  return card.raw === null || compileCard(card).every(isValidCron);
}
</script>

<template>
  <div>
    <v-card variant="outlined" :disabled="disabled" class="mb-4">
      <v-list class="py-0">
        <template v-for="(card, idx) in cards" :key="idx">
          <v-divider v-if="idx > 0" />
          <v-list-item class="py-3" data-testid="schedule-row" @click="edit(idx)">
            <v-list-item-title class="text-body-1">Schedule {{ idx + 1 }}</v-list-item-title>
            <v-list-item-subtitle class="schedule-summary text-body-2 mt-1">
              {{ summary(card) }}
            </v-list-item-subtitle>
            <template #append>
              <v-btn
                icon="mdi-pencil"
                variant="text"
                size="small"
                aria-label="Edit schedule"
                @click.stop="edit(idx)"
              />
              <v-btn
                v-if="cards.length > 1"
                icon="mdi-delete"
                variant="text"
                size="small"
                aria-label="Delete schedule"
                @click.stop="removeCard(idx)"
              />
            </template>
          </v-list-item>
        </template>
      </v-list>
    </v-card>

    <v-btn
      variant="outlined"
      size="small"
      prepend-icon="mdi-plus"
      :disabled="disabled || totalRules >= MAX_RULES"
      @click="addCard"
    >
      Add schedule
    </v-btn>

    <v-alert v-if="overBudget" type="warning" variant="tonal" density="compact" class="mt-3">
      This uses {{ totalRules }} rules, but the device supports at most 7. Remove a schedule or
      simplify the specific times.
    </v-alert>

    <v-alert v-if="conflict" type="info" variant="tonal" density="compact" class="mt-3">
      Schedules {{ conflict.first }} and {{ conflict.second }} both rotate at
      {{ conflict.time }} with different sources; Schedule {{ conflict.first }} wins.
    </v-alert>
    <div class="mt-6">
      <div class="text-body-2 text-medium-emphasis mb-2">Upcoming rotations</div>
      <template v-if="upcoming.length">
        <v-chip v-for="(r, i) in upcoming" :key="i" class="mr-2 mb-2 upcoming-chip" variant="tonal">
          {{ r }}
        </v-chip>
        <div class="text-caption text-disabled mt-1">
          Times shown in this browser's time zone; the frame follows the Time zone on its General
          tab.
        </div>
      </template>
      <div v-else class="text-caption text-disabled">No upcoming rotations for this schedule.</div>
    </div>

    <v-dialog v-model="dialog" max-width="640" scrollable :fullscreen="$vuetify.display.xs">
      <v-card data-testid="schedule-dialog">
        <v-card-title>
          {{ editIndex === null ? "New schedule" : `Schedule ${editIndex + 1}` }}
        </v-card-title>
        <v-card-text>
          <!-- Advanced raw mode -->
          <template v-if="draft.raw !== null">
            <v-textarea
              v-model="draft.raw"
              label="Cron expressions"
              rows="1"
              auto-grow
              variant="outlined"
              density="compact"
              hint="minute hour day-of-week, one per line"
              persistent-hint
              :error="!rawValid(draft)"
              :error-messages="rawValid(draft) ? [] : ['Invalid cron expression']"
            />
          </template>

          <!-- Friendly builder -->
          <template v-else>
            <!-- Days -->
            <v-btn-toggle
              :model-value="daysModel(draft)"
              color="primary"
              density="compact"
              variant="outlined"
              divided
              class="mb-3 me-4 wrap-toggle"
              @update:model-value="(v) => v && setDaysMode(draft, v)"
            >
              <v-btn v-for="o in daysOptions" :key="o.value" :value="o.value" size="small">
                {{ o.title }}
              </v-btn>
            </v-btn-toggle>

            <div v-if="Array.isArray(draft.days)" class="mb-3">
              <v-chip
                v-for="d in dayChips"
                :key="d.value"
                :color="draft.days.includes(d.value) ? 'primary' : undefined"
                :variant="draft.days.includes(d.value) ? 'flat' : 'outlined'"
                size="small"
                class="mr-1 mb-1"
                @click="toggleDay(draft, d.value)"
              >
                {{ d.label }}
              </v-chip>
            </div>

            <!-- Mode -->
            <v-btn-toggle
              v-model="draft.mode"
              color="primary"
              density="compact"
              variant="outlined"
              divided
              mandatory
              class="mb-3 wrap-toggle"
            >
              <v-btn value="interval" size="small">Throughout the day</v-btn>
              <v-btn value="times" size="small">At specific times</v-btn>
            </v-btn-toggle>

            <!-- Interval mode -->
            <v-row v-if="draft.mode === 'interval'" dense align="center">
              <v-col cols="6" sm="2">
                <v-select
                  v-model="draft.every"
                  :items="everyItems(draft.unit, draft.every)"
                  label="Every"
                  variant="outlined"
                  density="compact"
                  hide-details
                />
              </v-col>
              <v-col cols="6" sm="3">
                <v-select
                  v-model="draft.unit"
                  :items="[
                    { value: 'minutes', title: 'minutes' },
                    { value: 'hours', title: 'hours' },
                  ]"
                  label="Unit"
                  variant="outlined"
                  density="compact"
                  hide-details
                />
              </v-col>
              <v-col cols="6" sm="3">
                <v-select
                  :model-value="draft.fromHour"
                  :items="hourItems"
                  label="From"
                  variant="outlined"
                  density="compact"
                  hide-details
                  @update:model-value="(v) => setFromHour(draft, v)"
                />
              </v-col>
              <v-col cols="6" sm="3">
                <v-select
                  v-model="draft.toHour"
                  :items="toHourItems(draft)"
                  label="To"
                  variant="outlined"
                  density="compact"
                  hide-details
                />
              </v-col>
            </v-row>

            <!-- Specific times -->
            <div v-else>
              <div class="d-flex flex-wrap align-center ga-2">
                <v-text-field
                  v-for="(t, ti) in draft.times"
                  :key="ti"
                  v-model="draft.times[ti]"
                  type="time"
                  variant="outlined"
                  density="compact"
                  hide-details
                  style="max-width: 130px"
                  append-inner-icon="mdi-close"
                  @click:append-inner="removeTime(draft, ti)"
                />
                <v-btn variant="text" size="small" prepend-icon="mdi-plus" @click="addTime(draft)">
                  Add time
                </v-btn>
              </div>
            </div>
          </template>

          <div class="text-caption text-medium-emphasis mt-3">{{ describeCard(draft) }}</div>
          <v-btn variant="text" size="x-small" class="mt-1 px-0" @click="toggleAdvanced(draft)">
            {{ draft.raw !== null ? "Use builder" : "Advanced (cron)" }}
          </v-btn>

          <template v-if="scheduleSettings">
            <v-divider class="my-4" />
            <v-select
              v-if="showSources"
              v-model="draft.source"
              :items="sourcePicks"
              label="Source"
              variant="outlined"
              density="compact"
              class="mb-4"
              :hide-details="sourceAvailable(draft.source)"
              :error-messages="
                sourceAvailable(draft.source) ? [] : ['This frame can\'t rotate from this now']
              "
            />
            <v-select
              v-if="draft.source === 'storage'"
              v-model="draft.order"
              :items="orderItems"
              label="Order"
              variant="outlined"
              density="compact"
              hide-details
            />
            <div v-if="draftUsesUrl">
              <v-text-field
                v-model="draft.url"
                label="Image URL"
                variant="outlined"
                density="compact"
                placeholder="https://example.com/image"
                class="mb-4"
                :hint="draftUrlHint"
                persistent-hint
                :hide-details="urlValid(draft.url) && !draftUrlHint"
                :error-messages="urlValid(draft.url) ? [] : ['Enter an http:// or https:// URL']"
              />
              <div v-if="draftHttps" class="mb-3 d-flex flex-wrap align-center ga-2">
                <v-chip v-if="draftPinned" color="success" size="small" variant="tonal">
                  <v-icon start>mdi-check-circle</v-icon>
                  Certificate Pinned
                </v-chip>
                <v-btn
                  v-if="trust"
                  variant="tonal"
                  size="small"
                  prepend-icon="mdi-certificate"
                  :loading="trusting"
                  :disabled="!draftUrlSaved"
                  @click="trustDraftUrl"
                >
                  Trust certificate
                </v-btn>
                <span v-if="!draftUrlSaved" class="text-caption text-medium-emphasis">
                  Save the URL first.
                </span>
                <span
                  v-else-if="trustResult"
                  class="text-caption"
                  :class="trustResult.ok ? 'text-success' : 'text-error'"
                >
                  {{ trustResult.text }}
                </span>
              </div>
              <v-text-field
                v-model="draft.access_token"
                label="Access token"
                hint="Sent as Authorization: Bearer to this URL only"
                persistent-hint
                variant="outlined"
                density="compact"
                class="mb-2"
              />
              <v-row dense>
                <v-col cols="12" sm="6">
                  <v-text-field
                    v-model="draft.http_header_key"
                    label="Custom header name"
                    variant="outlined"
                    density="compact"
                    hide-details
                  />
                </v-col>
                <v-col cols="12" sm="6">
                  <v-text-field
                    v-model="draft.http_header_value"
                    label="Custom header value"
                    variant="outlined"
                    density="compact"
                    hide-details
                  />
                </v-col>
              </v-row>
              <v-checkbox
                v-if="canSaveDownloads"
                v-model="draft.save_downloaded_images"
                label="Save downloaded images to Downloads album"
                color="primary"
                density="compact"
                hide-details
                class="mt-2"
              />
              <v-checkbox
                v-model="draft.manage_config"
                label="Let this server manage the frame's settings"
                :hint="
                  'Its responses may change this frame\'s settings, as the PhotoFrame server does. Only for a server you trust.' +
                  (draftServerShared ? ' Applies to every schedule using this server.' : '')
                "
                persistent-hint
                color="primary"
                density="compact"
              />
            </div>
          </template>
          <v-alert
            v-if="draftOverBudget"
            type="warning"
            variant="tonal"
            density="compact"
            class="mt-3"
          >
            The schedules would use more than 7 rules. Simplify the specific times.
          </v-alert>
        </v-card-text>
        <v-card-actions>
          <v-spacer />
          <v-btn variant="text" @click="dialog = false">Cancel</v-btn>
          <v-btn color="primary" variant="flat" :disabled="!draftValid" @click="saveDraft">
            Done
          </v-btn>
        </v-card-actions>
      </v-card>
    </v-dialog>
  </div>
</template>

<style scoped>
/* Button groups wrap onto more rows on a narrow screen, each row full height */
.wrap-toggle {
  flex-wrap: wrap;
  height: auto !important;
}
.wrap-toggle :deep(.v-btn) {
  height: 36px !important;
}
/* A long upcoming-rotation label wraps instead of being cut off */
.upcoming-chip {
  height: auto !important;
  min-height: 32px;
  white-space: normal;
}
.schedule-summary {
  white-space: normal;
  -webkit-line-clamp: unset;
}
</style>
