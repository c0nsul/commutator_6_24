// tci2radioinfo.js — мост TCI (Thetis, WebSocket) → UDP RadioInfo :12060
// для плат коммутатора 6×24.
//
// Зачем: Thetis исправно шлёт в TCI состояние передачи (trx:0,true/false),
// но DXLog его в свой RadioInfo broadcast НЕ транслирует (формат N1MM
// отражает только передачу, запущенную самим логгером). Платы поэтому не
// видят TX, нажатый в Thetis. Мост слушает TCI напрямую и рассылает платам
// RadioInfo, где IsTransmitting — РЕАЛЬНОЕ состояние передатчика.
//
// ВАЖНО: broadcast DXLog на платы при этом надо выключить (или не направлять
// на платы) — иначе его вечное IsTransmitting=false будет биться с нашим
// true, и TX-защёлка на плате начнёт хлопать туда-сюда.
//
// Запуск:
//   node tci2radioinfo.js --host 192.168.0.99 --port 40001 \
//        --target 192.168.0.10,192.168.0.11
// Параметры по умолчанию: host 127.0.0.1, port 40001,
// target 192.168.0.10,192.168.0.11, udpport 12060, rx 0, vfo 0, radio 1.
"use strict";

const dgram = require("dgram");
const fs = require("fs");
const path = require("path");
const WebSocket = require("ws");

// ------------------------- параметры -------------------------
// Приоритет: --cli > tci2radioinfo.cfg (рядом с exe или скриптом) > умолчание.
// В pkg-сборке __dirname указывает внутрь snapshot, поэтому для exe
// берём каталог самого exe — cfg лежит рядом и правится блокнотом.
function cfgFile() {
  const dir = process.pkg ? path.dirname(process.execPath) : __dirname;
  const out = {};
  try {
    const txt = fs.readFileSync(path.join(dir, "tci2radioinfo.cfg"), "utf8");
    for (const line of txt.split(/\r?\n/)) {
      const t = line.trim();
      if (!t || t[0] === "#" || t[0] === ";") continue;
      const eq = t.indexOf("=");
      if (eq < 1) continue;
      let val = t.slice(eq + 1);
      // Инлайн-комментарий: всё после # или ; отбрасываем.
      // В наших значениях (IP, числа, hostname) эти символы не встречаются.
      const cm = val.search(/[#;]/);
      if (cm >= 0) val = val.slice(0, cm);
      out[t.slice(0, eq).trim().toLowerCase()] = val.trim();
    }
  } catch (e) { /* нет cfg — работаем на умолчаниях/CLI */ }
  return out;
}
const FILE = cfgFile();

function arg(name, def) {
  const i = process.argv.indexOf("--" + name);
  if (i >= 0 && i + 1 < process.argv.length) return process.argv[i + 1];
  return (name in FILE) ? FILE[name] : def;
}
const CFG = {
  host:    arg("host", "127.0.0.1"),
  port:    parseInt(arg("port", "40001"), 10),
  targets: arg("target", "192.168.0.10,192.168.0.11").split(",").map(s => s.trim()).filter(Boolean),
  udpPort: parseInt(arg("udpport", "12060"), 10),
  rx:      parseInt(arg("rx", "0"), 10),
  vfo:     parseInt(arg("vfo", "0"), 10),
  radio:   parseInt(arg("radio", "1"), 10),
  rate:    parseInt(arg("rate", "1000"), 10),   // heartbeat, мс (таймаут плат 5 с)
};

function ts() {
  return new Date().toTimeString().slice(0, 8);
}
function log(msg) {
  console.log(ts() + " " + msg);
}

// ------------------------- состояние TCI -------------------------
const st = {
  freqHz: 0,        // vfo выбранного приёмника в Гц
  tx: false,        // trx выбранного приёмника
  mode: "",
  haveTrx: false,
  haveVfo: false,
};

// Разбор одного TCI-сообщения (без завершающей ';').
function applyTci(msg) {
  const parts = msg.split(":");
  if (parts.length !== 2) return;
  const cmd = parts[0];
  const a = parts[1].split(",");
  if (cmd === "trx" && a.length >= 2 && parseInt(a[0], 10) === CFG.rx) {
    const v = a[1] === "true";
    if (!st.haveTrx || v !== st.tx) {
      st.tx = v;
      st.haveTrx = true;
      log("trx → " + (v ? "TX" : "RX"));
      sendNow("edge");          // фронт передачи — немедленно, не ждём heartbeat
    }
  } else if (cmd === "vfo" && a.length >= 3 &&
             parseInt(a[0], 10) === CFG.rx && parseInt(a[1], 10) === CFG.vfo) {
    const f = parseInt(a[2], 10);
    if (f > 0 && f !== st.freqHz) {
      st.freqHz = f;
      st.haveVfo = true;
    }
  } else if (cmd === "modulation" && a.length >= 2 && parseInt(a[0], 10) === CFG.rx) {
    st.mode = a[1].toUpperCase();
  }
}

// ------------------------- UDP RadioInfo -------------------------
const udp = dgram.createSocket("udp4");
let lastSent = "";

function buildXml() {
  // DXLog/N1MM: Freq в единицах 10 Гц (353500 = 3 535 000 Гц)
  const units = Math.round(st.freqHz / 10);
  return '<?xml version="1.0"?>\n' +
    "<RadioInfo>\n" +
    "<app>TCI-bridge</app>\n" +
    "<RadioNr>" + CFG.radio + "</RadioNr>\n" +
    "<Freq>" + units + "</Freq>\n" +
    "<TXFreq>" + units + "</TXFreq>\n" +
    "<Mode>" + (st.mode || "USB") + "</Mode>\n" +
    "<IsTransmitting>" + (st.tx ? "true" : "false") + "</IsTransmitting>\n" +
    "</RadioInfo>\n";
}

function sendNow(why) {
  const xml = buildXml();
  lastSent = xml;
  const buf = Buffer.from(xml, "utf8");
  for (const ip of CFG.targets) {
    udp.send(buf, CFG.udpPort, ip, (err) => {
      if (err) log("udp send " + ip + " ERR: " + err.message);
    });
  }
  if (why !== "beat") log("udp → " + CFG.targets.join(",") + " [" + why + "] tx=" + st.tx + " f=" + st.freqHz);
}

// ------------------------- TCI WebSocket -------------------------
let ws = null;
let buf = "";
let everConnected = false;

function connect() {
  const url = "ws://" + CFG.host + ":" + CFG.port;
  log("connect " + url + " ...");
  ws = new WebSocket(url);

  ws.on("open", () => {
    everConnected = true;
    buf = "";
    log("TCI connected");
  });
  ws.on("message", (data) => {
    buf += data.toString("utf8");
    // Сообщения заканчиваются ';' и могут идти пачкой в одном фрейме.
    let p;
    while ((p = buf.indexOf(";")) >= 0) {
      const msg = buf.slice(0, p).trim();
      buf = buf.slice(p + 1);
      if (msg) applyTci(msg);
    }
    if (buf.length > 4096) buf = buf.slice(-1024);   // мусор не копим
  });
  ws.on("close", () => {
    log("TCI closed — reconnect 2 s");
    setTimeout(connect, 2000);
  });
  ws.on("error", (err) => {
    log("TCI error: " + err.message + (everConnected ? "" : " (Thetis запущен? TCI включён? порт верный?)"));
    try { ws.close(); } catch (e) { /* ignore */ }
  });
}

// heartbeat: платы считают CAT мёртвым после 5 с тишины
setInterval(() => {
  if (ws && ws.readyState === WebSocket.OPEN) sendNow("beat");
}, CFG.rate);

log("tci2radioinfo: host=" + CFG.host + ":" + CFG.port +
    " targets=" + CFG.targets.join(",") + " udp=" + CFG.udpPort +
    " rx=" + CFG.rx + " vfo=" + CFG.vfo);
connect();
