<script setup>
import { nextTick, ref } from "vue";

// Holds back its slot until the owner says they have a backup of their frame.
defineProps({
  label: { type: String, required: true },
  // From backupAdvice() in utils/deviceCatalog.js
  advice: { type: Object, required: true },
});

const step = ref("closed"); // closed → asking → confirmed
const question = ref(null);

async function ask() {
  step.value = "asking";
  await nextTick();
  question.value?.focus();
}
</script>

<template>
  <slot v-if="step === 'confirmed'" />
  <button v-else-if="step === 'closed'" type="button" class="solid" data-test="ask" @click="ask">
    {{ label }}
  </button>
  <div v-else class="gate" role="group" aria-labelledby="backup-gate-question">
    <p id="backup-gate-question" ref="question" tabindex="-1">
      <strong>Have you backed up this {{ advice.frame }}?</strong>
      {{ advice.reason }} Your own backup file is the only way back.
    </p>
    <div class="answers">
      <button type="button" class="solid" data-test="confirm" @click="step = 'confirmed'">
        Yes, I have the backup file
      </button>
      <a href="#backup" @click="step = 'closed'">No, back up first</a>
    </div>
  </div>
</template>

<style scoped>
.gate {
  background: #f8e3cf;
  border: 1px solid #d99a66;
  border-radius: 6px;
  padding: 1rem 1.2rem;
  color: var(--ink);
  line-height: 1.55;
}
.gate p {
  margin: 0 0 0.9rem;
  outline: none;
}
.gate strong {
  display: block;
}
.answers {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 0.7rem 1.3rem;
}
.answers a {
  color: #85420f;
  font-weight: 600;
}
.solid {
  padding: 0.7rem 1.3rem;
  border-radius: 999px;
  background: var(--ink);
  color: var(--cream);
  font-weight: 600;
  cursor: pointer;
}
.solid:focus-visible {
  outline: 2px solid var(--accent-deep);
  outline-offset: 2px;
}
</style>
