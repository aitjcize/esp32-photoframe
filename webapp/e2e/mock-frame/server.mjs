// A fake photo frame for the e2e suite: every route the web UI calls, with
// the status codes, bodies and content types of main/http_server.c and
// main/wifi_provisioning.c, over in-memory state.
//
// Tests drive it through /__mock/* (not on a real frame):
//   POST  /__mock/reset     { profile?, mode?, patch? }  fresh state
//   GET   /__mock/state                                  the whole state
//   PATCH /__mock/state     deep-merged into the state
//   GET   /__mock/requests  the /api requests seen since the last reset
//   POST  /__mock/server-push { url, payload }  a fetch from url answered with
//         X-Config-Payload: payload (a string); returns { applied, error }
//
// Run standalone: node e2e/mock-frame/server.mjs [--port 4810] [--profile e1002]
import { randomBytes } from "node:crypto";
import { createServer } from "node:http";
import { fileURLToPath } from "node:url";
import { isValidCron } from "../../src/utils/cron.js";
import { isGrayDisplayType } from "../../src/utils/displayType.js";
import { AuthLimiter, checkAuth, foreignRequestError } from "./guard.mjs";
import { boundaryOf, parseMultipart } from "./multipart.mjs";
import {
  createState,
  defaultPalette,
  defaultProcessing,
  panelFields,
  THUMBNAIL_JPEG,
} from "./state.mjs";

const MAX_CRON_RULES = 7;
// A new schedule's settings (schedule_t all zero)
const SCHEDULE_DEFAULTS = {
  source: "storage",
  order: "random",
  url: "",
  access_token: "",
  http_header_key: "",
  http_header_value: "",
  save_downloaded_images: false,
  manage_config: false,
};
// remote_config.c: what only the owner may set, never a server push
const OWNER_ONLY = [
  "wifi_ssid",
  "wifi_password",
  "ip_mode",
  "static_ip",
  "static_netmask",
  "static_gateway",
  "dns_server",
  "ntp_server",
  "ha_url",
];
const HTTP_PASSWORD_MAX_BYTES = 63;
const TIMEZONE_MAX_LEN = 64;
const ALBUM_NAME_MAX_LEN = 64;

class HttpError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

const STATUS_TEXT = {
  200: "OK",
  302: "Found",
  400: "Bad Request",
  401: "Unauthorized",
  403: "Forbidden",
  404: "Not Found",
  405: "Method Not Allowed",
  409: "Conflict",
  429: "Too Many Requests",
  500: "Internal Server Error",
  502: "Bad Gateway",
  503: "Service Unavailable",
};

function sendJson(res, body, status = 200, headers = {}) {
  res.writeHead(status, STATUS_TEXT[status], { "Content-Type": "application/json", ...headers });
  res.end(typeof body === "string" ? body : JSON.stringify(body, null, "\t"));
}

// httpd_resp_send_err(): the message as the body, served as HTML
function sendErr(res, status, message) {
  res.writeHead(status, STATUS_TEXT[status], { "Content-Type": "text/html" });
  res.end(message.replace(/&/g, "&amp;").replace(/</g, "&lt;"));
}

function sendText(res, status, text, type = "text/html") {
  res.writeHead(status, STATUS_TEXT[status], { "Content-Type": type });
  res.end(text);
}

function readBody(req) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    req.on("data", (c) => chunks.push(c));
    req.on("end", () => resolve(Buffer.concat(chunks)));
    req.on("error", reject);
  });
}

function parseJson(body) {
  try {
    return JSON.parse(body.toString("utf8"));
  } catch {
    return undefined;
  }
}

function isPlainObject(v) {
  return v !== null && typeof v === "object" && !Array.isArray(v);
}

function deepMerge(target, patch) {
  for (const [key, value] of Object.entries(patch)) {
    // JSON can name these, and they reach every object in the process
    if (key === "__proto__" || key === "constructor" || key === "prototype") continue;
    if (isPlainObject(value) && isPlainObject(target[key])) deepMerge(target[key], value);
    else target[key] = value;
  }
  return target;
}

// album_name_is_valid()
function albumNameValid(name) {
  return (
    typeof name === "string" &&
    name !== "" &&
    !name.startsWith(".") &&
    name.length <= ALBUM_NAME_MAX_LEN &&
    !/[/\\]/.test(name) &&
    !name.includes("..")
  );
}

// Numbers the firmware keeps as float32 come back with float32 noise
// (1.4 -> 1.399999976158142), which the UI has to tolerate
const f32 = (v) => Math.fround(v);

function processingToJson(p) {
  return {
    exposure: f32(p.exposure),
    saturation: f32(p.saturation),
    toneMode: p.toneMode,
    contrast: f32(p.contrast),
    strength: f32(p.strength),
    shadowBoost: f32(p.shadowBoost),
    highlightCompress: f32(p.highlightCompress),
    midpoint: f32(p.midpoint),
    colorMethod: p.colorMethod,
    ditherAlgorithm: p.ditherAlgorithm,
    compressDynamicRange: p.compressDynamicRange,
    scaleMode: p.scaleMode,
    backgroundColor: p.backgroundColor,
  };
}

// processing_settings_from_json() over the defaults: a POST replaces the
// whole set, so a field it leaves out goes back to its default
function processingFromJson(json, displayType) {
  const out = defaultProcessing(displayType);
  for (const key of [
    "exposure",
    "saturation",
    "contrast",
    "strength",
    "shadowBoost",
    "highlightCompress",
    "midpoint",
  ]) {
    if (typeof json[key] === "number") out[key] = json[key];
  }
  for (const key of ["toneMode", "colorMethod", "ditherAlgorithm", "backgroundColor"]) {
    if (typeof json[key] === "string") out[key] = json[key];
  }
  if (typeof json.compressDynamicRange === "boolean") {
    out.compressDynamicRange = json.compressDynamicRange;
  }
  if (["cover", "fit"].includes(json.scaleMode)) out.scaleMode = json.scaleMode;
  return out;
}

const COLOR_NAMES = ["black", "white", "yellow", "red", "blue", "green"];

function paletteToJson(palette, displayType) {
  if (isGrayDisplayType(displayType)) {
    return { black_y: palette.black_y, white_y: palette.white_y, gamma: palette.gamma };
  }
  return Object.fromEntries(COLOR_NAMES.map((n) => [n, { ...palette[n] }]));
}

// color_palette_from_json() over the defaults
function paletteFromJson(json) {
  const out = defaultPalette();
  for (const name of COLOR_NAMES) {
    if (!isPlainObject(json[name])) continue;
    for (const c of ["r", "g", "b"]) {
      if (typeof json[name][c] === "number") out[name][c] = json[name][c] & 0xff;
    }
  }
  for (const key of ["black_y", "white_y", "gamma"]) {
    if (typeof json[key] === "number") out[key] = f32(json[key]);
  }
  return out;
}

const IPV4 = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/;
const isIpv4 = (s) => IPV4.test(s) && s.split(".").every((p) => Number(p) <= 255);

export function createMockFrame({ profile = "e1002" } = {}) {
  let state = createState(profile);
  let requests = [];
  const limiter = new AuthLimiter();
  let lastDisplayedIndex = -1;

  function storageReady() {
    return state.system.sdcard_inserted || state.system.has_flash_storage;
  }

  function requireStorage() {
    if (!storageReady()) throw new HttpError(404, "Storage not found");
  }

  function storageRoot() {
    return state.system.sdcard_inserted ? "/sdcard/images" : "/littlefs/images";
  }

  function configJson() {
    syncLegacy();
    const { ...c } = state.config;
    c.http_auth_enabled = state.httpPassword !== "";
    if (!c.last_fetch_error) delete c.last_fetch_error;
    // Firmware before schedules (#180)
    if (state.legacyFirmware) {
      delete c.rotate_schedules;
      delete c.ca_cert_server;
      delete c.ca_cert_servers;
    }
    return c;
  }

  // The first schedule's settings under the older keys (config_manager.c)
  const LEGACY = {
    rotation_mode: "source",
    sd_rotation_mode: "order",
    image_url: "url",
    access_token: "access_token",
    http_header_key: "http_header_key",
    http_header_value: "http_header_value",
    save_downloaded_images: "save_downloaded_images",
  };
  function syncLegacy() {
    const c = state.config;
    c.rotate_cron = c.rotate_schedules.flatMap((s) => s.cron);
    for (const [key, field] of Object.entries(LEGACY)) c[key] = c.rotate_schedules[0][field];
  }

  function freshId(taken) {
    let id;
    do id = randomBytes(4).toString("hex");
    while (taken.includes(id));
    return id;
  }

  // The server of a URL, as url_same_server() compares them
  const serverOf = (url) => (/^[a-z]+:\/\/[^/?#]*/i.exec(url || "")?.[0] || "").toLowerCase();

  // A pin per server (pin_store.c); ca_cert_set/_server as the API reports them
  const pinned = (url) => state.config.ca_cert_servers.some((p) => serverOf(p) === serverOf(url));
  function setPins(list) {
    const c = state.config;
    c.ca_cert_servers = list;
    c.ca_cert_set = list.length > 0;
    c.ca_cert_server = list[0] || "";
  }

  // cert_pin_fetch_and_store() for a new HTTPS server; "" or the reason
  function trustServer(url) {
    if (/unreachable/.test(url)) return "connection failed";
    const others = state.config.ca_cert_servers.filter((p) => serverOf(p) !== serverOf(url));
    setPins(/self-signed/.test(url) ? [...others, url] : others);
    state.config.last_fetch_error = "";
    return "";
  }

  // Sets the schedules (config_manager_set_schedules): ids where missing, a pin
  // no schedule uses dropped
  function setSchedules(list) {
    const c = state.config;
    const taken = list.map((s) => s.id);
    for (const s of list) if (!s.id) taken.push((s.id = freshId(taken)));
    c.rotate_schedules = list;
    setPins(c.ca_cert_servers.filter((p) => list.some((s) => serverOf(s.url) === serverOf(p))));
    syncLegacy();
  }

  // schedules_from_json() (rotation_source.c): [schedules] or [null, error]
  function parseSchedules(list) {
    if (!Array.isArray(list) || !list.length)
      return [null, "rotate_schedules must be a non-empty array"];
    const out = [];
    for (const [k, s] of list.entries()) {
      const bad = (msg) => [null, `Schedule ${k + 1}: ${msg}`];
      if (typeof s !== "object" || s === null || Array.isArray(s)) return bad("must be an object");
      const id = s.id ?? "";
      if (typeof id !== "string") return bad("id must be a string");
      if (id !== "" && !/^[0-9a-f]{8}$/.test(id)) return bad("id must be 8 lowercase hex digits");
      const cur = state.config.rotate_schedules.find((c) => id && c.id === id);
      const next = { ...(cur || { ...SCHEDULE_DEFAULTS }), id };
      if (!Array.isArray(s.cron) || !s.cron.length) return bad("needs at least one cron rule");
      const rules = s.cron.map((r) =>
        typeof r === "string" ? r.trim().split(/\s+/).join(" ") : r
      );
      if (rules.some((r) => typeof r !== "string" || !isValidCron(r)))
        return bad("invalid cron rule");
      next.cron = rules;
      if (s.source !== undefined) {
        if (!["storage", "url"].includes(s.source)) return bad('source must be "storage" or "url"');
        next.source = s.source;
      }
      if (s.order !== undefined) {
        if (!["random", "sequential"].includes(s.order))
          return bad('order must be "random" or "sequential"');
        next.order = s.order;
      }
      const limits = { url: 256, access_token: 512, http_header_key: 64, http_header_value: 512 };
      for (const [key, max] of Object.entries(limits)) {
        if (s[key] === undefined) continue;
        if (typeof s[key] !== "string") return bad(`${key} must be a string`);
        if (s[key].length >= max) return bad(`${key} is too long (max ${max - 1})`);
        next[key] = s[key];
      }
      for (const key of ["save_downloaded_images", "manage_config"]) {
        if (s[key] === undefined) continue;
        if (typeof s[key] !== "boolean") return bad(`${key} must be true or false`);
        next[key] = s[key];
      }
      if (next.url !== "" && !/^https?:\/\//.test(next.url))
        return bad("url must start with http:// or https://");
      if (id && out.some((o) => o.id === id)) return bad("repeats another schedule's id");
      out.push(next);
    }
    if (out.flatMap((s) => s.cron).length > MAX_CRON_RULES)
      return [null, `At most ${MAX_CRON_RULES} cron rules across all schedules`];
    return [out];
  }

  // apply_rotate_schedules(); "" on success
  function applySchedules(list) {
    const [out, err] = parseSchedules(list);
    if (!out) return err;
    if (out.some((s) => s.source === "storage") && !storageReady())
      return "This frame has no storage to rotate from";
    const c = state.config;
    for (const s of out) {
      const before = c.rotate_schedules.find((o) => s.id && o.id === s.id)?.url;
      const covered = pinned(s.url);
      if (s.url.startsWith("https://") && serverOf(s.url) !== serverOf(before) && !covered) {
        const why = trustServer(s.url);
        if (why) return `Failed to pin TLS certificate for image URL: ${why}`;
      }
    }
    setSchedules(out);
    return "";
  }

  // The older rotate_cron (schedules_carry_rules): rules keep their schedule by
  // text, new ones join the first, schedules left without rules go
  function setRules(rules) {
    const scheds = state.config.rotate_schedules.map((s) => ({ ...s, old: s.cron, cron: [] }));
    const unmatched = [];
    for (const rule of rules) {
      const s = scheds.find((x) => x.old.includes(rule));
      if (s) {
        s.old = s.old.filter((_, i) => i !== s.old.indexOf(rule));
        s.cron.push(rule);
      } else unmatched.push(rule);
    }
    scheds[0].cron.push(...unmatched);
    setSchedules(scheds.filter((s) => s.cron.length).map(({ old: _old, ...s }) => s));
  }

  // An older client's device-wide setting goes to every schedule
  function setAll(field, value) {
    setSchedules(state.config.rotate_schedules.map((s) => ({ ...s, [field]: value })));
  }

  // apply_legacy_rotation(): the device-wide keys of firmware before schedules
  function applyLegacy(json, fail) {
    const c = state.config;
    // Before a rule change can remove it
    const first = { ...c.rotate_schedules[0] };
    const str = (key) => typeof json[key] === "string";
    if (Array.isArray(json.rotate_cron)) {
      const rules = json.rotate_cron;
      if (rules.length > MAX_CRON_RULES) fail(`Too many schedule rules (max ${MAX_CRON_RULES})`);
      else if (rules.length === 0) fail("Schedule must contain at least one rule");
      else if (rules.some((r) => typeof r !== "string")) fail("Schedule rule must be a string");
      else {
        const bad = rules.find((r) => !isValidCron(r));
        if (bad !== undefined) fail(`Invalid cron expression: ${bad}`);
        else setRules(rules);
      }
    } else if (typeof json.rotate_interval === "number" && json.rotate_interval > 0) {
      const hours = Math.max(1, Math.round(json.rotate_interval / 3600));
      setRules([`0 */${hours} *`]);
    }
    // One equal to what GET reports (the first schedule's) is skipped: older
    // clients send their whole form back
    const changed = (key, field, value) => str(key) && value !== first[field];
    const source = json.rotation_mode === "url" ? "url" : "storage";
    if (changed("rotation_mode", "source", source)) setAll("source", source);
    const order = json.sd_rotation_mode === "sequential" ? "sequential" : "random";
    if (changed("sd_rotation_mode", "order", order)) setAll("order", order);
    let urlSet = false;
    if (str("image_url") && json.image_url && !/^https?:\/\//.test(json.image_url)) {
      fail("Image URL must start with http:// or https://");
    } else if (changed("image_url", "url", json.image_url)) {
      const url = json.image_url;
      const known = serverOf(url) === serverOf(c.image_url) || pinned(url);
      const why = url.startsWith("https://") && !known ? trustServer(url) : "";
      if (why) fail(`Failed to pin TLS certificate for image URL: ${why}`);
      else {
        setAll("url", url);
        urlSet = true;
      }
    }
    // A new URL takes its credentials along
    for (const key of ["access_token", "http_header_key", "http_header_value"]) {
      if (str(key) && (urlSet || json[key] !== first[key])) setAll(key, json[key]);
    }
    if (
      typeof json.save_downloaded_images === "boolean" &&
      json.save_downloaded_images !== first.save_downloaded_images
    ) {
      setAll("save_downloaded_images", json.save_downloaded_images);
    }
  }

  // apply_config_from_json(): every valid field applies, a rejected one sets
  // the error message (the last one wins) and the request answers 400.
  // fromRemote: pushed by the image server, which can't set the owner's keys
  function applyConfig(json, fromRemote = false) {
    const c = state.config;
    let error = "";
    const fail = (msg) => (error = msg);
    if (fromRemote) {
      for (const key of Object.keys(json)) {
        if (OWNER_ONLY.includes(key.toLowerCase()) || key === "http_password") delete json[key];
      }
    }
    const str = (key) => typeof json[key] === "string";
    const bool = (key) => typeof json[key] === "boolean";

    if (str("device_name")) c.device_name = json.device_name;
    if (str("timezone")) {
      const tz = json.timezone;
      if (tz === "") fail("Time zone must not be empty");
      else if (/[^\x20-\x7e]/.test(tz)) fail("Time zone must be printable ASCII");
      else if (tz.length > TIMEZONE_MAX_LEN - 1)
        fail(`Time zone is too long (max ${TIMEZONE_MAX_LEN - 1} characters)`);
      else c.timezone = tz;
    }
    // rotate_schedules carries every source setting; next to it the older
    // keys are ignored, alone they set every schedule (config_apply.c)
    const legacyKeys = ["rotate_cron", "rotate_interval", ...Object.keys(LEGACY)];
    if (json.rotate_schedules !== undefined && !state.legacyFirmware) {
      const err = applySchedules(json.rotate_schedules);
      if (err) fail(err);
    } else if (fromRemote && legacyKeys.some((k) => json[k] !== undefined)) {
      fail("The image server must send rotate_schedules");
    } else if (legacyKeys.some((k) => json[k] !== undefined)) {
      applyLegacy(json, fail);
    }
    if (str("ntp_server")) c.ntp_server = json.ntp_server;
    if (str("ip_mode") || str("static_ip") || str("static_netmask") || str("static_gateway")) {
      const mode = str("ip_mode") ? json.ip_mode : c.ip_mode;
      const next = {
        ip: str("static_ip") ? json.static_ip : c.static_ip,
        mask: str("static_netmask") ? json.static_netmask : c.static_netmask,
        gw: str("static_gateway") ? json.static_gateway : c.static_gateway,
      };
      if (mode === "static") {
        if (!isIpv4(next.ip)) fail("Invalid static IP address");
        else if (!isIpv4(next.mask)) fail("Invalid static netmask");
        else if (!isIpv4(next.gw)) fail("Invalid static gateway");
        else {
          Object.assign(c, {
            ip_mode: "static",
            static_ip: next.ip,
            static_netmask: next.mask,
            static_gateway: next.gw,
          });
        }
      } else {
        Object.assign(c, {
          ip_mode: "dhcp",
          static_ip: next.ip,
          static_netmask: next.mask,
          static_gateway: next.gw,
        });
      }
    }
    if (str("dns_server")) {
      if (json.dns_server !== "" && !isIpv4(json.dns_server)) fail("Invalid DNS server address");
      else c.dns_server = json.dns_server;
    }
    if (str("wifi_ssid") && json.wifi_ssid !== "" && json.wifi_ssid !== c.wifi_ssid) {
      // The frame tries the new network and goes back to the old one on failure
      const password = str("wifi_password") ? json.wifi_password : undefined;
      const expected = state.reachableNetworks[json.wifi_ssid];
      if (expected !== undefined && (password === undefined || password === expected)) {
        c.wifi_ssid = json.wifi_ssid;
      } else {
        fail("Failed to connect to WiFi network. Please check SSID and password.");
      }
    }
    if (str("display_orientation")) {
      c.display_orientation = json.display_orientation === "portrait" ? "portrait" : "landscape";
    }
    if (typeof json.display_rotation_deg === "number") {
      if (json.display_rotation_deg === 0 || json.display_rotation_deg === 180) {
        c.display_rotation_deg = json.display_rotation_deg;
      } else {
        fail("Display rotation must be 0 or 180 degrees");
      }
    }
    for (const key of [
      "auto_update",
      "auto_rotate",
      "deep_sleep_enabled",
      "debug_log_enabled",
      "low_battery_indicator",
    ]) {
      if (bool(key)) c[key] = json[key];
    }
    for (const key of ["ha_url", "openai_api_key", "google_api_key"]) {
      if (str(key)) c[key] = json[key];
    }
    if (str("status_url")) {
      if (/^(https?:\/\/[^\s/?#]\S{0,247})?$/i.test(json.status_url)) {
        c.status_url = json.status_url;
      } else {
        fail(
          "Status update URL must start with http:// or https:// and have at most 255 characters"
        );
      }
    }
    if (str("http_password")) {
      if (Buffer.byteLength(json.http_password) > HTTP_PASSWORD_MAX_BYTES) {
        fail(`Device password is too long (max ${HTTP_PASSWORD_MAX_BYTES} bytes)`);
      } else {
        state.httpPassword = json.http_password;
        limiter.reset();
      }
    }
    if (
      "bt_wake_enabled" in json ||
      "bt_wake_mode" in json ||
      "bt_wake_gpio" in json ||
      "bt_wake_mac" in json
    ) {
      if (
        !c.bt_wake_pins ||
        ("bt_wake_mode" in json && !["pulse", "link"].includes(json.bt_wake_mode)) ||
        ("bt_wake_enabled" in json && !bool("bt_wake_enabled")) ||
        ("bt_wake_gpio" in json && !c.bt_wake_pins.includes(json.bt_wake_gpio))
      ) {
        fail("Invalid Bluetooth wake settings");
      } else {
        c.bt_wake_enabled = json.bt_wake_enabled ?? c.bt_wake_enabled;
        if ("bt_wake_mode" in json) c.bt_wake_mode = json.bt_wake_mode;
        c.bt_wake_gpio = json.bt_wake_gpio ?? c.bt_wake_gpio;
        c.bt_wake_mac = json.bt_wake_mac ?? c.bt_wake_mac;
      }
    }
    if (typeof json.low_battery_threshold === "number") {
      const t = Math.trunc(json.low_battery_threshold);
      if (t >= 5 && t <= 50) c.low_battery_threshold = t;
      else fail("Low battery threshold must be between 5 and 50 percent");
    }
    return error;
  }

  // schedules_may_manage(): url's server has a URL schedule, each with manage_config
  function mayManage(url) {
    const own = state.config.rotate_schedules.filter(
      (s) => s.source === "url" && serverOf(s.url) === serverOf(url)
    );
    return own.length > 0 && own.every((s) => s.manage_config);
  }

  // fetch_apply_remote_config(): the X-Config-Payload of a fetch from url
  function serverPush(url, payload) {
    if (!mayManage(url)) return { applied: false, error: "" };
    let error = "";
    if (isPlainObject(payload.config)) error = applyConfig(payload.config, true);
    if (isPlainObject(payload.processing_settings)) {
      state.processing = processingFromJson(payload.processing_settings, state.system.display_type);
      state.processingSaved = true;
    }
    if (isPlainObject(payload.color_palette))
      state.palette = paletteFromJson(payload.color_palette);
    return { applied: true, error };
  }

  function albumImages(name) {
    const album = state.albums[name];
    return album.images.map((img) => {
      const entry = { filename: img.filename, album: name };
      if (img.thumbnail) entry.thumbnail = img.thumbnail.filename;
      return entry;
    });
  }

  function findImage(filepath) {
    const slash = filepath.indexOf("/");
    if (slash < 0) return null;
    const album = state.albums[filepath.slice(0, slash)];
    const name = filepath.slice(slash + 1);
    if (!album) return null;
    const index = album.images.findIndex((img) => img.filename === name);
    return index < 0 ? null : { album, index, image: album.images[index] };
  }

  // Requests that draw or store a picture, refused while an update installs
  const PICTURE_REQUESTS = new Set([
    "POST /api/display",
    "POST /api/display-image",
    "POST /api/rotate",
    "POST /api/upload",
    "POST /api/calibration/display",
  ]);

  // A panel refresh: 503 while one is already running
  function refreshPanel(res, displayed, thumbnail = null) {
    if (state.displayBusy) {
      state.displayBusy = false;
      sendJson(res, { status: "busy", message: "Display is currently updating, please wait" }, 503);
      return false;
    }
    state.displayed = displayed;
    state.displayedThumbnail = thumbnail;
    state.displayCount++;
    return true;
  }

  // The firmware's (filepath) JSON body for /api/display and /api/delete
  async function filepathFrom(req) {
    const body = await readBody(req);
    if (body.length === 0) throw new HttpError(400, "No data received");
    const json = parseJson(body);
    if (json === undefined) throw new HttpError(400, "Invalid JSON");
    if (typeof json.filepath !== "string") throw new HttpError(400, "Missing filepath");
    if (json.filepath.includes("..")) throw new HttpError(400, "Invalid filepath");
    return json.filepath;
  }

  // parse_multipart_upload(): { image, thumbnail } parts, the image a .png or
  // .epdgz when an album upload requires it
  async function multipartFrom(req, requirePng) {
    const type = req.headers["content-type"];
    if (!type) throw new HttpError(400, "No Content-Type header");
    const boundary = boundaryOf(type);
    if (!boundary) throw new HttpError(400, "No boundary found");
    const parts = parseMultipart(await readBody(req), boundary);
    const image = parts.find((p) => p.name === "image" && p.filename !== undefined);
    const thumbnail = parts.find((p) => p.name === "thumbnail" && p.filename !== undefined);
    if (image && requirePng && !/\.(png|epdgz)$/i.test(image.filename)) {
      throw new HttpError(400, "Only PNG and EPDGZ files are allowed");
    }
    return { image, thumbnail };
  }

  // wifi_provisioning_scan_handler, served by both servers
  function wifiScan(req, res) {
    const best = new Map();
    for (const ap of state.provision.aps) {
      if (!ap.ssid) continue;
      if (!best.has(ap.ssid) || ap.rssi > best.get(ap.ssid).rssi) best.set(ap.ssid, ap);
    }
    sendJson(res, JSON.stringify([...best.values()].sort((a, b) => b.rssi - a.rssi)));
  }

  const routes = {
    "GET /api/system-info": (req, res) => sendJson(res, state.system),
    "GET /api/wifi/scan": wifiScan,
    // wifi_mode_handler (#90): a network is joined before anything changes;
    // the restart into the new mode is immediate here
    "POST /api/wifi/mode": async (req, res) => {
      const json = parseJson(await readBody(req));
      const mode = json?.mode;
      if (mode !== "sta" && mode !== "hotspot") {
        sendJson(res, { error: 'mode must be "sta" or "hotspot"' }, 400);
        return;
      }
      if (mode === state.config.wifi_mode) {
        sendJson(res, { status: "success", restart: false });
        return;
      }
      if (mode === "sta") {
        const ssid = typeof json.ssid === "string" ? json.ssid : "";
        const typed = typeof json.password === "string" ? json.password : "";
        // wifi_mode_sta_password: none typed keeps the saved network's
        const password =
          typed || (ssid === state.config.wifi_ssid ? (state.provision.joinable[ssid] ?? "") : "");
        if (!ssid) {
          sendJson(res, { error: "A WiFi network name is required" }, 400);
          return;
        }
        if (state.provision.joinable[ssid] !== password) {
          sendJson(
            res,
            {
              error:
                "Could not join that network. Check the name and password. " +
                `Use a ${state.provision.info.wifi_bands} network.`,
            },
            400
          );
          return;
        }
        state.config.wifi_ssid = ssid;
      }
      state.config.wifi_mode = mode;
      sendJson(res, {
        status: "success",
        restart: true,
        ...(mode === "hotspot" ? { ssid: "PhotoFrame - A1B2C", password: "mockhotspot2" } : {}),
      });
    },
    // time_set_handler: only a hotspot frame takes the browser's clock
    "POST /api/time": async (req, res) => {
      const timestamp = parseJson(await readBody(req))?.timestamp;
      if (
        state.config.wifi_mode !== "hotspot" ||
        typeof timestamp !== "number" ||
        timestamp < 1704067200
      ) {
        sendJson(
          res,
          { error: "The clock is set from the browser only in hotspot mode, to a time after 2024" },
          409
        );
        return;
      }
      state.time.timestamp = Math.floor(timestamp);
      state.time.wallClock = new Date(state.time.timestamp * 1000)
        .toISOString()
        .slice(0, 19)
        .replace("T", " ");
      sendJson(res, { status: "success" });
    },
    "GET /api/battery": (req, res) => sendJson(res, state.battery),
    "POST /api/keep_alive": (req, res) => {
      state.keepAlives++;
      sendJson(res, '{"status":"ok"}');
    },
    "GET /api/time": (req, res) =>
      sendJson(res, {
        time: state.time.wallClock,
        timestamp: state.time.timestamp,
        timezone: state.config.timezone,
      }),
    "POST /api/time/sync": (req, res) => {
      if (state.timeSyncFails) {
        sendJson(res, { status: "error", message: "Failed to trigger NTP sync" });
        return;
      }
      sendJson(res, {
        status: "success",
        time: state.time.wallClock,
        timestamp: state.time.timestamp,
        timezone: state.config.timezone,
      });
    },
    "GET /api/config": (req, res) => sendJson(res, configJson()),
    "POST /api/config": configWrite,
    "PATCH /api/config": configWrite,
    "POST /api/trust-certificate": async (req, res) => {
      const wanted = parseJson(await readBody(req))?.url;
      const scheds = state.config.rotate_schedules;
      const url = wanted
        ? scheds.find((s) => s.url === wanted)?.url
        : scheds.find((s) => s.source === "url" && s.url)?.url;
      if (wanted && !url) {
        sendJson(res, '{"message":"No schedule has that URL","status":"error"}', 400);
      } else if (!url?.startsWith("https://")) {
        sendJson(res, '{"message":"Image URL is not an HTTPS URL","status":"error"}', 400);
      } else {
        const why = trustServer(url);
        if (why) sendJson(res, { message: "Connection failed", status: "error" }, 400);
        else
          sendJson(res, {
            ca_cert_set: pinned(url),
            ca_cert_server: pinned(url) ? url : "",
            ca_cert_servers: state.config.ca_cert_servers,
            status: "success",
          });
      }
    },
    "GET /api/debug/log": (req, res) => {
      if (!state.debugLog) throw new HttpError(404, "No debug logs available");
      res.writeHead(200, {
        "Content-Type": "text/plain",
        "Content-Disposition": 'attachment; filename="debug.log"',
      });
      res.end(state.debugLog);
    },
    "DELETE /api/debug/log": (req, res) => {
      state.debugLog = "";
      sendJson(res, '{"status":"success"}');
    },
    "POST /api/crash/clear": (req, res) => {
      state.system.last_crash = null;
      sendJson(res, '{"status":"success"}');
    },
    "POST /api/sleep": (req, res) => {
      state.sleeps++;
      sendJson(res, { status: "success", message: "Entering sleep mode" });
      // From now on the frame is gone until something wakes it
      res.on("finish", () => (state.asleep = true));
    },
    "POST /api/rotate": (req, res) => {
      if (state.config.rotation_mode === "url") {
        if (state.urlFetchError) {
          state.config.last_fetch_error = state.urlFetchError;
          sendJson(res, { status: "error", message: state.urlFetchError }, 502);
          return;
        }
        const shown = { source: "url", url: state.config.image_url };
        if (!refreshPanel(res, shown, THUMBNAIL_JPEG)) return;
      } else {
        const all = Object.entries(state.albums)
          .filter(([, a]) => a.enabled)
          .flatMap(([name, a]) => a.images.map((img) => `${name}/${img.filename}`));
        lastDisplayedIndex = all.length ? (lastDisplayedIndex + 1) % all.length : -1;
        const filepath = all[lastDisplayedIndex];
        if (!refreshPanel(res, filepath ? { source: "album", filepath } : null)) return;
      }
      sendJson(res, { status: "success", message: "Image rotation triggered" });
    },
    "GET /api/albums": (req, res) => {
      requireStorage();
      sendJson(
        res,
        Object.entries(state.albums).map(([name, a]) => ({ name, enabled: a.enabled }))
      );
    },
    "POST /api/albums": async (req, res) => {
      requireStorage();
      const json = parseJson(await readBody(req));
      if (json === undefined) throw new HttpError(400, "Invalid JSON");
      if (typeof json.name !== "string") throw new HttpError(400, "Missing album name");
      if (!albumNameValid(json.name)) throw new HttpError(400, "Invalid album name");
      if (state.albums[json.name]) throw new HttpError(500, "Failed to create album");
      state.albums[json.name] = { enabled: true, images: [] };
      sendJson(res, { status: "success" });
    },
    "DELETE /api/albums": (req, res, url) => {
      requireStorage();
      if (!url.search) throw new HttpError(400, "Missing album name");
      const name = url.searchParams.get("name");
      if (name === null) throw new HttpError(400, "Missing album name parameter");
      if (!albumNameValid(name) || name === "Default") {
        throw new HttpError(400, "Invalid album name");
      }
      if (!state.albums[name]) throw new HttpError(500, "Failed to delete album");
      delete state.albums[name];
      sendJson(res, { status: "success" });
    },
    "PUT /api/albums/enabled": async (req, res, url) => {
      requireStorage();
      if (!url.search) throw new HttpError(400, "Missing album name");
      const name = url.searchParams.get("name");
      if (name === null) throw new HttpError(400, "Missing album name parameter");
      const json = parseJson(await readBody(req));
      if (json === undefined) throw new HttpError(400, "Invalid JSON");
      if (typeof json.enabled !== "boolean") throw new HttpError(400, "Missing enabled field");
      if (!state.albums[name]) throw new HttpError(500, "Failed to update album");
      state.albums[name].enabled = json.enabled;
      sendJson(res, { status: "success" });
    },
    "GET /api/images": (req, res, url) => {
      requireStorage();
      const name = url.searchParams.get("album");
      if (name === null) throw new HttpError(400, "Missing album parameter");
      if (!albumNameValid(name)) throw new HttpError(400, "Invalid album");
      if (!state.albums[name]) throw new HttpError(500, "Failed to open album directory");
      sendJson(res, albumImages(name));
    },
    // The thumbnail of what the panel shows; a picture without one: 404
    "GET /api/current_image": (req, res) => {
      const { source, filepath } = state.displayed ?? {};
      const thumb =
        source === "album" ? findImage(filepath)?.image.thumbnail?.data : state.displayedThumbnail;
      if (!thumb) throw new HttpError(404, "No image currently displayed");
      res.writeHead(200, { "Content-Type": "image/jpeg", "Cache-Control": "public, max-age=30" });
      res.end(thumb);
    },
    "GET /api/image": (req, res, url) => {
      requireStorage();
      if (!url.search) throw new HttpError(400, "No filename specified");
      const filepath = url.searchParams.get("filepath");
      if (filepath === null) throw new HttpError(400, "Missing filepath parameter");
      if (filepath.includes("..")) throw new HttpError(400, "Invalid filepath");
      // A thumbnail is served by its own name; an image by its own bytes
      const slash = filepath.indexOf("/");
      const album = state.albums[filepath.slice(0, slash)];
      const name = filepath.slice(slash + 1);
      const thumb = album?.images.find((img) => img.thumbnail?.filename === name)?.thumbnail;
      if (thumb) {
        res.writeHead(200, { "Content-Type": "image/jpeg" });
        res.end(thumb.data);
        return;
      }
      const found = findImage(filepath);
      if (!found) throw new HttpError(404, "Image not found");
      res.writeHead(200, { "Content-Type": "application/octet-stream" });
      res.end(found.image.data);
    },
    "POST /api/upload": async (req, res, url) => {
      requireStorage();
      const albumName = url.searchParams.get("album") ?? "Default";
      if (!albumNameValid(albumName)) throw new HttpError(400, "Invalid album name");
      const { image, thumbnail } = await multipartFrom(req, true);
      if (!image || !thumbnail) {
        throw new HttpError(400, "Upload incomplete - expected image and thumbnail");
      }
      const base = image.filename.replace(/\.[^.]*$/, "");
      if (/[/\\]/.test(image.filename) || !albumNameValid(base)) {
        throw new HttpError(400, "Invalid file name");
      }
      const ext = /\.epdgz$/i.test(image.filename) ? ".epdgz" : ".png";
      // The album's directory is made on the first upload into it
      const album = (state.albums[albumName] ??= { enabled: true, images: [] });
      const filename = `${base}${ext}`;
      album.images = album.images.filter((img) => img.filename !== filename);
      album.images.push({
        filename,
        album: albumName,
        data: Buffer.from(image.data),
        contentType: image.contentType,
        thumbnail: { filename: `${base}.jpg`, data: Buffer.from(thumbnail.data) },
      });
      state.system.storage_used += image.data.length + thumbnail.data.length;
      sendJson(res, { status: "success", filepath: `${storageRoot()}/${albumName}/${filename}` });
    },
    "POST /api/delete": async (req, res) => {
      requireStorage();
      const filepath = await filepathFrom(req);
      const found = findImage(filepath);
      if (!found) throw new HttpError(500, "Failed to delete file");
      found.album.images.splice(found.index, 1);
      sendJson(res, { status: "success" });
    },
    // move_image_handler with image_routes_move()'s answers
    "POST /api/move": async (req, res) => {
      requireStorage();
      if (state.displayBusy) {
        throw new HttpError(503, "Display is currently updating, please wait");
      }
      const body = await readBody(req);
      const json = body.length ? parseJson(body) : undefined;
      if (json === undefined) throw new HttpError(400, "Invalid JSON");
      if (typeof json.filepath !== "string" || json.filepath.includes("..")) {
        throw new HttpError(400, "Missing filepath");
      }
      if (typeof json.album !== "string") throw new HttpError(400, "Missing album");
      const slash = json.filepath.indexOf("/");
      if (slash <= 0 || !/\.(bmp|png|epdgz)$/i.test(json.filepath)) {
        throw new HttpError(400, "Not an album image");
      }
      if (!albumNameValid(json.album)) throw new HttpError(400, "Invalid album name");
      if (json.filepath.slice(0, slash) === json.album) {
        throw new HttpError(409, "The image is already in that album");
      }
      const found = findImage(json.filepath);
      if (!found) throw new HttpError(404, "Image not found");
      const target = state.albums[json.album];
      if (!target) throw new HttpError(404, "Album not found");
      // any format of the same name would share the thumbnail
      const stem = (name) => name.replace(/\.[^.]*$/, "");
      if (target.images.some((img) => stem(img.filename) === stem(found.image.filename))) {
        throw new HttpError(409, "That album has an image of the same name");
      }
      found.album.images.splice(found.index, 1);
      target.images.push(found.image);
      const filepath = `${json.album}/${found.image.filename}`;
      if (state.displayed?.filepath === json.filepath) state.displayed.filepath = filepath;
      sendJson(res, { status: "success", filepath });
    },
    "POST /api/display": async (req, res) => {
      const filepath = await filepathFrom(req);
      if (!findImage(filepath)) throw new HttpError(500, "Failed to display image");
      if (!refreshPanel(res, { source: "album", filepath })) return;
      sendJson(res, { status: "success" });
    },
    "POST /api/display-image": async (req, res) => {
      const type = req.headers["content-type"] || "";
      let image, thumbnail;
      if (type.startsWith("multipart/")) {
        ({ image, thumbnail } = await multipartFrom(req, false));
        if (!image) throw new HttpError(400, "No image file in multipart upload");
      } else {
        const data = await readBody(req);
        if (data.length === 0) throw new HttpError(400, "Empty request body");
        image = { filename: "", data };
      }
      const known = /\.(jpe?g|png|bmp|epdgz)$/i.test(image.filename) || image.filename === "";
      if (!known) throw new HttpError(400, "Unsupported image format");
      if (
        !refreshPanel(
          res,
          { source: "direct", filename: image.filename, bytes: image.data.length },
          thumbnail ? Buffer.from(thumbnail.data) : null
        )
      )
        return;
      sendJson(res, { status: "success", message: "Image displayed successfully" });
    },
    "POST /api/format-storage": (req, res) => {
      if (!storageReady()) {
        throw new HttpError(400, "Format requires a persistent storage (SD card or flash)");
      }
      state.albums = { Default: { enabled: true, images: [] } };
      state.system.storage_used = 0;
      sendJson(res, { status: "success", message: "Storage formatted successfully" });
    },
    // main/http_server.c panel_handler: the frame restarts to drive another
    // panel, which here is at once
    "POST /api/panel": async (req, res) => {
      const body = await readBody(req);
      let id;
      try {
        id = JSON.parse(body.toString("utf8")).panel;
      } catch {
        id = undefined;
      }
      if (typeof id !== "string") throw new HttpError(400, "Missing panel");
      if (!state.boardPanels.includes(id)) throw new HttpError(400, "Unknown panel");
      const restart = id !== state.system.panel;
      if (restart) {
        state.panelChanges++;
        Object.assign(state.system, panelFields(id));
        // Defaults are worked out at boot for the panel driven; saved
        // settings stay (processing_settings.c)
        if (!state.processingSaved) state.processing = defaultProcessing(state.system.display_type);
      }
      sendJson(res, { status: "success", restart });
    },
    "POST /api/factory-reset": (req, res) => {
      state.factoryResets++;
      sendJson(
        res,
        '{"status":"success","message":"Factory reset initiated. Device will restart."}'
      );
    },
    "POST /api/calibration/display": (req, res) => {
      if (state.calibrationFails) {
        sendJson(res, '{"status":"error","message":"Failed to display calibration pattern"}', 500);
        return;
      }
      state.displayed = { source: "calibration" };
      sendJson(res, '{"status":"success","message":"Calibration pattern displayed"}');
    },
    "GET /api/settings/processing": (req, res) => sendJson(res, processingToJson(state.processing)),
    "POST /api/settings/processing": async (req, res) => {
      const body = await readBody(req);
      if (body.length === 0 || body.length > 8192) {
        throw new HttpError(400, "Request body missing or too large");
      }
      const json = parseJson(body);
      if (!isPlainObject(json)) throw new HttpError(400, "Invalid JSON");
      state.processing = processingFromJson(json, state.system.display_type);
      state.processingSaved = true;
      sendJson(res, '{"success":true}');
    },
    "DELETE /api/settings/processing": (req, res) => {
      state.processing = defaultProcessing(state.system.display_type);
      state.processingSaved = false;
      sendJson(res, processingToJson(state.processing));
    },
    "GET /api/settings/palette": (req, res) =>
      sendJson(res, paletteToJson(state.palette, state.system.display_type)),
    "POST /api/settings/palette": async (req, res) => {
      const body = await readBody(req);
      if (body.length === 0 || body.length > 8192) {
        throw new HttpError(400, "Request body missing or too large");
      }
      const json = parseJson(body);
      if (!isPlainObject(json)) throw new HttpError(400, "Invalid JSON");
      state.palette = paletteFromJson(json);
      sendJson(res, '{"success":true}');
    },
    "DELETE /api/settings/palette": (req, res) => {
      state.palette = defaultPalette();
      sendJson(res, '{"success":true}');
    },
    "GET /api/ota/status": (req, res) => {
      const ota = state.ota;
      // An install moves on each time it is looked at, so a test can follow
      // it to the end without waiting on a clock
      if (ota.state === "downloading") {
        ota.progress_percent = Math.min(100, ota.progress_percent + 50);
        if (ota.progress_percent >= 100) ota.state = "installing";
      } else if (ota.state === "installing") {
        ota.state = "success";
      }
      const body = {
        state: ota.state,
        device_id: state.system.device_id,
        channel: ota.channel,
        current_version: ota.current_version,
        latest_version: ota.latest_version,
        progress_percent: ota.progress_percent,
      };
      if (ota.rolled_back_version) body.rolled_back_version = ota.rolled_back_version;
      if (ota.other_rolled_back_version)
        body.other_rolled_back_version = ota.other_rolled_back_version;
      if (ota.state === "error" && ota.error_message) body.error_message = ota.error_message;
      if (state.config.auto_update && ota.auto_update_error)
        body.auto_update_error = ota.auto_update_error;
      sendJson(res, body);
    },
    "PUT /api/ota/channel": async (req, res) => {
      const { channel } = parseJson(await readBody(req)) || {};
      const ota = state.ota;
      if (!["stable", "dev"].includes(channel))
        return sendJson(res, { error: "Invalid channel" }, 400);
      if (["checking", "downloading", "installing", "success"].includes(ota.state)) {
        return sendJson(res, { error: "Firmware update busy" }, 409);
      }
      if (ota.channel !== channel) {
        Object.assign(ota, { channel, latest_version: "", state: "idle", progress_percent: 0 });
      }
      sendJson(res, { status: "success" });
    },
    "POST /api/ota/check": (req, res) => {
      const ota = state.ota;
      if (ota.checkFails || ["checking", "downloading", "installing"].includes(ota.state)) {
        sendJson(res, { status: "error", message: "Failed to check for updates" });
        return;
      }
      const release = ota.channel === "dev" ? ota.devRelease : ota.release;
      ota.latest_version = release || ota.current_version;
      const available = ota.latest_version !== ota.current_version;
      ota.state = available ? "update_available" : "idle";
      sendJson(res, { update_available: available, status: "success" });
    },
    "POST /api/ota/update": (req, res) => {
      const ota = state.ota;
      const channel = req.headers["x-ota-channel"];
      const version = req.headers["x-ota-version"];
      if (
        (channel !== undefined || version !== undefined) &&
        (channel !== ota.channel || version !== ota.latest_version)
      ) {
        return sendJson(res, { status: "error", message: "Firmware offer changed. Check again." });
      }
      if (ota.state !== "update_available") {
        sendJson(res, {
          status: "error",
          message: "No update available or update already in progress",
        });
        return;
      }
      ota.state = "downloading";
      ota.progress_percent = 0;
      state.otaInstalls++;
      sendJson(res, { status: "success", message: "OTA update started" });
    },
    // ota_install_upload(): an app image of this project, installed as it
    // streams in (the board marker check isn't mocked)
    "POST /api/ota/upload": async (req, res) => {
      const body = await readBody(req);
      const isApp = body.length >= 112 && body[0] === 0xe9 && body.readUInt32LE(32) === 0xabcd5432;
      if (!isApp) {
        sendJson(
          res,
          {
            status: "error",
            message:
              "Not an app image: use the esp32-photoframe-<board>.bin file, not the merged one",
          },
          400
        );
        return;
      }
      state.ota.state = "success";
      state.otaUploads++;
      sendJson(res, { status: "success", message: "Firmware installed, restarting" });
    },
  };

  async function configWrite(req, res) {
    const body = await readBody(req);
    if (body.length + 1 > 4096) throw new HttpError(400, "Request body too large");
    const json = parseJson(body);
    if (json === undefined || json === null) throw new HttpError(400, "Invalid JSON");
    const error = isPlainObject(json) ? applyConfig(json) : "";
    if (error) {
      sendJson(res, { status: "error", message: error }, 400);
      return;
    }
    sendJson(res, { status: "success" });
  }

  // The setup hotspot's own server (wifi_provisioning.c): no password gate,
  // no Host check (the captive portal answers every name)
  const provisionRoutes = {
    "GET /api/keep_alive": (req, res) => sendJson(res, '{"status":"ok"}'),
    "GET /api/provision/info": (req, res) => sendJson(res, state.provision.info),
    "GET /api/wifi/scan": wifiScan,
    "POST /save": async (req, res) => {
      const origin = req.headers.origin;
      if (origin !== undefined && !/^https?:\/\//i.test(origin)) {
        throw new HttpError(403, "Cross-site request refused");
      }
      if (origin !== undefined) {
        const hostport = origin.replace(/^https?:\/\//i, "").split("/")[0];
        if (hostport.toLowerCase() !== (req.headers.host || "").toLowerCase()) {
          throw new HttpError(403, "Cross-site request refused");
        }
      }
      const body = await readBody(req);
      if (body.length === 0) throw new HttpError(400, "No data received");
      const form = new URLSearchParams(body.toString("utf8"));
      const mode = form.get("mode") ?? "sta";
      if (mode !== "sta" && mode !== "hotspot") throw new HttpError(400, "Unknown mode");
      if (mode === "hotspot") {
        state.provision.saved = {
          mode,
          deviceName: form.get("deviceName") || state.provision.info.device_name,
          timezone: form.get("timezone") || state.provision.info.timezone,
        };
        sendText(res, 200, "<html><body><h1>Hotspot Mode Set!</h1></body></html>");
        return;
      }
      const ssid = form.get("ssid");
      if (!ssid) throw new HttpError(400, "Missing SSID");
      const wantStatic = form.get("ipMode") === "static";
      if (
        wantStatic &&
        !["staticIp", "staticNetmask", "staticGateway"].every((k) => isIpv4(form.get(k) ?? ""))
      ) {
        throw new HttpError(
          400,
          "Invalid static IP configuration (IP, netmask and gateway must be valid IPv4 addresses)"
        );
      }
      const dns = form.get("dnsServer");
      if (dns && !isIpv4(dns)) throw new HttpError(400, "Invalid DNS server address");
      const password = form.get("password") ?? "";
      const expected = state.provision.joinable[ssid];
      if (expected === undefined || expected !== password) {
        sendText(
          res,
          400,
          "<html><body><h1>WiFi Connection Failed</h1><p>Could not connect to the WiFi network. " +
            "Please check your credentials and try again.</p></body></html>"
        );
        return;
      }
      state.provision.saved = {
        ssid,
        password,
        deviceName: form.get("deviceName") || state.provision.info.device_name,
        ipMode: wantStatic ? "static" : "dhcp",
        staticIp: form.get("staticIp") ?? "",
        staticNetmask: form.get("staticNetmask") ?? "",
        staticGateway: form.get("staticGateway") ?? "",
        dnsServer: dns ?? "",
        timezone: form.get("timezone") || state.provision.info.timezone,
      };
      sendText(
        res,
        200,
        "<html><body><h1>WiFi Configured!</h1><p>Successfully connected to your WiFi network.</p>" +
          "<p>Device will restart in 3 seconds...</p></body></html>"
      );
    },
  };

  async function handleControl(req, res, url) {
    if (url.pathname === "/__mock/health") return sendJson(res, { ok: true });
    if (url.pathname === "/__mock/reset" && req.method === "POST") {
      const opts = parseJson(await readBody(req)) ?? {};
      state = createState(opts.profile ?? profile);
      if (opts.mode) state.mode = opts.mode;
      if (opts.patch) deepMerge(state, opts.patch);
      requests = [];
      limiter.reset();
      lastDisplayedIndex = -1;
      return sendJson(res, { ok: true });
    }
    if (url.pathname === "/__mock/state" && req.method === "GET") {
      // File contents are reported by size only
      const json = JSON.stringify(state, (key, value) =>
        value?.type === "Buffer" && Array.isArray(value.data) ? { bytes: value.data.length } : value
      );
      return sendJson(res, json);
    }
    if (url.pathname === "/__mock/state" && req.method === "PATCH") {
      deepMerge(state, parseJson(await readBody(req)) ?? {});
      return sendJson(res, { ok: true });
    }
    if (url.pathname === "/__mock/requests") return sendJson(res, requests);
    if (url.pathname === "/__mock/server-push" && req.method === "POST") {
      const { url: from, payload } = parseJson(await readBody(req)) ?? {};
      return sendJson(res, serverPush(from, JSON.parse(payload)));
    }
    sendErr(res, 404, "unknown mock control route");
  }

  async function handle(req, res) {
    const url = new URL(req.url, "http://frame");
    if (url.pathname.startsWith("/__mock/")) return handleControl(req, res, url);

    if (state.asleep) {
      // Deep sleep: nothing answers
      req.socket.destroy();
      return;
    }
    requests.push({
      method: req.method,
      path: url.pathname,
      query: Object.fromEntries(url.searchParams),
      origin: req.headers.origin,
      authorization: req.headers.authorization !== undefined,
    });

    const key = `${req.method} ${url.pathname}`;
    if (state.mode === "provision") {
      const handler = provisionRoutes[key];
      if (!handler) {
        // The captive portal answers anything else with a page that sends the
        // phone's browser back to setup
        return sendText(res, 200, "<html><head><meta http-equiv='refresh' content='0;url=/'>");
      }
      return handler(req, res, url);
    }

    const refused = foreignRequestError(req, state.config.device_name);
    if (refused) return sendJson(res, { error: refused }, 403);
    const auth = checkAuth(req, state.httpPassword, limiter);
    if (auth !== "ok") {
      if (auth.lockedOutMs) {
        return sendJson(res, '{"error":"too many wrong passwords, try again later"}', 429, {
          "Retry-After": String(Math.ceil(auth.lockedOutMs / 1000)),
        });
      }
      return sendJson(res, '{"error":"authentication required"}', 401, {
        "WWW-Authenticate": 'Basic realm="ESP32 PhotoFrame"',
      });
    }

    const handler = routes[key];
    if (!handler) {
      const known = Object.keys(routes).some((r) => r.endsWith(` ${url.pathname}`));
      return known
        ? sendErr(res, 405, "Request method for this URI is not handled by server")
        : sendErr(res, 404, "This URI does not exist");
    }
    if (
      PICTURE_REQUESTS.has(key) &&
      ["downloading", "installing", "success"].includes(state.ota.state)
    ) {
      const message = "Installing a firmware update, try again in a minute";
      return sendJson(res, { status: "busy", message }, 503);
    }
    return handler(req, res, url);
  }

  const server = createServer((req, res) => {
    Promise.resolve(handle(req, res)).catch((error) => {
      if (error instanceof HttpError) sendErr(res, error.status, error.message);
      else {
        console.error(error);
        sendErr(res, 500, "Internal Server Error");
      }
    });
  });

  return {
    server,
    get state() {
      return state;
    },
    listen(port = 0, host = "127.0.0.1") {
      return new Promise((resolve) => {
        server.listen(port, host, () => resolve(`http://${host}:${server.address().port}`));
      });
    },
    close() {
      return new Promise((resolve) => server.close(resolve));
    },
  };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const arg = (name, fallback) => {
    const i = process.argv.indexOf(`--${name}`);
    return i > 0 ? process.argv[i + 1] : fallback;
  };
  const frame = createMockFrame({ profile: arg("profile", "e1002") });
  const url = await frame.listen(Number(arg("port", 4810)), arg("host", "127.0.0.1"));
  console.log(`mock frame (${frame.state.profile}) listening on ${url}`);
}
