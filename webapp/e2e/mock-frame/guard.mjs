// The checks every firmware route runs before its handler: the Host/Origin
// guard (main/request_guard.c, refuse_foreign_request in main/http_server.c)
// and the optional device password (http_auth_check, docs/API.md).

const PRIVATE_SUFFIXES = [".local", ".lan", ".home", ".internal", ".home.arpa", ".localdomain"];

// Lowercase host without port or trailing dot, or null when there is none
function normalizeHost(host) {
  if (!host) return null;
  let name;
  let ipv6 = false;
  if (host.startsWith("[")) {
    const end = host.indexOf("]");
    if (end < 0) return null;
    name = host.slice(0, end + 1);
    ipv6 = true;
  } else {
    name = host.split(":")[0];
  }
  name = name.toLowerCase().replace(/\.$/, "");
  return name ? { name, ipv6 } : null;
}

function isIpv4(s) {
  const parts = s.split(".");
  return parts.length === 4 && parts.every((p) => /^\d{1,3}$/.test(p) && Number(p) <= 255);
}

// sanitize_hostname(): the frame's mDNS label for its device name
export function hostnameFor(deviceName) {
  let out = "";
  for (const c of deviceName) {
    if (/[A-Za-z0-9]/.test(c)) out += c.toLowerCase();
    else if (out && !out.endsWith("-")) out += "-";
  }
  return out.replace(/-$/, "");
}

export function hostAllowed(host, ownNames = []) {
  const parsed = normalizeHost(host);
  if (!parsed) return false;
  const { name, ipv6 } = parsed;
  if (ipv6 || isIpv4(name)) return true;
  const dot = name.indexOf(".");
  if (dot < 0) return true;
  if (PRIVATE_SUFFIXES.some((suffix) => name.length > suffix.length && name.endsWith(suffix))) {
    return true;
  }
  const label = name.slice(0, dot);
  return ownNames.some((own) => own && own === label);
}

export function originAllowed(origin, host) {
  if (origin === undefined) return true;
  const m = /^https?:\/\/(.*)$/i.exec(origin);
  if (!m || !host) return false;
  const hostport = m[1].split("/")[0];
  return hostport.toLowerCase() === host.toLowerCase();
}

const WRITE_METHODS = new Set(["POST", "PUT", "PATCH", "DELETE"]);

// The JSON error the firmware sends for a refused request, or null to go on
export function foreignRequestError(req, deviceName) {
  const host = req.headers.host;
  if (host !== undefined) {
    const own = hostnameFor(deviceName);
    const ownNames = own === hostnameFor("PhotoFrame") ? [] : [own];
    if (!hostAllowed(host, ownNames)) {
      return "use the frame's IP address or local name (or rename the frame to reach it by its router DNS name)";
    }
  }
  if (WRITE_METHODS.has(req.method) && !originAllowed(req.headers.origin, host)) {
    return "requests from other sites are not allowed";
  }
  return null;
}

// Wrong passwords per client: 5 free, then a 30 s lockout that doubles up to
// 15 minutes (http_auth.c). The fleet-wide limit is not modelled.
const FREE_FAILURES = 5;
const LOCKOUT_MS = 30_000;
const LOCKOUT_MAX_MS = 15 * 60_000;

export class AuthLimiter {
  constructor(now = () => Date.now()) {
    this.now = now;
    this.clients = new Map();
  }

  reset() {
    this.clients.clear();
  }

  // Milliseconds the client still has to wait, 0 when it may try
  retryAfter(addr) {
    const rec = this.clients.get(addr);
    return rec && rec.lockedUntil > this.now() ? rec.lockedUntil - this.now() : 0;
  }

  record(addr, ok) {
    if (ok) {
      this.clients.delete(addr);
      return;
    }
    const rec = this.clients.get(addr) ?? { failures: 0, lockedUntil: 0, lockout: 0 };
    rec.failures++;
    if (rec.failures > FREE_FAILURES) {
      rec.lockout = rec.lockout ? Math.min(rec.lockout * 2, LOCKOUT_MAX_MS) : LOCKOUT_MS;
      rec.lockedUntil = this.now() + rec.lockout;
    }
    this.clients.set(addr, rec);
  }
}

// "ok", "denied" or { lockedOutMs }: the username is ignored, the password is
// the whole credential
export function checkAuth(req, password, limiter) {
  if (!password) return "ok";
  const header = req.headers.authorization;
  if (!header) return "denied";
  const addr = req.socket.remoteAddress;
  const wait = limiter.retryAfter(addr);
  if (wait > 0) return { lockedOutMs: wait };
  let ok = false;
  const m = /^Basic\s+(\S.*)$/i.exec(header);
  if (m) {
    const decoded = Buffer.from(m[1], "base64").toString("utf8");
    const colon = decoded.indexOf(":");
    ok = colon >= 0 && decoded.slice(colon + 1) === password;
  }
  limiter.record(addr, ok);
  return ok ? "ok" : "denied";
}
