import { describe, expect, it } from "vitest";
import { refusalReason } from "./refusal.js";
import { jsonResponse, textResponse } from "../test/fakeFetch.js";

describe("refusalReason", () => {
  it.each([
    ["a message", jsonResponse({ status: "busy", message: "Installing" }, 503), "Installing"],
    ["an error", jsonResponse({ error: "locked out" }, 429), "locked out"],
    ["plain text", textResponse("Failed to create file\n", 500), "Failed to create file"],
    ["JSON without a reason", jsonResponse({ status: "error" }, 500), "the frame refused"],
    ["JSON that is no object", textResponse("null", 500), "the frame refused"],
    ["a web page", textResponse("<html>Bad Gateway</html>", 502), "the frame refused"],
    ["nothing", textResponse("", 500), "the frame refused"],
  ])("reads %s", async (_name, response, reason) => {
    expect(await refusalReason(response)).toBe(reason);
  });
});
