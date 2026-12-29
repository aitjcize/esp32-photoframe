<script setup>
import { computed, onBeforeUnmount, ref } from "vue";
import {
  backupName,
  closeFrame,
  loadEsptool,
  minutesLeft,
  openFrame,
  readBackup,
  writeBackup,
} from "../utils/flashBackup";

const props = defineProps({
  // Replaced in tests; esptool-js is otherwise fetched on first use
  esptool: { type: Function, default: loadEsptool },
});

const supported = "serial" in navigator;
const task = ref(null); // "backup" | "restore" while one runs
const stage = ref("");
const progress = ref(0);
const remaining = ref(null);
const error = ref("");
const done = ref("");
const saved = ref(null); // { name, url } of the last backup
const file = ref(null);
const confirmed = ref(false);

let started = 0;

let touched = false;
const percent = computed(() => Math.floor(progress.value * 100));

function pickFile(event) {
  file.value = event.target.files?.[0] || null;
  confirmed.value = false;
}

function warnBeforeLeaving(event) {
  event.preventDefault();
}

async function withFrame(name, work) {
  error.value = done.value = "";
  let port;
  try {
    port = await navigator.serial.requestPort();
  } catch {
    return; // the port list was closed
  }
  task.value = name;
  stage.value = "Connecting to the frame…";
  progress.value = 0;
  remaining.value = null;
  started = Date.now();
  window.addEventListener("beforeunload", warnBeforeLeaving);
  touched = false;
  let frame;
  try {
    frame = await openFrame(port, await props.esptool());
    done.value = await work(frame);
  } catch (e) {
    const reason = e?.message || String(e);
    if (e?.noAnswer) {
      error.value =
        `Couldn't connect to the frame: ${reason}. A Bloomin8 Canvas may be asleep: press its ` +
        "power button once, listen for the start-up sound and try again right away.";
    } else if (!frame) {
      error.value = `Couldn't connect to the frame: ${reason}`;
    } else if (name === "restore" && touched) {
      error.value =
        `The restore stopped partway: ${reason} The frame won't start until a restore ` +
        "finishes. Reconnect it and try again.";
    } else {
      error.value = reason;
    }
  } finally {
    if (frame) await closeFrame(frame);
    window.removeEventListener("beforeunload", warnBeforeLeaving);
    task.value = null;
  }
}

function report(value) {
  // The first call of a restore comes when the writing starts
  if (value === 0) started = Date.now();
  touched = true;
  progress.value = value;
  remaining.value = minutesLeft(value, Date.now() - started);
}

function save() {
  const link = document.createElement("a");
  link.href = saved.value.url;
  link.download = saved.value.name;
  link.click();
}

function forgetSaved() {
  if (saved.value) URL.revokeObjectURL(saved.value.url);
  saved.value = null;
}

const backup = () =>
  withFrame("backup", async (frame) => {
    const total = frame.size / 0x100000;
    stage.value = `Checking which parts of the ${total} MB memory hold data…`;
    const image = await readBackup(frame, report, (bytes) => {
      started = Date.now(); // the check says nothing about the reading speed
      stage.value =
        bytes < frame.size
          ? `Reading ${(bytes / 0x100000).toFixed(1)} MB of data. The rest of the ${total} MB is blank…`
          : `Reading ${total} MB of data…`;
    });
    forgetSaved();
    saved.value = {
      name: backupName(frame),
      url: URL.createObjectURL(new Blob([image], { type: "application/octet-stream" })),
    };
    save();
    return "Backup complete and checked. Make sure the file is in your downloads.";
  });

const restore = () =>
  withFrame("restore", async (frame) => {
    const image = new Uint8Array(await file.value.arrayBuffer());
    stage.value = "Writing your backup. Don't unplug the frame…";
    await writeBackup(frame, image, file.value.name, report);
    confirmed.value = false;
    return "Restored and checked. If the frame doesn't restart by itself, press its power or reset button.";
  });

onBeforeUnmount(forgetSaved);
</script>

<template>
  <div class="backup">
    <div class="who">
      <p>
        <strong>Bloomin8 Canvas: always back up first.</strong> Bloomin8's firmware downloads
        contain only the app, not everything a frame needs to start again after PhotoFrame has
        replaced it. Without your own backup there is no way back.
      </p>
      <p>
        <strong>paperlesspaper OpenPaper 7: always back up first.</strong> The frame's memory holds
        the certificates it uses to reach their service, and only paperlesspaper can issue new ones.
      </p>
      <p>
        <strong>PicPak: always back up first.</strong> There is no firmware download, and the
        frame's memory holds its serial number. To connect it, hold the button while you plug in the
        USB-C cable. Once PhotoFrame is installed, run it from the battery or a charger: on a
        computer it can restart over and over.
      </p>
      <p>
        <strong>Other frames: a good idea, but less critical.</strong> Most makers, such as Seeed
        Studio, let you reinstall their firmware from a web page. Check that yours does before you
        skip the backup.
      </p>
      <p id="canvas-usb">
        <strong>Bloomin8 Canvas Gen 2: connect it like this, each time.</strong>
      </p>
      <ol aria-labelledby="canvas-usb">
        <li>
          Plug in the USB-C cable. To restore, choose your backup file and tick the box below now.
        </li>
        <li>Press the power button <strong>4 times</strong>. This turns on the USB port.</li>
        <li>
          Press it <strong>once more</strong> to wake the frame. You should hear the start-up sound.
          If you don't, press it once again.
        </li>
        <li>
          Right away, click <strong>Back up my frame</strong> or <strong>Restore my frame</strong>
          below, and pick the port that has just appeared.
        </li>
      </ol>
    </div>
    <div class="backup-grid">
      <section class="backup-card">
        <h4>Back up</h4>
        <p>
          Save everything in the frame's memory, including the firmware it came with, to a file on
          this computer. Do this <strong>before</strong> you install PhotoFrame. Nothing is
          uploaded.
        </p>
        <p class="time">
          <strong>Takes around 5 to 10 minutes.</strong> Keep the frame plugged in and this tab
          open. A frame with many photos in its internal memory can take longer.
        </p>
        <button
          type="button"
          class="action"
          data-test="backup"
          :disabled="!supported || task !== null"
          @click="backup"
        >
          Back up my frame
        </button>
        <p v-if="saved" class="note">
          <button type="button" class="text-button" @click="save">Save the file again</button>
        </p>
      </section>

      <section class="backup-card">
        <h4>Restore</h4>
        <p>
          Put a backup back on the frame it came from. This replaces the firmware, the settings and
          any photos in the frame's internal memory.
        </p>
        <label class="file">
          <span>Backup file</span>
          <input type="file" accept=".bin" :disabled="task !== null" @change="pickFile" />
        </label>
        <label class="confirm">
          <input v-model="confirmed" type="checkbox" :disabled="!file || task !== null" />
          <span>I made this backup from this frame</span>
        </label>
        <p class="time">
          <strong>Takes around 5 minutes.</strong> Don't unplug the frame or close this tab.
        </p>
        <button
          type="button"
          class="action"
          data-test="restore"
          :disabled="!supported || !file || !confirmed || task !== null"
          @click="restore"
        >
          Restore my frame
        </button>
      </section>
    </div>

    <div v-if="task" class="running">
      <div class="running-text">
        <span role="status">{{ stage }}</span>
        <span v-if="progress > 0"
          >{{ percent }}%<template v-if="remaining"
            >, about {{ remaining }} min left</template
          ></span
        >
      </div>
      <progress :value="progress" max="1" :aria-label="stage"></progress>
      <p class="note">
        Keep this tab open, the computer awake and the frame plugged in until this finishes.
      </p>
    </div>
    <p v-if="error" class="message message-error" role="alert">{{ error }}</p>
    <p v-if="done" class="message message-done" role="status">{{ done }}</p>

    <p v-if="!supported" class="note">
      Backing up needs Chrome, Edge or Opera on a computer: this browser can't use USB devices.
    </p>
    <p class="note">
      Keep the file private. It holds your WiFi password and the frame maker's firmware, so don't
      share it, and never restore one from someone else's frame. We don't host manufacturers'
      firmware: your own backup is the way back.
    </p>
  </div>
</template>

<style scoped>
.backup {
  display: grid;
  gap: 1.2rem;
  color: var(--ink-2);
  line-height: 1.6;
}
.backup p {
  margin: 0;
}
.backup-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(min(300px, 100%), 1fr));
  gap: 1.1rem;
}
.backup-card {
  display: flex;
  flex-direction: column;
  align-items: flex-start;
  gap: 1rem;
  background: var(--paper-soft);
  border: 1px solid var(--rule);
  border-radius: 6px;
  padding: clamp(1.3rem, 3vw, 1.8rem);
}
h4 {
  font-family: var(--serif);
  font-size: 1.35rem;
  font-weight: 500;
  line-height: 1.2;
  color: var(--ink);
  margin: 0;
}
.action {
  margin-top: auto;
  padding: 0.7rem 1.3rem;
  border-radius: 999px;
  background: var(--ink);
  color: var(--cream);
  font-weight: 600;
  cursor: pointer;
}
.action:disabled {
  opacity: 0.4;
  cursor: not-allowed;
}
.action:focus-visible,
.text-button:focus-visible {
  outline: 2px solid var(--accent-deep);
  outline-offset: 2px;
}
.text-button {
  color: var(--accent-deep);
  text-decoration: underline;
  cursor: pointer;
}
.who {
  display: grid;
  gap: 0.6rem;
  max-width: 75ch;
}
.who ol {
  margin: 0;
  padding-left: 1.4rem;
  list-style: decimal;
  display: grid;
  gap: 0.3rem;
}
.who strong {
  color: var(--ink);
}
.time {
  background: #f8e3cf;
  border-radius: 6px;
  padding: 0.7rem 0.9rem;
  font-size: 0.92rem;
  color: var(--ink);
}
.file {
  display: grid;
  gap: 0.3rem;
  max-width: 100%;
  font-size: 0.9rem;
}
.file span {
  font-weight: 600;
}
.file input {
  max-width: 100%;
}
.confirm {
  display: flex;
  align-items: baseline;
  gap: 0.5rem;
  font-size: 0.9rem;
}
.running-text {
  display: flex;
  justify-content: space-between;
  gap: 1rem;
  font-weight: 600;
  color: var(--ink);
}
progress {
  width: 100%;
  height: 0.6rem;
  accent-color: var(--accent-deep);
}
.message {
  border-radius: 6px;
  padding: 0.9rem 1.1rem;
  color: var(--ink);
  overflow-wrap: anywhere;
}
.message-error {
  background: #f8dcd3;
  border: 1px solid #c97a62;
}
.message-done {
  background: #dfe8d3;
  border: 1px solid #93ad80;
}
.backup .note {
  font-size: 0.86rem;
  color: var(--ink-3);
}
</style>
