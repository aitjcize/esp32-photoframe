<script setup>
import { ref, computed, watch } from "vue";
import { useAppStore, useSettingsStore } from "../stores";

const appStore = useAppStore();
const settingsStore = useSettingsStore();
const sleepDialog = ref(false);
const rotating = ref(false);

const deviceTitle = computed(
  () => settingsStore.deviceSettings.deviceName?.trim() || "ESP32 PhotoFrame"
);

watch(
  deviceTitle,
  (title) => {
    document.title = title;
  },
  { immediate: true }
);

const failure = ref("");
const failureOpen = ref(false);

async function handleSleep() {
  await appStore.enterSleep();
  sleepDialog.value = false;
}

async function handleRotate() {
  rotating.value = true;
  const why = await appStore.rotateNow();
  rotating.value = false;
  if (why) {
    failure.value = `Could not show the next image: ${why}`;
    failureOpen.value = true;
  }
}

function getBatteryColor(level) {
  if (level < 20) return "error";
  if (level < 50) return "warning";
  return "success";
}
</script>

<template>
  <v-app-bar color="primary" density="comfortable">
    <template #prepend>
      <v-img src="/icon.svg" alt="PhotoFrame" width="40" height="40" class="ml-2" />
    </template>

    <v-app-bar-title class="ml-4">{{ deviceTitle }}</v-app-bar-title>

    <template #append>
      <!-- Rotate Now Button -->
      <v-btn
        icon
        class="mr-2"
        :loading="rotating"
        title="Rotate to next image"
        @click="handleRotate"
      >
        <v-icon>mdi-rotate-right</v-icon>
      </v-btn>

      <!-- Sleep Button -->
      <v-btn icon class="mr-2" title="Enter deep sleep" @click="sleepDialog = true">
        <v-icon>mdi-sleep</v-icon>
      </v-btn>

      <!-- Battery Status -->
      <v-chip
        v-if="appStore.battery.connected"
        variant="flat"
        :color="getBatteryColor(appStore.battery.level)"
        class="text-white"
      >
        <v-icon :icon="appStore.battery.charging ? 'mdi-battery-charging' : 'mdi-battery'" start />
        {{ appStore.battery.level }}%
        <span v-if="appStore.battery.charging" class="ml-1">Charging</span>
      </v-chip>
      <v-chip v-else variant="flat" color="grey-darken-1" class="mr-2 text-white">
        <v-icon icon="mdi-power-plug-off" start />
        No battery
      </v-chip>
    </template>
  </v-app-bar>

  <!-- Sleep Confirmation Dialog -->
  <v-dialog v-model="sleepDialog" max-width="400">
    <v-card>
      <v-card-title>Enter deep sleep?</v-card-title>
      <v-card-text>
        The frame will enter deep sleep and stop responding until woken up.
      </v-card-text>
      <v-card-actions>
        <v-spacer />
        <v-btn variant="text" @click="sleepDialog = false"> Cancel </v-btn>
        <v-btn color="primary" @click="handleSleep"> Sleep </v-btn>
      </v-card-actions>
    </v-card>
  </v-dialog>

  <v-snackbar v-model="failureOpen" color="error" :timeout="6000">{{ failure }}</v-snackbar>
</template>
