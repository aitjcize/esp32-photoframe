import { execFileSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { isDevice, test } from "./support/fixtures.js";

// For a frame with a built-in wake radio (Bloomin8 Gen 2), not for the release
// suite, which runs on the E1002. See README.md.
if (isDevice && process.env.E2E_BLE_WAKE === "1") {
  test("a sleeping frame wakes over Bluetooth @device", () => {
    test.setTimeout(240_000);
    const script = fileURLToPath(new URL("./support/ble_wake.py", import.meta.url));
    execFileSync(
      "uv",
      ["run", "--no-project", "--python", "3.12", "--with", "bleak==3.1.0", "python", script],
      { stdio: "inherit", timeout: 220_000 }
    );
  });
}
