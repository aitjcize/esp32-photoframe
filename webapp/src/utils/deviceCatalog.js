// The landing page's device list: boards.json grouped by who makes the hardware.

export const VENDORS = [
  { id: "waveshare", name: "Waveshare", prefix: "Waveshare " },
  { id: "seeedstudio", name: "Seeed Studio", prefix: "Seeed Studio " },
  { id: "m5stack", name: "M5Stack", prefix: "M5Stack " },
  { id: "bloomin8", name: "Bloomin8", prefix: "Bloomin8 " },
  { id: "diy", name: "Build your own", prefix: "" },
];

const KINDS = {
  device: "Ready-made frame",
  driver: "Driver board, add a panel",
  hat: "ESP32 board + e-Paper HAT",
};

// boards.json gives the panel's native scan order; these frames stand upright
const UPRIGHT = new Set(["m5stack_m5paper_v11"]);

function vendorId(board) {
  return board.group === "hat" ? "diy" : board.id.split("_")[0];
}

function screenTone(board) {
  const type = board.display_type || "spectra6";
  if (type === "bw") return "bw";
  return type.startsWith("gc") ? "gray" : "color";
}

function describe(board, vendor) {
  const [a, b] = board.resolution;
  const [width, height] = UPRIGHT.has(board.id) ? [Math.min(a, b), Math.max(a, b)] : [a, b];
  return {
    id: board.id,
    name: board.label.startsWith(vendor.prefix)
      ? board.label.slice(vendor.prefix.length)
      : board.label,
    kind: KINDS[board.group],
    display: board.display,
    resolution: `${a} × ${b}`,
    storage: board.storage,
    panels: (board.panels || []).map((p) => p.label),
    experimental: Boolean(board.experimental),
    url: board.url,
    art: {
      vendor: vendor.id,
      group: board.group,
      diagonal: parseFloat(board.display),
      width,
      height,
      tone: screenTone(board),
    },
  };
}

/** The maker's downloads can't restore these, so ask for a backup before installing. */
export function needsBackup(boardId) {
  return boardId.startsWith("bloomin8_");
}

/**
 * Every board once, under its vendor, ready-made frames first. Those marked
 * "unlisted", which nobody has run on the hardware yet, are left out.
 */
export function groupByVendor(allBoards) {
  const boards = allBoards.filter((b) => !b.unlisted);
  const unknown = boards.filter((b) => !VENDORS.some((v) => v.id === vendorId(b)));
  if (unknown.length) {
    throw new Error(`No vendor for ${unknown.map((b) => b.id).join(", ")}: add it to VENDORS`);
  }
  return VENDORS.map((vendor) => {
    const own = boards.filter((b) => vendorId(b) === vendor.id);
    const ready = own.filter((b) => b.group === "device");
    const rest = own.filter((b) => b.group !== "device");
    return {
      id: vendor.id,
      name: vendor.name,
      devices: [...ready, ...rest].map((b) => describe(b, vendor)),
    };
  }).filter((vendor) => vendor.devices.length);
}
