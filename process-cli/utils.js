/**
 * CLI utility functions for image processing
 * Handles file loading, HEIC conversion, and EXIF orientation
 */

import fs from "fs";
import { loadImage, createCanvas } from "canvas";
import ExifReader from "exifreader";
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
 * @param {number} [grayLevels] - Gray levels it shows: 16 (GC16), 4 ("gc4") or
 *   2 ("bw")
 * @returns {Object} { theoretical, perceived } palette pair
 */
export function buildPalette(devicePalette, grayscale, grayLevels = 16) {
  if (grayscale) {
    // Grayscale (GC16, a 4-gray or a black and white panel): dither against
    // the gray ramp of its levels. A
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
    if (grayLevels === 4) return GRAYSCALE4;
    if (grayLevels === 16) return GRAYSCALE16;
    return makeGrayscale({ levels: grayLevels });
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
 * A JPEG with its EXIF (APP1 "Exif") segments removed, so the decoder can't
 * apply the orientation itself; any other buffer is returned as is.
 *
 * node-canvas's loadImage() applies a JPEG's EXIF orientation only for some
 * metadata layouts (it gives up when, say, an APP2 ICC profile comes first)
 * and never for PNG's eXIf or WebP. Decoding without the tag and applying
 * the orientation read with ExifReader keeps it applied exactly once.
 * (epaper-image-convert's withoutJpegExif, until a release has it.)
 *
 * @param {Buffer} buffer - The encoded image
 * @returns {Buffer}
 */
export function withoutJpegExif(buffer) {
  if (buffer.length < 4 || buffer[0] !== 0xff || buffer[1] !== 0xd8) {
    return buffer;
  }
  const kept = [buffer.subarray(0, 2)];
  let pos = 2;
  while (pos + 4 <= buffer.length && buffer[pos] === 0xff) {
    const marker = buffer[pos + 1];
    // Start of scan: the entropy-coded data follows; keep the rest as is
    if (marker === 0xda) break;
    const length = (buffer[pos + 2] << 8) | buffer[pos + 3];
    const end = pos + 2 + length;
    if (length < 2 || end > buffer.length) break;
    const isExif =
      marker === 0xe1 &&
      length >= 8 &&
      buffer.toString("latin1", pos + 4, pos + 8) === "Exif";
    if (!isExif) kept.push(buffer.subarray(pos, end));
    pos = end;
  }
  kept.push(buffer.subarray(pos));
  return Buffer.concat(kept);
}

/**
 * The encoded bytes to decode: a HEIC/HEIF file converted to JPEG, any
 * other file as stored
 * @param {string} imagePath - Path to image file
 * @returns {Promise<Buffer>}
 */
async function readImageBytes(imagePath) {
  const ext = imagePath.toLowerCase();
  const inputBuffer = fs.readFileSync(imagePath);
  if (ext.endsWith(".heic") || ext.endsWith(".heif")) {
    // libheif applies the HEIF's own rotation while converting, and the JPEG
    // it writes carries no EXIF to apply again
    return Buffer.from(
      await heicConvert({
        buffer: inputBuffer,
        format: "JPEG",
        quality: 1,
      }),
    );
  }
  return inputBuffer;
}

/**
 * Get the EXIF orientation of an encoded image (JPEG, PNG eXIf, WebP, ...)
 * @param {Buffer} buffer - The encoded image
 * @returns {number} EXIF orientation value (1-8)
 */
function getExifOrientation(buffer) {
  try {
    // From the EXIF block itself: ExifReader's flattened tags hold XMP's
    // tiff:Orientation, as a string, when the file carries both
    const tags = ExifReader.load(buffer, { expanded: true });
    const orientation = Number(
      tags.exif?.Orientation?.value ?? tags.xmp?.Orientation?.value,
    );
    return Number.isInteger(orientation) && orientation >= 1 && orientation <= 8
      ? orientation
      : 1;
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

  // Load image (with HEIC conversion if needed). The decoder gets no EXIF to
  // orient by: the orientation is applied below, once, for every format.
  const bytes = await readImageBytes(imagePath);
  const img = await loadImage(withoutJpegExif(bytes));
  let canvas = createCanvas(img.width, img.height);
  const ctx = canvas.getContext("2d");
  ctx.drawImage(img, 0, 0);

  // Apply EXIF orientation
  const exifOrientation = getExifOrientation(bytes);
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
