<script setup>
defineEmits(["install"]);

const DOCS = "https://github.com/aitjcize/esp32-photoframe/blob/main/docs";
const ESPTOOL = `${DOCS}/bloomin8.md#back-up-install-and-restore-gen-2`;

const identify = "curl http://<FRAME_IP>/deviceInfo";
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
      </li>
      <li>
        <h3>Press it once more to wake the frame</h3>
        <p>
          The port alone isn't enough: the frame must be awake too.
          <strong>Press the power button once and listen for the start-up sound</strong>, then carry
          on right away, before it goes back to sleep. Do this each time before you back up, install
          or restore.
        </p>
        <ul>
          <li>No sound? The frame was awake and has just turned off. Press once more.</li>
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
          <strong>around 5 to 10 minutes</strong>. If the browser can't connect,
          <a :href="ESPTOOL" target="_blank" rel="noopener">use esptool</a>, which has been done on
          a real Gen 2.
        </p>
      </li>
      <li>
        <h3>Install PhotoFrame</h3>
        <p>
          Pick <strong>Bloomin8 Canvas Gen 2</strong> in the
          <a href="#flash" @click.prevent="$emit('install')">web installer</a> and choose the same
          port. It takes around 4 minutes. If the browser can't connect, build it and
          <a :href="ESPTOOL" target="_blank" rel="noopener">use esptool</a>.
        </p>
        <p>
          Never upload PhotoFrame through the Bloomin8 app or the frame's own update page. It uses a
          different flash layout.
        </p>
      </li>
      <li>
        <h3>Go back to the Bloomin8 firmware</h3>
        <p>
          Turn on USB and wake the frame as in steps 1 and 2, then use
          <a href="#backup">Restore my frame</a> with your backup file. If the browser can't
          connect, <a :href="ESPTOOL" target="_blank" rel="noopener">use esptool</a>. Restoring
          takes <strong>around 5 minutes</strong>.
        </p>
      </li>
    </ol>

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
