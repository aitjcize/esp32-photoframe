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
