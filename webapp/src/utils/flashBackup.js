// Reads a frame's whole flash into a file and writes it back, over Web Serial.
// The owner's own backup is the only copy: vendor firmware isn't ours to share.

// Loaded on demand, and never part of the web UI the firmware embeds
const ESPTOOL_URL = "https://unpkg.com/esptool-js@0.8.0/bundle.js";

const WRITE_CHUNK = 0x100000;
const READ_BLOCK = 0x20000;
// MD5 of READ_BLOCK bytes of 0xff
const BLANK_MD5 = "41d2e2c0c0edfccf76fa1c3e38bc1cf2";
const PARTITION_TABLE = 0x8000;
// The chips our frames use, to name the frame a file came from
const CHIPS = [
  { name: "ESP32", id: 0, bootloader: 0x1000 },
  { name: "ESP32-S3", id: 9, bootloader: 0 },
  { name: "ESP32-C5", id: 23, bootloader: 0x2000 },
  { name: "ESP32-C6", id: 13, bootloader: 0 },
  { name: "ESP32-C3", id: 5, bootloader: 0 },
];
const ROM_BAUD = 115200;
// The ESP32-C3 reads no further into a larger flash, such as PicPak's 32 MB
const C3_REACH = 0x1000000;
const CONNECT_ATTEMPTS = 15;

export function loadEsptool() {
  return import(/* @vite-ignore */ ESPTOOL_URL);
}

/** The Bloomin8 Gen 2's CH343 bridge corrupts long reads above 115200. */
export function baudFor({ usbVendorId, usbProductId } = {}) {
  return usbVendorId === 0x1a86 && usbProductId === 0x55d3 ? ROM_BAUD : 460800;
}

function encryptionOn(security) {
  // enabled by an odd number of set bits
  let bits = security.flashCryptCnt & 7;
  let count = 0;
  for (; bits; bits >>= 1) count += bits & 1;
  return count % 2 === 1;
}

/**
 * Connects and identifies the frame; throws if a raw copy couldn't restore it.
 * The error's `noAnswer` tells a frame that is off or asleep from the rest.
 */
export async function openFrame(port, esptool) {
  const transport = new esptool.Transport(port);
  const loader = new esptool.ESPLoader({
    transport,
    baudrate: baudFor(port.getInfo()),
    romBaudrate: ROM_BAUD,
  });
  let security = null;
  let answered = false;
  const detectChip = loader.detectChip.bind(loader);
  loader.detectChip = async (mode) => {
    await detectChip(mode, CONNECT_ATTEMPTS);
    answered = true;
    // The plain ESP32 doesn't report it; checkImage() still catches encryption
    security = await loader.getSecurityInfo().catch(() => null);
    if (security && (security.parsedFlags.SECURE_DOWNLOAD_ENABLE || encryptionOn(security))) {
      throw new Error("This frame's flash is locked or encrypted, so a backup can't restore it.");
    }
  };
  try {
    await loader.main();
    const size = loader.flashSizeBytes((await loader.detectFlashSize()) || "");
    if (!(size > 0)) throw new Error("Couldn't read the size of this frame's flash.");
    const chip = loader.chip.CHIP_NAME;
    const mac = (await loader.chip.readMac(loader)).replace(/[^0-9a-f]/gi, "").toLowerCase();
    return {
      loader,
      transport,
      chip,
      mac,
      size: chip === "ESP32-C3" ? Math.min(size, C3_REACH) : size,
    };
  } catch (error) {
    await transport.disconnect().catch(() => {});
    if (!answered) throw Object.assign(new Error(error?.message || error), { noAnswer: true });
    throw error;
  }
}

export async function closeFrame({ loader, transport }) {
  await loader.after("hard_reset").catch(() => {});
  await transport.disconnect().catch(() => {});
}

/** Whole minutes to go, or null while it's too early to tell. */
export function minutesLeft(progress, elapsedMs) {
  if (progress <= 0 || elapsedMs < 5000) return null;
  return Math.max(1, Math.round((elapsedMs * (1 - progress)) / progress / 60000));
}

export function backupName({ chip, mac }, date = new Date()) {
  return `frame-backup-${chip.toLowerCase()}-${mac}-${date.toISOString().slice(0, 10)}.bin`;
}

function isCopyOf(image, { bootloader, id }) {
  const chipId = image[bootloader + 12] | (image[bootloader + 13] << 8);
  const table = image[PARTITION_TABLE] === 0xaa && image[PARTITION_TABLE + 1] === 0x50;
  return image[bootloader] === 0xe9 && chipId === id && table;
}

/** Throws unless `image` is a full copy of this chip's flash. */
export function checkImage(image, { loader, size, chip }) {
  const { BOOTLOADER_FLASH_OFFSET: bootloader, IMAGE_CHIP_ID: id } = loader.chip;
  const matches = isCopyOf(image, { bootloader, id });
  const other = !matches && CHIPS.find((c) => c.id !== id && isCopyOf(image, c));
  if (other) {
    throw new Error(
      `The port you picked is an ${chip} frame, but this file is from an ${other.name} frame. ` +
        "Try again and pick the other frame's port."
    );
  }
  if (image.length !== size) {
    throw new Error(
      `The frame on this port has ${size} bytes of flash, but this file is ${image.length}. ` +
        "Check that you picked the right port. Firmware downloads can't be restored here."
    );
  }
  if (!matches) {
    throw new Error(`This isn't a working copy of an ${chip} frame's flash.`);
  }
}

/** A backup holds one frame's calibration and identity: refuse another's. */
export function checkOwner(fileName, { mac }) {
  const saved = /^frame-backup-.+-([0-9a-f]{12})-\d{4}-/.exec(fileName)?.[1];
  if (saved && saved !== mac) {
    throw new Error("This backup was made from a different frame. Use the one from this frame.");
  }
}

/** End of the last partition the image's own table lists, 0 if the table is cut short. */
function partitionsEnd(image) {
  const view = new DataView(image.buffer, image.byteOffset, image.length);
  let end = 0;
  for (let at = PARTITION_TABLE; at + 32 <= image.length; at += 32) {
    // The checksum entry closes a complete table
    if (view.getUint16(at) === 0xebeb) return end;
    if (view.getUint16(at) !== 0xaa50) break;
    end = Math.max(end, view.getUint32(at + 4, true) + view.getUint32(at + 8, true));
  }
  return 0;
}

/** Fills in the blank tail that a shorter esptool backup may leave out. */
export function completeImage(image, { size, loader }) {
  if (image.length >= size) return image;
  const end = partitionsEnd(image);
  // A board with a smaller flash says so in its bootloader's header
  const madeFor = 0x100000 << (image[loader.chip.BOOTLOADER_FLASH_OFFSET + 3] >> 4);
  if (end === 0 || image.length < end || madeFor !== size) return image;
  const full = new Uint8Array(size).fill(0xff);
  full.set(image);
  return full;
}

/**
 * The whole flash. Blocks the chip's checksum shows to be blank are filled in
 * without sending them; the others are checked against the chip's as they're read.
 * `onFound` gets the number of bytes to read, once that is known.
 */
export async function readBackup(frame, onProgress, onFound = () => {}) {
  const { loader, size } = frame;
  const image = new Uint8Array(size).fill(0xff);
  const used = [];
  for (let at = 0; at < size; at += READ_BLOCK) {
    if ((await loader.flashMd5sum(at, READ_BLOCK)) !== BLANK_MD5) used.push(at);
  }
  onFound(used.length * READ_BLOCK);
  for (const [i, at] of used.entries()) {
    const data = await loader.readFlash(at, READ_BLOCK, (_packet, done) =>
      onProgress((i + done / READ_BLOCK) / used.length)
    );
    image.set(data, at);
  }
  checkImage(image, frame);
  return image;
}

/** Writes a backup over the whole flash; the chip's checksum is checked after each chunk. */
export async function writeBackup(frame, backup, fileName, onProgress) {
  const image = completeImage(backup, frame);
  checkImage(image, frame);
  checkOwner(fileName, frame);
  const fileArray = [];
  // Blank chunks compress to nothing, so only the others count as progress
  const before = [0];
  for (let at = 0; at < image.length; at += WRITE_CHUNK) {
    const data = image.subarray(at, at + WRITE_CHUNK);
    fileArray.push({ address: at, data });
    before.push(before.at(-1) + (data.some((byte) => byte !== 0xff) ? 1 : 0));
  }
  onProgress(0); // from here on the frame's flash is being replaced
  await frame.loader.writeFlash({
    fileArray,
    flashMode: "keep",
    flashFreq: "keep",
    flashSize: "keep",
    eraseAll: false,
    compress: true,
    reportProgress: (i, written, total) =>
      onProgress((before[i] + (before[i + 1] - before[i]) * (written / total)) / before.at(-1)),
  });
}
