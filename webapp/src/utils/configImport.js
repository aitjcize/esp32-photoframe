// Checks around importing a config export (Settings > Maintenance).

// Valid JSON is not yet a config export: null, a number, a list or an object without any settings block
// would be "imported" - nothing is sent - and still end in "Config imported successfully!".
export function looksLikeConfigExport(data) {
  if (!data || typeof data !== "object" || Array.isArray(data)) return false;
  return ["config", "processing", "palette"].some(
    (key) => data[key] && typeof data[key] === "object" && !Array.isArray(data[key])
  );
}

// The frame skips a setting of the wrong type and still answers "success". After an import the file is
// compared with what the frame reports now; read-only status values are not settings of the file.
export const IMPORT_NOT_COMPARED =
  /(_configured|_available)$|^(last_fetch_error|http_auth_enabled|ca_cert_set)$/;

export function sameValue(a, b) {
  if (a === b) return true;
  if (typeof a !== "object" || typeof b !== "object" || a === null || b === null) return false;
  const keysA = Object.keys(a);
  return keysA.length === Object.keys(b).length && keysA.every((key) => sameValue(a[key], b[key]));
}

// The imported config's keys the frame now reports differently
export function settingsNotTakenIn(config, now) {
  return Object.keys(config).filter(
    (key) => key in now && !IMPORT_NOT_COMPARED.test(key) && !sameValue(config[key], now[key])
  );
}
