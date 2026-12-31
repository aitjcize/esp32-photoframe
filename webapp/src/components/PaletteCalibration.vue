<script setup>
import { computed, ref, watch } from "vue";
import { useAppStore, useSettingsStore } from "../stores";
import { getCanvasContext } from "@aitjcize/epaper-image-convert";
import { inksOf, withoutMissingInks } from "../utils/displayType";
import { extractColorBoxes, validateExtractedColors } from "../utils/paletteExtract";

const appStore = useAppStore();
const settingsStore = useSettingsStore();

const API_BASE = "";

// Calibration flow state
const calibrationStep = ref(0); // 0 = not started, 1-4 = steps
const loading = ref(false);
const statusMessage = ref("");
const statusType = ref("info");
const measuredPalette = ref(null);
const calibrationCanvas = ref(null);
const hasUploadedPhoto = ref(false);
const showResetDialog = ref(false);

const displayType = computed(() => appStore.systemInfo.display_type);
const colorNames = computed(() => inksOf(displayType.value));
const withoutMissing = (palette) => withoutMissingInks(palette, displayType.value);

// Store original palette to restore on cancel
let originalPalette = null;

// Show the measured palette in the preview from the moment the review step
// opens (the colours are measured a step earlier), and each edit as it's made
watch(
  [measuredPalette, calibrationStep],
  ([newPalette, step]) => {
    if (newPalette && step === 4) {
      // Update settingsStore.palette to trigger preview update
      Object.assign(settingsStore.palette, withoutMissing(newPalette));
    }
  },
  { deep: true }
);

// Editing black moves the inks the panel lacks along with it
watch(
  () => settingsStore.palette.black,
  () => Object.assign(settingsStore.palette, withoutMissing(settingsStore.palette)),
  { deep: true }
);

function startCalibration() {
  // Save original palette to restore on cancel
  originalPalette = JSON.parse(JSON.stringify(settingsStore.palette));
  calibrationStep.value = 1;
  statusMessage.value = "";
  measuredPalette.value = null;
  hasUploadedPhoto.value = false;
}

function cancelCalibration() {
  // Restore original palette if we modified it during review
  if (originalPalette) {
    Object.assign(settingsStore.palette, originalPalette);
    originalPalette = null;
  }
  calibrationStep.value = 0;
  statusMessage.value = "";
  measuredPalette.value = null;
}

async function displayCalibrationPattern() {
  loading.value = true;
  statusMessage.value = "Displaying calibration pattern on the frame...";
  statusType.value = "info";

  try {
    const response = await appStore.draw(() =>
      fetch(`${API_BASE}/api/calibration/display`, { method: "POST" })
    );

    if (response.ok) {
      statusMessage.value = "Calibration pattern displayed on the frame";
      statusType.value = "success";
      setTimeout(() => {
        calibrationStep.value = 2;
        statusMessage.value = "";
      }, 1500);
    } else {
      const data = await response.json().catch(() => ({}));
      throw new Error(data.message || "Failed to display calibration pattern");
    }
  } catch (error) {
    if (error.message.includes("Failed to fetch") || error.message.includes("NetworkError")) {
      statusMessage.value =
        "Frame not connected. Use 'Skip' if pattern is already displayed, or connect to your frame.";
    } else {
      statusMessage.value = `Error: ${error.message}`;
    }
    statusType.value = "error";
  } finally {
    loading.value = false;
  }
}

function skipToPhotoStep() {
  calibrationStep.value = 2;
  statusMessage.value = "";
}

function proceedToUpload() {
  calibrationStep.value = 3;
  statusMessage.value = "";
}

async function onPhotoSelected(event) {
  const file = event.target.files[0];
  if (!file) return;

  loading.value = true;
  statusMessage.value = "Analyzing photo...";
  statusType.value = "info";

  try {
    const img = await loadImage(file);
    const canvas = calibrationCanvas.value;
    canvas.width = img.width;
    canvas.height = img.height;
    const ctx = getCanvasContext(canvas);
    ctx.drawImage(img, 0, 0);
    hasUploadedPhoto.value = true;

    // Extract color boxes
    const palette = extractColorBoxes(ctx, img.width, img.height);

    if (palette) {
      const validation = validateExtractedColors(palette, colorNames.value);
      if (!validation.valid) {
        throw new Error(validation.message);
      }

      measuredPalette.value = palette;
      statusMessage.value = "Colors extracted successfully";
      statusType.value = "success";

      setTimeout(() => {
        calibrationStep.value = 4;
        statusMessage.value = "";
      }, 1000);
    } else {
      throw new Error(
        "Could not detect color boxes. Please ensure the photo shows the entire display clearly."
      );
    }
  } catch (error) {
    statusMessage.value = `Error: ${error.message}`;
    statusType.value = "error";
  } finally {
    loading.value = false;
  }
}

function loadImage(file) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = (e) => {
      const img = new Image();
      img.onload = () => resolve(img);
      img.onerror = reject;
      img.src = e.target.result;
    };
    reader.onerror = reject;
    reader.readAsDataURL(file);
  });
}

async function saveCalibration() {
  if (!measuredPalette.value) return;

  loading.value = true;
  statusMessage.value = "Saving calibration...";
  statusType.value = "info";

  try {
    const response = await fetch(`${API_BASE}/api/settings/palette`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(withoutMissing(measuredPalette.value)),
    });

    if (response.ok) {
      statusMessage.value = "Calibration saved successfully";
      statusType.value = "success";

      // Update store palette (already updated via watcher, but ensure it's set)
      Object.assign(settingsStore.palette, withoutMissing(measuredPalette.value));

      // Clear original palette since we're saving the new one
      originalPalette = null;

      setTimeout(() => {
        calibrationStep.value = 0;
        statusMessage.value = "";
        measuredPalette.value = null;
      }, 1500);
    } else {
      throw new Error("Failed to save calibration");
    }
  } catch (error) {
    statusMessage.value = `Error: ${error.message}`;
    statusType.value = "error";
  } finally {
    loading.value = false;
  }
}

async function resetPalette() {
  showResetDialog.value = true;
}

async function confirmResetPalette() {
  showResetDialog.value = false;
  loading.value = true;
  try {
    const response = await fetch(`${API_BASE}/api/settings/palette`, {
      method: "DELETE",
    });

    if (response.ok) {
      await settingsStore.loadPalette();
      statusMessage.value = "Palette reset to defaults";
      statusType.value = "success";
      setTimeout(() => (statusMessage.value = ""), 2000);
    } else {
      throw new Error("Failed to reset palette");
    }
  } catch (error) {
    statusMessage.value = `Error: ${error.message}`;
    statusType.value = "error";
  } finally {
    loading.value = false;
  }
}

async function savePalette() {
  loading.value = true;
  Object.assign(settingsStore.palette, withoutMissing(settingsStore.palette));
  statusMessage.value = "Saving palette...";
  statusType.value = "info";

  try {
    const response = await fetch(`${API_BASE}/api/settings/palette`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(settingsStore.palette),
    });

    if (response.ok) {
      statusMessage.value = "Palette saved successfully";
      statusType.value = "success";
      setTimeout(() => (statusMessage.value = ""), 2000);
    } else {
      throw new Error("Failed to save palette");
    }
  } catch (error) {
    statusMessage.value = `Error: ${error.message}`;
    statusType.value = "error";
  } finally {
    loading.value = false;
  }
}
</script>

<template>
  <div>
    <v-dialog v-model="showResetDialog" max-width="400">
      <v-card>
        <v-card-title>Reset palette?</v-card-title>
        <v-card-text> Reset color palette to default values? </v-card-text>
        <v-card-actions>
          <v-spacer />
          <v-btn variant="text" @click="showResetDialog = false"> Cancel </v-btn>
          <v-btn color="error" @click="confirmResetPalette"> Reset </v-btn>
        </v-card-actions>
      </v-card>
    </v-dialog>

    <v-alert type="info" variant="tonal" class="mb-4">
      Calibrate the color palette for your own panel, since they differ from batch to batch. This
      improves color accuracy during image processing.
    </v-alert>

    <!-- Current Palette Display -->
    <div v-if="calibrationStep === 0">
      <h3 class="text-subtitle-1 mb-4">Current palette</h3>

      <v-row>
        <v-col v-for="name in colorNames" :key="name" cols="6" md="4" lg="2">
          <v-card variant="outlined">
            <div
              class="color-swatch"
              :style="{
                backgroundColor: `rgb(${settingsStore.palette[name]?.r || 0}, ${settingsStore.palette[name]?.g || 0}, ${settingsStore.palette[name]?.b || 0})`,
              }"
            />
            <v-card-text class="pa-2">
              <div class="text-subtitle-2 text-capitalize mb-2">
                {{ name }}
              </div>
              <v-text-field
                v-model.number="settingsStore.palette[name].r"
                label="R"
                type="number"
                density="compact"
                variant="outlined"
                :min="0"
                :max="255"
                class="mb-1"
              />
              <v-text-field
                v-model.number="settingsStore.palette[name].g"
                label="G"
                type="number"
                density="compact"
                variant="outlined"
                :min="0"
                :max="255"
                class="mb-1"
              />
              <v-text-field
                v-model.number="settingsStore.palette[name].b"
                label="B"
                type="number"
                density="compact"
                variant="outlined"
                :min="0"
                :max="255"
              />
            </v-card-text>
          </v-card>
        </v-col>
      </v-row>

      <v-alert v-if="statusMessage" :type="statusType" variant="tonal" class="mt-4">
        {{ statusMessage }}
      </v-alert>

      <div class="d-flex mt-4" style="gap: 8px">
        <v-btn color="primary" :loading="loading" @click="startCalibration">
          <v-icon icon="mdi-camera" start />
          Start calibration
        </v-btn>
        <v-btn variant="outlined" :loading="loading" @click="savePalette">
          <v-icon icon="mdi-content-save" start />
          Save palette
        </v-btn>
        <v-btn variant="text" color="error" :loading="loading" @click="resetPalette">
          Reset to defaults
        </v-btn>
      </div>
    </div>

    <!-- Calibration Flow -->
    <v-card v-else variant="outlined" class="mt-4">
      <v-card-text>
        <!-- Step 1: Display Pattern -->
        <div v-if="calibrationStep === 1">
          <h3 class="text-h6 mb-4">Step 1: Display calibration image</h3>
          <p class="mb-4">
            Click the button below to display the calibration pattern on your frame. The pattern
            shows 6 color boxes.
            <template v-if="colorNames.length < 6">
              Two of them are black, because your panel has no blue and green.
            </template>
          </p>

          <v-alert v-if="statusMessage" :type="statusType" variant="tonal" class="mb-4">
            {{ statusMessage }}
          </v-alert>

          <div class="d-flex" style="gap: 8px">
            <v-btn color="primary" :loading="loading" @click="displayCalibrationPattern">
              Display calibration pattern
            </v-btn>
            <v-btn variant="outlined" @click="skipToPhotoStep"> Skip (already displayed) </v-btn>
            <v-btn variant="text" @click="cancelCalibration"> Cancel </v-btn>
          </div>
        </div>

        <!-- Step 2: Take Photo -->
        <div v-if="calibrationStep === 2">
          <h3 class="text-h6 mb-4">Step 2: Take photo</h3>
          <p class="mb-4">Take a photo of your display showing the calibration pattern.</p>

          <v-alert type="warning" variant="tonal" class="mb-4">
            <strong>Important:</strong>
            <ul class="mt-2">
              <li>Use natural daylight (5500K) or a daylight-balanced light source</li>
              <li>Avoid shadows, reflections, and glare on the display</li>
              <li>Capture the entire display with all 6 color boxes visible</li>
              <li>Hold the camera parallel to the display (avoid angles)</li>
            </ul>
          </v-alert>

          <v-card variant="outlined" class="mb-4 pa-3">
            <p class="text-subtitle-2 mb-2">Example photo:</p>
            <img
              :src="'/measurement_sample.jpg'"
              alt="Sample calibration photo"
              class="sample-image"
            />
            <p class="text-caption text-grey mt-2">
              Photo should be cropped to show only the display area with all 6 color boxes clearly
              visible.
            </p>
          </v-card>

          <div class="d-flex" style="gap: 8px">
            <v-btn color="primary" @click="proceedToUpload"> Continue to upload </v-btn>
            <v-btn variant="text" @click="cancelCalibration"> Cancel </v-btn>
          </div>
        </div>

        <!-- Step 3: Upload Photo -->
        <div v-if="calibrationStep === 3">
          <h3 class="text-h6 mb-4">Step 3: Crop & upload photo</h3>
          <p class="mb-4">
            Crop the photo to show only the display area (remove bezels and surroundings), then
            upload it.
          </p>

          <v-alert v-if="statusMessage" :type="statusType" variant="tonal" class="mb-4">
            <div style="white-space: pre-line">{{ statusMessage }}</div>
          </v-alert>

          <v-file-input
            accept="image/*"
            label="Select calibration photo"
            variant="outlined"
            prepend-icon="mdi-camera"
            :loading="loading"
            @change="onPhotoSelected"
          />

          <canvas
            v-show="hasUploadedPhoto"
            ref="calibrationCanvas"
            class="calibration-canvas mt-4"
          />

          <div class="d-flex mt-4" style="gap: 8px">
            <v-btn variant="text" @click="cancelCalibration"> Cancel </v-btn>
          </div>
        </div>

        <!-- Step 4: Review & Save -->
        <div v-if="calibrationStep === 4">
          <h3 class="text-h6 mb-4">Step 4: Review & save</h3>
          <p class="mb-4">
            Review the extracted colors below. You can manually adjust values if needed.
          </p>

          <v-alert v-if="statusMessage" :type="statusType" variant="tonal" class="mb-4">
            {{ statusMessage }}
          </v-alert>

          <v-row v-if="measuredPalette">
            <v-col v-for="name in colorNames" :key="name" cols="6" md="4" lg="2">
              <v-card variant="outlined">
                <div
                  class="color-swatch"
                  :style="{
                    backgroundColor: `rgb(${measuredPalette[name].r}, ${measuredPalette[name].g}, ${measuredPalette[name].b})`,
                  }"
                />
                <v-card-text class="pa-2">
                  <div class="text-subtitle-2 text-capitalize mb-2">
                    {{ name }}
                  </div>
                  <v-text-field
                    v-model.number="measuredPalette[name].r"
                    label="R"
                    type="number"
                    density="compact"
                    variant="outlined"
                    :min="0"
                    :max="255"
                    class="mb-1"
                  />
                  <v-text-field
                    v-model.number="measuredPalette[name].g"
                    label="G"
                    type="number"
                    density="compact"
                    variant="outlined"
                    :min="0"
                    :max="255"
                    class="mb-1"
                  />
                  <v-text-field
                    v-model.number="measuredPalette[name].b"
                    label="B"
                    type="number"
                    density="compact"
                    variant="outlined"
                    :min="0"
                    :max="255"
                  />
                </v-card-text>
              </v-card>
            </v-col>
          </v-row>

          <div class="d-flex mt-4" style="gap: 8px">
            <v-btn color="primary" :loading="loading" @click="saveCalibration">
              Save calibration
            </v-btn>
            <v-btn variant="text" @click="cancelCalibration"> Cancel </v-btn>
          </div>
        </div>
      </v-card-text>
    </v-card>
  </div>
</template>

<style scoped>
.color-swatch {
  height: 60px;
  border-bottom: 1px solid rgba(0, 0, 0, 0.12);
}

.calibration-canvas {
  max-width: 100%;
  border: 1px solid #ddd;
  border-radius: 4px;
}

.sample-image {
  max-width: 100%;
  max-height: 300px;
  border: 1px solid #ddd;
  border-radius: 4px;
}
</style>
