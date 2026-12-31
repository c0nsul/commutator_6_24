// arbitration_model.js — host-модель арбитража band/mb из mega_web.ino v8.1.
// Логика функций переведена с C++ максимально близко к коду прошивки;
// время — целочисленное (мс), сеть — очередь пакетов с задержкой/потерями.
// Запуск: node tests/arbitration_model.js
"use strict";

// ---------- Константы прошивки ----------
const BAND_COUNT = 6, PORT_COUNT = 4, MB_GROUPS = 7;
const PEER_SEND_MS = 300, PEER_SEND_OFF_MS = 2000, PEER_LOST_MS = 5000;
const BOOT_GRACE_MS = 2000;
const BLK = { NONE: 0, BOOT: 1, TX: 2, BAND: 3, MB: 4, SRC: 5, NO_BAND: 6, TEST: 7 };

// mbMask: биты (band*4+port). Модельная группа G0: 20M/P1 и 40M/P1
// (band 3 port 0 = bit 12; band 2 port 0 = bit 8). G1: 80M/P2 + 20M/P2.
function makeMasks() {
  const m = new Array(MB_GROUPS).fill(0);
  m[0] = (1 << (3 * 4 + 0)) | (1 << (2 * 4 + 0));   // G0: 20M/P1 + 40M/P1
  m[1] = (1 << (1 * 4 + 1)) | (1 << (3 * 4 + 1));   // G1: 80M/P2 + 20M/P2
  return m;
}
const mbMask = makeMasks();

// ---------- Плата ----------
function makeBoard(ip, hwBand, portMap) {
  return {
    ip,                       // массив [a,b,c,d]
    hwBand,                   // вход от контроллера (фиксирован в сценарии)
    catBand: -1, holdBand: -1,
    lastPort: portMap.slice(), // lastPort[6]
    curBand: -1, curPort: -1,
    appliedBand: -1, appliedPort: -1,
    peerAlive: false, peerGone: false,
    peerBand: -1, peerPort: -1, peerHearsUs: false,
    peerHeld: 0, peerClaim: 0,
    lastPeerRx: 0, lastPeerTx: 0, peerTxNow: false,
    bootTime: 0, bootGraceUntil: 0,
    testMode: false, txHold: false,
    tx: [],                   // лог событий для отладки
  };
}

function ipKey(ip) { return ((ip[0] << 24) | (ip[1] << 16) | (ip[2] << 8) | ip[3]) >>> 0; }
function effBand(b) {
  const x = (b.hwBand >= 0) ? b.hwBand : b.catBand;
  return x >= 0 ? x : b.holdBand;
}
function weYieldToPeer(b, peerIP) { return ipKey(b.ip) >= ipKey(peerIP); }

function bandConflict(b, peerIP) {
  const eb = effBand(b);
  if (eb < 0 || eb !== b.peerBand) return false;
  if (b.peerGone && !b.peerAlive) return false;
  if (b.peerPort < 0 && b.appliedBand === eb) return false;
  if (!b.peerAlive || b.peerPort >= 0) return true;
  return weYieldToPeer(b, peerIP);
}

function mbHeld(b) {
  if (b.appliedBand < 0 || b.appliedPort < 0) return 0;
  const bit = 1 << (b.appliedBand * PORT_COUNT + b.appliedPort);
  let m = 0;
  for (let g = 0; g < MB_GROUPS; g++) if (mbMask[g] & bit) m |= 1 << g;
  return m;
}
function activePeerHeld(b) { return (b.peerGone && !b.peerAlive) ? 0 : b.peerHeld; }
function activePeerClaim(b) { return (b.peerGone && !b.peerAlive) ? 0 : b.peerClaim; }
function mbGroupOf(bb, p) {
  const bit = 1 << (bb * PORT_COUNT + p);
  for (let g = 0; g < MB_GROUPS; g++) if (mbMask[g] & bit) return g;
  return -1;
}
function mbWanted(b) {
  if (b.curBand < 0 || b.curPort < 0) return 0;
  const g = mbGroupOf(b.curBand, b.curPort);
  return g >= 0 ? 1 << g : 0;
}
function mbClaimF(b) {
  if (b.testMode || b.txHold) return 0;
  return (mbWanted(b) & ~mbHeld(b)) & 0x7F;
}
function mbYield(b, peerIP) {
  if (b.curBand < 0 || b.curPort < 0) return false;
  const g = mbGroupOf(b.curBand, b.curPort);
  if (g < 0) return false;
  if (b.peerGone && !b.peerAlive) return false;
  const bit = 1 << g;
  const weHold = (b.appliedBand === b.curBand && b.appliedPort === b.curPort);
  const weHoldGroup = (mbHeld(b) & bit) !== 0;
  if (activePeerHeld(b) & bit) {
    if (weHold) return weYieldToPeer(b, peerIP);
    return true;
  }
  if (activePeerClaim(b) & bit) {
    if (weHoldGroup) return false;
    if (!b.peerAlive) return true;
    return weYieldToPeer(b, peerIP);
  }
  return false;
}
function blockReason(b, peerIP, now) {
  if (b.testMode) return BLK.TEST;
  if (b.txHold) return BLK.TX;
  if (b.curBand < 0) return BLK.NO_BAND;
  if (!b.peerAlive && now < b.bootGraceUntil) return BLK.BOOT;
  if (bandConflict(b, peerIP)) return BLK.BAND;
  if (mbYield(b, peerIP)) return BLK.MB;
  return BLK.NONE;
}

function syncRelays(b, peerIP, now, events) {
  const nb = effBand(b);
  const np = nb >= 0 ? b.lastPort[nb] : -1;
  if (nb !== b.curBand || np !== b.curPort) {
    b.curBand = nb; b.curPort = np;
    b.peerTxNow = true;
  }
  if (!b.peerAlive && now < b.bootGraceUntil) return;
  const br = blockReason(b, peerIP, now);
  const rb = (br === BLK.BAND || br === BLK.MB) ? -1 : nb;
  const rp = rb >= 0 ? np : -1;
  if (b.txHold && (rb !== b.appliedBand || rp !== b.appliedPort)) return;
  if (rb === b.appliedBand && rp === b.appliedPort) return;
  // allRelaysOff + break 15 мс + включение — мгновенно в модели
  b.appliedBand = rb; b.appliedPort = rp;
  b.peerTxNow = true;
  events.push({ t: now, board: ipKey(b.ip), rb, rp, br });
}

function peerSendBytes(b) {
  const sb = b.appliedBand >= 0 ? b.appliedBand : b.curBand;
  const sp = b.appliedBand >= 0 ? b.appliedPort : -1;
  return [0xC6, 0x24, sb & 0xFF, sp & 0xFF,
          (b.peerAlive ? 1 : 0) | (mbHeld(b) << 1),
          mbClaimF(b) & 0x7F];
}

function peerReceiveOne(b, pkt, now) {
  const p = pkt.bytes;
  let bb = p[2] << 24 >> 24, pp = p[3] << 24 >> 24; // знаковые int8
  if (bb < -1 || bb >= BAND_COUNT || pp < -1 || pp >= PORT_COUNT) return;
  b.lastPeerRx = now;
  if (!b.peerAlive || b.peerGone) {
    b.peerAlive = true;
    b.peerGone = false;
  }
  const hears = (p[4] & 1) !== 0;
  const held = p[4] >> 1;
  const claim = p[5] & 0x7F;
  if (bb === b.peerBand && pp === b.peerPort && hears === b.peerHearsUs &&
      held === b.peerHeld && claim === b.peerClaim) return;
  b.peerBand = bb; b.peerPort = pp; b.peerHearsUs = hears;
  b.peerHeld = held; b.peerClaim = claim;
}

module.exports = {
  BAND_COUNT, PORT_COUNT, MB_GROUPS, BLK, mbMask,
  PEER_SEND_MS, PEER_SEND_OFF_MS, PEER_LOST_MS, BOOT_GRACE_MS,
  makeBoard, ipKey, effBand, bandConflict, mbHeld, mbYield, blockReason,
  syncRelays, peerSendBytes, peerReceiveOne, mbGroupOf, mbClaimF
};
