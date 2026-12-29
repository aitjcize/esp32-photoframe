// The panel color models the firmware reports (system-info display_type):
// "spectra6" (6 inks), "bwry" (black, white, red and yellow), and the grayscale
// "gc16", "gc4" and "bw" (16, 4 and 2 levels). Mirrors main/display_type.c.

const GRAY_LEVELS = { gc16: 16, gc4: 4, bw: 2 };

// How many gray levels a grayscale panel shows, or 0 for a color one
export function grayLevelsOf(displayType) {
  return GRAY_LEVELS[displayType] ?? 0;
}

export function isGrayDisplayType(displayType) {
  return grayLevelsOf(displayType) > 0;
}

const INKS = ["black", "white", "yellow", "red", "blue", "green"];

// The inks of a color panel
export function inksOf(displayType) {
  return displayType === "bwry" ? INKS.slice(0, 4) : INKS;
}

// The palette with each ink the panel lacks made equal to black, as the frame
// keeps it (main/color_palette.c): the converter then never picks it
export function withoutMissingInks(palette, displayType) {
  const inks = inksOf(displayType);
  return Object.fromEntries(
    Object.entries(palette).map(([name, color]) => [
      name,
      INKS.includes(name) && !inks.includes(name) ? { ...palette.black } : color,
    ])
  );
}
