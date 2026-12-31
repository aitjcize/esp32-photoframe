import { defineStore } from "pinia";
import { ref, computed } from "vue";
import { grayLevelsOf, isGrayDisplayType } from "../utils/displayType";
import { refusalReason } from "../utils/refusal";

export const useAppStore = defineStore("app", () => {
  // State
  const albums = ref([]);
  const selectedAlbum = ref("Default");
  const images = ref([]);
  const battery = ref({
    connected: false,
    level: 0,
    voltage: 0,
    charging: false,
  });
  const systemInfo = ref({
    width: 800,
    height: 480,
    has_sdcard: false,
    sdcard_inserted: false,
    has_flash_storage: false,
    storage_total: 0,
    storage_used: 0,
    version: "v1.0",
    project_name: "PhotoFrame",
    wakeup_key_name: "wake button",
    compile_time: "",
    compile_date: "",
    idf_version: "",
    board_name: "waveshare_photopainter_73",
    last_crash: null,
  });
  const loading = ref({
    albums: false,
    images: false,
    battery: false,
    systemInfo: false,
  });

  // What the panel shows: an object URL, "" when the frame has no preview
  const currentImage = ref({ url: "", bytes: 0, loading: true });
  // The panel is being redrawn at this page's request
  const draws = ref(0);
  const drawing = computed(() => draws.value > 0);
  // Why the frame did not show the next picture, for the header to tell
  const nextFailure = ref("");

  // API base URL (empty for same-origin)
  const API_BASE = "";

  // Getters
  const sortedAlbums = computed(() => {
    return [...albums.value].sort((a, b) => {
      if (a.name === "Default") return -1;
      if (b.name === "Default") return 1;
      return a.name.localeCompare(b.name);
    });
  });

  const currentAlbumImages = computed(() => images.value);

  // Grayscale panels ("gc16", "gc4", or "bw" in black and white) hide the
  // color-only controls (saturation, 6-color palette calibration).
  const isGrayscale = computed(() => isGrayDisplayType(systemInfo.value.display_type));
  // Number of gray levels a grayscale panel shows
  const grayLevels = computed(() => grayLevelsOf(systemInfo.value.display_type) || 16);
  // The panels the board can drive, and the one it drives: a board that takes
  // more than one (the XIAO EE03, EE04) lets the owner choose
  const panels = computed(() => systemInfo.value.panels || []);
  const currentPanel = computed(() => panels.value.find((p) => p.id === systemInfo.value.panel));

  // Actions
  async function loadBatteryStatus() {
    try {
      const response = await fetch(`${API_BASE}/api/battery`);
      if (!response.ok || response.headers.get("content-type")?.includes("text/html")) {
        return;
      }
      const data = await response.json();
      battery.value = {
        connected: data.battery_connected,
        level: data.battery_level,
        voltage: data.battery_voltage,
        charging: data.charging,
      };
    } catch (_error) {
      console.log("Battery API not available (standalone mode)");
    }
  }

  async function loadAlbums() {
    loading.value.albums = true;
    try {
      if (!systemInfo.value.sdcard_inserted && !systemInfo.value.has_flash_storage) {
        albums.value = [{ name: "Default", enabled: true, image_count: 0 }];
        return;
      }
      const response = await fetch(`${API_BASE}/api/albums`);
      if (!response.ok || response.headers.get("content-type")?.includes("text/html")) {
        albums.value = [{ name: "Default", enabled: true, image_count: 0 }];
        return;
      }
      albums.value = await response.json();
    } catch (error) {
      console.log("Failed to load albums (standalone mode):", error);
      albums.value = [{ name: "Default", enabled: true, image_count: 0 }];
    } finally {
      loading.value.albums = false;
    }
  }

  async function loadImages(albumName) {
    loading.value.images = true;
    try {
      if (!systemInfo.value.sdcard_inserted && !systemInfo.value.has_flash_storage) {
        images.value = [];
        return;
      }
      const response = await fetch(`${API_BASE}/api/images?album=${encodeURIComponent(albumName)}`);
      if (!response.ok || response.headers.get("content-type")?.includes("text/html")) {
        images.value = [];
        return;
      }
      images.value = await response.json();
    } catch (error) {
      console.log("Failed to load images (standalone mode):", error);
      images.value = [];
    } finally {
      loading.value.images = false;
    }
  }

  function selectAlbum(albumName) {
    selectedAlbum.value = albumName;
    loadImages(albumName);
  }

  async function toggleAlbumEnabled(albumName, enabled) {
    try {
      const response = await fetch(
        `${API_BASE}/api/albums/enabled?name=${encodeURIComponent(albumName)}`,
        {
          method: "PUT",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ enabled }),
        }
      );
      if (response.ok) {
        await loadAlbums();
      }
    } catch (error) {
      console.error("Failed to toggle album:", error);
    }
  }

  async function createAlbum(name) {
    try {
      const response = await fetch(`${API_BASE}/api/albums`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ name: name.trim() }),
      });
      if (response.ok) {
        await loadAlbums();
        return true;
      }
      return false;
    } catch (error) {
      console.error("Failed to create album:", error);
      return false;
    }
  }

  async function deleteAlbum(albumName) {
    try {
      const response = await fetch(`${API_BASE}/api/albums?name=${encodeURIComponent(albumName)}`, {
        method: "DELETE",
      });
      if (response.ok) {
        await loadAlbums();
        await loadSystemInfo();
        if (selectedAlbum.value === albumName) {
          selectAlbum("Default");
        }
        return true;
      }
      return false;
    } catch (error) {
      console.error("Failed to delete album:", error);
      return false;
    }
  }

  // Sends a request for each image, one at a time, which is all the frame's
  // web server and storage handle well. One that is refused doesn't keep the
  // others back; a frame that no longer answers does. Resolves to the file
  // names done, and the frame's first refusal: { done, message }.
  async function changeImages(path, album, filenames, more, onProgress) {
    const done = [];
    let message = null;
    for (const [i, filename] of filenames.entries()) {
      onProgress?.(i);
      try {
        const response = await fetch(`${API_BASE}${path}`, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ filepath: `${album}/${filename}`, ...more }),
        });
        if (response.ok) done.push(filename);
        else message ??= (await response.text()) || "The frame refused";
      } catch (error) {
        console.error("Failed to change an image:", error);
        message = "The frame did not answer";
        break;
      }
    }
    if (done.length) await loadImages(album);
    return { done, message };
  }

  async function deleteImages(album, filenames, onProgress) {
    const result = await changeImages("/api/delete", album, filenames, {}, onProgress);
    if (result.done.length) await loadSystemInfo();
    return result;
  }

  // Into another album (#182)
  const moveImages = (album, filenames, toAlbum, onProgress) =>
    changeImages("/api/move", album, filenames, { album: toAlbum }, onProgress);

  // displayImage and rotateNow resolve to null, or to why the frame did not
  async function displayImage(album, filename) {
    try {
      const fullPath = `${album}/${filename}`;
      const response = await draw(() =>
        fetch(`${API_BASE}/api/display`, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ filepath: fullPath }),
        })
      );
      return response.ok ? null : await refusalReason(response);
    } catch (error) {
      console.error("Failed to display image:", error);
      return "the frame did not answer";
    }
  }

  let imageAsk = 0;
  let imageAnswered = 0; // the latest request that said what is shown
  let imageData = new Uint8Array();
  async function loadCurrentImage() {
    const ask = ++imageAsk;
    let blob = null;
    try {
      // The frame lets its answer be cached for 30 s, longer than a change takes
      const response = await fetch(`${API_BASE}/api/current_image`, { cache: "no-store" });
      if (response.ok) blob = await response.blob();
      // Busy or starting: what was shown last still stands
      else if (response.status !== 404) return;
    } catch (_error) {
      return; // asleep, most likely
    } finally {
      if (ask === imageAsk) currentImage.value.loading = false;
    }
    if (ask < imageAnswered) return;
    const shown = blob?.type.startsWith("image/");
    const data = new Uint8Array(shown ? await blob.arrayBuffer() : 0);
    if (ask < imageAnswered) return; // a later one has answered
    imageAnswered = ask;
    // The same picture stays as it is, rather than being drawn anew
    const same = data.length === imageData.length && data.every((byte, i) => byte === imageData[i]);
    if (same) return;
    imageData = data;
    const old = currentImage.value.url;
    currentImage.value = {
      url: shown ? URL.createObjectURL(blob) : "",
      bytes: data.length,
      loading: false,
    };
    if (old) URL.revokeObjectURL(old);
  }

  // Runs a request that redraws the panel, which the frame answers when done
  async function draw(request) {
    draws.value++;
    try {
      return await request();
    } finally {
      draws.value--;
      if (!drawing.value) loadCurrentImage();
    }
  }

  async function showNext() {
    if (drawing.value) return;
    nextFailure.value = (await rotateNow()) || "";
  }

  async function enterSleep() {
    try {
      const response = await fetch(`${API_BASE}/api/sleep`, { method: "POST" });
      return response.ok;
    } catch (error) {
      console.error("Failed to enter sleep:", error);
      return false;
    }
  }

  async function rotateNow() {
    try {
      const response = await draw(() => fetch(`${API_BASE}/api/rotate`, { method: "POST" }));
      return response.ok ? null : await refusalReason(response);
    } catch (error) {
      console.error("Failed to rotate:", error);
      return "the frame did not answer";
    }
  }

  // Set once the frame restarts onto another network (#90): nothing at this
  // address to keep awake, and no "asleep" hint over the joining details
  const frameMoved = ref(false);

  async function keepAlive() {
    if (frameMoved.value) return true;
    try {
      const response = await fetch(`${API_BASE}/api/keep_alive`, { method: "POST" });
      return response.ok;
    } catch (error) {
      console.error("Failed to send keep-alive:", error);
      return false;
    }
  }

  async function loadSystemInfo() {
    loading.value.systemInfo = true;
    try {
      const response = await fetch(`${API_BASE}/api/system-info`);
      if (response.ok) {
        systemInfo.value = await response.json();
      }
    } catch (error) {
      console.error("Failed to load system info:", error);
    } finally {
      loading.value.systemInfo = false;
    }
  }

  return {
    // State
    albums,
    selectedAlbum,
    images,
    battery,
    systemInfo,
    loading,
    currentImage,
    drawing,
    nextFailure,
    // Getters
    sortedAlbums,
    currentAlbumImages,
    isGrayscale,
    grayLevels,
    panels,
    currentPanel,
    // Actions
    loadBatteryStatus,
    loadAlbums,
    loadImages,
    selectAlbum,
    toggleAlbumEnabled,
    createAlbum,
    deleteAlbum,
    deleteImages,
    moveImages,
    loadCurrentImage,
    draw,
    displayImage,
    enterSleep,
    rotateNow,
    showNext,
    keepAlive,
    loadSystemInfo,
    frameMoved,
  };
});
