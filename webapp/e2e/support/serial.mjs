// Resets the frame through FRAME_SERIAL with esptool, to wake it from deep
// sleep. Needs a USB-to-UART bridge: the chip's own USB is off while asleep.
import { execFileSync } from "node:child_process";

export const FRAME_SERIAL = process.env.FRAME_SERIAL || "";

// Returns esptool's output
export function resetFrame() {
  return execFileSync(
    process.env.ESPTOOL || "esptool",
    ["--port", FRAME_SERIAL, "--after", "hard-reset", "read-mac"],
    { encoding: "utf8", stdio: "pipe", timeout: 60_000 }
  );
}

// Whether esptool reached the chip through its own USB, which can't wake it
export function isNativeUsb(report) {
  return /USB mode:\s*USB-(Serial\/JTAG|OTG)/i.test(report);
}

// Waits until the frame answers at `url` again
export async function waitForFrame(url, timeoutMs = 120_000) {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    try {
      const res = await fetch(`${url}/api/system-info`, { signal: AbortSignal.timeout(3000) });
      if (res.ok) {
        return;
      }
    } catch {
      // still booting
    }
    if (Date.now() > deadline) {
      throw new Error(`the frame at ${url} didn't come back after a reset`);
    }
    await new Promise((resolve) => setTimeout(resolve, 2000));
  }
}

// Whether the frame answers at `url` now
export async function frameAnswers(url) {
  try {
    return (await fetch(`${url}/api/system-info`, { signal: AbortSignal.timeout(3000) })).ok;
  } catch {
    return false;
  }
}

// Waits out a cold boot's update check, which starts up to 15 s after the
// frame answers (the saved status can't tell). False if it never ends.
export async function bootUpdateCheckDone(request) {
  await new Promise((resolve) => setTimeout(resolve, 40_000));
  const deadline = Date.now() + 60_000;
  while (Date.now() < deadline) {
    const res = await request.get("/api/ota/status").catch(() => null);
    if (res?.ok() && (await res.json()).state !== "checking") {
      return true;
    }
    await new Promise((resolve) => setTimeout(resolve, 2000));
  }
  return false;
}
