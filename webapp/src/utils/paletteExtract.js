// Reading the panel's colours off a photo of the calibration pattern
// (PaletteCalibration.vue).
import { rgbToLab } from "@aitjcize/epaper-image-convert";

// LAB to RGB conversion (not exported from library)
export function labToRgb(L, a, b) {
  // LAB to XYZ
  let y = (L + 16) / 116;
  let x = a / 500 + y;
  let z = y - b / 200;

  const delta = 6 / 29;
  const f = (t) => (t > delta ? t * t * t : 3 * delta * delta * (t - 4 / 29));

  // D65 illuminant
  x = 0.95047 * f(x);
  y = 1.0 * f(y);
  z = 1.08883 * f(z);

  // XYZ to RGB
  let r = x * 3.2406 + y * -1.5372 + z * -0.4986;
  let g = x * -0.9689 + y * 1.8758 + z * 0.0415;
  let bOut = x * 0.0557 + y * -0.204 + z * 1.057;

  // Gamma correction
  const gamma = (c) => (c > 0.0031308 ? 1.055 * Math.pow(c, 1 / 2.4) - 0.055 : 12.92 * c);
  r = Math.round(Math.max(0, Math.min(255, gamma(r) * 255)));
  g = Math.round(Math.max(0, Math.min(255, gamma(g) * 255)));
  bOut = Math.round(Math.max(0, Math.min(255, gamma(bOut) * 255)));

  return [r, g, bOut];
}

// `inks` are those the panel has; blue and green are missing on some
export function validateExtractedColors(palette, inks = Object.keys(palette)) {
  const expectations = {
    black: { maxBrightness: 70, name: "Black" },
    white: { minBrightness: 150, name: "White" },
    yellow: { minR: 150, minG: 150, maxB: 100, name: "Yellow" },
    red: { minR: 100, maxG: 80, maxB: 80, name: "Red" },
    blue: { maxR: 100, maxG: 100, minB: 100, name: "Blue" },
    green: { maxR: 100, minG: 80, maxB: 100, name: "Green" },
  };

  const errors = [];
  const brightness = (color) => (color.r + color.g + color.b) / 3;

  if (brightness(palette.black) > expectations.black.maxBrightness) {
    errors.push(
      `Black is too bright (${Math.round(brightness(palette.black))}). Expected < ${expectations.black.maxBrightness}.`
    );
  }

  if (brightness(palette.white) < expectations.white.minBrightness) {
    errors.push(
      `White is too dark (${Math.round(brightness(palette.white))}). Expected > ${expectations.white.minBrightness}.`
    );
  }

  if (palette.yellow.r < expectations.yellow.minR || palette.yellow.g < expectations.yellow.minG) {
    errors.push(`Yellow doesn't have enough red/green. Check lighting.`);
  }

  if (palette.red.r < expectations.red.minR) {
    errors.push(`Red is not red enough. Check lighting conditions.`);
  }

  if (inks.includes("blue") && palette.blue.b < expectations.blue.minB) {
    errors.push(`Blue is not blue enough. Check lighting conditions.`);
  }

  if (inks.includes("green") && palette.green.g < expectations.green.minG) {
    errors.push(`Green is not green enough. Check lighting conditions.`);
  }

  if (errors.length > 0) {
    return {
      valid: false,
      message:
        "Color validation failed:\n• " +
        errors.join("\n• ") +
        "\n\nPlease retake the photo under proper lighting (5500K daylight, no shadows/glare).",
    };
  }

  return { valid: true };
}

export function extractColorBoxes(ctx, width, height) {
  const imageData = ctx.getImageData(0, 0, width, height);
  const data = imageData.data;

  // Detect orientation: portrait (height > width) or landscape
  const isPortrait = height > width;
  const cols = isPortrait ? 2 : 3;
  const rows = isPortrait ? 3 : 2;

  // Step 1: Divide image into 6 grid cells and run clustering on each cell
  const cellWidth = width / cols;
  const cellHeight = height / rows;
  const boxes = [];

  for (let row = 0; row < rows; row++) {
    for (let col = 0; col < cols; col++) {
      const cellX = col * cellWidth;
      const cellY = row * cellHeight;

      // Sample pixels from center 90% of the cell (small margin to avoid grid lines)
      const marginX = cellWidth * 0.05;
      const marginY = cellHeight * 0.05;
      const samples = [];
      const step = 2;

      for (let y = cellY + marginY; y < cellY + cellHeight - marginY; y += step) {
        for (let x = cellX + marginX; x < cellX + cellWidth - marginX; x += step) {
          const px = Math.floor(x);
          const py = Math.floor(y);
          if (px >= 0 && px < width && py >= 0 && py < height) {
            const idx = (py * width + px) * 4;
            samples.push({
              x: px,
              y: py,
              r: data[idx],
              g: data[idx + 1],
              b: data[idx + 2],
            });
          }
        }
      }

      // Cluster colors within this cell
      const clusters = clusterColors(samples);

      // Get the dominant cluster (largest by point count)
      clusters.sort((a, b) => b.points.length - a.points.length);
      const dominant = clusters[0];

      // Recalculate median from the dominant cluster's points
      const rValues = dominant.points.map((p) => p.r).sort((a, b) => a - b);
      const gValues = dominant.points.map((p) => p.g).sort((a, b) => a - b);
      const bValues = dominant.points.map((p) => p.b).sort((a, b) => a - b);
      const mid = Math.floor(dominant.points.length / 2);

      // Calculate bounding box from dominant cluster points
      const minX = Math.min(...dominant.points.map((p) => p.x));
      const maxX = Math.max(...dominant.points.map((p) => p.x));
      const minY = Math.min(...dominant.points.map((p) => p.y));
      const maxY = Math.max(...dominant.points.map((p) => p.y));

      boxes.push({
        gridRow: row,
        gridCol: col,
        medianColor: {
          r: rValues[mid],
          g: gValues[mid],
          b: bValues[mid],
        },
        boundingBox: { minX, maxX, minY, maxY },
      });
    }
  }

  // Draw detected regions
  ctx.strokeStyle = "lime";
  ctx.lineWidth = 3;
  boxes.forEach((box) => {
    const { minX, maxX, minY, maxY } = box.boundingBox;
    ctx.strokeRect(minX, minY, maxX - minX, maxY - minY);
  });

  // Map grid positions to color names based on orientation
  // Landscape layout (row-major):
  //   [0:Black] [1:White] [2:Yellow]
  //   [3:Red]   [4:Blue]  [5:Green]
  // Portrait layout (90° CW rotation):
  //   [3:Red]   [0:Black]
  //   [4:Blue]  [1:White]
  //   [5:Green] [2:Yellow]
  const colorNames = ["black", "white", "yellow", "red", "blue", "green"];
  const portraitIndexMap = [3, 0, 4, 1, 5, 2]; // Maps grid position to color index

  // Toggle LAB brightness scaling (set to false to use raw measured colors)
  const ENABLE_LAB_BRIGHTNESS_SCALING = false;

  const palette = {};

  if (ENABLE_LAB_BRIGHTNESS_SCALING) {
    // Get measured L* values for black and white
    const blackGridIdx = isPortrait ? portraitIndexMap.indexOf(0) : 0; // black is color index 0
    const whiteGridIdx = isPortrait ? portraitIndexMap.indexOf(1) : 1; // white is color index 1
    const blackBox = boxes[blackGridIdx];
    const whiteBox = boxes[whiteGridIdx];

    const [measuredBlackL] = rgbToLab(
      blackBox.medianColor.r,
      blackBox.medianColor.g,
      blackBox.medianColor.b
    );
    const [measuredWhiteL] = rgbToLab(
      whiteBox.medianColor.r,
      whiteBox.medianColor.g,
      whiteBox.medianColor.b
    );

    // Target L* values: black ~10, white ~90
    const targetBlackL = 0;
    const targetWhiteL = 100;

    // Calculate linear mapping from measured L* to target L*
    const measuredRange = measuredWhiteL - measuredBlackL;
    const targetRange = targetWhiteL - targetBlackL;

    boxes.forEach((box, gridIdx) => {
      const colorIdx = isPortrait ? portraitIndexMap[gridIdx] : gridIdx;
      const colorName = colorNames[colorIdx];

      // Convert to LAB
      const [l, a, b] = rgbToLab(box.medianColor.r, box.medianColor.g, box.medianColor.b);

      // Map L* from measured range to target range
      const normalizedL = (l - measuredBlackL) / measuredRange;
      const adjustedL = targetBlackL + normalizedL * targetRange;

      // Convert back to RGB
      const [r, g, bOut] = labToRgb(adjustedL, a, b);

      palette[colorName] = { r, g, b: bOut };
    });
  } else {
    // Use raw measured colors without adjustment
    boxes.forEach((box, gridIdx) => {
      const colorIdx = isPortrait ? portraitIndexMap[gridIdx] : gridIdx;
      const colorName = colorNames[colorIdx];
      palette[colorName] = { ...box.medianColor };
    });
  }

  return palette;
}

export function clusterColors(samples) {
  const groups = [];
  const threshold = 40;

  samples.forEach((sample) => {
    let closestGroup = null;
    let minDist = Infinity;

    for (const group of groups) {
      const dr = sample.r - group.centroid.r;
      const dg = sample.g - group.centroid.g;
      const db = sample.b - group.centroid.b;
      const dist = Math.sqrt(dr * dr + dg * dg + db * db);

      if (dist < minDist && dist < threshold) {
        minDist = dist;
        closestGroup = group;
      }
    }

    if (closestGroup) {
      closestGroup.points.push(sample);
      const n = closestGroup.points.length;
      closestGroup.centroid.r = (closestGroup.centroid.r * (n - 1) + sample.r) / n;
      closestGroup.centroid.g = (closestGroup.centroid.g * (n - 1) + sample.g) / n;
      closestGroup.centroid.b = (closestGroup.centroid.b * (n - 1) + sample.b) / n;
    } else {
      groups.push({
        centroid: { r: sample.r, g: sample.g, b: sample.b },
        points: [sample],
      });
    }
  });

  // Calculate median color for each group
  groups.forEach((group) => {
    const rValues = group.points.map((p) => p.r).sort((a, b) => a - b);
    const gValues = group.points.map((p) => p.g).sort((a, b) => a - b);
    const bValues = group.points.map((p) => p.b).sort((a, b) => a - b);

    const mid = Math.floor(group.points.length / 2);
    group.medianColor = {
      r: rValues[mid],
      g: gValues[mid],
      b: bValues[mid],
    };
  });

  return groups;
}
