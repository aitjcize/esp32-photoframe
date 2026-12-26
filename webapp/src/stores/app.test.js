import { beforeEach, describe, expect, it, vi } from "vitest";
import { createPinia, setActivePinia } from "pinia";
import { useAppStore } from "./app.js";
import { fakeFetch, textResponse } from "../test/fakeFetch.js";

const SD_INFO = { sdcard_inserted: true, has_flash_storage: false, display_type: "spectra6" };

function storeWith(routes, systemInfo = SD_INFO) {
  const fetch = fakeFetch(routes);
  vi.stubGlobal("fetch", fetch);
  const store = useAppStore();
  store.systemInfo = { ...store.systemInfo, ...systemInfo };
  return { store, fetch };
}

beforeEach(() => {
  setActivePinia(createPinia());
  vi.unstubAllGlobals();
  vi.spyOn(console, "log").mockImplementation(() => {});
  vi.spyOn(console, "error").mockImplementation(() => {});
});

describe("display type", () => {
  it.each([
    ["spectra6", false, 16],
    ["gc16", true, 16],
    ["gc4", true, 4],
    [undefined, false, 16],
  ])("%s: grayscale %s with %i gray levels", (displayType, gray, levels) => {
    const store = useAppStore();
    store.systemInfo = { ...store.systemInfo, display_type: displayType };
    expect(store.isGrayscale).toBe(gray);
    expect(store.grayLevels).toBe(levels);
  });
});

describe("sortedAlbums", () => {
  it("puts Default first and the rest in alphabetical order", () => {
    const store = useAppStore();
    store.albums = [{ name: "zoo" }, { name: "Beach" }, { name: "Default" }, { name: "alps" }];
    expect(store.sortedAlbums.map((a) => a.name)).toEqual(["Default", "alps", "Beach", "zoo"]);
    // the store's own list keeps the frame's order
    expect(store.albums[0].name).toBe("zoo");
  });
});

describe("loadBatteryStatus", () => {
  it("maps the frame's fields", async () => {
    const { store } = storeWith({
      "GET /api/battery": {
        battery_level: 42,
        battery_voltage: 3900,
        charging: true,
        usb_connected: true,
        battery_connected: true,
      },
    });
    await store.loadBatteryStatus();
    expect(store.battery).toEqual({ connected: true, level: 42, voltage: 3900, charging: true });
  });

  it.each([
    ["an HTML page (a dev server without a frame)", textResponse("<html>", 200)],
    ["an error", textResponse("System is still initializing", 503)],
    ["a network failure", new TypeError("Failed to fetch")],
  ])("keeps the previous reading on %s", async (_name, answer) => {
    const { store } = storeWith({ "GET /api/battery": answer });
    const previous = { connected: true, level: 77, voltage: 4012, charging: false };
    store.battery = { ...previous };
    await store.loadBatteryStatus();
    expect(store.battery).toEqual(previous);
  });
});

describe("loadAlbums", () => {
  it("lists the frame's albums", async () => {
    const albums = [
      { name: "Default", enabled: true },
      { name: "Trip", enabled: false },
    ];
    const { store } = storeWith({ "GET /api/albums": albums });
    await store.loadAlbums();
    expect(store.albums).toEqual(albums);
    expect(store.loading.albums).toBe(false);
  });

  it("does not ask a frame without storage, and shows just Default", async () => {
    const { store, fetch } = storeWith({}, { sdcard_inserted: false, has_flash_storage: false });
    await store.loadAlbums();
    expect(fetch).not.toHaveBeenCalled();
    expect(store.albums).toEqual([{ name: "Default", enabled: true, image_count: 0 }]);
  });

  it("asks a frame with flash storage", async () => {
    const { store } = storeWith(
      { "GET /api/albums": [{ name: "Default", enabled: true }] },
      { sdcard_inserted: false, has_flash_storage: true }
    );
    await store.loadAlbums();
    expect(store.albums).toEqual([{ name: "Default", enabled: true }]);
  });

  it.each([
    ["Storage not found", textResponse("Storage not found", 404)],
    ["a network failure", new TypeError("Failed to fetch")],
  ])("falls back to Default on %s", async (_name, answer) => {
    const { store } = storeWith({ "GET /api/albums": answer });
    await store.loadAlbums();
    expect(store.albums).toEqual([{ name: "Default", enabled: true, image_count: 0 }]);
    expect(store.loading.albums).toBe(false);
  });
});

describe("loadImages / selectAlbum", () => {
  it("lists one album's pictures, the name URL-encoded", async () => {
    const images = [{ filename: "a.png", album: "Trips & Hikes", thumbnail: "a.jpg" }];
    const { store, fetch } = storeWith({ "GET /api/images": images });
    store.selectAlbum("Trips & Hikes");
    expect(store.selectedAlbum).toBe("Trips & Hikes");
    await vi.waitFor(() => expect(store.images).toEqual(images));
    expect(fetch.calls[0].query).toEqual({ album: "Trips & Hikes" });
  });

  it("empties the list when the album cannot be read", async () => {
    const { store } = storeWith({
      "GET /api/images": textResponse("Failed to open album directory", 500),
    });
    store.images = [{ filename: "stale.png" }];
    await store.loadImages("Gone");
    expect(store.images).toEqual([]);
  });

  it("lists nothing on a frame without storage", async () => {
    const { store, fetch } = storeWith({}, { sdcard_inserted: false, has_flash_storage: false });
    await store.loadImages("Default");
    expect(store.images).toEqual([]);
    expect(fetch).not.toHaveBeenCalled();
  });
});

describe("album changes", () => {
  it("creates an album with a trimmed name and reloads the list", async () => {
    let albums = [{ name: "Default", enabled: true }];
    const { store } = storeWith({
      "POST /api/albums": ({ body }) => {
        albums = [...albums, { name: body.name, enabled: true }];
        return { status: "success" };
      },
      "GET /api/albums": () => albums,
    });
    expect(await store.createAlbum("  Garden ")).toBe(true);
    expect(store.albums.map((a) => a.name)).toEqual(["Default", "Garden"]);
  });

  it.each([
    ["refused", textResponse("Invalid album name", 400)],
    ["unreachable", new TypeError("Failed to fetch")],
  ])("reports a create the frame %s", async (_name, answer) => {
    const { store } = storeWith({ "POST /api/albums": answer });
    expect(await store.createAlbum("a/b")).toBe(false);
  });

  it("deleting the selected album selects Default", async () => {
    const { store, fetch } = storeWith({
      "DELETE /api/albums": { status: "success" },
      "GET /api/albums": [{ name: "Default", enabled: true }],
      "GET /api/system-info": { ...SD_INFO, storage_used: 1 },
      "GET /api/images": [],
    });
    store.selectedAlbum = "Old Trip";
    expect(await store.deleteAlbum("Old Trip")).toBe(true);
    expect(fetch.to("DELETE /api/albums")[0].query).toEqual({ name: "Old Trip" });
    expect(store.selectedAlbum).toBe("Default");
    expect(store.systemInfo.storage_used).toBe(1);
  });

  it("deleting another album keeps the selection", async () => {
    const { store } = storeWith({
      "DELETE /api/albums": { status: "success" },
      "GET /api/albums": [],
      "GET /api/system-info": SD_INFO,
    });
    store.selectedAlbum = "Keep";
    await store.deleteAlbum("Other");
    expect(store.selectedAlbum).toBe("Keep");
  });

  it("a refused delete changes nothing", async () => {
    const { store } = storeWith({ "DELETE /api/albums": textResponse("Invalid album name", 400) });
    store.selectedAlbum = "Trip";
    store.albums = [{ name: "Trip", enabled: true }];
    expect(await store.deleteAlbum("Trip")).toBe(false);
    expect(store.selectedAlbum).toBe("Trip");
    expect(store.albums).toEqual([{ name: "Trip", enabled: true }]);
  });

  it("toggles auto-rotation and reloads only when the frame agrees", async () => {
    const { store, fetch } = storeWith({
      "PUT /api/albums/enabled": { status: "success" },
      "GET /api/albums": [{ name: "Trip", enabled: false }],
    });
    await store.toggleAlbumEnabled("Trip", false);
    expect(fetch.to("PUT /api/albums/enabled")[0]).toMatchObject({
      query: { name: "Trip" },
      body: { enabled: false },
    });
    expect(store.albums).toEqual([{ name: "Trip", enabled: false }]);

    const refused = storeWith({ "PUT /api/albums/enabled": textResponse("x", 500) });
    await refused.store.toggleAlbumEnabled("Trip", true);
    expect(refused.fetch.to("GET /api/albums")).toEqual([]);
  });
});

describe("pictures", () => {
  it("deletes album/filename and refreshes the selected album and storage", async () => {
    const { store, fetch } = storeWith({
      "POST /api/delete": { status: "success" },
      "GET /api/images": [],
      "GET /api/system-info": SD_INFO,
    });
    store.selectedAlbum = "Trip";
    expect(await store.deleteImages("Trip", ["x.png"])).toEqual({ done: ["x.png"], message: null });
    expect(fetch.to("POST /api/delete")[0].body).toEqual({ filepath: "Trip/x.png" });
    expect(fetch.to("GET /api/images")[0].query).toEqual({ album: "Trip" });
    expect(fetch.to("GET /api/system-info")).toHaveLength(1);
  });

  it("a refused delete refreshes nothing", async () => {
    const { store, fetch } = storeWith({
      "POST /api/delete": textResponse("File not found", 404),
    });
    expect(await store.deleteImages("Trip", ["gone.png"])).toEqual({
      done: [],
      message: "File not found",
    });
    expect(fetch.calls.map((c) => `${c.method} ${c.path}`)).toEqual(["POST /api/delete"]);
  });

  it.each([
    ["displayImage", "POST /api/display", (s) => s.displayImage("A", "b.png")],
    ["rotateNow", "POST /api/rotate", (s) => s.rotateNow()],
  ])("%s says why the frame did not", async (_name, route, act) => {
    const message = "Display is currently updating, please wait";
    const answers = [
      [{ status: "success" }, null],
      [new Response(JSON.stringify({ status: "busy", message }), { status: 503 }), message],
      [new TypeError("Failed to fetch"), "the frame did not answer"],
    ];
    for (const [answer, why] of answers) {
      setActivePinia(createPinia());
      expect(await act(storeWith({ [route]: answer }).store)).toBe(why);
    }
  });

  it("moves album/filename into another album and refreshes the selected album", async () => {
    const { store, fetch } = storeWith({
      "POST /api/move": { status: "success", filepath: "Home/x.png" },
      "GET /api/images": [],
    });
    store.selectedAlbum = "Trip";
    expect(await store.moveImages("Trip", ["x.png"], "Home")).toEqual({
      done: ["x.png"],
      message: null,
    });
    expect(fetch.to("POST /api/move")[0].body).toEqual({ filepath: "Trip/x.png", album: "Home" });
    expect(fetch.to("GET /api/images")[0].query).toEqual({ album: "Trip" });
  });

  it("a refused move says why and refreshes nothing", async () => {
    const { store, fetch } = storeWith({
      "POST /api/move": textResponse("That album has an image of the same name", 409),
    });
    expect(await store.moveImages("Trip", ["x.png"], "Home")).toEqual({
      done: [],
      message: "That album has an image of the same name",
    });
    expect(fetch.calls.map((c) => `${c.method} ${c.path}`)).toEqual(["POST /api/move"]);
  });

  it("moves the others past one refused, and stops once the frame is gone", async () => {
    const { store, fetch } = storeWith({
      "POST /api/move": (call) => {
        if (call.body.filepath === "Trip/b.png") return textResponse("Same name", 409);
        if (call.body.filepath === "Trip/d.png") throw new TypeError("Failed to fetch");
        return { status: "success" };
      },
      "GET /api/images": [],
    });
    store.selectedAlbum = "Trip";
    const at = [];
    const names = ["a.png", "b.png", "c.png"];
    expect(await store.moveImages("Trip", names, "Home", (i) => at.push(i))).toEqual({
      done: ["a.png", "c.png"],
      message: "Same name",
    });
    expect(at).toEqual([0, 1, 2]);
    // The album is read once, not after each
    expect(fetch.to("GET /api/images")).toHaveLength(1);

    expect(await store.moveImages("Trip", ["d.png", "e.png"], "Home")).toEqual({
      done: [],
      message: "The frame did not answer",
    });
    expect(fetch.to("POST /api/move")).toHaveLength(4);
  });

  it("displays album/filename", async () => {
    const { store, fetch } = storeWith({ "POST /api/display": { status: "success" } });
    expect(await store.displayImage("A", "b.png")).toBeNull();
    expect(fetch.calls[0].body).toEqual({ filepath: "A/b.png" });
  });
});

describe("device actions", () => {
  it.each([
    ["enterSleep", "POST /api/sleep"],
    ["keepAlive", "POST /api/keep_alive"],
  ])("%s says whether the frame answered", async (action, route) => {
    const ok = storeWith({ [route]: { status: "success" } });
    expect(await ok.store[action]()).toBe(true);

    setActivePinia(createPinia());
    const failed = storeWith({ [route]: textResponse("Bad Gateway", 502) });
    expect(await failed.store[action]()).toBe(false);

    setActivePinia(createPinia());
    const asleep = storeWith({ [route]: new TypeError("Failed to fetch") });
    expect(await asleep.store[action]()).toBe(false);
  });

  it("keepAlive asks nothing of a frame that moved to another network (#90)", async () => {
    const { store, fetch } = storeWith({ "POST /api/keep_alive": new TypeError("gone") });
    store.frameMoved = true;
    expect(await store.keepAlive()).toBe(true);
    expect(fetch.to("POST /api/keep_alive")).toHaveLength(0);
  });

  it("loadSystemInfo replaces the info and keeps it when the frame fails", async () => {
    const { store } = storeWith({ "GET /api/system-info": { version: "v9", width: 1 } });
    await store.loadSystemInfo();
    expect(store.systemInfo).toEqual({ version: "v9", width: 1 });

    setActivePinia(createPinia());
    const failed = storeWith({ "GET /api/system-info": textResponse("x", 500) });
    await failed.store.loadSystemInfo();
    expect(failed.store.systemInfo.version).toBe("v1.0");
    expect(failed.store.loading.systemInfo).toBe(false);
  });
});
