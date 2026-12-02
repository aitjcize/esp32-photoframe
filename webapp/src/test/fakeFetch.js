// A stand-in for window.fetch that answers like the frame: routes are keyed
// "METHOD /path" and give a body (sent as JSON), a Response, an Error to throw
// (a network failure), or a function of the request returning one of those.
import { vi } from "vitest";

export function jsonResponse(body, status = 200) {
  return new Response(JSON.stringify(body), {
    status,
    headers: { "content-type": "application/json" },
  });
}

export function textResponse(text, status, contentType = "text/html") {
  return new Response(text, { status, headers: { "content-type": contentType } });
}

function parseBody(body) {
  if (typeof body !== "string") return body;
  try {
    return JSON.parse(body);
  } catch {
    return body;
  }
}

// data: URLs (a generated picture turned into a file) are decoded for real
const realFetch = globalThis.fetch;

export function fakeFetch(routes = {}) {
  const calls = [];
  const fetch = vi.fn(async (url, init = {}) => {
    if (String(url).startsWith("data:")) return realFetch(url);
    const u = new URL(url, "http://frame.local");
    const request = {
      method: init.method || "GET",
      path: u.pathname,
      query: Object.fromEntries(u.searchParams),
      body: parseBody(init.body),
    };
    calls.push(request);
    let out = routes[`${request.method} ${request.path}`];
    if (out === undefined) return textResponse("This URI does not exist", 404);
    if (typeof out === "function") out = await out(request);
    if (out instanceof Error) throw out;
    if (out instanceof Response) return out;
    return jsonResponse(out);
  });
  fetch.calls = calls;
  // The requests made to one route
  fetch.to = (key) => calls.filter((c) => `${c.method} ${c.path}` === key);
  // Forget the requests so far
  fetch.reset = () => {
    calls.length = 0;
    fetch.mockClear();
  };
  return fetch;
}
