import qrcode from "qrcode-generator";

// The WIFI: payload a phone camera joins a WPA network from, as the firmware's
// wifi_qr_payload() writes it: \ ; , : " escaped in the name and password
export function wifiQrPayload(ssid, password) {
  const esc = (s) => s.replace(/([\\;,:"])/g, "\\$1");
  return `WIFI:T:WPA;S:${esc(ssid)};P:${esc(password)};;`;
}

// The payload as a QR image (data: URL)
export function wifiQrDataUrl(ssid, password, cellSize = 4) {
  const qr = qrcode(0, "L");
  qr.addData(wifiQrPayload(ssid, password));
  qr.make();
  return qr.createDataURL(cellSize, 2);
}

// The hotspot a frame with deviceId makes (setup and standalone hotspot), as
// the firmware's get_setup_ap_ssid() names it; "" for an id too short
export function hotspotSsid(deviceId) {
  if (!deviceId || deviceId.length < 12) return "";
  return `PhotoFrame - ${deviceId.slice(7, 12).toUpperCase()}`;
}
