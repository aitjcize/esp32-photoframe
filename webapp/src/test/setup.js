// Browser APIs jsdom lacks but Vuetify's components touch while mounting.
// Node-environment tests have no window and skip all of this.
if (typeof window !== "undefined") {
  class ResizeObserverStub {
    observe() {}
    unobserve() {}
    disconnect() {}
  }
  window.ResizeObserver ??= ResizeObserverStub;
  globalThis.ResizeObserver ??= ResizeObserverStub;
  window.IntersectionObserver ??= class {
    observe() {}
    unobserve() {}
    disconnect() {}
    takeRecords() {
      return [];
    }
  };
  window.matchMedia ??= (query) => ({
    matches: false,
    media: query,
    addEventListener() {},
    removeEventListener() {},
    addListener() {},
    removeListener() {},
  });
  window.visualViewport ??= Object.assign(new EventTarget(), { width: 1024, height: 768 });
}

// Unmount what each test mounted, so a dialog or snackbar teleported to
// <body> cannot satisfy the next test's assertions
if (typeof window !== "undefined") {
  const { afterEach } = await import("vitest");
  const { enableAutoUnmount } = await import("@vue/test-utils");
  enableAutoUnmount(afterEach);
}
