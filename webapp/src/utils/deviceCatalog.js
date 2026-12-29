// The landing page's device list: boards.json grouped by who makes the hardware.
import { boardArt, boardScreens } from "./deviceArt.js";

export const VENDORS = [
  { id: "waveshare", name: "Waveshare", prefix: "Waveshare " },
  { id: "seeedstudio", name: "Seeed Studio", prefix: "Seeed Studio " },
  { id: "m5stack", name: "M5Stack", prefix: "M5Stack " },
  { id: "bloomin8", name: "Bloomin8", prefix: "Bloomin8 " },
  { id: "paperlesspaper", name: "paperlesspaper", prefix: "paperlesspaper " },
  { id: "picpak", name: "PicPak", prefix: "PicPak " },
  { id: "diy", name: "Build your own", prefix: "" },
];

const KINDS = {
  device: "Ready-made frame",
  driver: "Driver board, add a panel",
  hat: "ESP32 board + e-Paper HAT",
};

// Other names and usual misspellings, for the search
const ALIASES = {
  bloomin8: ["blooming8", "bloomin 8", "EinkCanvas"],
  seeedstudio: ["Seed Studio"],
  m5stack: ["M5 Stack"],
  generic_esp32s3: ["DevKitC", "DIY"],
  seeedstudio_xiao_esp32c5: ["DIY"],
};

function kind(board) {
  return board.with_panel ? "Driver board with its panel, no case" : KINDS[board.group];
}

function vendorId(board) {
  return board.group === "hat" ? "diy" : board.id.split("_")[0];
}

function describe(board, vendor) {
  const screens = boardScreens(board);
  return {
    id: board.id,
    name: board.label.startsWith(vendor.prefix)
      ? board.label.slice(vendor.prefix.length)
      : board.label,
    kind: kind(board),
    display: board.display,
    resolution: `${board.resolution[0]} × ${board.resolution[1]}`,
    storage: board.storage,
    panels: (board.panels || []).map((p) => p.label),
    url: board.url,
    art: boardArt(board),
    // What utils/deviceSearch.js looks at
    search: {
      readyMade: board.group === "device",
      sizes: [...new Set(screens.map((s) => s.diagonal))],
      tones: [...new Set(screens.map((s) => s.tone))],
      resolution: board.resolution,
      names: [
        vendor.name,
        board.label,
        kind(board),
        board.display,
        // "esp32s3" and "s3" both find it
        (board.target || "esp32s3").replace("esp32", "esp32-"),
        ...(ALIASES[board.id.split("_")[0]] || []),
        ...(ALIASES[board.id] || []),
        ...(board.panels || []).flatMap((p) => [p.label, p.id, p.kit]),
      ].filter(Boolean),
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
  picpak: {
    frame: "PicPak",
    reason:
      "Installing PhotoFrame erases the PicPak firmware, which can't be downloaded, and may erase your frame's serial number.",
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
