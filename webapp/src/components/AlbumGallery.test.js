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
    buttonNamed("New Album").click();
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
    buttonNamed("Display").click();
    await flushPromises();
    expect(document.body.textContent).toContain("Could not show the image on the display");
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

  it("offers no move with only one album", async () => {
    const { wrapper, store } = mounted();
    store.albums = [{ name: "Default", enabled: true }];
    await flushPromises();
    expect(wrapper.find('button[title="Move to album"]').exists()).toBe(false);
    expect(wrapper.find('button[title="Delete image"]').exists()).toBe(true);
  });
});
