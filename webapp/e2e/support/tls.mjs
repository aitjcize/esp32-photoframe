// HTTPS servers on the test machine for the device-mode HTTPS specs: the
// frame fetches from them over the LAN. Certificates are made fresh for each
// run with the openssl CLI (Node can't issue X.509), naming the address the
// frame reaches this machine on.
import { execFileSync } from "node:child_process";
import dgram from "node:dgram";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import http from "node:http";
import https from "node:https";
import { tmpdir } from "node:os";
import { join } from "node:path";

// This machine's address on the route to `host`. Connecting a UDP socket
// sends nothing; it only picks the interface.
export function localAddressFacing(host) {
  return new Promise((resolve, reject) => {
    const socket = dgram.createSocket("udp4");
    socket.on("error", reject);
    socket.connect(9, host, () => {
      const { address } = socket.address();
      socket.close();
      resolve(address);
    });
  });
}

// Certificates for `ip`, in a temporary directory:
//   selfSigned(), each call another self-signed server certificate
//   ca, and caSigned(), each call another server certificate issued by it
export class CertFactory {
  constructor(ip) {
    this.ip = ip;
    this.dir = mkdtempSync(join(tmpdir(), "e2e-tls-"));
    this.count = 0;
    this.ca = this.#make("ca", [
      "-x509",
      "-subj",
      "/CN=e2e test CA",
      "-addext",
      "basicConstraints=critical,CA:TRUE",
      "-addext",
      "keyUsage=critical,keyCertSign,cRLSign",
    ]);
  }

  #path(name) {
    return join(this.dir, name);
  }

  #make(name, args) {
    const key = this.#path(`${name}.key`);
    const out = this.#path(`${name}.${args.includes("-x509") ? "pem" : "csr"}`);
    execFileSync(
      "openssl",
      ["req", "-newkey", "rsa:2048", "-nodes", "-keyout", key, "-out", out, "-days", "2", ...args],
      { stdio: "pipe" }
    );
    return { key: readFileSync(key), cert: args.includes("-x509") ? readFileSync(out) : null, out };
  }

  // What a NAS or Home Assistant generates for itself: no CA flag
  selfSigned() {
    const name = `self${++this.count}`;
    return this.#make(name, [
      "-x509",
      "-subj",
      `/CN=${this.ip}`,
      "-addext",
      `subjectAltName=IP:${this.ip}`,
      "-addext",
      "basicConstraints=critical,CA:FALSE",
    ]);
  }

  caSigned() {
    const name = `leaf${++this.count}`;
    const req = this.#make(name, [
      "-subj",
      `/CN=${this.ip}`,
      "-addext",
      `subjectAltName=IP:${this.ip}`,
    ]);
    const ext = this.#path(`${name}.ext`);
    writeFileSync(ext, `subjectAltName=IP:${this.ip}\nbasicConstraints=critical,CA:FALSE\n`);
    const pem = this.#path(`${name}.pem`);
    execFileSync(
      "openssl",
      [
        "x509",
        "-req",
        "-in",
        req.out,
        "-CA",
        this.#path("ca.pem"),
        "-CAkey",
        this.#path("ca.key"),
        "-set_serial",
        String(1000 + this.count),
        "-days",
        "2",
        "-extfile",
        ext,
        "-out",
        pem,
      ],
      { stdio: "pipe" }
    );
    return { key: req.key, cert: readFileSync(pem) };
  }

  // The server's certificate followed by the CA's, as a server sends its chain
  withChain(leaf) {
    return { key: leaf.key, cert: Buffer.concat([leaf.cert, this.ca.cert]) };
  }

  dispose() {
    rmSync(this.dir, { recursive: true, force: true });
  }
}

// An HTTPS (or, without a certificate, HTTP) server answering what the frame
// asks: GET of any path is `image` as a JPEG; POST (Home Assistant's notify)
// is {"rotate": true}. `requests` lists what it was asked; use() swaps the
// certificate for the next connections.
export async function startServer({ image, tls }) {
  const requests = [];
  const handler = (req, res) => {
    let body = "";
    req.on("data", (chunk) => (body += chunk));
    req.on("end", () => {
      requests.push({ method: req.method, path: req.url, body });
      if (req.method === "POST") {
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(JSON.stringify({ rotate: true }));
      } else {
        res.writeHead(200, { "Content-Type": "image/jpeg", "Content-Length": image.length });
        res.end(image);
      }
    });
  };
  const server = tls ? https.createServer(tls, handler) : http.createServer(handler);
  // A frame reaching for a certificate it doesn't trust drops the handshake
  server.on("tlsClientError", () => {});
  await new Promise((resolve) => server.listen(0, "0.0.0.0", resolve));
  return {
    port: server.address().port,
    requests,
    use(next) {
      server.setSecureContext(next);
    },
    close() {
      server.closeAllConnections?.();
      return new Promise((resolve) => server.close(resolve));
    },
  };
}
