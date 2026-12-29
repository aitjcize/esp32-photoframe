import { describe, expect, it } from "vitest";
import boards from "../../../boards/boards.json";
import { groupByVendor } from "./deviceCatalog.js";
import { searchVendors } from "./deviceSearch.js";

const vendors = groupByVendor(boards);
const all = vendors.flatMap((v) => v.devices.map((d) => d.id));
const find = (query, filters) =>
  searchVendors(vendors, query, filters).flatMap((v) => v.devices.map((d) => d.id));

const E1002 = "seeedstudio_reterminal_e1002";
const STICKY = "seeedstudio_reterminal_sticky";
const EE = (n) => `seeedstudio_xiao_ee0${n}`;
const PAINTER = "waveshare_photopainter_73";
const WS133 = "waveshare_epaper_133e6";
const M5PAPER = "m5stack_m5paper_v11";
const CANVAS = "bloomin8_133_gen2";
const E1004 = "seeedstudio_reterminal_e1004";

describe("searchVendors", () => {
  it.each(["", "   ", "photo frame", "e-paper display", "E Ink"])("lists all for %j", (query) => {
    expect(find(query)).toEqual(all);
  });

  it.each([
    ["E1002", [E1002]],
    ["e 1002", [E1002]],
    ["1002", [E1002]],
    ["reTerminal-E1002", [E1002]],
    ["reterminale1002", [E1002]],
    ["sticky", [STICKY]],
    ["Sticky seeed", [STICKY]],
    ["ee04", [EE(4)]],
    ["EE-04", [EE(4)]],
    ["xiao ee 04", [EE(4)]],
    ["photo painter", [PAINTER]],
    ["PhotoPainter waveshare", [PAINTER]],
    ["esp32-s3-photopainter", [PAINTER]],
    ["ESP32-S3-ePaper-13.3E6", [WS133]],
    ["waveshare 13.3", [WS133]],
    ["m5 paper", [M5PAPER]],
    ["Bloomin 8", [CANVAS]],
    ["blooming8", [CANVAS]],
    ["gen2 canvas", [CANVAS]],
    ["TRMNL", [EE(4)]],
    ["trmnl og kit", [EE(4)]],
    ["GDEB0709E01", [EE(2)]],
    ["ed103tc2", [EE(3)]],
    ['"e1002"', [E1002]],
    ["esp32c6", ["paperlesspaper_openpaper7"]],
    ["C6", ["paperlesspaper_openpaper7"]],
    ["ESP32-C3", ["picpak"]],
    ["c5", [CANVAS, "seeedstudio_xiao_esp32c5"]],
  ])("finds %j by its name", (query, ids) => {
    expect(find(query)).toEqual(ids);
  });

  it("finds a maker's frames, and the builds that use its parts", () => {
    expect(find("waveshare")).toEqual([
      PAINTER,
      WS133,
      "generic_esp32s3",
      "seeedstudio_xiao_esp32c5",
    ]);
    expect(find("seed studio")).toEqual(find("Seeed Studio"));
    expect(find("m5stack")).toEqual([M5PAPER]);
  });

  it.each([
    '13.3"',
    "13.3″",
    "13.3”",
    "13 inch",
    "13-inch",
    '13"',
    "13,3 inches",
    "13.3in",
    "13.3",
  ])("finds the 13.3-inch screens by %j", (query) => {
    expect(find(query)).toEqual([WS133, E1004, EE(2), CANVAS]);
  });

  it("doesn't take other numbers for a screen size", () => {
    // 6-color and 16 levels aren't 6 or 16 inches
    expect(find('6"')).toEqual([]);
    expect(find("16 inch")).toEqual([]);
    expect(find('1"')).toEqual([]);
    expect(find("4 inch")).toEqual([STICKY, EE(5), M5PAPER, "picpak"]);
  });

  it("finds a board by each of its panels' sizes", () => {
    expect(find('7.09"')).toEqual([EE(2)]);
    expect(find('4.26"')).toEqual([EE(5)]);
    expect(find("7.3 inch")).toContain(EE(4));
    expect(find("7.5 inch")).toContain(EE(4));
    for (const id of [PAINTER, E1002, EE(2), EE(4)]) expect(find("7 color")).toContain(id);
  });

  it("finds a resolution either way round", () => {
    const expected = [WS133, E1004, EE(2), CANVAS];
    for (const query of ["1200x1600", "1600 x 1200", "1200 × 1600", "1200 1600", "1200 x"]) {
      expect(find(query), query).toEqual(expected);
    }
  });

  it("finds screens by color", () => {
    expect(find("6 color")).toEqual(find("", ["color"]).filter((id) => id !== "picpak"));
    expect(find("four color")).toEqual(["picpak"]);
    // a 4-gray panel next to a color one counts too, a 480-line one doesn't
    expect(find("4 color")).toContain("picpak");
    expect(find("4 color")).not.toContain(E1002);
    expect(find("six colour")).toEqual(find("6-color"));
    expect(find("spectra 6")).toEqual(find("6-color"));
    expect(find("grey")).toEqual(find("", ["gray"]));
    expect(find("gray scale")).toEqual(find("grayscale"));
    for (const query of ["black and white", "white black", "b&w", "B/W", "bw"]) {
      expect(find(query), query).toEqual(find("", ["bw"]));
    }
    expect(find("bw")).toEqual([EE(4), EE(5), "generic_esp32s3"]);
  });

  it("wants every word, in any order", () => {
    expect(find("color seeed 7.3 reterminal")).toEqual([E1002]);
    expect(find('gray 10.3" driver')).toEqual([EE(3)]);
    expect(find("e1002 waveshare")).toEqual([]);
    expect(find("kindle")).toEqual([]);
  });

  it("combines filters with the query", () => {
    expect(find("", ["ready", "color"])).toEqual([
      PAINTER,
      E1002,
      E1004,
      CANVAS,
      "paperlesspaper_openpaper7",
      "picpak",
    ]);
    expect(find("10.3", ["build"])).toEqual([EE(3)]);
    expect(find("", ["ready", "bw"])).toEqual([]);
    expect(find("", ["ready"]).length + find("", ["build"]).length).toBe(all.length);
  });

  it("leaves out makers without a match and the list it was given alone", () => {
    expect(searchVendors(vendors, "m5paper").map((v) => v.id)).toEqual(["m5stack"]);
    expect(vendors.flatMap((v) => v.devices)).toHaveLength(all.length);
  });

  it("finds a four-color frame by its colors", () => {
    const picpak = groupByVendor([
      {
        id: "picpak",
        group: "device",
        label: "PicPak",
        display: '4.2" black, white, red and yellow',
        display_type: "bwry",
        resolution: [400, 300],
      },
    ]);
    for (const query of ["picpak", "pic pak", "4-color", "red yellow", "400x300", '4.2"']) {
      expect(searchVendors(picpak, query), query).toHaveLength(1);
    }
    expect(searchVendors(picpak, "", ["color"])).toHaveLength(1);
    expect(searchVendors(picpak, "6-color")).toEqual([]);
  });
});
