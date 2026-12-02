// The tone curve ToneCurve.vue draws: what the processing parameters do to a
// brightness, 0..1 in and out.

// Simple RGB to LAB L* conversion (approximate)
export function rgbToL(r, g, b) {
  // Convert to linear RGB
  const toLinear = (c) => {
    c = c / 255;
    return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4);
  };
  const lr = toLinear(r);
  const lg = toLinear(g);
  const lb = toLinear(b);

  // Convert to Y (luminance)
  const y = 0.2126 * lr + 0.7152 * lg + 0.0722 * lb;

  // Convert Y to L*
  const yn = 1.0; // Reference white Y
  const fy = y / yn > 0.008856 ? Math.pow(y / yn, 1 / 3) : ((903.3 * y) / yn + 16) / 116;
  return 116 * fy - 16;
}

// The panel's black and white as L*, the range dynamic-range compression maps
// into; null when the curve is not compressed
export function dynamicRange(params, palette) {
  if (!params.compressDynamicRange || !palette) return null;
  const black = palette.black || { r: 0, g: 0, b: 0 };
  const white = palette.white || { r: 255, g: 255, b: 255 };
  return {
    blackL: rgbToL(black.r, black.g, black.b),
    whiteL: rgbToL(white.r, white.g, white.b),
  };
}

// The curve at one input, clamped to 0..1; range from dynamicRange()
export function toneCurveAt(input, params, range = null) {
  let output;

  if (params.toneMode === "scurve") {
    const strength = params.strength;
    const midpoint = params.midpoint;
    const shadowBoost = params.shadowBoost;
    const highlightCompress = params.highlightCompress;

    if (strength === 0) {
      output = input;
    } else if (input <= midpoint) {
      const shadowVal = input / midpoint;
      output = Math.pow(shadowVal, 1.0 - strength * shadowBoost) * midpoint;
    } else {
      const highlightVal = (input - midpoint) / (1.0 - midpoint);
      output =
        midpoint + Math.pow(highlightVal, 1.0 + strength * highlightCompress) * (1.0 - midpoint);
    }
  } else {
    const contrast = params.contrast;
    output = ((input * 255.0 - 128.0) * contrast + 128.0) / 255.0;
  }

  output = Math.max(0, Math.min(1, output));

  // Apply dynamic range compression if enabled
  if (range) {
    // Map output from 0-1 to blackL-whiteL range (normalized to 0-1)
    output = (range.blackL + output * (range.whiteL - range.blackL)) / 100;
  }

  return Math.max(0, Math.min(1, output));
}
