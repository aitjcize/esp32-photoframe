<script setup>
import { computed, onMounted, onUnmounted, ref } from "vue";
import { useSettingsStore } from "../stores";

const settings = useSettingsStore();
const status = ref(null);
const error = ref("");
const action = ref("");
const busy = ref(false);
const restarting = ref(false);
const canEnable = computed(
  () =>
    settings.deviceSettings.httpAuthWasEnabled &&
    settings.deviceSettings.httpAuthEnabled &&
    settings.deviceSettings.wifiMode !== "hotspot"
);
const messages = {
  off: "Off",
  paused: "Paused. Check your home WiFi and device password.",
  restart: "Restart the frame to connect.",
  waiting: "Waiting for WiFi…",
  connecting: "Connecting…",
  login: "Sign in to add this frame to your tailnet.",
  connected: "Connected",
  error: "Connection failed. Check WiFi and try restarting the frame.",
  erase_failed: "Could not read or erase the identity. Restart or try Forget again.",
};
const login = computed(() => {
  const url = status.value?.login_url;
  return status.value?.state === "login" && url?.startsWith("https://login.tailscale.com/")
    ? url
    : "";
});

let generation = 0;
let timer;
let disposed = false;
// A refused action stays on screen until the next one
let refused = false;
function refreshAfter(delay) {
  if (!disposed) timer = setTimeout(refresh, delay);
}

async function refresh() {
  const current = generation;
  try {
    const response = await fetch("/api/tailscale", { cache: "no-store" });
    if (!response.ok) throw new Error();
    const data = await response.json();
    if (disposed || current !== generation) return;
    status.value = data;
    restarting.value = false;
    if (!refused) error.value = "";
    if (data.state !== "off") refreshAfter(data.state === "connected" ? 15000 : 3000);
  } catch {
    if (!disposed && current === generation) {
      status.value = null;
      if (!restarting.value && !refused) error.value = "Unable to read Tailscale status.";
      refreshAfter(5000);
    }
  }
}

async function apply() {
  generation++;
  clearTimeout(timer);
  busy.value = true;
  refused = false;
  error.value = "";
  try {
    const response = await fetch("/api/tailscale", {
      method: "PUT",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ action: action.value }),
    });
    const data = await response.json();
    if (!response.ok || !data.restart) {
      refused = true;
      error.value = data.error || "Could not save Tailscale settings.";
      return;
    }
    status.value = null;
    restarting.value = true;
    refreshAfter(5000);
  } catch {
    error.value = "Lost contact with the frame. Reconnect and check its status.";
  } finally {
    action.value = "";
    busy.value = false;
    if (!restarting.value) refreshAfter(5000);
  }
}

onMounted(refresh);
onUnmounted(() => {
  disposed = true;
  clearTimeout(timer);
});
</script>

<template>
  <section class="mt-5" aria-label="Tailscale">
    <div class="text-subtitle-1 font-weight-medium">Tailscale (experimental)</div>
    <div class="text-body-2 text-medium-emphasis">
      Access this frame while awake or fetch photos using your server’s Tailscale IPv4 address.
      Extra connections use more battery. Only set this up on a trusted network.
    </div>
    <div v-if="restarting" class="mt-2" role="status">
      Restarting… If you lose access, reconnect over local WiFi.
    </div>
    <template v-else-if="status">
      <div class="mt-2" role="status">{{ messages[status.state] }} {{ status.ip }}</div>
      <div v-if="status.state === 'off' && !canEnable" class="text-body-2">
        Join home WiFi and save a device password above before enabling Tailscale.
      </div>
      <v-btn
        v-if="login"
        :href="login"
        target="_blank"
        rel="noopener noreferrer"
        color="primary"
        class="mt-2"
      >
        Sign in to Tailscale
      </v-btn>
      <div v-if="!action" class="d-flex flex-wrap ga-2 mt-2">
        <v-btn
          v-if="status.state === 'off'"
          :disabled="!canEnable"
          variant="tonal"
          @click="action = 'enable'"
        >
          Enable Tailscale
        </v-btn>
        <v-btn
          v-else-if="status.state !== 'erase_failed'"
          variant="tonal"
          @click="action = 'disable'"
        >
          Disable Tailscale
        </v-btn>
        <v-btn v-if="status.can_forget" variant="text" color="error" @click="action = 'forget'"
          >Forget identity</v-btn
        >
      </div>
      <div v-else class="mt-2">
        <p v-if="action === 'enable'">
          After restart, sign in here to join your tailnet. Limit access to trusted devices.
        </p>
        <p v-else-if="action === 'disable'">
          Disconnect and keep this frame’s identity for next time?
        </p>
        <p v-else>
          Disconnect and erase local keys? Remove this device from the Tailscale admin console
          separately.
        </p>
        <p class="text-body-2 mb-2">The frame will restart. Save any other edits first.</p>
        <v-btn variant="tonal" :loading="busy" @click="apply">Confirm and restart</v-btn>
        <v-btn variant="text" :disabled="busy" @click="action = ''">Cancel</v-btn>
      </div>
    </template>
    <div v-if="error" role="alert" class="text-error mt-2">{{ error }}</div>
  </section>
</template>
