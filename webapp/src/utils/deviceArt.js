// What each frame looks like, for the drawings in components/DeviceArt.vue.
//
// Sizes are millimetres, read off the makers' pages and drawings. The screen's
// own size comes from boards.json, so a board without an entry still gets a
// plain case or circuit board of the right shape.
//
// A ready-made frame:
//   size     outer width and height, seen from the front
//   top      from the top edge to the screen (default: centered)
//   color    the case; `bar` is the width of a picture frame's moulding, `wood`
//            its grain, `mat` the color of the card around the screen
//   buttons  [side, from the top or left edge, length, color] on the outline
//   knob     [x, y, radius] of a round button on the front
//   marks    [x, y] of small touch symbols on the front
//   upright  stands on its short side, though boards.json has it on its long one
//
// A bare board, `pcbs`: turned so that the panel's connector is on the left,
// each with a size, a color and `parts` as [kind, x, y, width, height]

const E10XX = {
  size: [176, 120],
  color: "#f7f7f5",
  radius: 2,
  buttons: [
    ["top", 101, 7, "#e4e4e0"],
    ["top", 109, 7, "#e4e4e0"],
    ["top", 119, 8, "#6bb04a"],
  ],
};

const BLACK_PCB = "#26282c";

// EE02, EE03 and EE04 share an outline, their buttons and the XIAO's place
const XIAO_80MM = [
  ["switch", 38, 5, 5, 9],
  ["button", 38, 17, 6, 4],
  ["button", 38, 27, 6, 4],
  ["button", 38, 36, 6, 4],
  ["button", 38, 46, 6, 4],
  ["board", 21, 57, 22, 18],
  ["module", 22, 59, 13, 14],
  ["usb", 37, 61.5, 8, 9],
  ["battery", 10, 73, 8, 8],
];

const LOOKS = {
  waveshare_photopainter_73: {
    size: [214, 154],
    color: "#cd8347",
    bar: 20,
    wood: true,
    mat: "#fcfbf8",
  },
  bloomin8_133_gen2: { size: [312, 403], color: "#454548", bar: 12, mat: "#f8f6f0" },
  seeedstudio_reterminal_e1001: { ...E10XX, top: 6.5 },
  seeedstudio_reterminal_e1002: { ...E10XX, top: 7 },
  seeedstudio_reterminal_e1003: {
    ...E10XX,
    size: [226, 187],
    top: 8,
    buttons: E10XX.buttons.map(([side, at, ...rest]) => [side, at + 29, ...rest]),
  },
  seeedstudio_reterminal_e1004: {
    size: [284, 369],
    top: 43,
    color: "#2f3033",
    bar: 7,
    mat: "#f7f7f5",
    marks: [
      [124, 341],
      [142, 341],
      [160, 341],
    ],
  },
  seeedstudio_reterminal_sticky: {
    upright: true,
    size: [65.5, 106],
    top: 7,
    color: "#f3f2ee",
    radius: 3,
    buttons: [
      ["right", 11, 7, "#d3d1ca"],
      ["right", 24, 9, "#d3d1ca"],
      ["right", 35, 9, "#d3d1ca"],
    ],
  },
  m5stack_m5paper_v11: {
    upright: true,
    size: [66, 118],
    top: 3.5,
    color: "#f4f4f2",
    radius: 5,
    buttons: [["right", 45, 10, "#8c8c8a"]],
  },
  paperlesspaper_openpaper7: {
    upright: true,
    size: [200, 260],
    color: "#e2c096",
    bar: 16,
    wood: true,
    mat: "#fcfbf8",
  },
  picpak: { size: [92, 99], top: 4.5, color: "#d5372f", radius: 5, knob: [14, 84, 7] },

  waveshare_epaper_133e6: {
    pcbs: [
      {
        size: [25.4, 75],
        color: BLACK_PCB,
        parts: [
          ["fpc", 0.5, 14, 5, 34],
          ["module", 3.7, 50, 18, 25],
          ["chip", 9.5, 36, 5.5, 11],
          ["battery", 20.5, 16.5, 4.5, 8],
          ["button", 4.4, 1, 3, 4],
          ["button", 18, 1, 3, 4],
          ["usb", 8.2, -1, 9, 6],
        ],
      },
    ],
  },
  seeedstudio_xiao_ee02: {
    pcbs: [{ size: [43, 80], color: BLACK_PCB, parts: [["fpc", 1, 8, 6, 34], ...XIAO_80MM] }],
  },
  seeedstudio_xiao_ee03: {
    pcbs: [
      {
        size: [43, 80],
        color: BLACK_PCB,
        parts: [["fpc", 1, 6, 6, 25], ["chip", 14, 33, 15, 15], ...XIAO_80MM],
      },
    ],
  },
  seeedstudio_xiao_ee04: {
    pcbs: [
      {
        size: [44, 81],
        color: BLACK_PCB,
        parts: [["fpc", 1, 10, 6, 30], ["fpc", 1, 44, 6, 16], ...XIAO_80MM],
      },
    ],
  },
  seeedstudio_xiao_ee05: {
    pcbs: [
      {
        size: [52, 27],
        color: BLACK_PCB,
        parts: [
          ["fpc", 1, 5, 6, 17],
          ["button", 10, -1, 4, 4],
          ["button", 16, -1, 4, 4],
          ["button", 10, 24, 4, 4],
          ["button", 16, 24, 4, 4],
          ["battery", 20, 4, 8, 8],
          ["module", 32, 7, 13, 13],
          ["usb", 45, 9, 9, 9],
        ],
      },
    ],
  },

  generic_esp32s3: {
    pcbs: [
      { size: [30, 65], color: "#1f5f9e", parts: hatParts() },
      {
        size: [26, 63],
        color: BLACK_PCB,
        parts: [
          ["pins", 1, 12, 2, 48],
          ["pins", 23, 12, 2, 48],
          ["chip", 4, 1, 18, 6],
          ["module", 4, 7, 18, 18],
          ["button", 6, 46, 4, 4],
          ["button", 16, 46, 4, 4],
          ["usb", 3, 57, 8, 8],
          ["usb", 15, 57, 8, 8],
        ],
      },
    ],
  },
  seeedstudio_xiao_esp32c5: {
    pcbs: [
      { size: [30, 65], color: "#1f5f9e", parts: hatParts() },
      {
        size: [18, 21],
        color: BLACK_PCB,
        parts: [
          ["pins", 0, 3, 2, 16],
          ["pins", 16, 3, 2, 16],
          ["module", 3, 6, 12, 11],
          ["usb", 4.5, -2, 9, 8],
        ],
      },
    ],
  },
};

function hatParts() {
  return [
    ["fpc", 1, 20, 6, 25],
    ["battery", 22, 22, 7, 21],
  ];
}

const PLAIN_PCB = [
  {
    size: [43, 70],
    color: BLACK_PCB,
    parts: [
      ["fpc", 1, 20, 6, 30],
      ["module", 18, 42, 16, 18],
      ["usb", 22, 63, 9, 9],
    ],
  },
];

const TONES = { bw: "bw", bwr: "bwry", bwry: "bwry" };

/** "color", "gray", "bw", or "bwry" for black, white, red and yellow. */
function toneOf(type) {
  return TONES[type] || (type.startsWith("gc") || type.startsWith("gray") ? "gray" : "color");
}

/** Every screen a board can have, its default first: { diagonal, tone }. */
export function boardScreens(board) {
  if (!board.panels?.length) {
    return [
      { diagonal: parseFloat(board.display), tone: toneOf(board.display_type || "spectra6") },
    ];
  }
  return board.panels.map((panel) => ({
    diagonal: parseFloat(panel.label),
    tone: toneOf(panelType(panel, board)),
  }));
}

// Panel ids end in what they show, or in a part number that says nothing
function panelType(panel, board) {
  const type = panel.id.split("_").slice(1).join("_");
  return /^(spectra|gray|bw)/.test(type) ? type : board.display_type || "spectra6";
}

/** What DeviceArt draws for a board of boards.json. */
export function boardArt(board) {
  const look = LOOKS[board.id] || {};
  const [a, b] = board.resolution;
  const [width, height] = look.upright ? [Math.min(a, b), Math.max(a, b)] : [a, b];
  const [first, ...others] = boardScreens(board).map((s) => ({ ...s, width, height }));
  return {
    ...first,
    // one more size next to the default is enough to say that there is a choice
    other: others.find((s) => s.diagonal !== first.diagonal),
    pcbs: look.pcbs || (board.group === "driver" || board.group === "hat" ? PLAIN_PCB : undefined),
    look,
  };
}

export const VIEW = { width: 240, height: 176 };
const GAP = 16;
const PANEL_EDGE = 4;
const PANEL_FOOT = 9;

function screenSize({ diagonal, width, height }) {
  const mm = (diagonal * 25.4) / Math.hypot(width, height);
  return { w: width * mm, h: height * mm };
}

/** Where the parts of a ready-made frame go, in millimetres. */
function layoutFrame(art) {
  const { w: sw, h: sh } = screenSize(art);
  const margin = 4 + art.diagonal * 0.9;
  const [w, h] = art.look.size || [sw + 2 * margin, sh + 2 * margin];
  return {
    x: 0,
    y: 0,
    w,
    h,
    screens: [{ x: (w - sw) / 2, y: art.look.top ?? (h - sh) / 2, w: sw, h: sh, tone: art.tone }],
  };
}

function panelAt(screen, x, y) {
  const { w, h } = screenSize(screen);
  const glass = { x, y, w: w + PANEL_EDGE + PANEL_FOOT, h: h + 2 * PANEL_EDGE };
  return { x: x + PANEL_EDGE, y: y + PANEL_EDGE, w, h, tone: screen.tone, glass };
}

/** Where a bare panel and its boards go: panel, cable, board, wires, board. */
function layoutBoards(art) {
  const main = panelAt(art, 0, 0);
  const screens = [main];
  if (art.other) {
    const other = panelAt(art.other, 0, 0).glass;
    const peek = other.w * 0.12;
    // The smaller panel lies in front; the board's cable stays in the open
    if (art.other.diagonal < art.diagonal) {
      screens.push(panelAt(art.other, -peek * 2, main.glass.h - other.h + peek));
    } else {
      screens.unshift(
        panelAt(art.other, main.glass.w - other.w - peek, main.glass.h - other.h - peek)
      );
    }
  }

  let x = main.glass.w;
  const middle = main.glass.h / 2;
  const pcbs = art.pcbs.map((pcb, i) => {
    const [w, h] = pcb.size;
    const fpc = pcb.parts.find(([kind]) => kind === "fpc");
    const y = i ? middle - h / 2 : middle - fpc[2] - fpc[4] / 2;
    const placed = { ...pcb, x: x + GAP, y, w, h, link: { x, y: middle, fpc: !i && fpc[4] } };
    x = placed.x + w;
    return placed;
  });

  const boxes = [...screens.map((s) => s.glass), ...pcbs];
  const left = Math.min(...boxes.map((b) => b.x));
  const top = Math.min(...boxes.map((b) => b.y));
  return {
    x: left,
    y: top,
    w: Math.max(...boxes.map((b) => b.x + b.w)) - left,
    h: Math.max(...boxes.map((b) => b.y + b.h)) - top,
    screens,
    pcbs,
  };
}

/**
 * The parts in millimetres, and the scale and offset that center them in VIEW.
 * Small frames are drawn smaller than large ones, but not as small as they are.
 */
export function layoutArt(art) {
  const box = art.pcbs ? layoutBoards(art) : layoutFrame(art);
  const fit = Math.min((VIEW.width - 14) / box.w, (VIEW.height - 14) / box.h);
  const scale = art.pcbs ? Math.min(fit, 1.05) : fit * (Math.min(art.diagonal, 13.3) / 13.3) ** 0.3;
  return {
    ...box,
    scale,
    dx: VIEW.width / 2 - (box.x + box.w / 2) * scale,
    dy: VIEW.height / 2 - (box.y + box.h / 2) * scale,
  };
}
