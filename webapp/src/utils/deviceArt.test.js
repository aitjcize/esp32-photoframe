// @vitest-environment jsdom
import { mount } from "@vue/test-utils";
import { describe, expect, it } from "vitest";
import boards from "../../../boards/boards.json";
import DeviceArt from "../components/DeviceArt.vue";
import { boardArt, layoutArt, VIEW } from "./deviceArt.js";

const board = (id) => boards.find((b) => b.id === id);
// Boards that aren't in boards.json yet, and ones nobody has drawn
const OPENPAPER = {
  id: "paperlesspaper_openpaper7",
  group: "device",
  display: '7.3" 6-color',
  resolution: [800, 480],
};
const PICPAK = {
  id: "picpak",
  group: "device",
  display: '4.2" 4-color',
  display_type: "bwry",
  resolution: [400, 300],
};
const NEW_FRAME = { ...PICPAK, id: "acme_frame", display: '10.3" gray', display_type: "gc16" };
const NEW_BOARD = { ...NEW_FRAME, id: "acme_board", group: "driver" };
const everything = [...boards, OPENPAPER, PICPAK, NEW_FRAME, NEW_BOARD];

const inside = (outer, inner) =>
  inner.x >= outer.x &&
  inner.y >= outer.y &&
  inner.x + inner.w <= outer.x + outer.w &&
  inner.y + inner.h <= outer.y + outer.h;

describe("layoutArt", () => {
  it.each(everything.map((b) => [b.id, b]))("fits %s in the picture", (_id, b) => {
    const at = layoutArt(boardArt(b));
    const left = at.x * at.scale + at.dx;
    const top = at.y * at.scale + at.dy;
    expect(left).toBeGreaterThan(0);
    expect(top).toBeGreaterThan(0);
    expect(left + at.w * at.scale).toBeLessThan(VIEW.width);
    expect(top + at.h * at.scale).toBeLessThan(VIEW.height);
    // a wrong size in the list would put the screen outside of its case
    for (const screen of at.screens) expect(inside(at, screen)).toBe(true);
    for (const pcb of at.pcbs || []) expect(inside(at, pcb)).toBe(true);
  });

  it("draws the screen at its real size", () => {
    const [screen] = layoutArt(boardArt(board("seeedstudio_reterminal_e1002"))).screens;
    expect(Math.hypot(screen.w, screen.h)).toBeCloseTo(7.3 * 25.4);
    expect(screen.w / screen.h).toBeCloseTo(800 / 480);
  });

  it("stands the frames upright that are used that way", () => {
    for (const b of [
      board("m5stack_m5paper_v11"),
      board("seeedstudio_reterminal_sticky"),
      OPENPAPER,
    ]) {
      const [screen] = layoutArt(boardArt(b)).screens;
      expect(screen.h, b.id).toBeGreaterThan(screen.w);
    }
  });

  it("draws a large frame larger than a small one", () => {
    const height = (b) => {
      const at = layoutArt(boardArt(b));
      return at.h * at.scale;
    };
    expect(height(board("seeedstudio_reterminal_sticky"))).toBeLessThan(
      height(board("bloomin8_133_gen2"))
    );
  });
});

describe("boardArt", () => {
  it("shows a second panel only if it has another size", () => {
    expect(boardArt(board("seeedstudio_xiao_ee05"))).toMatchObject({
      diagonal: 4.26,
      tone: "bw",
      other: { diagonal: 7.5, tone: "gray" },
    });
    expect(boardArt(board("seeedstudio_xiao_ee02")).other).toMatchObject({ diagonal: 7.09 });
    expect(boardArt(board("seeedstudio_xiao_ee03")).other).toBeUndefined();
  });

  it("takes the colors of a panel named by its part number from the board", () => {
    expect(boardArt(board("seeedstudio_xiao_ee03")).tone).toBe("gray");
  });

  it("draws unknown boards from what boards.json says", () => {
    expect(layoutArt(boardArt(NEW_FRAME))).toMatchObject({ screens: [{ tone: "gray" }] });
    expect(boardArt(NEW_FRAME).pcbs).toBeUndefined();
    expect(boardArt(NEW_BOARD).pcbs).toHaveLength(1);
    expect(boardArt(PICPAK).tone).toBe("bwry");
  });
});

describe("DeviceArt", () => {
  it.each(everything.map((b) => [b.id, b]))("renders %s without a broken number", (_id, b) => {
    const wrapper = mount(DeviceArt, { props: { art: boardArt(b) } });
    expect(wrapper.html()).not.toMatch(/NaN|undefined|Infinity/);
    expect(wrapper.attributes("aria-hidden")).toBe("true");
  });
});
