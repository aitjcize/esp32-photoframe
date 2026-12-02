/**
 * CLI utility functions for image processing
 * Handles file loading, HEIC conversion, and EXIF orientation
 */

import fs from "fs";
import { loadImage, createCanvas } from "canvas";
import exifParser from "exif-parser";
import heicConvert from "heic-convert";
import {
  processImage,
  applyExifOrientation,
  rotateImage,
  makeGrayscale,
  SPECTRA6,
  GRAYSCALE16,
  GRAYSCALE4,
} from "@aitjcize/epaper-image-convert";

/**
 * Build the palette pair the library dithers with from what a device reports.
 *
 * `devicePalette` is the body of GET /api/settings/palette (live or from an
 * exported config file): the six perceived colours on a colour panel, or
 * { black_y, white_y, gamma } on a grayscale (GC16) panel.
 *
 * @param {Object|null} devicePalette - Device palette, or null for the defaults
 * @param {boolean} grayscale - Target is a grayscale panel
 * @param {number} [grayLevels] - Gray levels it shows: 16 (GC16) or 4 ("gc4")
 * @returns {Object} { theoretical, perceived } palette pair
 */
export function buildPalette(devicePalette, grayscale, grayLevels = 16) {
  if (grayscale) {
    // Grayscale (GC16, or a 4-gray panel): dither against the gray ramp. A
    // device that reports its measured luminance endpoints gets the ramp the
    // webapp preview uses; otherwise the library's default calibration.
    if (
      devicePalette &&
      typeof devicePalette.black_y === "number" &&
      typeof devicePalette.white_y === "number"
    ) {
      return makeGrayscale({
        levels: grayLevels,
        blackY: devicePalette.black_y,
        whiteY: devicePalette.white_y,
        gamma: devicePalette.gamma,
      });
    }
    return grayLevels === 4 ? GRAYSCALE4 : GRAYSCALE16;
  }
  if (devicePalette) {
    // Use SPECTRA6 theoretical with device-provided perceived palette
    return {
      theoretical: SPECTRA6.theoretical,
      perceived: devicePalette,
    };
  }
  // Use default SPECTRA6 palette
  return SPECTRA6;
}

/**
 * Load image with HEIC support
 * @param {string} imagePath - Path to image file
 * @returns {Promise<Image>} Loaded image
 */
async function loadImageWithHeicSupport(imagePath) {
  const ext = imagePath.toLowerCase();
  if (ext.endsWith(".heic") || ext.endsWith(".heif")) {
    const inputBuffer = fs.readFileSync(imagePath);
    const outputBuffer = await heicConvert({
      buffer: inputBuffer,
      format: "JPEG",
      quality: 1,
    });
    return await loadImage(outputBuffer);
  }
  return await loadImage(imagePath);
}

/**
 * Get EXIF orientation from image file
 * @param {string} imagePath - Path to image file
 * @returns {number} EXIF orientation value (1-8)
 */
function getExifOrientation(imagePath) {
  try {
    const buffer = fs.readFileSync(imagePath);
    const parser = exifParser.create(buffer);
    const result = parser.parse();
    return result.tags.Orientation || 1;
  } catch (error) {
    return 1;
  }
}

/**
 * Process image pipeline: load, apply EXIF, process, return canvas
 * @param {string} imagePath - Path to image file
 * @param {Object} processingParams - Processing parameters
 * @param {number} displayWidth - Display width in pixels
 * @param {number} displayHeight - Display height in pixels
 * @param {Object} devicePalette - Optional device-specific palette
 * @param {Object} options - Processing options:
 *   - verbose {boolean} - Enable verbose logging
 *   - skipDithering {boolean} - Skip dithering step
 *   - autoOrient {boolean} - Auto-rotate image to match target orientation
 *   - orientation {string} - Display orientation: "landscape" or "portrait"
 *   - scaleMode {string} - Scale mode: "cover" or "fit" (default: "cover")
 *   - backgroundColor {string} - Palette color name for fit mode background (default: "white")
 * @returns {Promise<Object>} { canvas, originalCanvas, thumbnail }
 */
export async function processImagePipeline(
  imagePath,
  processingParams,
  displayWidth,
  displayHeight,
  devicePalette = null,
  options = {},
) {
  const {
    verbose = false,
    skipDithering = false,
    autoOrient = false,
    orientation = "landscape",
    scaleMode = "cover",
    backgroundColor = "white",
    usePerceivedOutput = false,
    grayscale = false,
    grayLevels = 16,
  } = options;

  // Load image (with HEIC conversion if needed)
  const img = await loadImageWithHeicSupport(imagePath);
  let canvas = createCanvas(img.width, img.height);
  const ctx = canvas.getContext("2d");
  ctx.drawImage(img, 0, 0);

  // Apply EXIF orientation
  const exifOrientation = getExifOrientation(imagePath);
  if (exifOrientation > 1) {
    if (verbose) {
      console.log(`  Applying EXIF orientation: ${exifOrientation}`);
    }
    canvas = applyExifOrientation(canvas, exifOrientation, createCanvas);
    if (verbose) {
      console.log(`  After EXIF correction: ${canvas.width}x${canvas.height}`);
    }
  }

  // Auto-orient: rotate to match target orientation if they differ
  if (autoOrient) {
    const isSourcePortrait = canvas.height > canvas.width;
    const isTargetPortrait = displayHeight > displayWidth;
    if (isSourcePortrait !== isTargetPortrait) {
      canvas = rotateImage(canvas, 90, createCanvas);
      if (verbose) {
        console.log(
          `  Auto-oriented: rotated 90° to match ${isTargetPortrait ? "portrait" : "landscape"} target`,
        );
      }
    }
  }

  // Build palette object for the library
  // The library expects { theoretical, perceived } format
  // devicePalette from the device is the "perceived" palette
  const palette = buildPalette(devicePalette, grayscale, grayLevels);

  // Call shared processImage pipeline (handles rotation, resize, preprocessing, dithering)
  return processImage(canvas, {
    displayWidth,
    displayHeight,
    palette,
    params: processingParams,
    orientation,
    scaleMode,
    backgroundColor,
    verbose,
    createCanvas,
    skipDithering,
    usePerceivedOutput,
  });
}
