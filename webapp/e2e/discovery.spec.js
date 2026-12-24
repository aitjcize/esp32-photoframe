import dgram from "node:dgram";
import { expect, test } from "./support/fixtures.js";

// A one-shot mDNS query: a frame answers it directly, with its TXT record
function announcements(address, service, seconds = 5) {
  const labels = [...service.split("."), "local"];
  const question = Buffer.concat([
    Buffer.from([0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0]),
    ...labels.map((l) => Buffer.concat([Buffer.from([l.length]), Buffer.from(l)])),
    Buffer.from([0, 0, 12, 0, 1]), // PTR, IN
  ]);
  return new Promise((resolve, reject) => {
    const answers = [];
    const socket = dgram.createSocket("udp4");
    const ask = () => socket.send(question, 5353, "224.0.0.251");
    const again = setInterval(ask, 1000);
    socket.on("error", reject);
    socket.on("message", (msg, from) => {
      if (from.address === address) answers.push(msg.toString("latin1"));
    });
    ask();
    setTimeout(() => {
      clearInterval(again);
      socket.close();
      resolve(answers.join("\n"));
    }, seconds * 1000);
  });
}

test("the frame announces its ID, which the app matches to its wake radio @device", async ({
  frame,
}) => {
  const info = await frame.get("/api/system-info");
  const answers = await announcements(info.ip, "_esp32-pframe._tcp");
  expect(answers).toContain(`id=${info.device_id}`);
});
