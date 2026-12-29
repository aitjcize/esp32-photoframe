<script setup>
import { computed } from "vue";

// A drawing, not a product photo: the screen's shape, colors and relative
// size, and whether it is a finished frame or a bare panel with a board.
const props = defineProps({
  // `art` of a device in utils/deviceCatalog.js
  art: { type: Object, required: true },
});

const W = 240;
const H = 176;

const CASES = {
  waveshare: { bezel: 13, fill: "#fbf7ee", edge: "#b9a582", radius: 4 },
  seeedstudio: { bezel: 9, fill: "#dcd9d2", edge: "#98938a", radius: 6, buttons: true },
  m5stack: { bezel: 6, fill: "#eceae4", edge: "#98938a", radius: 7 },
  paperlesspaper: { bezel: 12, fill: "#f6f4ef", edge: "#a8a294", radius: 2 },
  bloomin8: { bezel: 6, fill: "#3a3530", edge: "#1f1b17", radius: 3 },
};
const BARE = { bezel: 3, fill: "#f3f1ea", edge: "#a8a294", radius: 1 };

const TONES = {
  color: { sky: "#6f93b8", sun: "#e6c229", far: "#b5493a", near: "#4b7a4f", ground: "#26221e" },
  gray: { sky: "#c9c9c5", sun: "#f4f4f0", far: "#8f8f8b", near: "#5c5c59", ground: "#262625" },
  bw: { sky: "#f4f4f0", sun: "#262625", far: "#f4f4f0", near: "#262625", ground: "#262625" },
};

const finished = computed(() => props.art.group === "device");
const shell = computed(() => (finished.value && CASES[props.art.vendor]) || BARE);
const tone = computed(() => TONES[props.art.tone]);

// Square root keeps a 4.3" panel readable next to a 13.3" one
const screen = computed(() => {
  const { diagonal, width, height } = props.art;
  const scale = (170 * Math.sqrt(diagonal / 13.3)) / Math.hypot(width, height);
  return { w: width * scale, h: height * scale };
});

const parts = computed(() => (finished.value ? [] : props.art.group === "hat" ? [30, 26] : [36]));
const body = computed(() => {
  const w = screen.value.w + 2 * shell.value.bezel;
  const h = screen.value.h + 2 * shell.value.bezel;
  const extra = parts.value.reduce((sum, part) => sum + part + 16, 0);
  return { x: (W - w - extra) / 2, y: (H - h) / 2, w, h };
});
const boards = computed(() => {
  let x = body.value.x + body.value.w;
  return parts.value.map((w) => {
    const board = { x: x + 16, w, from: x };
    x = board.x + w;
    return board;
  });
});

const landscape = computed(() => {
  const { w, h } = screen.value;
  const at = (x, y) => `${(x * w).toFixed(1)} ${(y * h).toFixed(1)}`;
  const hill = (a, b, c, d) =>
    `M${at(0, a)}C${at(0.3, b)} ${at(0.6, c)} ${at(1, d)}V${h.toFixed(1)}H0Z`;
  return {
    far: hill(0.66, 0.36, 0.78, 0.5),
    near: hill(0.7, 0.72, 0.58, 0.78),
    ground: hill(0.88, 0.8, 0.96, 0.86),
  };
});
</script>

<template>
  <svg class="device-art" :viewBox="`0 0 ${W} ${H}`" aria-hidden="true">
    <template v-if="finished && shell.buttons">
      <rect
        v-for="n in 3"
        :key="n"
        :x="body.x + body.w - 14 - n * 15"
        :y="body.y - 3"
        width="10"
        height="5"
        rx="1.5"
        fill="#98938a"
      />
    </template>

    <template v-for="(b, i) in boards" :key="b.x">
      <rect :x="b.from - 1" :y="H / 2 - 9" width="18" height="18" fill="#c98a3b" />
      <path :d="`M${b.from} ${H / 2 - 4}h16m-16 4h16m-16 4h16`" stroke="#a06a26" stroke-width="1" />
      <rect :x="b.x" :y="H / 2 - 32" :width="b.w" height="64" rx="3" fill="#2f4a3c" />
      <rect
        v-if="i === boards.length - 1"
        :x="b.x + 5"
        :y="H / 2 - 25"
        :width="b.w - 10"
        height="24"
        rx="2"
        fill="#c4c1b8"
      />
      <circle
        v-for="n in 3"
        :key="n"
        :cx="b.x + (b.w * n) / 4"
        :cy="H / 2 + 22"
        r="2.4"
        fill="#e8c89a"
      />
    </template>

    <rect
      :x="body.x"
      :y="body.y"
      :width="body.w"
      :height="body.h"
      :rx="shell.radius"
      :fill="shell.fill"
      :stroke="shell.edge"
    />
    <svg :x="body.x + shell.bezel" :y="body.y + shell.bezel" :width="screen.w" :height="screen.h">
      <rect width="100%" height="100%" :fill="tone.sky" />
      <circle cx="72%" cy="27%" :r="Math.min(screen.w, screen.h) * 0.1" :fill="tone.sun" />
      <path :d="landscape.far" :fill="tone.far" :stroke="art.tone === 'bw' ? '#262625' : 'none'" />
      <path :d="landscape.near" :fill="tone.near" />
      <path :d="landscape.ground" :fill="tone.ground" />
    </svg>
  </svg>
</template>

<style scoped>
.device-art {
  display: block;
  width: 100%;
  height: auto;
}
</style>
