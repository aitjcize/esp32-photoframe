// The panel color models the firmware reports (system-info display_type):
// "spectra6" (6 inks), and the grayscale "gc16", "gc4" and "bw" (16, 4 and 2
// levels). Mirrors main/display_type.c.

const GRAY_LEVELS = { gc16: 16, gc4: 4, bw: 2 };

// How many gray levels a grayscale panel shows, or 0 for a color one
export function grayLevelsOf(displayType) {
  return GRAY_LEVELS[displayType] ?? 0;
}

export function isGrayDisplayType(displayType) {
  return grayLevelsOf(displayType) > 0;
}
