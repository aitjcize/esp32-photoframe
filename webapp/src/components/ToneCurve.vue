<script setup>
import { ref, onMounted, watch, nextTick, useAttrs } from "vue";
import { dynamicRange, toneCurveAt } from "../utils/toneCurve";

defineOptions({ inheritAttrs: false });

const props = defineProps({
  params: {
    type: Object,
    required: true,
  },
  size: {
    type: Number,
    default: 200,
  },
  palette: {
    type: Object,
    default: null,
  },
  histogram: {
    type: Array,
    default: null,
  },
});

const attrs = useAttrs();
const canvasRef = ref(null);

function drawToneCurve() {
  if (!canvasRef.value) return;

  const canvas = canvasRef.value;
  const ctx = canvas.getContext("2d");
  const size = props.size;

  canvas.width = size;
  canvas.height = size;

  ctx.fillStyle = "#f5f5f5";
  ctx.fillRect(0, 0, size, size);

  // Draw histogram if available (behind everything)
  if (props.histogram && props.histogram.length === 256) {
    ctx.fillStyle = "rgba(180, 180, 180, 0.4)";
    ctx.beginPath();
    ctx.moveTo(0, size);

    for (let i = 0; i < 256; i++) {
      const x = (i / 255) * size;
      const height = props.histogram[i] * size * 0.8; // Scale to 80% of canvas height
      const y = size - height;
      ctx.lineTo(x, y);
    }

    ctx.lineTo(size, size);
    ctx.closePath();
    ctx.fill();
  }

  ctx.strokeStyle = "#e0e0e0";
  ctx.lineWidth = 1;
  for (let i = 0; i <= 4; i++) {
    const pos = (i / 4) * size;
    ctx.beginPath();
    ctx.moveTo(pos, 0);
    ctx.lineTo(pos, size);
    ctx.stroke();
    ctx.beginPath();
    ctx.moveTo(0, pos);
    ctx.lineTo(size, pos);
    ctx.stroke();
  }

  ctx.strokeStyle = "#bdbdbd";
  ctx.beginPath();
  ctx.moveTo(0, size);
  ctx.lineTo(size, 0);
  ctx.stroke();

  ctx.strokeStyle = "#1976D2";
  ctx.lineWidth = 2;
  ctx.beginPath();

  const params = props.params;
  const range = dynamicRange(params, props.palette);

  for (let x = 0; x <= size; x++) {
    const output = toneCurveAt(x / size, params, range);
    const y = size - output * size;

    if (x === 0) {
      ctx.moveTo(x, y);
    } else {
      ctx.lineTo(x, y);
    }
  }

  ctx.stroke();
}

function scheduleDraw() {
  requestAnimationFrame(() => drawToneCurve());
}

onMounted(async () => {
  await nextTick();
  scheduleDraw();
});

watch(
  () => props.params,
  async () => {
    await nextTick();
    scheduleDraw();
  },
  { deep: true }
);

watch(
  () => props.palette,
  async () => {
    await nextTick();
    scheduleDraw();
  },
  { deep: true }
);

watch(
  () => props.histogram,
  async () => {
    await nextTick();
    scheduleDraw();
  }
);
</script>

<template>
  <canvas ref="canvasRef" v-bind="attrs" />
</template>
