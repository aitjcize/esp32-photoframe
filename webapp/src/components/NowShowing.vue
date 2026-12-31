<script setup>
import { computed, onMounted, onUnmounted, ref } from "vue";
import { useAppStore, useSettingsStore } from "../stores";
import { describeChange, nextChange } from "../utils/nextChange";

const appStore = useAppStore();
const settingsStore = useSettingsStore();

const REFRESH_MS = 30000;
// A frame without a thumbnail hands back the whole picture, too much to read
// again and again
const REFRESH_MAX_BYTES = 100 * 1024;

const now = ref(new Date());
let timer = null;

function refresh() {
  now.value = new Date();
  if (document.visibilityState !== "visible" || appStore.drawing) return;
  if (appStore.currentImage.bytes <= REFRESH_MAX_BYTES) appStore.loadCurrentImage();
}
function onVisible() {
  if (document.visibilityState !== "visible") return;
  now.value = new Date();
  // Read once it is drawn, if it is being
  if (!appStore.drawing) appStore.loadCurrentImage();
}

onMounted(() => {
  appStore.loadCurrentImage();
  // The frame's own buttons and schedule change the picture too
  timer = setInterval(refresh, REFRESH_MS);
  document.addEventListener("visibilitychange", onVisible);
});
onUnmounted(() => {
  clearInterval(timer);
  document.removeEventListener("visibilitychange", onVisible);
});

// Width over height of the panel as it hangs
const panelShape = computed(() => {
  const { width, height } = appStore.systemInfo;
  if (!width || !height) return 5 / 3;
  const wide = Math.max(width, height) / Math.min(width, height);
  return settingsStore.appliedOrientation === "portrait" ? 1 / wide : wide;
});
// A picture from elsewhere may have another shape: all of it is shown
const pictureShape = ref(0);
const broken = ref("");
const src = computed(() => {
  const { url } = appStore.currentImage;
  return url && url !== broken.value ? url : "";
});
const shape = computed(() =>
  src.value && pictureShape.value ? pictureShape.value : panelShape.value
);
function onLoad({ target }) {
  if (target.naturalWidth && target.naturalHeight) {
    pictureShape.value = target.naturalWidth / target.naturalHeight;
  }
}

const next = computed(() => nextChange(settingsStore.savedRotation, now.value));
const headline = computed(() => {
  if (appStore.drawing) return "Updating the display…";
  if (!settingsStore.savedRotation) return "";
  return next.value ? `Changes ${describeChange(next.value.at, now.value)}` : "Auto rotate is off";
});
const detail = computed(() => {
  if (appStore.drawing) return "This can take half a minute.";
  if (!settingsStore.savedRotation) return "";
  if (!next.value) return "This picture stays until you show another.";
  const { source, url } = next.value.schedule;
  if (source !== "url") return "The next picture comes from the frame's storage.";
  try {
    return `The next picture comes from ${new URL(url).host}.`;
  } catch {
    return "The next picture comes from a URL.";
  }
});
</script>

<template>
  <v-card class="now-showing">
    <v-card-title class="d-flex align-center">
      <v-icon icon="mdi-image-outline" class="mr-2" />
      Now showing
    </v-card-title>

    <v-card-text class="layout">
      <!-- As it hangs on the wall: a moulding, a white mat, the picture -->
      <div class="wall">
        <div class="moulding">
          <div class="mat">
            <div class="panel" :style="{ '--shape': shape }">
              <img
                v-if="src"
                :src="src"
                alt="The picture on the frame now"
                class="picture"
                :class="{ 'picture--going': appStore.drawing }"
                @load="onLoad"
                @error="broken = src"
              />
              <span v-else-if="!appStore.drawing && !appStore.currentImage.loading">
                No preview of this picture
              </span>
              <v-progress-circular
                v-if="appStore.drawing"
                indeterminate
                color="primary"
                class="busy"
              />
            </div>
          </div>
        </div>
      </div>

      <div class="about">
        <div aria-live="polite">
          <p class="text-h6 mb-1">{{ headline }}</p>
          <p class="text-body-2 text-medium-emphasis mb-4">{{ detail }}</p>
        </div>
        <v-btn
          color="primary"
          variant="outlined"
          prepend-icon="mdi-rotate-right"
          :disabled="appStore.drawing"
          @click="appStore.showNext"
        >
          Next picture
        </v-btn>
      </div>
    </v-card-text>
  </v-card>
</template>

<style scoped>
.layout {
  display: grid;
  grid-template-columns: minmax(0, 3fr) minmax(0, 2fr);
  gap: 32px;
  align-items: center;
}
.wall {
  container-type: inline-size;
  display: flex;
  justify-content: center;
  padding: 24px 0 30px;
  background: #efece7;
  border-radius: 4px;
}
.moulding {
  padding: 6px;
  background: #2a2420;
  border-radius: 2px;
  box-shadow: 0 8px 18px rgba(0, 0, 0, 0.25);
}
.mat {
  padding: 16px;
  background: #fbfbf9;
}
.panel {
  /* One long side for all: a panel is as large upright as lying */
  --side: min(340px, 100cqw - 72px);
  position: relative;
  display: flex;
  align-items: center;
  justify-content: center;
  width: calc(var(--side) * min(1, var(--shape)));
  aspect-ratio: var(--shape);
  padding: 0;
  text-align: center;
  background: #d9dcda;
  color: #4f5653;
  font-size: 0.8125rem;
}
.picture {
  display: block;
  width: 100%;
  height: 100%;
}
.picture--going {
  opacity: 0.45;
}
.busy {
  position: absolute;
}
@media (max-width: 720px) {
  .layout {
    grid-template-columns: minmax(0, 1fr);
    gap: 16px;
  }
  .about {
    text-align: center;
  }
}
</style>
