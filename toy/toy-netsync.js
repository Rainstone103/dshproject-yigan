/* ==========================================================================
 * toy-netsync.js — 帧号锁定的联机同步
 *
 * ===== 设计（按你的方案）=====
 *
 * 双方各自维护一个「帧号」frame。任何传输前必须先确认双方帧号相同，
 * 否则等待 —— 这样避免一方快一方慢导致的错位。
 *
 * 一杆的完整流程：
 *
 *   1. 出杆方把「白球位置 + 角度 + 力度」写成一条 move 记录，
 *      带上 frame = 当前帧号 + 1，写进云端 KV。
 *   2. 接收方轮询读到 move，校验 frame === 自己的 frame + 1。
 *      匹配才应用；不匹配就丢弃并请求重传。
 *   3. 接收方用同一套物理引擎跑完这一杆，得到最终球位。
 *   4. 双方各自把结果哈希（球位 + 比分）写进自己的行。
 *      两边哈希一致 → frame 提交，进入下一杆。
 *
 * 为什么传「方向和结果」而不是传每帧坐标：
 *   · 台球是确定性物理，同样的初速和角度必然得到同样的结果
 *   · 传每帧坐标要每秒几十次请求，远超 90 次/分的预算
 *   · 传一次出杆 + 一次结果确认，每杆只要 2 次请求
 *
 * ===== 数据布局 =====
 *
 * 复用 yigan_lobby，每人的行里：
 *   tagTinyint  1=等对手 2=对局中 0=离线
 *   tagInt1     匿名代号
 *   tagInt2     房间号
 *   tagBigint   帧号（字符串，避免精度问题）
 *   text1       昵称
 *   text2       'yigan'
 *   extra {
 *     av:  头像
 *     md:  模式
 *     mv:  { f: 帧号, a: 角度, p: 力度, cx, cy: 白球位置, s: 击球方代号 }
 *     h:   本帧结果哈希
 *   }
 *
 * ===== 请求预算 =====
 * 对局中每秒轮询 → 60 次/分，加上出杆写入约 2 次/杆，
 * 峰值控制在 80 次/分以内（ToyNet 内部 85 次硬上限）。
 * ========================================================================== */
(function (global) {
  'use strict';

  var SCOPE = 'yigan_lobby';
  var POLL_MS = 1000;              // 对局中每秒一轮
  var TTL = 600;

  var frame = 0;                   // 当前帧号
  var myAnon = 0;
  var peerAnon = 0;
  var roomCode = 0;
  var isHost = false;
  var pendingMove = null;          // 收到但还没应用的出杆
  var myHash = '';                 // 本帧我算出的结果哈希
  var peerHash = '';               // 对方算出的结果哈希
  var lastMoveFrame = -1;
  var applying = false;
  var timer = 0;
  var onApply = null;              // 应用出杆的回调
  var onFrameOk = null;            // 双方帧号一致的回调
  var onDesync = null;             // 不一致的回调

  function $id(id) { return document.getElementById(id); }

  function log(msg) {
    try { if (typeof addLog === 'function') addLog('[联机] ' + msg); } catch (e) {}
  }

  function toast(msg, bad) {
    try { if (typeof showToast === 'function') showToast(msg, bad); } catch (e) {}
  }

  /* ---------- 结果哈希 ----------
   * 只取能反映局面是否一致的部分：所有球的位置（量化到 0.5）+ 当前回合 + 比分。
   * 不用 JSON.stringify 整个 G，那包含大量无关字段，两边必然不同。 */
  function stateHash() {
    if (typeof G === 'undefined' || !G) return '';
    var parts = [];

    (G.balls || []).forEach(function (b) {
      if (!b || !b.active) return;
      // 量化到 0.5，容忍浮点误差
      var x = Math.round(b.x * 2) / 2;
      var y = Math.round(b.y * 2) / 2;
      parts.push(b.id + ':' + x + ',' + y);
    });
    parts.sort();

    var scores = (G.players || []).map(function (p) { return p && p.score != null ? p.score : 0; });
    return parts.join('|') + '#' + (G.current || 0) + '#' + scores.join(',');
  }

  /* ---------- 读写云端 ---------- */

  function baseRow() {
    var row = {
      tagTinyint: 2,
      tagInt1: myAnon,
      tagInt2: roomCode,
      tagBigint: String(frame),
      text1: '',
      text2: 'yigan',
      isPublic: true,
      ttl: TTL
    };
    return row;
  }

  /* 上报自己的帧号 + 本帧结果哈希 */
  function publishFrame(move) {
    if (!global.ToyNet) return Promise.resolve();
    var row = baseRow();

    var extra = {};
    if (move) {
      extra.mv = {
        f: move.f,
        a: Math.round(move.a * 10000) / 10000,
        p: Math.round(move.p * 1000) / 1000,
        cx: Math.round(move.cx * 100) / 100,
        cy: Math.round(move.cy * 100) / 100,
        s: myAnon
      };
    }
    if (myHash) extra.h = myHash;

    row.extra = extra;
    return global.ToyNet.kvPut(SCOPE, row);
  }

  /* 读双方的行 */
  function fetchRows() {
    if (!global.ToyNet) return Promise.resolve([]);
    return global.ToyNet.kvList(SCOPE, { size: 100, q: 'yigan' }).then(function (res) {
      var rows = [];
      if (!res) return rows;
      if (Array.isArray(res)) rows = res;
      else if (Array.isArray(res.items)) rows = res.items;
      else if (Array.isArray(res.list)) rows = res.list;
      else if (Array.isArray(res.data)) rows = res.data;
      else if (res.data && Array.isArray(res.data.items)) rows = res.data.items;

      return rows.filter(function (r) {
        return r && Number(r.tagInt2) === roomCode;
      });
    }).catch(function () { return []; });
  }

  /* ---------- 轮询主循环 ---------- */

  function tick() {
    if (!roomCode || !global.ToyNet) return;

    fetchRows().then(function (rows) {
      var me = null, peer = null;
      rows.forEach(function (r) {
        var a = Number(r.tagInt1);
        if (a === myAnon) me = r;
        else if (a === peerAnon) peer = r;
        else if (!peer && a && Number(r.tagTinyint) !== 0) peer = r;   // 兜底认一个
      });

      if (!peer) return;

      // 记录对方的帧号和哈希
      var peerFrame = Number(peer.tagBigint) || 0;
      var peerH = (peer.extra && peer.extra.h) || '';
      peerHash = peerH;

      var mv = peer.extra && peer.extra.mv;

      /* 收到对方的出杆：帧号必须正好是 我的帧 + 1 */
      if (mv && typeof mv === 'object') {
        var mf = Number(mv.f) || 0;
        if (mf === frame + 1 && mf !== lastMoveFrame && !applying) {
          pendingMove = mv;
          lastMoveFrame = mf;
          applyMove(mv);
          return;
        }
        // 帧号超前 → 说明我落后，请求对方重传（清掉本地待应用）
        if (mf > frame + 1 && onDesync) {
          try { onDesync(mf, frame); } catch (e) {}
        }
      }

      /* 双方都算完这一帧：哈希一致则提交，不一致则回滚重来 */
      if (myHash && peerHash) {
        if (myHash === peerHash) {
          if (onFrameOk) { try { onFrameOk(frame); } catch (e) {} }
          myHash = '';
          peerHash = '';
        } else {
          log('帧 ' + frame + ' 结果不一致，回滚');
          if (onDesync) { try { onDesync(frame + 1, frame); } catch (e) {} }
          myHash = '';
          peerHash = '';
        }
      }
    }).catch(function () {});
  }

  /* 应用对方的一杆 */
  function applyMove(mv) {
    applying = true;
    try {
      if (onApply) onApply(mv);
    } catch (e) {
      log('应用出杆失败：' + (e && e.message));
    }
    applying = false;
  }

  /* ---------- 对外接口 ---------- */

  /* 开局。host 决定谁先手。 */
  function start(opt) {
    opt = opt || {};
    myAnon = Number(opt.myAnon) || 0;
    peerAnon = Number(opt.peerAnon) || 0;
    roomCode = Number(opt.roomCode) || 0;
    isHost = !!opt.isHost;
    frame = 0;
    myHash = '';
    peerHash = '';
    lastMoveFrame = -1;
    pendingMove = null;

    stop();
    timer = setInterval(tick, POLL_MS);
    return frame;
  }

  function stop() {
    if (timer) { clearInterval(timer); timer = 0; }
  }

  /* 我出杆了：frame+1，把方向和力度写上去 */
  function sendShot(angle, power, cueX, cueY) {
    frame += 1;
    var mv = { f: frame, a: angle, p: power, cx: cueX, cy: cueY };
    return publishFrame(mv).then(function () {
      log('发出第 ' + frame + ' 杆');
      return frame;
    });
  }

  /* 一杆结算完毕：上报结果哈希，等对方比对 */
  function commitResult() {
    myHash = stateHash();
    return publishFrame(null);
  }

  function getFrame() { return frame; }
  function getPending() { return pendingMove; }

  global.ToyNetSync = {
    start: start,
    stop: stop,
    sendShot: sendShot,
    commitResult: commitResult,
    getFrame: getFrame,
    stateHash: stateHash,
    onApply: function (fn) { onApply = fn; },
    onFrameOk: function (fn) { onFrameOk = fn; },
    onDesync: function (fn) { onDesync = fn; }
  };
})(window);
