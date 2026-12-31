<script setup>
import { ref, computed, onMounted, onUnmounted } from "vue";
import { useAppStore } from "../stores";

const appStore = useAppStore();

const currentVersion = ref("Loading...");
const latestVersion = ref("-");
const otaState = ref("idle");
const progress = ref(0);
const errorMessage = ref("");
const rolledBackVersions = ref([]);
const autoUpdateError = ref("");
const channel = ref(null);
let savedChannel = null;
const savingChannel = ref(false);
const autoUpdate = ref(false);
const savingAutoUpdate = ref(false);
// The frame has no "up to date" state: a check that finds nothing leaves it
// idle, which after a check asked for here means it's on the latest release
const checkRequested = ref(false);
// Installing from a file is for frames that can't reach GitHub (#181), so it
// stays out of the way until asked for
const showUpload = ref(false);
const firmwareFile = ref(null);
const uploading = ref(false);
const firmwareFileName = computed(
  () => `esp32-photoframe-${appStore.systemInfo.board_name || "<board>"}.bin`
);

let statusPollInterval = null;
let channelRevision = 0;

const updateAvailable = computed(() => otaState.value === "update_available");
const checking = computed(() => otaState.value === "checking");
const installing = computed(
  () => otaState.value === "downloading" || otaState.value === "installing"
);

const statusMessage = computed(() => {
  switch (otaState.value) {
    case "idle":
      return "";
    case "checking":
      return "Checking for updates...";
    case "update_available":
      return `Update available: ${latestVersion.value}`;
    case "downloading":
      return "Downloading firmware...";
    case "installing":
      return "Installing firmware...";
    case "uploading":
      return "Sending the file to the frame and installing it...";
    case "success":
      return "Update successful! The frame will restart...";
    case "error":
      return errorMessage.value || "Update failed";
    case "up_to_date":
      return "You're running the latest version.";
    default:
      return "";
  }
});

const statusType = computed(() => {
  switch (otaState.value) {
    case "update_available":
    case "success":
      return "success";
    case "error":
      return "error";
    case "checking":
    case "downloading":
    case "installing":
    case "uploading":
      return "info";
    default:
      return "info";
  }
});

async function loadOTAStatus() {
  if (savingChannel.value) return;
  const revision = channelRevision;
  try {
    const response = await fetch("/api/ota/status");
    if (!response.ok) return;

    const data = await response.json();

    if (revision !== channelRevision) return;
    savedChannel = channel.value = data.channel || null;
    currentVersion.value = data.current_version || "Unknown";
    latestVersion.value = data.latest_version || "-";
    const state = data.state || "idle";
    otaState.value = state === "idle" && checkRequested.value ? "up_to_date" : state;
    progress.value = data.progress_percent || 0;
    errorMessage.value = data.error_message || "";
    autoUpdateError.value = data.auto_update_error || "";
    rolledBackVersions.value = [data.rolled_back_version, data.other_rolled_back_version].filter(
      Boolean
    );
  } catch (error) {
    console.error("Failed to load OTA status:", error);
  }
}

async function saveChannel(value) {
  if (savingChannel.value || savedChannel === value) return;
  savingChannel.value = true;
  channelRevision++;
  stopStatusPolling();
  checkRequested.value = false;
  try {
    const response = await fetch("/api/ota/channel", {
      method: "PUT",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ channel: value }),
    });
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    savedChannel = value;
    latestVersion.value = "-";
    otaState.value = "idle";
    errorMessage.value = "";
    autoUpdateError.value = "";
  } catch (error) {
    channel.value = savedChannel;
    errorMessage.value = "Failed to save the release channel: " + error.message;
    otaState.value = "error";
  } finally {
    savingChannel.value = false;
  }
}

async function loadAutoUpdate() {
  try {
    const response = await fetch("/api/config");
    if (!response.ok) return;
    const data = await response.json();
    autoUpdate.value = data.auto_update === true;
  } catch (error) {
    console.error("Failed to load the auto update setting:", error);
  }
}

// Saved on its own as soon as it is switched, like the Check and Install buttons
async function saveAutoUpdate(enabled) {
  savingAutoUpdate.value = true;
  try {
    const response = await fetch("/api/config", {
      method: "PATCH",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ auto_update: enabled }),
    });
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    autoUpdateError.value = "";
  } catch (error) {
    autoUpdate.value = !enabled;
    errorMessage.value = "Failed to save the auto update setting: " + error.message;
    otaState.value = "error";
  } finally {
    savingAutoUpdate.value = false;
  }
}

async function checkForUpdate() {
  checkRequested.value = false;
  otaState.value = "checking";
  try {
    const response = await fetch("/api/ota/check", { method: "POST" });
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    checkRequested.value = true;

    // Start polling for status updates
    startStatusPolling();

    // Immediately reload status
    await loadOTAStatus();
  } catch (error) {
    errorMessage.value = "Failed to check for updates: " + error.message;
    otaState.value = "error";
  }
}

async function installUpdate() {
  try {
    const headers = channel.value
      ? { "X-OTA-Channel": channel.value, "X-OTA-Version": latestVersion.value }
      : {};
    const response = await fetch("/api/ota/update", { method: "POST", headers });
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    // A refused install still answers 200, with the frame's reason
    const result = await response.json().catch(() => ({}));
    if (result.status === "error") {
      throw new Error(result.message || "refused");
    }

    // Start polling for status updates
    startStatusPolling();

    // Immediately reload status
    await loadOTAStatus();
  } catch (error) {
    errorMessage.value = "Failed to install update: " + error.message;
    otaState.value = "error";
  }
}

// The frame reads the whole file before answering, and restarts once it is
// installed, so its answer is the result
async function uploadFirmware() {
  const file = Array.isArray(firmwareFile.value) ? firmwareFile.value[0] : firmwareFile.value;
  if (!file) return;
  uploading.value = true;
  otaState.value = "uploading";
  try {
    const response = await fetch("/api/ota/upload", {
      method: "POST",
      headers: { "Content-Type": "application/octet-stream" },
      body: file,
    });
    let message = "";
    try {
      message = (await response.json()).message || "";
    } catch {
      // not JSON: an older firmware without this endpoint, or a proxy's page
    }
    if (!response.ok) {
      throw new Error(message || `HTTP ${response.status}`);
    }
    otaState.value = "success";
  } catch (error) {
    errorMessage.value = "Failed to install the file: " + error.message;
    otaState.value = "error";
  } finally {
    uploading.value = false;
  }
}

function startStatusPolling() {
  // Clear any existing interval
  stopStatusPolling();

  // Poll every second
  statusPollInterval = setInterval(async () => {
    await loadOTAStatus();

    // Stop polling if we're in a terminal state
    if (
      otaState.value === "idle" ||
      otaState.value === "update_available" ||
      otaState.value === "success" ||
      otaState.value === "error" ||
      otaState.value === "up_to_date"
    ) {
      stopStatusPolling();
    }
  }, 1000);
}

function stopStatusPolling() {
  if (statusPollInterval) {
    clearInterval(statusPollInterval);
    statusPollInterval = null;
  }
}

onMounted(() => {
  loadOTAStatus().then(() => {
    if (checking.value || installing.value) startStatusPolling();
  });
  loadAutoUpdate();
});

onUnmounted(() => {
  stopStatusPolling();
});
</script>

<template>
  <v-card style="overflow: visible">
    <v-card-title class="d-flex align-center">
      <v-icon icon="mdi-cellphone-arrow-down" class="mr-2" />
      Firmware
    </v-card-title>

    <v-card-text>
      <v-radio-group
        v-if="channel"
        v-model="channel"
        label="Release channel"
        inline
        color="primary"
        :disabled="savingChannel || checking || installing || uploading || otaState === 'success'"
        :hint="
          channel === 'dev'
            ? 'Dev follows the web flasher’s development build. It may be unstable. Automatic updates also use this channel.'
            : 'Stable follows published releases. To return from a Dev build, use Check and then Install.'
        "
        persistent-hint
        class="mb-4"
        @update:model-value="saveChannel"
      >
        <v-radio label="Stable" value="stable" />
        <v-radio label="Dev" value="dev" />
      </v-radio-group>

      <v-row align="center">
        <v-col cols="12" md="4">
          <v-list-item>
            <v-list-item-title class="text-body-2 text-grey"> Current version </v-list-item-title>
            <v-list-item-subtitle class="text-h6">
              {{ currentVersion }}
            </v-list-item-subtitle>
          </v-list-item>
        </v-col>

        <v-col cols="12" md="4">
          <v-list-item>
            <v-list-item-title class="text-body-2 text-grey"> Latest version </v-list-item-title>
            <v-list-item-subtitle class="text-h6">
              <span :class="{ 'text-success': updateAvailable }">
                {{ latestVersion }}
              </span>
            </v-list-item-subtitle>
          </v-list-item>
        </v-col>

        <v-col cols="12" md="4" class="d-flex flex-wrap justify-end gap-2">
          <v-btn
            variant="outlined"
            :loading="checking"
            :disabled="savingChannel || installing || uploading"
            class="mr-2"
            @click="checkForUpdate"
          >
            <v-icon icon="mdi-refresh" start />
            Check
          </v-btn>

          <v-btn
            v-if="updateAvailable"
            color="primary"
            :loading="installing"
            :disabled="savingChannel"
            @click="installUpdate"
          >
            <v-icon icon="mdi-download" start />
            Install
          </v-btn>
        </v-col>
      </v-row>

      <v-switch
        v-model="autoUpdate"
        label="Update firmware automatically"
        color="primary"
        class="mt-2"
        :loading="savingAutoUpdate"
        :disabled="savingAutoUpdate"
        hint="Checks the selected channel daily and installs available updates. A frame that sleeps installs on a scheduled wake, after showing the next picture."
        persistent-hint
        @update:model-value="saveAutoUpdate"
      />

      <v-switch
        v-model="showUpload"
        label="Install firmware from a file"
        color="primary"
        class="mt-2"
        hint="For a frame that can't reach GitHub."
        persistent-hint
      />

      <v-expand-transition>
        <div v-if="showUpload" class="mt-4">
          <p class="text-body-2 mb-2">
            Download <code>{{ firmwareFileName }}</code> from a
            <a href="https://github.com/aitjcize/esp32-photoframe/releases" target="_blank"
              >release</a
            >
            (not the merged file), choose it here and install. The frame restarts into it, and goes
            back to the firmware it has now if the new one keeps crashing.
          </p>
          <div class="d-flex align-center ga-2">
            <v-file-input
              v-model="firmwareFile"
              accept=".bin"
              label="Firmware file"
              variant="outlined"
              density="compact"
              prepend-icon="mdi-upload"
              hide-details
              :disabled="uploading"
            />
            <v-btn
              color="primary"
              :loading="uploading"
              :disabled="
                savingChannel ||
                !firmwareFile ||
                (Array.isArray(firmwareFile) && !firmwareFile.length)
              "
              @click="uploadFirmware"
            >
              Install file
            </v-btn>
          </div>
        </div>
      </v-expand-transition>

      <v-alert
        v-for="rolledBackVersion in rolledBackVersions"
        :key="rolledBackVersion"
        type="warning"
        variant="tonal"
        class="mt-4"
        density="compact"
      >
        Firmware {{ rolledBackVersion }} didn't start properly. The frame won't install it
        automatically. You can retry it manually.
      </v-alert>

      <v-alert v-if="autoUpdateError" type="info" variant="tonal" class="mt-4" density="compact">
        The last automatic update didn't go through: {{ autoUpdateError }}. The frame will try
        again.
      </v-alert>

      <!-- Progress Bar -->
      <v-expand-transition>
        <div v-if="installing" class="mt-4">
          <v-progress-linear :model-value="progress" color="primary" height="8" rounded />
          <p class="text-body-2 text-center mt-2">{{ progress }}%</p>
        </div>
      </v-expand-transition>

      <!-- Status Message -->
      <v-alert
        v-if="statusMessage"
        :type="statusType"
        variant="tonal"
        class="mt-4"
        density="compact"
      >
        {{ statusMessage }}
      </v-alert>
    </v-card-text>
  </v-card>
</template>
