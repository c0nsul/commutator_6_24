// devfake.js — стенд Thetis: фейковый TCI WebSocket-сервер для проверки
// моста БЕЗ трансивера. Порт 44001 (боевой Thetis обычно на 40001 —
// не пересекаются). Каждые 6 секунд переключает trx true/false,
// имитируя передачу; пачки по 4 одинаковых сообщения, как реальный Thetis.
//
//   node devfake.js            — в одном окне
//   node tci2radioinfo.js --port 44001 --target 127.0.0.1 --udpport 12660
//                            — мост в другом
"use strict";
const WebSocket = require("ws");

const PORT = 44001;
const wss = new WebSocket.Server({ port: PORT });
let tx = false;

wss.on("connection", (ws) => {
  console.log("client connected");
  // Thetis при подключении выгружает снимок состояния
  ws.send("vfo:0,0,14074000;modulation:0,usb;trx:0,false;" +
          "agc_gain:0,63;volume:-60.0;app_focus:true;");
  const timer = setInterval(() => {
    tx = !tx;
    const line = "trx:0," + tx + ";";
    if (ws.readyState === WebSocket.OPEN) {
      ws.send(line + line + line + line);   // пачка по 4, как Thetis
      console.log("trx -> " + tx);
    }
  }, 6000);
  ws.on("close", () => clearInterval(timer));
});

console.log("devfake TCI server on ws://127.0.0.1:" + PORT +
            " — trx переключается каждые 6 с");
