<script setup>
import { ref, onMounted, onUnmounted } from "vue";
import WifiNetworkPicker from "../components/WifiNetworkPicker.vue";
import { mdnsHostname } from "../utils/hostname";
import { browserTimeZone, ruleForZone } from "../utils/timezone";

// Inline SVG icon paths (works offline during provisioning)
const ICON_PATHS = {
  eye: "M12 9a3 3 0 0 0-3 3a3 3 0 0 0 3 3a3 3 0 0 0 3-3a3 3 0 0 0-3-3m0 8a5 5 0 0 1-5-5a5 5 0 0 1 5-5a5 5 0 0 1 5 5a5 5 0 0 1-5 5m0-12.5C7 4.5 2.73 7.61 1 12c1.73 4.39 6 7.5 11 7.5s9.27-3.11 11-7.5c-1.73-4.39-6-7.5-11-7.5",
  eyeOff:
    "M11.83 9L15 12.16V12a3 3 0 0 0-3-3zm-4.3.8l1.55 1.55c-.05.21-.08.42-.08.65a3 3 0 0 0 3 3c.22 0 .44-.03.65-.08l1.55 1.55c-.67.33-1.41.53-2.2.53a5 5 0 0 1-5-5c0-.79.2-1.53.53-2.2M2 4.27l2.28 2.28l.45.45C3.08 8.3 1.78 10 1 12c1.73 4.39 6 7.5 11 7.5c1.55 0 3.03-.3 4.38-.84l.43.42L19.73 22L21 20.73L3.27 3M12 7a5 5 0 0 1 5 5c0 .64-.13 1.26-.36 1.82l2.93 2.93c1.5-1.25 2.7-2.89 3.43-4.75c-1.73-4.39-6-7.5-11-7.5c-1.4 0-2.74.25-4 .7l2.17 2.15C10.74 7.13 11.35 7 12 7",
};

// "sta": join the home WiFi. "hotspot": the frame keeps its own hotspot and
// joins no network (#90).
const mode = ref("sta");
const ssid = ref("");
const wifiBands = ref("");
const password = ref("");
const deviceName = ref("PhotoFrame");
const showPassword = ref(false);
const loading = ref(false);
const status = ref(null); // 'success' | 'error' | 'info' | null
const statusMessage = ref("");

// Advanced network settings (#43): static IP + DNS override for networks
// without DHCP. Collapsed by default — almost everyone uses DHCP.
const showAdvanced = ref(false);
const ipMode = ref("dhcp");
const staticIp = ref("");
const staticNetmask = ref("255.255.255.0");
const staticGateway = ref("");
const dnsServer = ref("");

// This phone's time zone, for a frame still on the default. Empty: sent nothing.
const timezone = ref("");

// Start from the frame's current name and network settings: setup reopened
// with the wake key keeps them unless they are changed here.
async function loadCurrentSettings() {
  try {
    const response = await fetch("/api/provision/info");
    if (!response.ok) return;
    const info = await response.json();
    wifiBands.value = info.wifi_bands || "";
    if (info.timezone === "UTC0") timezone.value = ruleForZone(browserTimeZone()) || "";
    if (info.device_name) deviceName.value = info.device_name;
    if (info.ip_mode === "static") {
      ipMode.value = "static";
      staticIp.value = info.static_ip || "";
      staticNetmask.value = info.static_netmask || "255.255.255.0";
      staticGateway.value = info.static_gateway || "";
    }
    dnsServer.value = info.dns_server || "";
    showAdvanced.value = ipMode.value === "static" || !!dnsServer.value;
  } catch (e) {
    console.error("Loading current settings failed:", e);
  }
}

let keepAliveInterval = null;

onMounted(() => {
  loadCurrentSettings();
  keepAliveInterval = setInterval(() => {
    fetch("/api/keep_alive").catch(() => {});
  }, 60000);
});

onUnmounted(() => {
  if (keepAliveInterval) {
    clearInterval(keepAliveInterval);
    keepAliveInterval = null;
  }
});

async function useHotspot() {
  loading.value = true;
  status.value = "info";
  statusMessage.value = "Saving...";
  const formData = new URLSearchParams();
  formData.append("mode", "hotspot");
  formData.append("deviceName", deviceName.value);
  if (timezone.value) formData.append("timezone", timezone.value);
  try {
    const response = await fetch("/save", {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: formData.toString(),
    });
    if (!response.ok) {
      throw new Error(`the frame answered ${response.status}`);
    }
    status.value = "success";
    statusMessage.value =
      "Hotspot mode set! The frame restarts in 3 seconds and keeps this hotspot, " +
      "password and all: your phone rejoins it by itself. Then open http://192.168.4.1.\n\n" +
      "To let in another phone, hold the frame's wake button for 5 seconds and set it up again.";
  } catch (error) {
    loading.value = false;
    status.value = "error";
    statusMessage.value = "Error: " + error.message;
  }
}

async function submitForm() {
  if (mode.value === "hotspot") {
    return useHotspot();
  }
  loading.value = true;
  status.value = "info";
  statusMessage.value = "Testing WiFi connection...";

  const formData = new URLSearchParams();
  formData.append("ssid", ssid.value);
  formData.append("password", password.value);
  formData.append("deviceName", deviceName.value);
  formData.append("ipMode", ipMode.value);
  if (ipMode.value === "static") {
    formData.append("staticIp", staticIp.value.trim());
    formData.append("staticNetmask", staticNetmask.value.trim());
    formData.append("staticGateway", staticGateway.value.trim());
  }
  if (dnsServer.value.trim()) {
    formData.append("dnsServer", dnsServer.value.trim());
  }
  if (timezone.value) formData.append("timezone", timezone.value);

  try {
    const response = await fetch("/save", {
      method: "POST",
      headers: {
        "Content-Type": "application/x-www-form-urlencoded",
      },
      body: formData.toString(),
    });

    if (response.ok) {
      status.value = "success";
      const hostname = mdnsHostname(deviceName.value);
      statusMessage.value = `Credentials saved! Device will restart in 3 seconds and attempt to connect to "${ssid.value}".`;

      setTimeout(() => {
        statusMessage.value += `\n\nRestarting now... Close this page and reconnect to your WiFi network, then visit http://${hostname}.local`;
      }, 3000);
    } else {
      loading.value = false;
      status.value = "error";

      const text = await response.text();
      if (text.includes("Connection Failed") || text.includes("connect")) {
        statusMessage.value =
          "WiFi Connection Failed. Please check your password and network name.";
        if (wifiBands.value) statusMessage.value += ` Use a ${wifiBands.value} network.`;
      } else {
        statusMessage.value = "An error occurred. Please try again.";
      }
    }
  } catch (error) {
    loading.value = false;
    status.value = "error";
    statusMessage.value = "Error: " + error.message;
  }
}
</script>

<template>
  <v-app>
    <v-main class="provision-main bg-grey-lighten-4">
      <v-card class="provision-card" elevation="12">
        <v-card-title class="text-h6"> PhotoFrame Setup </v-card-title>

        <v-card-subtitle class="mb-2"> Connect your PhotoFrame to WiFi </v-card-subtitle>

        <v-form @submit.prevent="submitForm">
          <v-btn-toggle
            v-model="mode"
            mandatory
            color="primary"
            variant="outlined"
            density="comfortable"
            class="mode-toggle mb-4"
            :disabled="loading"
          >
            <v-btn value="sta">Home WiFi</v-btn>
            <v-btn value="hotspot">Hotspot</v-btn>
          </v-btn-toggle>

          <p v-if="mode === 'hotspot'" class="text-body-2 mb-4">
            The frame joins no WiFi network and keeps this hotspot. Wake it with its button, join
            the hotspot (your phone remembers it) and open http://192.168.4.1 to manage it.
            Scheduled rotation uses the photos stored on the frame.
          </p>

          <WifiNetworkPicker
            v-if="mode === 'sta'"
            v-model="ssid"
            :disabled="loading"
            class="mb-2"
          />

          <v-text-field
            v-if="mode === 'sta'"
            v-model="password"
            label="WiFi Password"
            :type="showPassword ? 'text' : 'password'"
            variant="outlined"
            :disabled="loading"
            hint="Leave blank for open networks"
            class="mb-2"
          >
            <template #append-inner>
              <span class="password-toggle" @click="showPassword = !showPassword">
                <svg viewBox="0 0 24 24" class="btn-icon">
                  <path
                    :d="showPassword ? ICON_PATHS.eyeOff : ICON_PATHS.eye"
                    fill="currentColor"
                  />
                </svg>
              </span>
            </template>
          </v-text-field>

          <v-text-field
            v-model="deviceName"
            label="Device Name"
            variant="outlined"
            :disabled="loading"
            hint="Used for mDNS hostname"
            class="mb-2"
          />

          <div v-if="mode === 'sta'" class="mb-4">
            <button
              type="button"
              class="advanced-toggle"
              :disabled="loading"
              @click="showAdvanced = !showAdvanced"
            >
              {{ showAdvanced ? "▾" : "▸" }} Advanced network settings
            </button>

            <div v-if="showAdvanced" class="mt-2">
              <v-select
                v-model="ipMode"
                :items="[
                  { title: 'Automatic (DHCP)', value: 'dhcp' },
                  { title: 'Static IP', value: 'static' },
                ]"
                label="IP Configuration"
                variant="outlined"
                density="compact"
                :disabled="loading"
                class="mb-2"
              />

              <template v-if="ipMode === 'static'">
                <v-text-field
                  v-model="staticIp"
                  label="IP Address"
                  variant="outlined"
                  density="compact"
                  :disabled="loading"
                  placeholder="192.168.1.50"
                  class="mb-2"
                />
                <v-text-field
                  v-model="staticNetmask"
                  label="Netmask"
                  variant="outlined"
                  density="compact"
                  :disabled="loading"
                  class="mb-2"
                />
                <v-text-field
                  v-model="staticGateway"
                  label="Gateway"
                  variant="outlined"
                  density="compact"
                  :disabled="loading"
                  placeholder="192.168.1.1"
                  class="mb-2"
                />
              </template>

              <v-text-field
                v-model="dnsServer"
                label="DNS Server (optional)"
                variant="outlined"
                density="compact"
                :disabled="loading"
                :hint="
                  ipMode === 'static'
                    ? 'Leave empty to use the gateway'
                    : 'Leave empty to use DHCP-provided DNS'
                "
                persistent-hint
                class="mb-2"
              />
            </div>
          </div>

          <v-btn type="submit" color="primary" size="large" block :loading="loading">
            {{ mode === "sta" ? "Connect to WiFi" : "Use Hotspot" }}
          </v-btn>
        </v-form>

        <v-alert v-if="status" :type="status" variant="tonal" class="mt-4" :icon="false">
          <div style="white-space: pre-line">{{ statusMessage }}</div>
        </v-alert>
      </v-card>
    </v-main>
  </v-app>
</template>

<style scoped>
.provision-main {
  min-height: 100vh;
  padding: 16px;
  display: flex;
  align-items: flex-start;
  justify-content: center;
  padding-top: 40px;
}

.provision-card {
  width: 100%;
  max-width: 380px;
  padding: 20px;
}

.mode-toggle {
  width: 100%;
}

.mode-toggle .v-btn {
  flex: 1;
}

.btn-icon {
  width: 22px;
  height: 22px;
}

.password-toggle {
  cursor: pointer;
  user-select: none;
  display: flex;
  align-items: center;
  opacity: 0.6;
}

.password-toggle:hover {
  opacity: 1;
}

.advanced-toggle {
  background: none;
  border: none;
  padding: 0;
  color: rgb(var(--v-theme-primary));
  cursor: pointer;
  font-size: 0.875rem;
}

.advanced-toggle:disabled {
  opacity: 0.5;
  cursor: default;
}
</style>
