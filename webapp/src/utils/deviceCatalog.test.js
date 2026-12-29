import { describe, expect, it } from "vitest";
import boards from "../../../boards/boards.json";
import { groupByVendor } from "./deviceCatalog.js";

const vendors = groupByVendor(boards);
const device = (id) => vendors.flatMap((v) => v.devices).find((d) => d.id === id);

describe("groupByVendor", () => {
  it("lists every board once, but not the untried ones", () => {
    const ids = vendors.flatMap((v) => v.devices.map((d) => d.id));
    const listed = boards.map((b) => b.id).filter((id) => id !== "bloomin8_133_gen1");
    expect([...ids].sort()).toEqual(listed.sort());
    expect(ids).toContain("bloomin8_133_gen2");
  });

  it("counts ESP32 boards with a HAT as builds of your own", () => {
    expect(vendors.at(-1).name).toBe("Build your own");
    expect(vendors.at(-1).devices.map((d) => d.id)).toEqual([
      "generic_esp32s3",
      "seeedstudio_xiao_esp32c5",
    ]);
  });

  it("puts a vendor's ready-made frames before its driver boards", () => {
    const seeed = vendors.find((v) => v.id === "seeedstudio").devices.map((d) => d.name);
    expect(seeed[0]).toBe("reTerminal E1001");
    expect(seeed.at(-1)).toBe("XIAO EE05");
  });

  it("says whether a driver board comes with its panel", () => {
    expect(device("waveshare_epaper_133e6").kind).toBe("Driver board with its panel, no case");
    expect(device("seeedstudio_xiao_ee02").kind).toBe("Driver board, add a panel");
  });

  it("describes the screen to draw", () => {
    expect(device("seeedstudio_reterminal_e1002").art).toMatchObject({
      diagonal: 7.3,
      tone: "color",
    });
    expect(device("seeedstudio_reterminal_e1001").art.tone).toBe("gray");
    expect(device("seeedstudio_xiao_ee05").art).toMatchObject({ diagonal: 4.26, tone: "bw" });
    // held upright, though its panel scans 960 × 540
    expect(device("m5stack_m5paper_v11")).toMatchObject({
      resolution: "960 × 540",
      art: { width: 540, height: 960 },
    });
  });

  it("has a place for the makers whose frames are coming", () => {
    const [paper, picpak] = groupByVendor([
      { ...boards[0], id: "paperlesspaper_openpaper7", label: "paperlesspaper OpenPaper 7" },
      { ...boards[0], id: "picpak", label: "PicPak" },
    ]);
    expect(paper).toMatchObject({ name: "paperlesspaper", devices: [{ name: "OpenPaper 7" }] });
    expect(picpak).toMatchObject({ name: "PicPak", devices: [{ name: "PicPak" }] });
  });

  it("refuses a board whose vendor it doesn't know", () => {
    expect(() => groupByVendor([{ ...boards[0], id: "acme_frame" }])).toThrow(/acme_frame/);
  });
});
