// A DNS server for the device specs: names under `.e2e.test` resolve to this
// machine, everything else goes to its own resolver. Needs port 53 (macOS
// lets a user bind it).
import dgram from "node:dgram";
import { getServers } from "node:dns";

export const TEST_DOMAIN = "e2e.test";

// The query's name and type, and where its question section ends
export function parseQuestion(msg) {
  const labels = [];
  let i = 12;
  while (msg[i]) {
    labels.push(msg.subarray(i + 1, i + 1 + msg[i]).toString());
    i += msg[i] + 1;
  }
  return { name: labels.join(".").toLowerCase(), type: msg.readUInt16BE(i + 1), end: i + 5 };
}

// The answer to `msg` (an A query, or another type: no records) naming `ip`
export function answerFor(msg, ip) {
  const { type, end } = parseQuestion(msg);
  const header = Buffer.from(msg.subarray(0, 12));
  header.writeUInt16BE(0x8180, 2); // response, recursion desired and available
  header.writeUInt16BE(1, 4);
  header.writeUInt16BE(type === 1 ? 1 : 0, 6);
  header.writeUInt32BE(0, 8);
  const answer =
    type === 1
      ? Buffer.from([0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4, ...ip.split(".").map(Number)])
      : Buffer.alloc(0);
  return Buffer.concat([header, msg.subarray(12, end), answer]);
}

// `queries` lists the names asked for under the test domain
export async function startDns(ip) {
  const upstream = getServers().find((s) => !s.includes(":"));
  if (!upstream) {
    throw new Error("this machine has no IPv4 resolver to pass the frame's other lookups to");
  }
  const queries = [];
  const socket = dgram.createSocket("udp4");
  socket.on("message", (msg, from) => {
    const { name } = parseQuestion(msg);
    if (name === TEST_DOMAIN || name.endsWith(`.${TEST_DOMAIN}`)) {
      queries.push(name);
      socket.send(answerFor(msg, ip), from.port, from.address);
      return;
    }
    const relay = dgram.createSocket("udp4");
    const done = () => relay.close();
    const timer = setTimeout(done, 3000);
    relay.on("message", (reply) => {
      clearTimeout(timer);
      socket.send(reply, from.port, from.address);
      done();
    });
    relay.send(msg, 53, upstream);
  });
  await new Promise((resolve, reject) => {
    socket.once("error", reject);
    socket.bind(53, "0.0.0.0", resolve);
  });
  return { queries, close: () => new Promise((resolve) => socket.close(resolve)) };
}
