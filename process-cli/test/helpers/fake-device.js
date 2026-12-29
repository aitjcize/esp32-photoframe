// A stand-in for a photo frame's HTTP API, plus an async runner for cli.js.
// The CLI talks to the fake over 127.0.0.1:<port>; nothing leaves the host.

import http from "http";
import path from "path";
import { spawn } from "child_process";
import { fileURLToPath } from "url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
export const CLI = path.join(__dirname, "..", "..", "cli.js");

// Split a multipart/form-data body into { name, filename, contentType, data }.
export function parseMultipart(body, contentTypeHeader) {
  const m = /boundary=([^;]+)/.exec(contentTypeHeader || "");
  if (!m) return [];
  const boundary = Buffer.from(`--${m[1]}`);
  const parts = [];
  let start = body.indexOf(boundary);
  while (start !== -1) {
    const next = body.indexOf(boundary, start + boundary.length);
    if (next === -1) break;
    const chunk = body.subarray(start + boundary.length + 2, next - 2);
    const headerEnd = chunk.indexOf("\r\n\r\n");
    const headers = chunk.subarray(0, headerEnd).toString("utf8");
    parts.push({
      name: /name="([^"]+)"/.exec(headers)?.[1],
      filename: /filename="([^"]+)"/.exec(headers)?.[1],
      contentType: /Content-Type: ([^\r\n]+)/i.exec(headers)?.[1],
      data: chunk.subarray(headerEnd + 4),
    });
    start = next;
  }
  return parts;
}

/**
 * Start a fake device. `routes` maps "METHOD /path" to a handler
 * (req, body) => { status: <number>, body } | string | object, or to a list
 * of such results consumed one per request (the last one repeats). Unrouted
 * requests get 404. Every request is recorded in `requests`.
 */
export async function startFakeDevice(routes = {}) {
  const requests = [];
  const replies = new Map(Object.entries(routes));
  const counters = new Map();
  const server = http.createServer((req, res) => {
    const chunks = [];
    req.on("data", (c) => chunks.push(c));
    req.on("end", () => {
      const body = Buffer.concat(chunks);
      const pathname = req.url.split("?")[0];
      const key = `${req.method} ${pathname}`;
      requests.push({
        method: req.method,
        url: req.url,
        headers: req.headers,
        body,
        parts: parseMultipart(body, req.headers["content-type"]),
      });
      let route = replies.get(key);
      if (Array.isArray(route)) {
        const i = counters.get(key) ?? 0;
        counters.set(key, i + 1);
        route = route[Math.min(i, route.length - 1)];
      }
      let reply = typeof route === "function" ? route(req, body) : route;
      if (reply === undefined) reply = { status: 404, body: "not found" };
      if (typeof reply !== "object" || typeof reply.status !== "number") {
        reply = { status: 200, body: reply };
      }
      const payload =
        typeof reply.body === "string"
          ? reply.body
          : JSON.stringify(reply.body);
      res.writeHead(reply.status, { "Content-Type": "application/json" });
      res.end(payload);
    });
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const { port } = server.address();
  return {
    host: `127.0.0.1:${port}`,
    requests,
    paths: () => requests.map((r) => `${r.method} ${r.url}`),
    close: () => new Promise((resolve) => server.close(resolve)),
  };
}

// Run cli.js without blocking this process's event loop (the fake device
// lives here and has to answer). Resolves with status/stdout/stderr.
export function runCli(args, { cwd, env = {}, timeout = 60000 } = {}) {
  return new Promise((resolve, reject) => {
    const child = spawn(process.execPath, [CLI, ...args], {
      cwd,
      env: { ...process.env, PHOTOFRAME_RETRY_DELAY_MS: "0", ...env },
    });
    let stdout = "";
    let stderr = "";
    child.stdout.on("data", (d) => (stdout += d));
    child.stderr.on("data", (d) => (stderr += d));
    const timer = setTimeout(() => {
      child.kill("SIGKILL");
      reject(new Error(`cli timed out\n${stdout}\n${stderr}`));
    }, timeout);
    child.on("close", (status) => {
      clearTimeout(timer);
      resolve({ status, stdout, stderr });
    });
  });
}
