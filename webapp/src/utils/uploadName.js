// The file name an upload gets on the frame.
//
// A short, unique basename from (filename + upload timestamp) so two photos
// that share a name (e.g. "IMG_1234.jpg" from different sources) don't collide
// in the device album. crypto.subtle.digest() requires a secure context
// (HTTPS/localhost) and is undefined on the device's plain-HTTP mDNS origin,
// so we use a 32-bit FNV-1a hash over the payload plus a base-36 millisecond
// suffix. 12 chars total, deterministic from the inputs, collision-resistant
// enough here.
export function uploadBaseName(fileName, uploadTs) {
  const sourceName = fileName.replace(/\.[^/.]+$/, "");
  const payload = `${sourceName}:${uploadTs}`;
  let fnv = 0x811c9dc5;
  for (let i = 0; i < payload.length; i++) {
    fnv ^= payload.charCodeAt(i);
    fnv = Math.imul(fnv, 0x01000193);
  }
  return (fnv >>> 0).toString(16).padStart(8, "0") + uploadTs.toString(36).slice(-4);
}
