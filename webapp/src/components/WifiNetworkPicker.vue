<script setup>
import { onMounted, ref } from "vue";

// A WiFi network name: picked from the frame's scan (/api/wifi/scan, served
// by both the setup page and the web UI) or typed. Inline icons: the setup
// page works offline.
defineProps({
  disabled: { type: Boolean, default: false },
  label: { type: String, default: "WiFi Network Name (SSID)" },
});
const ssid = defineModel({ type: String, default: "" });

const ICON_PATHS = {
  wifiStrength1:
    "M12 3C7.79 3 3.7 4.41.38 7C4.41 12.06 7.89 16.37 12 21.5c4.08-5.08 8.24-10.26 11.65-14.5C20.32 4.41 16.22 3 12 3m0 2c3.07 0 6.09.86 8.71 2.45l-5.1 6.36A8.4 8.4 0 0 0 12 13c-1.25 0-2.5.28-3.61.8L3.27 7.44C5.91 5.85 8.93 5 12 5",
  wifiStrength2:
    "M12 3C7.79 3 3.7 4.41.38 7C4.41 12.06 7.89 16.37 12 21.5c4.08-5.08 8.24-10.26 11.65-14.5C20.32 4.41 16.22 3 12 3m0 2c3.07 0 6.09.86 8.71 2.45l-3.21 3.98C16.26 10.74 14.37 10 12 10c-2.38 0-4.26.75-5.5 1.43L3.27 7.44C5.91 5.85 8.93 5 12 5",
  wifiStrength3:
    "M12 3C7.79 3 3.7 4.41.38 7C4.41 12.06 7.89 16.37 12 21.5c4.08-5.08 8.24-10.26 11.65-14.5C20.32 4.41 16.22 3 12 3m0 2c3.07 0 6.09.86 8.71 2.45l-1.94 2.43C17.26 9 14.88 8 12 8C9 8 6.68 9 5.21 9.84l-1.94-2.4C5.91 5.85 8.93 5 12 5",
  wifiStrength4:
    "M12 3C7.79 3 3.7 4.41.38 7C4.41 12.06 7.89 16.37 12 21.5c4.08-5.08 8.24-10.26 11.65-14.5C20.32 4.41 16.22 3 12 3",
  refresh:
    "M17.65 6.35A7.96 7.96 0 0 0 12 4a8 8 0 0 0-8 8a8 8 0 0 0 8 8c3.73 0 6.84-2.55 7.73-6h-2.08A5.99 5.99 0 0 1 12 18a6 6 0 0 1-6-6a6 6 0 0 1 6-6c1.66 0 3.14.69 4.22 1.78L13 11h7V4z",
};

const networks = ref([]);
const scanning = ref(false);

function signalIcon(rssi) {
  if (rssi >= -50) return ICON_PATHS.wifiStrength4;
  if (rssi >= -60) return ICON_PATHS.wifiStrength3;
  if (rssi >= -70) return ICON_PATHS.wifiStrength2;
  return ICON_PATHS.wifiStrength1;
}

async function scanNetworks() {
  scanning.value = true;
  try {
    const response = await fetch("/api/wifi/scan");
    if (response.ok) {
      const data = await response.json();
      networks.value = data.map((n) => ({
        title: n.ssid,
        subtitle: `${n.rssi} dBm · ${n.auth}`,
        value: n.ssid,
        rssi: n.rssi,
        iconPath: signalIcon(n.rssi),
      }));
    }
  } catch (e) {
    console.error("WiFi scan failed:", e);
  } finally {
    scanning.value = false;
  }
}

function onPick(val) {
  // A picked list item arrives as the item object, a typed name as a string
  ssid.value = val && typeof val === "object" ? val.value : val || "";
}

onMounted(scanNetworks);

defineExpose({ scanNetworks, networks });
</script>

<template>
  <v-combobox
    :model-value="ssid"
    :items="networks"
    item-title="title"
    item-value="value"
    :label="label"
    variant="outlined"
    :disabled="disabled"
    :loading="scanning"
    placeholder="Select or type a network name"
    @update:model-value="onPick"
  >
    <template #item="{ item, props: itemProps }">
      <v-list-item v-bind="itemProps">
        <template #prepend>
          <svg viewBox="0 0 24 24" class="wifi-icon mr-2">
            <path :d="item.raw.iconPath" fill="currentColor" />
          </svg>
        </template>
        <template #append>
          <span class="text-caption text-medium-emphasis">{{ item.raw.subtitle }}</span>
        </template>
      </v-list-item>
    </template>
    <template #append-inner>
      <v-btn
        icon
        variant="text"
        size="small"
        :loading="scanning"
        :disabled="disabled"
        aria-label="Scan for networks"
        @mousedown.stop.prevent
        @keydown.stop
        @click.stop="scanNetworks"
      >
        <svg viewBox="0 0 24 24" class="btn-icon">
          <path :d="ICON_PATHS.refresh" fill="currentColor" />
        </svg>
      </v-btn>
    </template>
  </v-combobox>
</template>

<style scoped>
.wifi-icon {
  width: 20px;
  height: 20px;
}

.btn-icon {
  width: 22px;
  height: 22px;
}
</style>
