import { execFileSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { isDevice, test } from "./support/fixtures.js";

// Only the release suite may replace NVS, even temporarily.
if (isDevice && process.env.E2E_RELEASE === "1") {
  test.use({ trace: "off" });
  test("provision the E1002 over Bluetooth and restore NVS @device", async () => {
    // The helper bounds discovery and provisioning. Never time out its restore.
    test.setTimeout(0);
    execFileSync(
      "uv",
      [
        "run",
        "--python",
        "3.12",
        "--with-requirements",
        "ble-requirements.txt",
        "python",
        "-u",
        "ble_setup.py",
      ],
      { cwd: fileURLToPath(new URL("./support/", import.meta.url)), stdio: "inherit" }
    );
  });
}
