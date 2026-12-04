<script setup>
import { ref, computed, watch, onUnmounted } from "vue";
import { useAppStore, useSettingsStore } from "../stores";

// The panel a driver board drives, on a board that takes more than one (the
// XIAO EE03, EE04). The frame restarts to bring a new one up.
const appStore = useAppStore();
const settingsStore = useSettingsStore();

// How long the page waits for the frame to come back, and how often it asks
const RESTART_TIMEOUT_MS = 90_000;
const POLL_MS = 3_000;

const selected = ref(appStore.systemInfo.panel);
watch(
  () => appStore.systemInfo.panel,
  (id) => {
    selected.value = id;
  }
);

const items = computed(() =>
  appStore.panels.map((p) => ({
    value: p.id,
    title: p.connector ? `${p.label}, ${p.connector}` : p.label,
  }))
);
const hasConnectors = computed(() => appStore.panels.some((p) => p.connector));
const changed = computed(() => selected.value && selected.value !== appStore.systemInfo.panel);

// "", "saving", "restarting", "done", "slow" or "error"
const state = ref("");
const error = ref("");
let pollTimer = null;
let deadline = 0;

function labelOf(id) {
  return appStore.panels.find((p) => p.id === id)?.label || id;
}

async function poll(id) {
  try {
    const response = await fetch("/api/system-info");
    if (response.ok) {
      const info = await response.json();
      if (info.panel === id) {
        appStore.systemInfo = info;
        // The palette and the processing defaults follow the panel's color
        // model: a gray panel's calibration is no 6-ink palette
        await Promise.all([settingsStore.loadPalette(), settingsStore.loadSettings()]);
        state.value = "done";
        return;
      }
    }
  } catch {
    // still restarting
  }
  if (Date.now() >= deadline) {
    state.value = "slow";
    return;
  }
  pollTimer = setTimeout(() => poll(id), POLL_MS);
}

async function apply() {
  const id = selected.value;
  state.value = "saving";
  error.value = "";
  try {
    const response = await fetch("/api/panel", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ panel: id }),
    });
    if (!response.ok) {
      error.value = (await response.text()) || `HTTP ${response.status}`;
      state.value = "error";
      return;
    }
    const data = await response.json().catch(() => ({}));
    if (!data.restart) {
      state.value = "done";
      return;
    }
    state.value = "restarting";
    deadline = Date.now() + RESTART_TIMEOUT_MS;
    pollTimer = setTimeout(() => poll(id), POLL_MS);
  } catch (e) {
    error.value = e.message;
    state.value = "error";
  }
}

onUnmounted(() => clearTimeout(pollTimer));
</script>

<template>
  <v-row v-if="appStore.panels.length > 1">
    <v-col cols="12" md="6">
      <v-select
        v-model="selected"
        :items="items"
        label="Panel"
        variant="outlined"
        :disabled="state === 'saving' || state === 'restarting'"
        hint="The panel attached to this board. The frame restarts to drive another one."
        persistent-hint
      />
    </v-col>
    <v-col cols="12" md="6" class="d-flex flex-column justify-center ga-2">
      <v-btn
        color="primary"
        variant="tonal"
        :disabled="!changed || state === 'restarting'"
        :loading="state === 'saving'"
        style="align-self: flex-start"
        @click="apply"
      >
        Restart with this panel
      </v-btn>
      <span v-if="hasConnectors && changed" class="text-caption text-medium-emphasis">
        Set the board's jumper to the panel's connector before it restarts.
      </span>
      <span v-if="state === 'restarting'" class="text-caption">
        Restarting to drive the {{ labelOf(selected) }}…
      </span>
      <span v-else-if="state === 'done'" class="text-caption text-success">
        Driving the {{ labelOf(appStore.systemInfo.panel) }}.
      </span>
      <span v-else-if="state === 'slow'" class="text-caption text-warning">
        The frame hasn't come back yet. Reload this page once it has.
      </span>
      <span v-else-if="state === 'error'" class="text-caption text-error">
        Couldn't change the panel: {{ error }}
      </span>
    </v-col>
  </v-row>
</template>
