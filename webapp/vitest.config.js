import { defineConfig, mergeConfig } from "vitest/config";
import viteConfig from "./vite.config.js";

// Unit tests only: the Playwright specs under e2e/ run with `npm run test:e2e`.
export default mergeConfig(
  viteConfig,
  defineConfig({
    test: {
      include: ["src/**/*.test.js"],
      // Pure modules run in node; component and store tests opt into a DOM with
      // a `// @vitest-environment jsdom` docblock.
      environment: "node",
      setupFiles: ["./src/test/setup.js"],
      // Vuetify ships its components with CSS imports, which only Vite can resolve
      server: { deps: { inline: ["vuetify"] } },
      coverage: {
        provider: "v8",
        include: ["src/**/*.{js,vue}"],
        exclude: ["src/**/*.test.js", "src/test/**"],
        reporter: ["text-summary", "text", "html", "json-summary"],
        reportsDirectory: "coverage",
      },
    },
  })
);
