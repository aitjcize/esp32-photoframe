<script setup>
import { computed, ref, watch } from "vue";
import { useAppStore } from "../stores";

const appStore = useAppStore();

const newAlbumDialog = ref(false);
const newAlbumName = ref("");
const deleteAlbumDialog = ref(false);
const albumToDelete = ref(null);
const displayLoading = ref(false);
const displayDialog = ref(false);
const imageToDisplay = ref(null);

// Choosing several images of the album
const selecting = ref(false);
const selected = ref([]);
const selectedNames = computed(() =>
  appStore.currentAlbumImages.map((i) => i.filename).filter((name) => selected.value.includes(name))
);
const allSelected = computed(
  () =>
    selectedNames.value.length > 0 &&
    selectedNames.value.length === appStore.currentAlbumImages.length
);
function toggle(image) {
  selected.value = selected.value.includes(image.filename)
    ? selected.value.filter((name) => name !== image.filename)
    : [...selected.value, image.filename];
}
function toggleAll() {
  selected.value = allSelected.value ? [] : appStore.currentAlbumImages.map((i) => i.filename);
}
function stopSelecting() {
  selecting.value = false;
  selected.value = [];
}
watch(() => appStore.selectedAlbum, stopSelecting);

// What the delete and move dialogs are about: one image, or those selected
const deleteImageDialog = ref(false);
const moveImageDialog = ref(false);
const names = ref([]);
// Their album, kept for another try after the album shown was read again
const itsAlbum = ref("");
const onlyImage = computed(() =>
  names.value.length === 1
    ? appStore.currentAlbumImages.find((i) => i.filename === names.value[0])
    : undefined
);
const working = ref(false);
const progress = ref(0);
const moveTarget = ref(null);
const moveTargets = computed(() =>
  appStore.sortedAlbums.filter((album) => album.name !== itsAlbum.value)
);

// The store says whether an action worked; the dialogs used to close as if it had, whatever the frame
// answered (a name with a slash, an album that exists, a card that is busy).
const galleryMessage = ref("");
const galleryMessageOpen = ref(false);
function tellFailure(text) {
  galleryMessage.value = text;
  galleryMessageOpen.value = true;
}

async function createAlbum() {
  if (newAlbumName.value.trim()) {
    if (!(await appStore.createAlbum(newAlbumName.value))) {
      // the dialog stays open: the name can be corrected
      tellFailure("Could not create the album - the name must be new and must not contain a slash");
      return;
    }
    newAlbumName.value = "";
    newAlbumDialog.value = false;
  }
}

function confirmDeleteAlbum(album) {
  albumToDelete.value = album;
  deleteAlbumDialog.value = true;
}

async function deleteAlbum() {
  if (albumToDelete.value) {
    if (!(await appStore.deleteAlbum(albumToDelete.value.name))) {
      tellFailure("Could not delete the album");
    }
    albumToDelete.value = null;
    deleteAlbumDialog.value = false;
  }
}

function confirmDisplayImage(image) {
  imageToDisplay.value = image;
  displayDialog.value = true;
}

async function displayImage() {
  if (imageToDisplay.value) {
    displayDialog.value = false;
    displayLoading.value = true;
    if (!(await appStore.displayImage(imageToDisplay.value.album, imageToDisplay.value.filename))) {
      tellFailure("Could not show the image on the display");
    }
    displayLoading.value = false;
    imageToDisplay.value = null;
  }
}

const albumOf = (filename) =>
  appStore.currentAlbumImages.find((i) => i.filename === filename)?.album ?? appStore.selectedAlbum;

function confirmDeleteImages(filenames) {
  itsAlbum.value = albumOf(filenames[0]);
  names.value = [...filenames];
  deleteImageDialog.value = true;
}

function confirmMoveImages(filenames) {
  itsAlbum.value = albumOf(filenames[0]);
  names.value = [...filenames];
  moveTarget.value = null;
  moveImageDialog.value = true;
}

// Whether all were changed. What the frame refused stays selected.
async function changeImages(verb, change) {
  const all = names.value;
  working.value = true;
  progress.value = 0;
  const { done, message } = await change(itsAlbum.value, all, (i) => (progress.value = i));
  working.value = false;
  names.value = all.filter((name) => !done.includes(name));
  selected.value = selected.value.filter((name) => !done.includes(name));
  if (!names.value.length) {
    if (selecting.value) stopSelecting();
    return true;
  }
  tellFailure(
    all.length === 1
      ? `Could not ${verb} the image: ${message}`
      : `Could not ${verb} ${names.value.length} of ${all.length} images: ${message}`
  );
  return false;
}

async function deleteImages() {
  if (working.value) return;
  await changeImages("delete", appStore.deleteImages);
  deleteImageDialog.value = false;
}

async function moveImages() {
  if (!moveTarget.value || working.value) return;
  const moved = await changeImages("move", (album, filenames, onProgress) =>
    appStore.moveImages(album, filenames, moveTarget.value, onProgress)
  );
  // Or the dialog stays open: another album can be picked
  if (moved) moveImageDialog.value = false;
}

function getThumbnailUrl(image) {
  return `/api/image?filepath=${encodeURIComponent(image.album + "/" + image.thumbnail)}`;
}
</script>

<template>
  <v-card>
    <v-card-title class="d-flex align-center">
      <v-icon icon="mdi-image-multiple" class="mr-2" />
      Albums & Gallery
    </v-card-title>

    <v-card-text>
      <!-- Album List -->
      <div class="d-flex align-center mb-2">
        <span class="text-body-2 text-grey">
          ✓ = Enabled for auto-rotation • Click album name to view images
        </span>
        <v-spacer />
        <v-btn color="primary" size="small" @click="newAlbumDialog = true">
          <v-icon icon="mdi-plus" start />
          New Album
        </v-btn>
      </div>

      <div class="d-flex align-center flex-wrap gap-2 mb-4">
        <div
          v-for="album in appStore.sortedAlbums"
          :key="album.name"
          class="album-chip d-flex align-center"
          :class="{ 'album-chip--selected': appStore.selectedAlbum === album.name }"
        >
          <v-checkbox-btn
            :model-value="album.enabled"
            color="primary"
            hide-details
            density="compact"
            @click.stop
            @update:model-value="appStore.toggleAlbumEnabled(album.name, $event)"
          />
          <span class="album-name" @click="appStore.selectAlbum(album.name)">
            {{ album.name }}
          </span>
          <v-btn
            v-if="album.name !== 'Default'"
            icon
            size="x-small"
            variant="text"
            @click.stop="confirmDeleteAlbum(album)"
          >
            <v-icon size="small"> mdi-close </v-icon>
          </v-btn>
        </div>
      </div>

      <v-divider class="my-4" />

      <!-- Image Gallery -->
      <div class="d-flex align-center mb-4">
        <h3 class="text-h6">
          {{ appStore.selectedAlbum }}
        </h3>
        <v-spacer />
        <v-progress-circular v-if="displayLoading" indeterminate size="24" class="mr-2" />
        <span v-if="displayLoading" class="text-body-2 text-grey"> Updating display... </span>
        <v-btn
          v-if="!selecting && appStore.currentAlbumImages.length > 0"
          variant="outlined"
          size="small"
          class="ml-2"
          @click="selecting = true"
        >
          Select
        </v-btn>
      </div>

      <!-- What to do with the images selected -->
      <v-sheet
        v-if="selecting"
        class="selection-bar d-flex align-center flex-wrap ga-2 mb-4 py-2"
        role="toolbar"
        aria-label="Selected images"
      >
        <span class="text-body-2 mr-2">{{ selectedNames.length }} selected</span>
        <v-btn variant="text" size="small" @click="toggleAll">
          {{ allSelected ? "Select none" : "Select all" }}
        </v-btn>
        <v-spacer />
        <v-btn
          v-if="appStore.albums.length > 1"
          variant="outlined"
          size="small"
          prepend-icon="mdi-folder-move-outline"
          :disabled="!selectedNames.length"
          @click="confirmMoveImages(selectedNames)"
        >
          Move to album
        </v-btn>
        <v-btn
          color="error"
          variant="outlined"
          size="small"
          prepend-icon="mdi-delete"
          :disabled="!selectedNames.length"
          @click="confirmDeleteImages(selectedNames)"
        >
          Delete
        </v-btn>
        <v-btn variant="text" size="small" @click="stopSelecting"> Cancel </v-btn>
      </v-sheet>

      <div v-if="appStore.loading.images" class="d-flex justify-center align-center py-12">
        <v-progress-circular indeterminate color="primary" />
      </div>

      <template v-else>
        <v-row v-if="appStore.currentAlbumImages.length > 0">
          <v-col
            v-for="image in appStore.currentAlbumImages"
            :key="image.filename"
            cols="6"
            sm="4"
            md="3"
            lg="2"
          >
            <v-card
              variant="outlined"
              class="image-card"
              :class="{ 'image-card--selected': selecting && selected.includes(image.filename) }"
            >
              <v-img
                v-if="image.thumbnail"
                :src="getThumbnailUrl(image)"
                :alt="image.filename"
                aspect-ratio="1"
                contain
                class="cursor-pointer bg-grey-lighten-3"
                @click="selecting ? toggle(image) : confirmDisplayImage(image)"
              >
                <template #placeholder>
                  <div class="d-flex align-center justify-center fill-height">
                    <v-progress-circular indeterminate color="grey-lighten-4" />
                  </div>
                </template>
              </v-img>
              <div
                v-else
                class="d-flex flex-column align-center justify-center cursor-pointer bg-grey-lighten-3 pa-2"
                style="aspect-ratio: 1"
                @click="selecting ? toggle(image) : confirmDisplayImage(image)"
              >
                <v-icon icon="mdi-image-outline" size="32" color="grey" />
                <span class="text-caption text-grey text-truncate" style="max-width: 100%">{{
                  image.filename
                }}</span>
              </div>
              <v-checkbox-btn
                v-if="selecting"
                :model-value="selected.includes(image.filename)"
                class="select-box"
                color="primary"
                :aria-label="`Select ${image.filename}`"
                @update:model-value="toggle(image)"
              />
              <div v-if="!selecting" class="delete-hotspot">
                <v-btn
                  icon="mdi-delete"
                  size="x-small"
                  color="error"
                  class="delete-overlay"
                  title="Delete image"
                  aria-label="Delete image"
                  @click.stop="confirmDeleteImages([image.filename])"
                />
              </div>
              <div v-if="!selecting && appStore.albums.length > 1" class="move-hotspot">
                <v-btn
                  icon="mdi-folder-move-outline"
                  size="x-small"
                  color="primary"
                  class="delete-overlay"
                  title="Move to album"
                  aria-label="Move to album"
                  @click.stop="confirmMoveImages([image.filename])"
                />
              </div>
            </v-card>
          </v-col>
        </v-row>

        <v-alert v-else type="info" variant="tonal" class="mt-4">
          No images in this album. Upload images to get started.
        </v-alert>
      </template>
    </v-card-text>
  </v-card>

  <!-- New Album Dialog -->
  <v-dialog v-model="newAlbumDialog" max-width="400">
    <v-card>
      <v-card-title>Create New Album</v-card-title>
      <v-card-text>
        <v-text-field
          v-model="newAlbumName"
          label="Album Name"
          autofocus
          @keyup.enter="createAlbum"
        />
      </v-card-text>
      <v-card-actions>
        <v-spacer />
        <v-btn variant="text" @click="newAlbumDialog = false"> Cancel </v-btn>
        <v-btn color="primary" :disabled="!newAlbumName.trim()" @click="createAlbum">
          Create
        </v-btn>
      </v-card-actions>
    </v-card>
  </v-dialog>

  <!-- Delete Album Dialog -->
  <v-dialog v-model="deleteAlbumDialog" max-width="400">
    <v-card>
      <v-card-title>Delete Album?</v-card-title>
      <v-card-text>
        Are you sure you want to delete "{{ albumToDelete?.name }}"? This will also delete all
        images in the album.
      </v-card-text>
      <v-card-actions>
        <v-spacer />
        <v-btn variant="text" @click="deleteAlbumDialog = false"> Cancel </v-btn>
        <v-btn color="error" @click="deleteAlbum"> Delete </v-btn>
      </v-card-actions>
    </v-card>
  </v-dialog>

  <!-- Display Image Dialog -->
  <v-dialog v-model="displayDialog" max-width="400">
    <v-card>
      <v-card-title>
        <v-icon icon="mdi-monitor" class="mr-2" />
        Display Image?
      </v-card-title>
      <v-card-text>
        <div class="mb-3">Show this image on the e-paper display?</div>
        <div class="d-flex justify-center">
          <img
            v-if="imageToDisplay && imageToDisplay.thumbnail"
            :src="getThumbnailUrl(imageToDisplay)"
            alt=""
            class="confirm-thumb"
          />
        </div>
      </v-card-text>
      <v-card-actions>
        <v-spacer />
        <v-btn variant="text" @click="displayDialog = false"> Cancel </v-btn>
        <v-btn color="primary" @click="displayImage"> Display </v-btn>
      </v-card-actions>
    </v-card>
  </v-dialog>

  <!-- Delete Image Dialog -->
  <v-dialog v-model="deleteImageDialog" max-width="400" :persistent="working">
    <v-card>
      <v-card-title>
        <v-icon icon="mdi-delete" color="error" class="mr-2" />
        {{ names.length > 1 ? `Delete ${names.length} images?` : "Delete Image?" }}
      </v-card-title>
      <v-card-text>
        <div class="mb-3">
          Are you sure you want to delete {{ names.length > 1 ? "these images" : "this image" }}?
        </div>
        <div class="d-flex justify-center">
          <img
            v-if="onlyImage?.thumbnail"
            :src="getThumbnailUrl(onlyImage)"
            alt=""
            class="confirm-thumb"
          />
        </div>
      </v-card-text>
      <v-card-actions>
        <span v-if="working && names.length > 1" class="text-caption ml-2">
          {{ progress + 1 }} of {{ names.length }}
        </span>
        <v-spacer />
        <v-btn variant="text" :disabled="working" @click="deleteImageDialog = false">
          Cancel
        </v-btn>
        <v-btn color="error" :loading="working" @click="deleteImages"> Delete </v-btn>
      </v-card-actions>
    </v-card>
  </v-dialog>

  <!-- Move Image Dialog -->
  <v-dialog v-model="moveImageDialog" max-width="400" :persistent="working">
    <v-card>
      <v-card-title>
        <v-icon icon="mdi-folder-move-outline" class="mr-2" />
        {{ names.length > 1 ? `Move ${names.length} images to album` : "Move to Album" }}
      </v-card-title>
      <v-card-text>
        <v-radio-group v-model="moveTarget" hide-details>
          <v-radio
            v-for="album in moveTargets"
            :key="album.name"
            :label="album.name"
            :value="album.name"
          />
        </v-radio-group>
      </v-card-text>
      <v-card-actions>
        <span v-if="working && names.length > 1" class="text-caption ml-2">
          {{ progress + 1 }} of {{ names.length }}
        </span>
        <v-spacer />
        <v-btn variant="text" :disabled="working" @click="moveImageDialog = false"> Cancel </v-btn>
        <v-btn color="primary" :disabled="!moveTarget" :loading="working" @click="moveImages">
          Move
        </v-btn>
      </v-card-actions>
    </v-card>
  </v-dialog>

  <v-snackbar v-model="galleryMessageOpen" color="error" :timeout="6000">
    {{ galleryMessage }}
  </v-snackbar>
</template>

<style scoped>
.album-chip {
  border: 1px solid rgba(0, 0, 0, 0.12);
  border-radius: 20px;
  padding: 4px 4px 4px 4px;
  background: white;
  cursor: pointer;
  margin-right: 8px;
  margin-bottom: 8px;
}
.album-chip--selected {
  border-color: rgb(var(--v-theme-primary));
  background: rgb(var(--v-theme-primary) / 0.08);
}
.album-name {
  cursor: pointer;
  user-select: none;
  padding: 0 4px;
}
.image-card {
  transition:
    transform 0.2s,
    box-shadow 0.2s;
}
.image-card:hover {
  transform: translateY(-2px);
  box-shadow: 0 4px 12px rgba(0, 0, 0, 0.15);
}
.image-card--selected {
  outline: 3px solid rgb(var(--v-theme-primary));
  outline-offset: -1px;
}
/* Stays in sight while the page is scrolled for more images */
.selection-bar {
  position: sticky;
  top: var(--v-layout-top, 0);
  z-index: 3;
}
.select-box {
  position: absolute;
  top: 4px;
  left: 4px;
  z-index: 1;
  background: rgb(var(--v-theme-surface));
  border-radius: 50%;
}
.cursor-pointer {
  cursor: pointer;
}
.delete-hotspot {
  position: absolute;
  top: 0;
  right: 0;
  width: 48px;
  height: 48px;
  z-index: 1;
}
.move-hotspot {
  position: absolute;
  top: 0;
  left: 0;
  width: 48px;
  height: 48px;
  z-index: 1;
}
.delete-overlay {
  position: absolute;
  top: 4px;
  right: 4px;
  opacity: 0;
  transition: opacity 0.2s;
}
.move-hotspot .delete-overlay {
  right: auto;
  left: 4px;
}
/* Reveal the button as soon as the thumbnail itself is hovered or focused,
   not only its top-right corner (which nobody found). */
.image-card:hover .delete-overlay,
.image-card:focus-within .delete-overlay,
.delete-overlay:focus-visible {
  opacity: 1;
}
/* Touch screens have no hover: keep the button visible, with a larger target. */
@media (hover: none) {
  .image-card .delete-overlay {
    opacity: 0.92;
    width: 36px;
    height: 36px;
  }
}
.confirm-thumb {
  max-width: 100%;
  max-height: 60vh;
  display: block;
}
</style>

<style>
/* Their overflow: hidden would keep the bar from sticking to the window */
.v-window:has(.selection-bar),
.v-card:has(.selection-bar) {
  overflow: clip;
}
</style>
