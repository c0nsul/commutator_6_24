// selftest.js — end-to-end проверка моста без Thetis:
//   1. поднимает фейковый TCI WebSocket-сервер (шлёт vfo/trx как Thetis),
//   2. слушает UDP :12660 (тестовый порт, чтобы не биться с боевым 12060),
//   3. запускает tci2radioinfo.js дочерним процессом,
//   4. проверяет: IsTransmitting=false на старте, true после trx:true,
//      false после trx:false, частота в единицах 10 Гц.
"use strict";
const { spawn } = require("child_process");
const dgram = require("dgram");
const WebSocket = require("ws");

const WS_PORT = 44001;
const UDP_PORT = 12660;
const TARGET = "127.0.0.1";

let failures = 0;
function check(name, cond) {
  console.log((cond ? "PASS: " : "FAIL: ") + name);
  if (!cond) failures++;
}

// --- фейковый TCI-сервер: повторяет стиль Thetis (пачки по 4, дробные фреймы) ---
const wss = new WebSocket.Server({ port: WS_PORT });
let client = null;
wss.on("connection", (ws) => {
  client = ws;
  ws.send("vfo:0,0,3535000;modulation:0,cw;trx:0,false;");
});
function blast(line) {
  if (client && client.readyState === WebSocket.OPEN) {
    // Thetis шлёт пачками по несколько одинаковых — мост обязан дедуплицировать
    client.send(line + line + line + line);
  }
}

// --- UDP-сниффер ---
const udp = dgram.createSocket("udp4");
const received = [];
udp.on("message", (msg) => received.push(msg.toString("utf8")));
udp.bind(UDP_PORT);

// --- мост дочерним процессом ---
const child = spawn(process.execPath, [
  "tci2radioinfo.js",
  "--host", "127.0.0.1",
  "--port", String(WS_PORT),
  "--target", TARGET,
  "--udpport", String(UDP_PORT),
  "--rate", "300",
], { cwd: __dirname, stdio: ["ignore", "pipe", "pipe"] });
child.stderr.on("data", (d) => process.stderr.write("[bridge] " + d));

function wait(ms) { return new Promise((r) => setTimeout(r, ms)); }
function lastXml() { return received.length ? received[received.length - 1] : ""; }

(async () => {
  await wait(1500);

  check("udp-пакеты приходят", received.length >= 1);
  const x0 = lastXml();
  check("RadioInfo валиден", /<RadioInfo>/.test(x0) && /<\/RadioInfo>/.test(x0));
  check("freq в единицах 10 Гц (3535000 Гц → 353500)", /<Freq>353500<\/Freq>/.test(x0));
  check("IsTransmitting=false на старте", /<IsTransmitting>false<\/IsTransmitting>/.test(x0));

  const before = received.length;
  blast("trx:0,true;");
  await wait(700);
  check("trx:true → пакеты пошли сразу (edge)", received.length > before);
  check("IsTransmitting=true после trx:true", /<IsTransmitting>true<\/IsTransmitting>/.test(lastXml()));

  blast("tune:0,true;");
  await wait(400);
  check("tune не влияет на trx (остаётся true)", /<IsTransmitting>true<\/IsTransmitting>/.test(lastXml()));

  blast("trx:0,false;");
  await wait(700);
  check("IsTransmitting=false после trx:false", /<IsTransmitting>false<\/IsTransmitting>/.test(lastXml()));

  blast("vfo:0,0,14074000;");
  await wait(700);
  check("смена частоты → 1407400", /<Freq>1407400<\/Freq>/.test(lastXml()));

  child.kill();
  wss.close();
  udp.close();
  await wait(200);
  console.log(failures ? "SELFTEST FAIL (" + failures + ")" : "SELFTEST ALL PASS");
  process.exit(failures ? 1 : 0);
})().catch((e) => {
  console.error("SELFTEST ERROR: " + e.message);
  child.kill();
  process.exit(1);
});
