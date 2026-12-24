// The frame's mDNS name for its device name, as sanitize_hostname() in the
// firmware (main/hostname.c) makes it: lowercase letters and digits, one
// hyphen for each run of anything else (each byte of a non-ASCII character
// counts), none leading or trailing, at most 63 characters, "photoframe"
// when nothing is left.
export function mdnsHostname(deviceName, maxLength = 63) {
  let host = "";
  let lastWasHyphen = false;
  for (const byte of new TextEncoder().encode(deviceName || "")) {
    if (host.length >= maxLength) break;
    const c = String.fromCharCode(byte);
    if (/[A-Za-z0-9]/.test(c)) {
      host += c.toLowerCase();
      lastWasHyphen = false;
    } else if (!lastWasHyphen && host.length > 0) {
      host += "-";
      lastWasHyphen = true;
    }
  }
  if (host.endsWith("-")) host = host.slice(0, -1);
  return host || "photoframe".slice(0, maxLength);
}

// The frame sends only full names (*.ts.net) and Tailscale addresses through
// Tailscale, unlike computers, which also take a device's short name. Says so
// for a URL with a one-word host, "" for any other.
export function shortNameHint(url) {
  const host = /^https?:\/\/(?:[^/?#]*@)?([^/?#:[\]]+)/i.exec((url || "").trim())?.[1];
  return host && !host.replace(/\.$/, "").includes(".")
    ? `“${host}” is looked up on your home network. For a Tailscale device, enter its full name, ending in .ts.net.`
    : "";
}
