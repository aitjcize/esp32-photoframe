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

// ISRG Root X1's subject, as `-nameopt RFC2253,dump_all,dump_der` prints it
const ISRG_ROOT_X1_SUBJECT =
  "subject=CN=#130C4953524720526F6F74205831," +
  "O=#1320496E7465726E65742053656375726974792052657365617263682047726F7570,C=#13025553";

// Certificates for `ip`, in a temporary directory:
//   selfSigned(), each call another self-signed server certificate
//   ca, and caSigned(), each call another server certificate issued by it
//   publicLookalike(name), a chain for a public name whose issuer is named
//     like a root in the frame's CA bundle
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

  #make(name, args, bits = 2048) {
    const key = this.#path(`${name}.key`);
    const out = this.#path(`${name}.${args.includes("-x509") ? "pem" : "csr"}`);
    execFileSync(
      "openssl",
      [
        "req",
        "-newkey",
        `rsa:${bits}`,
        "-nodes",
        "-keyout",
        key,
        "-out",
        out,
        "-days",
        "2",
        ...args,
      ],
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

  // A chain for the public `name` from a CA of ours whose name matches ISRG
  // Root X1's bytes (PrintableStrings, not OpenSSL's default UTF8), so the
  // frame's CA bundle runs the real RSA-4096 check, then refuses it.
  publicLookalike(name) {
    if (!this.lookalikeCa) {
      const config = this.#path("printable.cnf");
      writeFileSync(config, "[req]\ndistinguished_name = dn\nstring_mask = nombstr\n[dn]\n");
      this.lookalikeCa = this.#make(
        "lookalike-ca",
        [
          "-x509",
          "-config",
          config,
          "-subj",
          "/C=US/O=Internet Security Research Group/CN=ISRG Root X1",
          "-addext",
          "basicConstraints=critical,CA:TRUE",
          "-addext",
          "keyUsage=critical,keyCertSign,cRLSign",
        ],
        4096
      );
      const subject = execFileSync(
        "openssl",
        [
          "x509",
          "-in",
          this.#path("lookalike-ca.pem"),
          "-noout",
          "-subject",
          "-nameopt",
          "RFC2253,dump_all,dump_der",
        ],
        { encoding: "utf8" }
      ).trim();
      if (subject !== ISRG_ROOT_X1_SUBJECT) {
        throw new Error(`the lookalike root's name isn't ISRG Root X1's bytes: ${subject}`);
      }
    }
    const id = `lookalike${++this.count}`;
    const req = this.#make(id, ["-subj", `/CN=${name}`]);
    const ext = this.#path(`${id}.ext`);
    writeFileSync(ext, `subjectAltName=DNS:${name}\nbasicConstraints=critical,CA:FALSE\n`);
    const pem = this.#path(`${id}.pem`);
    execFileSync(
      "openssl",
      [
        "x509",
        "-req",
        "-in",
        req.out,
        "-CA",
        this.#path("lookalike-ca.pem"),
        "-CAkey",
        this.#path("lookalike-ca.key"),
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
    return { key: req.key, cert: Buffer.concat([readFileSync(pem), this.lookalikeCa.cert]) };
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
// asks: GET is `pictures[path]` ({ type, body }), or `image` as a JPEG; POST (Home Assistant's notify)
// is {"rotate": true}. `requests` lists what it was asked, `tlsErrors` the
// handshakes that failed (a frame refusing the certificate); use() swaps the
// certificate for the next connections.
export async function startServer({ image, tls, configPayload, pictures = {} }) {
  const requests = [];
  const tlsErrors = [];
  const handler = (req, res) => {
    let body = "";
    req.on("data", (chunk) => (body += chunk));
    req.on("end", () => {
      requests.push({ method: req.method, path: req.url, headers: req.headers, body });
      if (req.method === "POST") {
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(JSON.stringify({ rotate: true }));
      } else {
        const payload = configPayload?.(req.url);
        if (payload) res.setHeader("X-Config-Payload", JSON.stringify(payload));
        const { type, body: picture } = pictures[req.url] ?? { type: "image/jpeg", body: image };
        res.writeHead(200, { "Content-Type": type, "Content-Length": picture.length });
        res.end(picture);
      }
    });
  };
  const server = tls ? https.createServer(tls, handler) : http.createServer(handler);
  // A frame reaching for a certificate it doesn't trust drops the handshake
  server.on("tlsClientError", (err) => tlsErrors.push(err.message));
  await new Promise((resolve) => server.listen(0, "0.0.0.0", resolve));
  return {
    port: server.address().port,
    requests,
    tlsErrors,
    use(next) {
      server.setSecureContext(next);
    },
    close() {
      server.closeAllConnections?.();
      return new Promise((resolve) => server.close(resolve));
    },
  };
}
