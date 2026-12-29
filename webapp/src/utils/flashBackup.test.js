import { describe, expect, it } from "vitest";
import { fakeEsptool, fakePort, flashImage, sameBytes } from "../test/fakeEsptool.js";
import {
  backupName,
  baudFor,
  checkImage,
  closeFrame,
  openFrame,
  minutesLeft,
  readBackup,
  writeBackup,
} from "./flashBackup.js";

const quiet = () => {};

describe("flash backup", () => {
  it("restores exactly what it read", async () => {
    const flash = flashImage();
    const original = flash.slice();
    const frame = await openFrame(fakePort(), fakeEsptool(flash));
    const progress = [];
    const backup = await readBackup(frame, (p) => progress.push(p));
    expect(sameBytes(backup, original)).toBe(true);
    expect(progress).toHaveLength(16);
    expect(progress.at(-1)).toBe(1);

    flash.fill(0);
    await writeBackup(frame, backup, backupName(frame), quiet);
    expect(sameBytes(flash, original)).toBe(true);
  });

  it("reads only the blocks that hold something, and still saves the whole flash", async () => {
    const flash = flashImage().fill(0xff, 0x120000);
    const esptool = fakeEsptool(flash);
    const progress = [];
    const backup = await readBackup(await openFrame(fakePort(), esptool), (p) => progress.push(p));
    expect(sameBytes(backup, flash)).toBe(true);
    expect(esptool.log.filter((l) => l.startsWith("read"))).toHaveLength(9);
    expect(progress.at(-1)).toBe(1);
  });

  it("accepts an esptool backup that leaves out the blank tail, and blanks it", async () => {
    const flash = new Uint8Array(0x200000).fill(0x33);
    const frame = await openFrame(fakePort(), fakeEsptool(flash));
    const progress = [];
    await writeBackup(frame, flashImage().slice(0, 0x120000), "backup.bin", (p) =>
      progress.push(p)
    );
    expect(sameBytes(flash, flashImage().fill(0xff, 0x120000))).toBe(true);
    expect(progress.at(-1)).toBe(1);
    // cut off inside a partition: not a full copy
    await expect(
      writeBackup(frame, flashImage().slice(0, 0x110000), "backup.bin", quiet)
    ).rejects.toThrow(/bytes/);
  });

  it("fills in nothing for a smaller frame's backup or a damaged partition table", async () => {
    const esptool = fakeEsptool(flashImage(0x400000));
    const frame = await openFrame(fakePort(), esptool);
    const damaged = flashImage(0x400000).slice(0, 0x200000);
    damaged.fill(0xff, 0x8020, 0x8040);
    for (const image of [flashImage(0x200000), damaged]) {
      await expect(writeBackup(frame, image, "backup.bin", quiet)).rejects.toThrow(/bytes/);
    }
    expect(esptool.log).not.toContain("write");
  });

  it("saves the part of a PicPak's 32 MB that its chip can reach", async () => {
    const chip = { CHIP_NAME: "ESP32-C3", IMAGE_CHIP_ID: 5, BOOTLOADER_FLASH_OFFSET: 0 };
    const frame = await openFrame(fakePort(), fakeEsptool(new Uint8Array(0x2000000), { chip }));
    expect(frame.size).toBe(0x1000000);
    const other = await openFrame(fakePort(), fakeEsptool(new Uint8Array(0x2000000)));
    expect(other.size).toBe(0x2000000);
  });

  it("keeps the Gen 2's bridge at the only speed it reads reliably", async () => {
    expect(baudFor({ usbVendorId: 0x1a86, usbProductId: 0x55d3 })).toBe(115200);
    expect(baudFor({ usbVendorId: 0x303a, usbProductId: 0x1001 })).toBe(460800);
    const esptool = fakeEsptool(flashImage());
    await openFrame(fakePort(), esptool);
    expect(esptool.log).toEqual(["baud 115200", "connect x15"]);
  });

  it("estimates the time left once there is something to go by", () => {
    const minute = 60000;
    expect(minutesLeft(0, 5 * minute)).toBeNull();
    expect(minutesLeft(0.001, 1000)).toBeNull();
    expect(minutesLeft(0.2, 5 * minute)).toBe(20);
    expect(minutesLeft(0.999, 25 * minute)).toBe(1);
  });

  it("names the file after the chip and the frame", () => {
    expect(
      backupName({ chip: "ESP32-C5", mac: "aabbccddee01" }, new Date("2026-12-24T01:00:00Z"))
    ).toBe("frame-backup-esp32-c5-aabbccddee01-2026-12-24.bin");
  });

  it("refuses a frame whose flash is locked or encrypted, and lets go of the port", async () => {
    for (const security of [
      { flashCryptCnt: 1 },
      { flashCryptCnt: 7 },
      { parsedFlags: { SECURE_DOWNLOAD_ENABLE: true } },
    ]) {
      const esptool = fakeEsptool(flashImage(), { security });
      await expect(openFrame(fakePort(), esptool)).rejects.toThrow(/locked or encrypted/);
      expect(esptool.log).toContain("disconnect");
    }
    // two bits: encryption was turned off again
    await openFrame(fakePort(), fakeEsptool(flashImage(), { security: { flashCryptCnt: 3 } }));
  });

  it("writes nothing unless the file is a full copy of this very frame", async () => {
    const flash = flashImage();
    const esptool = fakeEsptool(flash);
    const frame = await openFrame(fakePort(), esptool);
    const good = flashImage();
    const otherChip = flashImage();
    otherChip[0x2000 + 12] = 13;
    const blank = new Uint8Array(good.length).fill(0xff);
    const refused = [
      [good.subarray(0, 0x100000), "firmware.bin", /bytes/],
      [otherChip, "backup.bin", /isn't a working copy/],
      [blank, "backup.bin", /isn't a working copy/],
      [good, "frame-backup-esp32-c5-aabbccddee02-2026-12-24.bin", /different frame/],
    ];
    for (const [image, name, message] of refused) {
      await expect(writeBackup(frame, image, name, quiet)).rejects.toThrow(message);
    }
    expect(esptool.log).not.toContain("write");
    // a renamed backup can't be traced to a frame, but is accepted
    await writeBackup(frame, good, "my canvas.bin", quiet);
    expect(esptool.log).toContain("write");
  });

  it("says when the port is another kind of frame than the file's", async () => {
    // an S3 frame with twice the flash, and a Canvas backup
    const s3 = fakeEsptool(new Uint8Array(0x400000), {
      chip: { CHIP_NAME: "ESP32-S3", IMAGE_CHIP_ID: 9, BOOTLOADER_FLASH_OFFSET: 0 },
    });
    const frame = await openFrame(fakePort(), s3);
    await expect(writeBackup(frame, flashImage(), "backup.bin", quiet)).rejects.toThrow(
      /port you picked is an ESP32-S3 frame, but this file is from an ESP32-C5/
    );
    // an OpenPaper 7 backup
    const c6 = new Uint8Array(0x200000).fill(0xff);
    c6.set([0xe9, ...Array(11).fill(0), 13, 0]);
    c6.set([0xaa, 0x50], 0x8000);
    await expect(writeBackup(frame, c6, "backup.bin", quiet)).rejects.toThrow(
      /this file is from an ESP32-C6/
    );
    expect(s3.log).not.toContain("write");
  });

  it("doesn't hand out a read that could not be restored", async () => {
    const frame = await openFrame(fakePort(), fakeEsptool(new Uint8Array(0x200000).fill(0x11)));
    await expect(readBackup(frame, quiet)).rejects.toThrow(/isn't a working copy/);
    expect(() => checkImage(flashImage(), frame)).not.toThrow();
  });

  it("restarts the frame and lets go of the port at the end", async () => {
    const esptool = fakeEsptool(flashImage());
    await closeFrame(await openFrame(fakePort(), esptool));
    expect(esptool.log.slice(-2)).toEqual(["hard_reset", "disconnect"]);
  });
});
