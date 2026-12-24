import { createHash } from "node:crypto";

// A frame's flash behind esptool-js's API, for the backup tests.

const C5 = { CHIP_NAME: "ESP32-C5", IMAGE_CHIP_ID: 23, BOOTLOADER_FLASH_OFFSET: 0x2000 };

/** A flash with a bootloader and partition table where the ESP32-C5 has them. */
export function flashImage(size = 0x200000, fill = 0x5a) {
  const image = new Uint8Array(size).fill(fill);
  image.set([0xe9, 1, 2, Math.log2(size / 0x100000) << 4, 0, 0, 0, 0, 0, 0, 0, 0, 23, 0], 0x2000);
  image.set([0xaa, 0x50, 0, 0, 0, 0, 2, 0, 0, 0, 0x10, 0], 0x8000); // ends at 0x120000
  image.fill(0xff, 0x8020, 0x8c00);
  image.set([0xeb, 0xeb], 0x8020); // the table's checksum entry
  return image;
}

export function fakeEsptool(
  flash,
  { mac = "aa:bb:cc:dd:ee:01", security = {}, fail = {}, chip = C5 } = {}
) {
  const log = [];
  class Transport {
    async disconnect() {
      log.push("disconnect");
    }
  }
  class ESPLoader {
    constructor({ baudrate }) {
      log.push(`baud ${baudrate}`);
      this.chip = { ...chip, readMac: async () => mac };
    }
    async detectChip(_mode, attempts) {
      log.push(`connect x${attempts}`);
      if (fail.connect) throw new Error(fail.connect);
    }
    async main() {
      await this.detectChip("default_reset");
    }
    async getSecurityInfo() {
      return { flashCryptCnt: 0, parsedFlags: {}, ...security };
    }
    async detectFlashSize() {
      return `${flash.length / 0x100000}MB`;
    }
    flashSizeBytes(size) {
      return parseInt(size) * 0x100000;
    }
    async flashMd5sum(at, length) {
      return createHash("md5")
        .update(flash.subarray(at, at + length))
        .digest("hex");
    }
    async readFlash(at, length, onPacket) {
      log.push(`read ${at.toString(16)}`);
      if (fail.read) throw new Error(fail.read);
      onPacket(null, length, length);
      return flash.slice(at, at + length);
    }
    async writeFlash({ fileArray, reportProgress }) {
      log.push("write");
      if (fail.write) throw new Error(fail.write);
      fileArray.forEach(({ address, data }, i) => {
        flash.set(data, address);
        reportProgress(i, 1, 1);
      });
    }
    async after(mode) {
      log.push(mode);
    }
  }
  return { Transport, ESPLoader, log };
}

/** toEqual() takes seconds on megabytes. */
export const sameBytes = (a, b) =>
  Buffer.compare(Buffer.from(a.buffer, a.byteOffset, a.length), b) === 0;

export const fakePort = (info = { usbVendorId: 0x1a86, usbProductId: 0x55d3 }) => ({
  getInfo: () => info,
});
