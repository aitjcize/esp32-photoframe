// The landing page's device list: boards.json grouped by who makes the hardware.

export const VENDORS = [
  { id: "waveshare", name: "Waveshare", prefix: "Waveshare " },
  { id: "seeedstudio", name: "Seeed Studio", prefix: "Seeed Studio " },
  { id: "m5stack", name: "M5Stack", prefix: "M5Stack " },
  { id: "bloomin8", name: "Bloomin8", prefix: "Bloomin8 " },
  { id: "paperlesspaper", name: "paperlesspaper", prefix: "paperlesspaper " },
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

// Frames the maker's downloads can't restore: what installing PhotoFrame costs
const BACKUP_ADVICE = {
  bloomin8: {
    frame: "Bloomin8 Canvas",
    reason:
      "Installing PhotoFrame erases the Bloomin8 firmware, and Bloomin8's downloads can't bring it back.",
  },
  paperlesspaper: {
    frame: "OpenPaper 7",
    reason:
      "Installing PhotoFrame erases the paperlesspaper firmware and the certificates your frame uses to reach their service.",
  },
};

/** Why to ask for a backup before installing on this board, or null if there's no need. */
export function backupAdvice(boardId) {
  return BACKUP_ADVICE[boardId.split("_")[0]] || null;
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
