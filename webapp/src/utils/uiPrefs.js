import { computed, ref, watch } from "vue";

// Per-browser UI preferences, persisted to localStorage so they survive reloads.

const WIDE_EDIT_KEY = "photoframe.wideEdit";

function loadBool(key) {
  try {
    return localStorage.getItem(key) === "true";
  } catch {
    return false;
  }
}

// Wide side-by-side editing layout: when on, the upload/preview card breaks out
// to ~80vw and the image-processing controls sit next to the preview.
export const wideEdit = ref(loadBool(WIDE_EDIT_KEY));

watch(wideEdit, (value) => {
  try {
    localStorage.setItem(WIDE_EDIT_KEY, value ? "true" : "false");
  } catch {
    // localStorage can be unavailable (private mode / disabled); ignore.
  }
});

// Below this window width the controls can't sit beside the preview, so the
// toggle is hidden and the layout is the normal one; the preference is kept.
export const WIDE_EDIT_MIN_WIDTH = 1366;

const wideQuery =
  typeof window !== "undefined" && window.matchMedia
    ? window.matchMedia(`(min-width: ${WIDE_EDIT_MIN_WIDTH}px)`)
    : null;

export const wideEditFits = ref(wideQuery ? wideQuery.matches : false);
wideQuery?.addEventListener?.("change", (event) => {
  wideEditFits.value = event.matches;
});

// Whether the wide layout is in effect: chosen, and the window has room
export const wideEditOn = computed(() => wideEdit.value && wideEditFits.value);
