<script setup>
import { computed, ref, watch } from "vue";
import { useAppStore, useSettingsStore } from "../stores";
import WifiNetworkPicker from "./WifiNetworkPicker.vue";
import { mdnsHostname } from "../utils/hostname";
import { hotspotSsid, wifiQrDataUrl } from "../utils/wifiQr";

// The frame's WiFi: the owner's network or its standalone hotspot (#90). Shown
// as it is; changing it (and scanning for networks) waits for "Change". A
// network is joined (with the hotspot kept up) before anything changes.
const settingsStore = useSettingsStore();
const appStore = useAppStore();

const isHotspot = computed(() => settingsStore.deviceSettings.wifiMode === "hotspot");
const hotspotName = computed(() => hotspotSsid(appStore.systemInfo.device_id));
const currentNetwork = computed(() =>
  isHotspot.value
    ? hotspotName.value || "The frame's own hotspot"
    : settingsStore.deviceSettings.wifiSsid || "No network set"
);

const editing = ref(false);
// "sta" or "hotspot": the mode being set up
const targetMode = ref("sta");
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
// A mode switch went through: the frame is restarting into it
const restarting = ref(false);
// "", "saving", "done" or "error"
const state = ref("");
const message = ref("");
// The hotspot the frame switched to, for joining it from this page
const hotspot = ref(null);
const hotspotQr = computed(() =>
  hotspot.value ? wifiQrDataUrl(hotspot.value.ssid, hotspot.value.password) : ""
);

const hostname = computed(() => `${mdnsHostname(settingsStore.deviceSettings.deviceName)}.local`);

function startEditing() {
  targetMode.value = isHotspot.value ? "hotspot" : "sta";
  ssid.value = settingsStore.deviceSettings.wifiSsid;
  password.value = "";
  state.value = "";
  message.value = "";
  editing.value = true;
}

async function switchToHotspot() {
  confirming.value = false;
  state.value = "saving";
  const result = await settingsStore.switchWifiMode("hotspot");
  if (result.success) {
    state.value = "done";
    restarting.value = true;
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
    restarting.value = true;
    message.value =
      `Joined "${ssid.value}". The frame is restarting onto it and will show a QR code ` +
      `for its address: reconnect this device to your WiFi, then open http://${hostname.value}`;
  } else {
    state.value = "error";
    message.value = result.message;
  }
}

// A frame on WiFi moving to another network
async function changeNetwork() {
  state.value = "saving";
  message.value = `Trying "${ssid.value}"... the page reconnects once the frame is on it.`;
  const result = await settingsStore.changeWifiNetwork(ssid.value, password.value);
  if (result.success) {
    state.value = "done";
    message.value = `The frame is on "${ssid.value}".`;
    editing.value = false;
  } else {
    state.value = "error";
    message.value = result.message;
  }
}

const sameNetwork = computed(
  () => !isHotspot.value && ssid.value === settingsStore.deviceSettings.wifiSsid && !password.value
);
</script>

<template>
  <v-card variant="outlined" class="wifi-settings">
    <v-card-title class="text-subtitle-1">WiFi</v-card-title>
    <v-card-text>
      <div class="d-flex align-center flex-wrap ga-4">
        <div class="flex-grow-1">
          <div class="text-caption text-medium-emphasis">
            {{ isHotspot ? "Standalone hotspot" : "Home WiFi" }}
          </div>
          <div class="text-body-1 wifi-current">{{ currentNetwork }}</div>
        </div>
        <v-btn v-if="!editing" variant="outlined" :disabled="restarting" @click="startEditing">
          Change
        </v-btn>
      </div>

      <div v-if="editing" class="mt-4">
        <v-btn-toggle
          v-model="targetMode"
          mandatory
          color="primary"
          variant="outlined"
          density="comfortable"
          class="mb-4"
          :disabled="state === 'saving' || state === 'done'"
        >
          <v-btn value="sta">Home WiFi</v-btn>
          <v-btn value="hotspot">Standalone hotspot</v-btn>
        </v-btn-toggle>

        <template v-if="targetMode === 'sta'">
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
            v-if="isHotspot"
            color="primary"
            :disabled="!ssid || state === 'saving' || state === 'done'"
            :loading="state === 'saving'"
            @click="switchToHomeWifi"
          >
            Switch to Home WiFi
          </v-btn>
          <v-btn
            v-else
            color="primary"
            :disabled="!ssid || sameNetwork || state === 'saving'"
            :loading="state === 'saving'"
            @click="changeNetwork"
          >
            Connect
          </v-btn>
        </template>

        <template v-else-if="!isHotspot">
          <p class="mb-4">
            Without a WiFi network where the frame hangs, it can make its own hotspot instead: you
            join it from your phone to manage the frame, and it rotates the photos stored on it.
          </p>
          <v-btn
            color="primary"
            :disabled="state === 'saving' || state === 'done'"
            :loading="state === 'saving'"
            @click="confirming = true"
          >
            Switch to Standalone Hotspot
          </v-btn>
        </template>
        <p v-else class="mb-2">The frame already makes its own hotspot.</p>

        <v-btn
          v-if="state !== 'done'"
          variant="text"
          class="ml-2"
          :disabled="state === 'saving'"
          @click="editing = false"
        >
          Cancel
        </v-btn>
      </div>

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
.wifi-current {
  font-weight: 500;
}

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
