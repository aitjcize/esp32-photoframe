<script setup>
import BackupGate from "./BackupGate.vue";

defineEmits(["install"]);

const DOCS = "https://github.com/aitjcize/esp32-photoframe/blob/main/docs";

const identify = "curl http://<FRAME_IP>/deviceInfo";

const build = `git clone https://github.com/aitjcize/esp32-photoframe.git
cd esp32-photoframe
./build.py --board bloomin8_133_gen2 --fullclean`;

const tool = "esptool --port $PORT --chip esp32c5 --connect-attempts 15";
const flash = `cd build
${tool} write-flash @flash_args`;
const security = `${tool} get-security-info`;
const backup = `${tool} read-flash 0 ALL backup.bin`;
const restore = `${tool} write-flash 0 backup.bin`;
</script>

<template>
  <div class="guide">
    <div class="warning" role="note">
      <strong>Experimental: you could be left with a frame that doesn't start.</strong>
      PhotoFrame has only been started on one Gen 2. <b>Back up your own frame first.</b> Bloomin8's
      firmware downloads contain only the app, not the rest of what the frame needs to start, so
      your backup is the only way back. We can't give you a copy.
    </div>

    <div>
      <h3>Check that yours is a Gen 2</h3>
      <p>
        While the frame is awake on your WiFi, ask it and look at <code>board_model</code>. It must
        say <code>bloomin8_c5_v2</code>:
      </p>
      <pre><code>{{ identify }}</code></pre>
      <p class="small">
        Any other answer: stop here. This firmware is not for your frame, even if it is a 13.3"
        Canvas.
      </p>
    </div>

    <ol class="steps" data-test="gen2">
      <li>
        <h3>Press the power button 4 times to turn on USB</h3>
        <p>
          Take out the SD card and plug in the USB-C cable. The frame's USB data connection is off
          until you <strong>press the power button 4 times</strong>. A new serial port then appears
          on your computer.
        </p>
        <ul>
          <li>Port there, but no answer? The frame is asleep: press the power button once.</li>
          <li>Port gone? The reset button turns USB off. Press the power button 4 times again.</li>
          <li>
            Don't hold the power button for 10 seconds twice: on the Bloomin8 firmware that formats
            the SD card and erases the settings.
          </li>
        </ul>
      </li>
      <li>
        <h3>Back up your frame</h3>
        <p>
          Use <a href="#backup">Back up my frame</a> above and pick the new port. It takes
          <strong>around 11 minutes</strong>. Nobody has tried this frame from the browser yet. If
          it can't connect, <a href="#bloomin8-esptool">use esptool</a>, which has been done on a
          real Gen 2.
        </p>
      </li>
      <li>
        <h3>Install PhotoFrame</h3>
        <p>
          Pick <strong>Bloomin8 Canvas Gen 2</strong> in the
          <a href="#flash" @click.prevent="$emit('install')">web installer</a> and choose the same
          port. It takes around 4 minutes. Installing from the browser hasn't been tried on this
          frame yet; if it can't connect, build it and <a href="#bloomin8-esptool">use esptool</a>.
        </p>
        <p>
          Never upload PhotoFrame through the Bloomin8 app or the frame's own update page. It uses a
          different flash layout.
        </p>
      </li>
      <li>
        <h3>Go back to the Bloomin8 firmware</h3>
        <p>
          Turn on USB as in step 1, then use <a href="#backup">Restore my frame</a> with your backup
          file. If the browser can't connect, <a href="#bloomin8-esptool">use esptool</a>. Restoring
          takes <strong>around 11 minutes</strong>; it has not been tried on a real Canvas yet.
        </p>
      </li>
    </ol>

    <div id="bloomin8-esptool" class="anchor-target">
      <h3>Using esptool on Gen 2</h3>
      <p>
        <code>$PORT</code> is <code>/dev/cu.wchusbserial…</code> on macOS and
        <code>/dev/ttyACM…</code> or <code>/dev/ttyUSB…</code> on Linux. You need esptool v5. Leave
        the speed at its default: faster reads fail on this frame. "No serial data received" means
        the frame is off: press the power button once and try again.
      </p>
      <p>Check that Secure Boot and Flash Encryption are both disabled. If not, stop.</p>
      <pre><code>{{ security }}</code></pre>
      <p>
        Back up all 16 MB. This takes around 25 minutes; the website is faster because it skips the
        blank parts.
      </p>
      <pre><code>{{ backup }}</code></pre>
      <p>
        Build and flash PhotoFrame with ESP-IDF (<a
          :href="`${DOCS}/DEV.md`"
          target="_blank"
          rel="noopener"
          >setup</a
        >). Flashing takes around 4 minutes:
      </p>
      <BackupGate label="Show the build and flash commands">
        <pre><code>{{ build }}</code></pre>
        <pre><code>{{ flash }}</code></pre>
      </BackupGate>
      <p>Restore, also around 11 minutes:</p>
      <pre><code>{{ restore }}</code></pre>
    </div>

    <p class="small">
      Technical details:
      <a :href="`${DOCS}/bloomin8.md`" target="_blank" rel="noopener">Bloomin8 hardware notes</a>.
      Tried it? Please
      <a href="https://github.com/aitjcize/esp32-photoframe/issues" target="_blank" rel="noopener"
        >tell us how it went</a
      >.
    </p>
  </div>
</template>

<style scoped>
.guide {
  display: grid;
  grid-template-columns: minmax(0, 1fr);
  gap: 2.2rem;
  max-width: 820px;
  line-height: 1.6;
  color: var(--ink-2);
}
.guide p {
  margin: 0 0 0.8rem;
}
.steps li > button + p,
.steps li > .gate + p {
  margin-top: 0.9rem;
}
.guide a {
  color: var(--accent-deep);
}
h3 {
  font-family: var(--serif);
  font-size: 1.35rem;
  font-weight: 500;
  line-height: 1.25;
  color: var(--ink);
  margin: 0 0 0.6rem;
}
.warning {
  background: #f8e3cf;
  border: 1px solid #d99a66;
  border-radius: 6px;
  padding: 1.1rem 1.3rem;
  color: var(--ink);
}
.warning strong {
  display: block;
}
code {
  font-family: ui-monospace, "SF Mono", monospace;
  font-size: 0.86em;
  background: var(--paper-deep);
  padding: 0.1em 0.35em;
  border-radius: 3px;
  overflow-wrap: anywhere;
}
pre {
  background: var(--espresso);
  color: var(--cream);
  border-radius: 6px;
  padding: 0.9rem 1.1rem;
  margin: 0 0 0.9rem;
  overflow-x: auto;
  line-height: 1.7;
}
pre code {
  background: none;
  color: inherit;
  padding: 0;
  overflow-wrap: normal;
}
.steps {
  list-style: none;
  counter-reset: step;
  margin: 0;
  padding: 0;
  display: grid;
  grid-template-columns: minmax(0, 1fr);
  gap: 1.8rem;
}
.steps > li {
  counter-increment: step;
  position: relative;
  padding-left: 3rem;
}
.steps > li::before {
  content: counter(step);
  position: absolute;
  left: 0;
  top: -0.15rem;
  width: 2rem;
  height: 2rem;
  display: grid;
  place-items: center;
  border: 1px solid var(--accent);
  border-radius: 50%;
  font-family: var(--serif);
  color: var(--accent-deep);
}
.steps ul {
  margin: 0;
  padding-left: 1.2rem;
  display: grid;
  gap: 0.35rem;
}
.anchor-target {
  scroll-margin-top: 5rem;
}
.guide .small {
  font-size: 0.86rem;
  color: var(--ink-3);
  margin: 0;
}
@media (max-width: 560px) {
  .steps > li {
    padding-left: 0;
  }
  .steps > li::before {
    position: static;
    margin-bottom: 0.6rem;
  }
}
</style>
