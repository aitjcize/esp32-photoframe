// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import AlbumGallery from "./AlbumGallery.vue";
import { useAppStore } from "../stores";
import { fakeFetch, textResponse } from "../test/fakeFetch.js";
import { flushPromises, mountApp } from "../test/mount.js";

const IMAGES = [
  { filename: "a b.png", album: "Trips & Hikes", thumbnail: "a b.jpg" },
  { filename: "raw.epdgz", album: "Trips & Hikes" },
];

function mounted(routes = {}) {
  const fetch = fakeFetch(routes);
  vi.stubGlobal("fetch", fetch);
  const wrapper = mountApp(AlbumGallery, { attachTo: document.body });
  const store = useAppStore();
  store.systemInfo = { ...store.systemInfo, sdcard_inserted: true };
  store.albums = [
    { name: "Trips & Hikes", enabled: false },
    { name: "Default", enabled: true },
  ];
  store.selectedAlbum = "Trips & Hikes";
  store.images = IMAGES;
  return { wrapper, store, fetch };
}

const buttonNamed = (name) =>
  [...document.querySelectorAll("button")].find((b) => b.textContent.trim() === name);

afterEach(() => {
  vi.unstubAllGlobals();
});

describe("AlbumGallery", () => {
  it("lists Default first and offers no delete for it", async () => {
    const { wrapper } = mounted();
    await flushPromises();
    const chips = wrapper.findAll(".album-chip");
    expect(chips.map((c) => c.find(".album-name").text())).toEqual(["Default", "Trips & Hikes"]);
    expect(chips[0].findAll("button")).toHaveLength(0);
    expect(chips[1].findAll("button")).toHaveLength(1);
  });

  it("loads thumbnails by album/name, URL-encoded", async () => {
    const { wrapper } = mounted();
    await flushPromises();
    expect(wrapper.findComponent({ name: "VImg" }).props("src")).toBe(
      "/api/image?filepath=Trips%20%26%20Hikes%2Fa%20b.jpg"
    );
  });

  it("names a picture that has no thumbnail", async () => {
    const { wrapper } = mounted();
    await flushPromises();
    expect(wrapper.text()).toContain("raw.epdgz");
  });

  it("says when an album is empty", async () => {
    const { wrapper, store } = mounted();
    store.images = [];
    await flushPromises();
    expect(wrapper.text()).toContain("No images in this album.");
  });

  it("clicking an album name selects it and loads its pictures", async () => {
    const { wrapper, store, fetch } = mounted({ "GET /api/images": [] });
    await flushPromises();
    await wrapper.findAll(".album-name")[0].trigger("click");
    await flushPromises();
    expect(store.selectedAlbum).toBe("Default");
    expect(fetch.to("GET /api/images")[0].query).toEqual({ album: "Default" });
  });

  it("keeps the new-album dialog open with a hint when the frame refuses", async () => {
    mounted({ "POST /api/albums": textResponse("Invalid album name", 400) });
    await flushPromises();
    buttonNamed("New album").click();
    await flushPromises();
    const input = document.querySelector(".v-dialog input");
    input.value = "a/b";
    input.dispatchEvent(new Event("input"));
    await flushPromises();
    buttonNamed("Create").click();
    await flushPromises();
    expect(document.body.textContent).toContain("must not contain a slash");
    expect(document.querySelector(".v-dialog input").value).toBe("a/b");
  });

  it("reports a picture the panel could not show", async () => {
    const { wrapper } = mounted({ "POST /api/display": textResponse("busy", 503) });
    await flushPromises();
    await wrapper.find(".image-card .cursor-pointer").trigger("click");
    await flushPromises();
    buttonNamed("Show now").click();
    await flushPromises();
    expect(document.body.textContent).toContain("Could not show the image on the display: busy");
  });

  it("moves a picture to an album picked in the dialog", async () => {
    const { wrapper, fetch } = mounted({
      "POST /api/move": { status: "success", filepath: "Default/a b.png" },
      "GET /api/images": [],
    });
    await flushPromises();
    await wrapper.find('button[title="Move to album"]').trigger("click");
    await flushPromises();
    // the album it is in is not offered
    const labels = [...document.querySelectorAll(".v-dialog .v-radio label")];
    expect(labels.map((l) => l.textContent.trim())).toEqual(["Default"]);
    expect(buttonNamed("Move").disabled).toBe(true);
    labels[0].click();
    await flushPromises();
    buttonNamed("Move").click();
    await flushPromises();
    expect(fetch.to("POST /api/move")[0].body).toEqual({
      filepath: "Trips & Hikes/a b.png",
      album: "Default",
    });
    expect(fetch.to("GET /api/images")).toHaveLength(1);
  });

  it("says why a move was refused and keeps the dialog open", async () => {
    const { wrapper } = mounted({
      "POST /api/move": textResponse("That album has an image of the same name", 409),
    });
    await flushPromises();
    await wrapper.find('button[title="Move to album"]').trigger("click");
    await flushPromises();
    document.querySelector(".v-dialog .v-radio label").click();
    await flushPromises();
    buttonNamed("Move").click();
    await flushPromises();
    expect(document.body.textContent).toContain(
      "Could not move the image: That album has an image of the same name"
    );
    expect(document.querySelector(".v-overlay--active .v-radio")).not.toBeNull();
  });

  describe("selecting images", () => {
    const select = async (wrapper) => {
      await flushPromises();
      buttonNamed("Select").click();
      await flushPromises();
      expect(buttonNamed("Delete").disabled).toBe(true);
      buttonNamed("Select all").click();
      await flushPromises();
      expect(wrapper.text()).toContain("2 selected");
    };

    it("moves them, and keeps selected what was refused", async () => {
      const { wrapper, fetch } = mounted({
        "POST /api/move": (call) =>
          call.body.filepath.endsWith("raw.epdgz")
            ? textResponse("That album has an image of the same name", 409)
            : { status: "success" },
        "GET /api/images": [IMAGES[1]],
      });
      await select(wrapper);
      buttonNamed("Move to album").click();
      await flushPromises();
      expect(document.body.textContent).toContain("Move 2 images to album");
      document.querySelector(".v-dialog .v-radio label").click();
      await flushPromises();
      buttonNamed("Move").click();
      await flushPromises();
      expect(fetch.to("POST /api/move").map((c) => c.body)).toEqual([
        { filepath: "Trips & Hikes/a b.png", album: "Default" },
        { filepath: "Trips & Hikes/raw.epdgz", album: "Default" },
      ]);
      expect(document.body.textContent).toContain(
        "Could not move 1 of 2 images: That album has an image of the same name"
      );
      expect(wrapper.text()).toContain("1 selected");
    });

    it("deletes them after confirming, then stops selecting", async () => {
      const { wrapper, fetch } = mounted({
        "POST /api/delete": { status: "success" },
        "GET /api/images": [],
      });
      await select(wrapper);
      buttonNamed("Delete").click();
      await flushPromises();
      expect(document.body.textContent).toContain("Delete 2 images?");
      expect(fetch.to("POST /api/delete")).toHaveLength(0);
      const confirm = document.querySelectorAll(".v-dialog .v-card-actions button");
      confirm[confirm.length - 1].click();
      await flushPromises();
      expect(fetch.to("POST /api/delete")).toHaveLength(2);
      expect(wrapper.text()).not.toContain("selected");
    });

    it("picks an image by clicking it, until another album is opened", async () => {
      const { wrapper, store } = mounted({ "GET /api/images": [] });
      await flushPromises();
      buttonNamed("Select").click();
      await flushPromises();
      await wrapper.findComponent({ name: "VImg" }).trigger("click");
      expect(wrapper.text()).toContain("1 selected");
      expect(document.body.textContent).not.toContain("Show this image now?");
      store.selectAlbum("Default");
      await flushPromises();
      expect(wrapper.text()).not.toContain("selected");
    });
  });

  it("deletes from the album shown, whichever one uploads go to", async () => {
    const { wrapper, store, fetch } = mounted({
      "POST /api/delete": { status: "success" },
      "GET /api/images": [],
    });
    await flushPromises();
    store.selectedAlbum = "Default";
    await flushPromises();
    await wrapper.find('button[title="Delete image"]').trigger("click");
    await flushPromises();
    // Twice, as a key held down does
    buttonNamed("Delete").click();
    buttonNamed("Delete").click();
    await flushPromises();
    expect(fetch.to("POST /api/delete").map((c) => c.body)).toEqual([
      { filepath: "Trips & Hikes/a b.png" },
    ]);
    expect(fetch.to("GET /api/images").map((c) => c.query.album)).toEqual(["Trips & Hikes"]);
  });

  it("moves again from the same album after a refusal", async () => {
    const { wrapper, store, fetch } = mounted({
      "POST /api/move": (call) =>
        call.body.filepath.endsWith("raw.epdgz")
          ? textResponse("That album has an image of the same name", 409)
          : { status: "success" },
      // The one refused is gone by now, too
      "GET /api/images": [],
    });
    await flushPromises();
    buttonNamed("Select").click();
    await flushPromises();
    buttonNamed("Select all").click();
    await flushPromises();
    buttonNamed("Move to album").click();
    await flushPromises();
    document.querySelector(".v-dialog .v-radio label").click();
    await flushPromises();
    buttonNamed("Move").click();
    await flushPromises();
    store.selectedAlbum = "Default";
    await flushPromises();
    buttonNamed("Move").click();
    await flushPromises();
    expect(fetch.to("POST /api/move").map((c) => c.body.filepath)).toEqual([
      "Trips & Hikes/a b.png",
      "Trips & Hikes/raw.epdgz",
      "Trips & Hikes/raw.epdgz",
    ]);
  });

  it("offers no move with only one album", async () => {
    const { wrapper, store } = mounted();
    store.albums = [{ name: "Default", enabled: true }];
    await flushPromises();
    expect(wrapper.find('button[title="Move to album"]').exists()).toBe(false);
    expect(wrapper.find('button[title="Delete image"]').exists()).toBe(true);
  });
});
