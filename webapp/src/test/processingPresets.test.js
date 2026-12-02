// The frame's default processing settings must be epaper-image-convert's
// presets: balanced on a color panel, grayscale on a grayscale one. The
// fixture is the contract; the firmware's host tests
// (host_tests/test_settings_store.cpp) check processing_settings_get_defaults()
// against it, and this checks the library.
import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { getDefaultParams, getPreset } from "@aitjcize/epaper-image-convert";

const fixture = JSON.parse(
  readFileSync(new URL("../../../host_tests/fixtures/processing_presets.json", import.meta.url))
);

// A preset over the library's default parameters: what applying it leaves
function presetParams(name) {
  // eslint-disable-next-line no-unused-vars
  const { name: _n, title, description, ...params } = getPreset(name);
  return { ...getDefaultParams(), ...params };
}

describe("the frame's default processing settings", () => {
  it.each(["balanced", "grayscale"])("are the library's %s preset", (name) => {
    expect(presetParams(name)).toEqual(fixture[name]);
  });

  it("balanced is the library's default", () => {
    expect(getDefaultParams()).toEqual(fixture.balanced);
  });
});
