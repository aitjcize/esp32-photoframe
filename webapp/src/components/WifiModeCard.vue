<script setup>
import { computed, ref, watch } from "vue";
import { useSettingsStore } from "../stores";
import WifiNetworkPicker from "./WifiNetworkPicker.vue";
import { mdnsHostname } from "../utils/hostname";
import { wifiQrDataUrl } from "../utils/wifiQr";

// Switch between the owner's WiFi and the frame's standalone hotspot (#90).
// Either way the frame restarts into the new mode; a network is joined (with
// the hotspot kept up) before anything changes.
const settingsStore = useSettingsStore();

const isHotspot = computed(() => settingsStore.deviceSettings.wifiMode === "hotspot");
// Starts at the network the frame was on, whose saved password a blank keeps;
// settings that load later fill it in unless it was changed meanwhile
const ssid = ref(settingsStore.deviceSettings.wifiSsid);
watch(
  () => settingsStore.deviceSettings.wifiSsid,
  (saved, before) => {
    if (ssid.value === "" || ssid.value === before) ssid.value = saved;
  }
);
const password = ref("");
const passwordHint = computed(() =>
  ssid.value && ssid.value === settingsStore.deviceSettings.wifiSsid
    ? "Leave blank to use the saved password"
    : "Leave blank for open networks"
);
const confirming = ref(false);
// "", "saving", "done" or "error"
const state = ref("");
const message = ref("");
// The hotspot the frame switched to, for joining it from this page
const hotspot = ref(null);
const hotspotQr = computed(() =>
  hotspot.value ? wifiQrDataUrl(hotspot.value.ssid, hotspot.value.password) : ""
);

const hostname = computed(() => `${mdnsHostname(settingsStore.deviceSettings.deviceName)}.local`);

async function switchToHotspot() {
  confirming.value = false;
  state.value = "saving";
  const result = await settingsStore.switchWifiMode("hotspot");
  if (result.success) {
    state.value = "done";
    message.value =
      "The frame is restarting as a standalone hotspot. Join its WiFi below (the QR code is " +
      "on the frame's screen too), then open http://192.168.4.1.";
    if (result.ssid && result.password) {
      hotspot.value = { ssid: result.ssid, password: result.password };
    }
  } else {
    state.value = "error";
    message.value = result.message;
  }
}

async function switchToHomeWifi() {
  state.value = "saving";
  message.value = `Trying "${ssid.value}"... this takes up to 15 seconds.`;
  const result = await settingsStore.switchWifiMode("sta", {
    ssid: ssid.value,
    password: password.value,
  });
  if (result.success) {
    state.value = "done";
    message.value =
      `Joined "${ssid.value}". The frame is restarting onto it and will show a QR code ` +
      `for its address: reconnect this device to your WiFi, then open http://${hostname.value}`;
  } else {
    state.value = "error";
    message.value = result.message;
  }
}
</script>

<template>
  <v-card variant="outlined">
    <v-card-title class="text-subtitle-1">
      {{ isHotspot ? "Standalone hotspot" : "WiFi mode" }}
    </v-card-title>
    <v-card-text>
      <template v-if="isHotspot">
        <p class="mb-4">
          This frame joins no WiFi network: it makes its own hotspot when woken with its button, and
          rotates the photos stored on it. To put it on your WiFi, pick the network below.
        </p>
        <WifiNetworkPicker v-model="ssid" :disabled="state === 'saving'" class="mb-2" />
        <v-text-field
          v-model="password"
          label="WiFi Password"
          type="password"
          variant="outlined"
          :hint="passwordHint"
          persistent-hint
          :disabled="state === 'saving'"
          class="mb-2"
        />
        <v-btn
          color="primary"
          :disabled="!ssid || state === 'saving' || state === 'done'"
          :loading="state === 'saving'"
          @click="switchToHomeWifi"
        >
          Switch to Home WiFi
        </v-btn>
      </template>

      <template v-else>
        <p class="mb-4">
          Without a WiFi network where the frame hangs, it can make its own hotspot instead: you
          join it from your phone to manage the frame, and it rotates the photos stored on it.
        </p>
        <v-btn
          variant="outlined"
          :disabled="state === 'saving' || state === 'done'"
          :loading="state === 'saving'"
          @click="confirming = true"
        >
          Switch to Standalone Hotspot
        </v-btn>
      </template>

      <v-alert
        v-if="state === 'done' || state === 'error' || (state === 'saving' && message)"
        :type="state === 'error' ? 'error' : state === 'done' ? 'success' : 'info'"
        variant="tonal"
        class="mt-4"
      >
        {{ message }}
      </v-alert>

      <div v-if="hotspot" class="hotspot-join mt-4">
        <img :src="hotspotQr" alt="QR code to join the frame's hotspot" class="hotspot-qr" />
        <div>
          <div class="text-caption text-medium-emphasis">Network</div>
          <div class="text-body-1 mb-2">{{ hotspot.ssid }}</div>
          <div class="text-caption text-medium-emphasis">Password</div>
          <div class="text-body-1 hotspot-password">{{ hotspot.password }}</div>
        </div>
      </div>
    </v-card-text>

    <v-dialog v-model="confirming" max-width="440">
      <v-card>
        <v-card-title>Switch to standalone hotspot?</v-card-title>
        <v-card-text>
          The frame leaves your WiFi and restarts as its own hotspot. Image URL rotation, Home
          Assistant and automatic updates stop until it is back on a WiFi network.
        </v-card-text>
        <v-card-actions>
          <v-spacer />
          <v-btn @click="confirming = false">Cancel</v-btn>
          <v-btn color="primary" @click="switchToHotspot">Switch</v-btn>
        </v-card-actions>
      </v-card>
    </v-dialog>
  </v-card>
</template>

<style scoped>
.hotspot-join {
  display: flex;
  gap: 16px;
  align-items: center;
  flex-wrap: wrap;
}

.hotspot-qr {
  width: 160px;
  height: 160px;
  image-rendering: pixelated;
}

.hotspot-password {
  font-family: monospace;
  letter-spacing: 0.05em;
}
</style>
