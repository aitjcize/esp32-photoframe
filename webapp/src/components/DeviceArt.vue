<script setup>
import { computed, useId } from "vue";
import { layoutArt, VIEW } from "../utils/deviceArt";

// A drawing, not a product photo: those belong to the makers
const props = defineProps({
  // boardArt() of a board, see utils/deviceArt.js
  art: { type: Object, required: true },
});

const id = useId();

const TONES = {
  color: { sky: "#7fa3c4", sun: "#e6c229", far: "#b5493a", near: "#4b7a4f", ground: "#26221e" },
  gray: { sky: "#c9c9c5", sun: "#f4f4f0", far: "#8f8f8b", near: "#5c5c59", ground: "#262625" },
  bw: { sky: "#f4f4f0", sun: "#262625", far: "#f4f4f0", near: "#262625", ground: "#262625" },
  bwry: { sky: "#f4f1e8", sun: "#e0b421", far: "#b5372c", near: "#e0b421", ground: "#262625" },
};

const PARTS = {
  fpc: { fill: "#ece8dc", stroke: "#8f8b80" },
  pins: { fill: "#c9a45c", stroke: "none" },
  chip: { fill: "#3d4046", stroke: "#6b6f77" },
  module: { fill: "#d9dbdd", stroke: "#9a9da1" },
  board: { fill: "#16171a", stroke: "#4a4d53" },
  usb: { fill: "#b9bdc2", stroke: "#777b81" },
  battery: { fill: "#f1ede2", stroke: "#a39e91" },
  button: { fill: "#c4c6c9", stroke: "#6d7076" },
  switch: { fill: "#e4e5e6", stroke: "#8b8e93" },
};

const WIRES = ["#c0392b", "#26221e", "#d9a521", "#3f7d4e", "#33689c"];

const at = computed(() => layoutArt(props.art));
const look = computed(() => props.art.look);
const color = computed(() => look.value.color || "#e9e6de");
const bar = computed(() => look.value.bar || 0);

// Mitred corners, each side catching the light differently
const moulding = computed(() => {
  const { w, h } = at.value;
  const b = bar.value;
  if (!b) return [];
  return [
    { d: `M0 0H${w}L${w - b} ${b}H${b}Z`, fill: "#fff", opacity: 0.16 },
    { d: `M0 0L${b} ${b}V${h - b}L0 ${h}Z`, fill: "#fff", opacity: 0.05 },
    { d: `M${w} 0V${h}L${w - b} ${h - b}V${b}Z`, fill: "#000", opacity: 0.05 },
    { d: `M0 ${h}L${b} ${h - b}H${w - b}L${w} ${h}Z`, fill: "#000", opacity: 0.12 },
  ];
});

const grain = computed(() => {
  if (!look.value.wood) return "";
  const { w, h } = at.value;
  const b = bar.value;
  return [0.3, 0.55, 0.8]
    .map((n, i) => {
      const k = b * n;
      const wave = b * (i % 2 ? 0.12 : -0.12);
      const across = (y) => `M${k} ${y}Q${w * 0.35} ${y + wave} ${w * 0.55} ${y}T${w - k} ${y}`;
      const down = (x) => `M${x} ${k}Q${x + wave} ${h * 0.35} ${x} ${h * 0.55}T${x} ${h - k}`;
      return across(k) + across(h - k) + down(k) + down(w - k);
    })
    .join("");
});

const buttons = computed(() =>
  (look.value.buttons || []).map(([side, start, length, fill]) => {
    const { w } = at.value;
    return side === "top"
      ? { x: start, y: -1.6, width: length, height: 4, fill }
      : { x: w - 2.4, y: start, width: 4, height: length, fill };
  })
);

function scene({ w, h }) {
  const p = (x, y) => `${(x * w).toFixed(1)} ${(y * h).toFixed(1)}`;
  const hill = (a, b, c, d) => `M${p(0, a)}C${p(0.3, b)} ${p(0.6, c)} ${p(1, d)}V${h}H0Z`;
  return {
    far: hill(0.66, 0.36, 0.78, 0.5),
    near: hill(0.7, 0.72, 0.58, 0.78),
    ground: hill(0.88, 0.8, 0.96, 0.86),
  };
}
const screens = computed(() =>
  at.value.screens.map((s) => ({ ...s, tones: TONES[s.tone], scene: scene(s) }))
);

// The flat cable widens from the connector to the panel
function cable({ x, link }) {
  const half = link.fpc / 2;
  const wide = half + 3;
  const { y } = link;
  return `M${link.x - 2} ${y - wide}H${link.x + 5}L${x + 3} ${y - half}V${y + half}L${link.x + 5} ${y + wide}H${link.x - 2}Z`;
}
function wire({ x, link }, n) {
  const y = link.y + (n - 2) * 3;
  const sag = 5 + n * 2;
  return `M${link.x - 5} ${y}C${link.x + 6} ${y + sag} ${x - 6} ${y + sag} ${x + 1} ${y}`;
}
</script>

<template>
  <svg class="device-art" :viewBox="`0 0 ${VIEW.width} ${VIEW.height}`" aria-hidden="true">
    <defs>
      <pattern :id="`${id}-dots`" width="3" height="3" patternUnits="userSpaceOnUse">
        <circle cx="1" cy="1" r="0.55" fill="#262625" />
      </pattern>
    </defs>
    <g :transform="`translate(${at.dx} ${at.dy}) scale(${at.scale})`">
      <!-- A ready-made frame: buttons, case, moulding, mat -->
      <template v-if="!at.pcbs">
        <rect
          :x="2.5 / at.scale"
          :y="4 / at.scale"
          :width="at.w"
          :height="at.h"
          :rx="(look.radius || 1) + 1"
          fill="#2b1d0f"
          opacity="0.13"
        />
        <rect v-for="(b, i) in buttons" :key="i" class="line" v-bind="b" rx="1" stroke="#8f8c84" />
        <rect
          class="line"
          :width="at.w"
          :height="at.h"
          :rx="look.radius || 1"
          :fill="color"
          stroke="#2b1d0f"
          stroke-opacity="0.4"
        />
        <path v-for="m in moulding" :key="m.d" v-bind="m" />
        <path v-if="grain" class="line" :d="grain" fill="none" stroke="#6b3d14" opacity="0.22" />
        <rect
          v-if="look.mat"
          class="line"
          :x="bar"
          :y="bar"
          :width="at.w - 2 * bar"
          :height="at.h - 2 * bar"
          :fill="look.mat"
          stroke="#2b1d0f"
          stroke-opacity="0.35"
        />
        <circle
          v-if="look.knob"
          class="line"
          :cx="look.knob[0]"
          :cy="look.knob[1]"
          :r="look.knob[2]"
          fill="#fff"
          fill-opacity="0.14"
          stroke="#2b1d0f"
          stroke-opacity="0.45"
        />
        <circle
          v-for="[x, y] in look.marks || []"
          :key="x"
          class="line"
          :cx="x"
          :cy="y"
          r="2.6"
          fill="none"
          stroke="#a9a9a5"
        />
      </template>

      <!-- Boards with their connectors, joined to the panel -->
      <template v-for="(pcb, i) in at.pcbs || []" :key="`pcb${i}`">
        <path v-if="pcb.link.fpc" class="line" :d="cable(pcb)" fill="#c98a3b" stroke="#a06a26" />
        <rect
          class="line"
          :x="pcb.x"
          :y="pcb.y"
          :width="pcb.w"
          :height="pcb.h"
          rx="2"
          :fill="pcb.color"
          stroke="#0e0f11"
        />
        <template v-for="cx in [2.5, pcb.w - 2.5]" :key="cx">
          <circle
            v-for="cy in [2.5, pcb.h - 2.5]"
            :key="cy"
            :cx="pcb.x + cx"
            :cy="pcb.y + cy"
            r="1.2"
            fill="#cfa864"
          />
        </template>
        <rect
          v-for="([kind, x, y, width, height], n) in pcb.parts"
          :key="n"
          class="line"
          :x="pcb.x + x"
          :y="pcb.y + y"
          :width="width"
          :height="height"
          rx="0.8"
          v-bind="PARTS[kind]"
        />
        <template v-if="!pcb.link.fpc">
          <path
            v-for="(stroke, n) in WIRES"
            :key="stroke"
            class="wire"
            :d="wire(pcb, n)"
            :stroke="stroke"
          />
        </template>
      </template>

      <template v-for="(s, i) in screens" :key="i">
        <rect
          v-if="s.glass"
          class="line"
          :x="s.glass.x"
          :y="s.glass.y"
          :width="s.glass.w"
          :height="s.glass.h"
          rx="1"
          fill="#e9e7e0"
          stroke="#8f8a7d"
        />
        <svg :x="s.x" :y="s.y" :width="s.w" :height="s.h">
          <rect width="100%" height="100%" :fill="s.tones.sky" />
          <rect v-if="s.tone === 'bw'" width="100%" height="55%" :fill="`url(#${id}-dots)`" />
          <circle cx="72%" cy="27%" :r="Math.min(s.w, s.h) * 0.1" :fill="s.tones.sun" />
          <path
            class="line"
            :d="s.scene.far"
            :fill="s.tones.far"
            :stroke="s.tone === 'bw' ? '#262625' : 'none'"
          />
          <path :d="s.scene.near" :fill="s.tones.near" />
          <path :d="s.scene.ground" :fill="s.tones.ground" />
        </svg>
        <rect
          class="line"
          :x="s.x"
          :y="s.y"
          :width="s.w"
          :height="s.h"
          fill="none"
          stroke="#2b1d0f"
          stroke-opacity="0.45"
        />
      </template>
    </g>
  </svg>
</template>

<style scoped>
.device-art {
  display: block;
  width: 100%;
  height: auto;
}
/* Hairlines keep their width whatever the drawing's scale */
.line {
  vector-effect: non-scaling-stroke;
  stroke-width: 1;
}
.wire {
  fill: none;
  stroke-width: 1.3;
}
</style>
