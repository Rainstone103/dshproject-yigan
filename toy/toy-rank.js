/* ============================================================
 * toy-rank.js — B站 Toy 桌球排行榜
 *
 * 计分规则（3.2.0.132）：
 *   · 基准分 100；胜利 > 100，失败 < 100；只要打完完整对局就有分（最低 1）。
 *   · 按「胜场程度」分 18 档（9 胜档 + 9 负档，不止 8 档）：
 *     绝杀险胜 / 险胜 / 微胜 / 小胜 / 稳胜 / 明确胜 / 大胜 / 完胜 / 碾压完胜
 *     惜败 / 微败 / 小败 / 明确败 / 失利 / 大败 / 悬殊大败 / 惨败 / 碾压惨败
 *   · 结合「所选 C++ 在排行中的胜率」加权：
 *     胜率越高，赢它加分越多、输给它扣分越少；胜率随玩家自己的对战记录微调。
 *   · 每个完整对局的单局得分计入变量，两个榜同时提交：
 *     Board 1 平均榜：所有单局得分的平均值（round）
 *     Board 2 累加榜（只加不减）：对每个 C++ 取最高单局分，再累加
 *   · 战绩存云存档：bd_rank_v1（局数、总分、每个 C++ 最高分）、
 *     bd_rank_wl_v1（每个 C++ 的胜/负场数，用于计算该 C++ 胜率）。
 * ============================================================ */
(function () {
  'use strict';

  var KEY = 'bd_rank_v1';
  var KEY_WL = 'bd_rank_wl_v1';
  var BOARD_AVG = 1;
  var BOARD_BEST = 2;
  var BASE = 100;

  /* 9 胜档 + 9 负档，共 18 档；d 为相对 100 的基础分差 */
  var WIN_TIERS = [
    { name: '绝杀险胜', d: 3 }, { name: '险胜', d: 6 }, { name: '微胜', d: 10 },
    { name: '小胜', d: 15 }, { name: '稳胜', d: 22 }, { name: '明确胜', d: 30 },
    { name: '大胜', d: 40 }, { name: '完胜', d: 52 }, { name: '碾压完胜', d: 68 }
  ];
  var LOSS_TIERS = [
    { name: '惜败', d: 3 }, { name: '微败', d: 6 }, { name: '小败', d: 10 },
    { name: '明确败', d: 15 }, { name: '失利', d: 22 }, { name: '大败', d: 30 },
    { name: '悬殊大败', d: 40 }, { name: '惨败', d: 52 }, { name: '碾压惨败', d: 68 }
  ];

  /* 每个 C++ 模型在排行中的基础胜率（按模型强度分档，0.15～0.85）。
     玩家自己的对战记录会以贝叶斯平滑方式微调它。 */
  var CPP_WIN_RATE = {
    'gpt62sol': 0.86, 'gpt-astra': 0.84, 'deepseek-v4pro': 0.83, 'qwen4': 0.82,
    'kimi': 0.78, 'claude55': 0.77, 'gpt6-luna': 0.76, 'minimax27': 0.74,
    'hy41': 0.73, 'gemini4-neon': 0.72, 'grok47': 0.71, 'qwen38': 0.70,
    'ernie55': 0.68, 'deepseek': 0.66, 'kimi-k2.5': 0.66, 'doubao-2.2': 0.65,
    'workbuddy-max': 0.84, 'qwen-long': 0.63, 'gemini4-helium': 0.62, 'seedcode': 0.61,
    'qwen4-35b': 0.60, 'qwen37': 0.59, 'gemini4': 0.58, 'minimax': 0.56,
    'doubao': 0.55, 'muse13': 0.54, 'hy4': 0.52, 'workbuddy-fast': 0.50,
    'qwen35flash': 0.45, 'glm': 0.44, 'deepseek-low': 0.42, 'mimo': 0.40,
    'step5': 0.36, 'qwen35-397b': 0.18,
  'deepseek-v4.1-flash-1017-xhigh': 0.90, 'glm53flash': 0.82, 'mimo-v2.6-pro-high': 0.68, 'kimi-k2.7-code': 0.58,
  'minimax31flash': 0.57,
    /* 隐藏/兜底键 */
    'gpt-astra-new': 0.20, 'freeball-minimax': 0.20, 'doubao-code': 0.20,
    'claude55-relay': 0.20, 'doubao-code-new': 0.20, 'qwen': 0.20
  };

  var state = { n: 0, s: 0, b: {}, w: {}, l: {} };
  var loading = null;
  var modal = null;

  function toy() { return window.toy; }
  function inContainer() { return !!(window.ToyBridge && window.ToyBridge.inContainer); }
  function safe(fn) { try { return fn(); } catch (e) { return null; } }
  function clamp(v, a, b) { return Math.max(a, Math.min(b, v)); }
  function botName(kind) {
    var cfg = window.__billiards && window.__billiards.WASM_BOTS && window.__billiards.WASM_BOTS[kind];
    return (cfg && cfg.name) || kind || '未知 C++';
  }
  function esc(s) {
    return String(s == null ? '' : s).replace(/[&<>"']/g, function (c) {
      return ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c];
    });
  }
  function toast(msg) {
    try {
      if (window.ToyUI && window.ToyUI.toast) return window.ToyUI.toast(msg);
      var el = document.getElementById('toyToast');
      if (el) { el.textContent = msg; el.classList.add('show'); }
    } catch (e) { /* ignore */ }
  }

  function load() {
    if (loading) return loading;
    var t = toy();
    if (!t || !inContainer() || typeof t.getCloudStorage !== 'function') return Promise.resolve(state);
    loading = Promise.all([
      Promise.resolve(t.getCloudStorage([KEY])).catch(function () { return null; }),
      Promise.resolve(t.getCloudStorage([KEY_WL])).catch(function () { return null; })
    ]).then(function (res) {
      var a = res[0] && res[0][KEY];
      var b = res[1] && res[1][KEY_WL];
      try { if (a) a = JSON.parse(a); } catch (e) { a = null; }
      try { if (b) b = JSON.parse(b); } catch (e) { b = null; }
      state = {
        n: Math.max(0, Number(a && a.n) || 0),
        s: Math.max(0, Number(a && a.s) || 0),
        b: (a && a.b && typeof a.b === 'object') ? a.b : {},
        w: (b && b.w && typeof b.w === 'object') ? b.w : {},
        l: (b && b.l && typeof b.l === 'object') ? b.l : {}
      };
      return state;
    }).catch(function () { return state; });
    return loading;
  }

  function save() {
    var t = toy();
    if (!t || !inContainer() || typeof t.setCloudStorage !== 'function') return Promise.resolve(false);
    var payload = {};
    payload[KEY] = JSON.stringify({ n: state.n, s: state.s, b: state.b });
    payload[KEY_WL] = JSON.stringify({ w: state.w, l: state.l });
    /* 单次 setCloudStorage 直接写两个键，避免多次 QPS 触发 307044 */
    return Promise.resolve(t.setCloudStorage(payload)).then(function () { return true; })
      .catch(function () { return false; });
  }

  /* 该 C++ 在排行中的胜率：基础胜率 + 与当前玩家交手记录平滑修正 */
  function cppWinRate(kind, st) {
    var base = CPP_WIN_RATE[kind];
    if (base === undefined) base = 0.5;
    st = st || state;
    var w = Number(st.w[kind]) || 0;
    var l = Number(st.l[kind]) || 0;
    var n = w + l;
    if (n <= 0) return base;
    var observed = w / n;
    var prior = 6;
    return clamp(base * (prior / (n + prior)) + observed * (n / (n + prior)), 0.05, 0.95);
  }

  function cppRankList() {
    return Object.keys(CPP_WIN_RATE).filter(function (k) {
      return window.__billiards && window.__billiards.WASM_BOTS && window.__billiards.WASM_BOTS[k] && !window.__billiards.WASM_BOTS[k].hidden;
    }).map(function (k) { return { kind: k, name: botName(k), rate: cppWinRate(k) }; })
      .sort(function (a, b) { return b.rate - a.rate; });
  }

  /* 从终局局面算出「优势度」dom ∈ [-1, 1]，再映射到 18 档 */
  function dominance(g) {
    var p0 = g.players[0] || {}, p1 = g.players[1] || {};
    var balls = g.balls || [];
    var won = g.winner === 0;
    var dom = 0;
    var mode = g.mode || '8ball';
    if (mode === 'snooker' || mode === 'rotation') {
      var a = Number(p0.score) || 0, b = Number(p1.score) || 0;
      dom = (a - b) / Math.max(40, a + b, 60);
    } else if (mode === '8ball' && p0.group && p1.group) {
      var left0 = balls.filter(function (x) { return x.active && x.id !== 0 && x.type === p0.group; }).length;
      var left1 = balls.filter(function (x) { return x.active && x.id !== 0 && x.type === p1.group; }).length;
      var left = won ? left1 : left0;
      dom = (0.15 + clamp(left / 7, 0, 1) * 0.85);
    } else {
      var total = ({ '9ball': 9, '10ball': 10, '3ball': 3, '6ball': 6 })[mode] || 15;
      var rem = balls.filter(function (x) { return x.active && x.id !== 0; }).length;
      dom = won ? (0.15 + clamp(1 - rem / Math.max(1, total - 1), 0, 1) * 0.85)
                : -(0.15 + clamp(rem / Math.max(1, total - 1), 0, 1) * 0.85);
    }
    if (won) return clamp(Math.max(0.02, Math.abs(dom)), 0.02, 1);
    return -clamp(Math.max(0.02, Math.abs(dom)), 0.02, 1);
  }

  function tierFor(dom, won) {
    var arr = won ? WIN_TIERS : LOSS_TIERS;
    var a = clamp(Math.abs(dom), 0, 0.9999);
    var idx = Math.min(arr.length - 1, Math.floor(a * arr.length));
    return arr[idx];
  }

  /* 计算单局得分：基准 100 + 档位分差 × C++ 胜率系数 */
  function computeMatchScore(kind, g, st) {
    st = st || state;
    var won = g.winner === 0;
    var dom = dominance(g);
    var tier = tierFor(dom, won);
    var wr = cppWinRate(kind, st);
    var k = 0.7 + wr;                       // 0.75 ~ 1.65
    var delta = won ? Math.round(tier.d * k) : -Math.round(tier.d / k);
    var score = clamp(BASE + delta, 1, 999999);
    /* 严格保证：胜利 > 100，失败 < 100 */
    if (won && score <= BASE) score = BASE + 1;
    if (!won && score >= BASE) score = BASE - 1;
    return {
      kind: kind, name: botName(kind), won: won,
      tier: tier.name, delta: delta, winRate: wr,
      dominance: Math.round(dom * 100) / 100, score: score
    };
  }

  function avgScore(st) { st = st || state; return st.n > 0 ? Math.round(st.s / st.n) : 0; }
  function bestSum(st) {
    st = st || state;
    var sum = 0;
    Object.keys(st.b).forEach(function (k) { sum += Number(st.b[k]) || 0; });
    return Math.round(sum);
  }

  function submitBoards() {
    var t = toy();
    if (!t || !inContainer() || typeof t.submitScore !== 'function') return Promise.resolve(false);
    var avg = avgScore();
    var total = bestSum();
    if (!avg || !total) return Promise.resolve(false);
    var note1 = '平均 ' + avg + ' · ' + state.n + ' 场';
    var note2 = '最高累加 · ' + Object.keys(state.b).length + ' 个 C++';
    return Promise.all([
      Promise.resolve(t.submitScore({ board: BOARD_AVG, score: avg, scoreNote: note1 })).catch(function () { return null; }),
      Promise.resolve(t.submitScore({ board: BOARD_BEST, score: total, scoreNote: note2 })).catch(function () { return null; })
    ]).then(function () { return true; }).catch(function () { return false; });
  }

  /* 完整对局（玩家 0 号位 vs C++）结束时调用一次 */
  function recordMatch(g) {
    if (!g || (g.winner !== 0 && g.winner !== 1)) return Promise.resolve(null);
    if (g.rankRecorded) return Promise.resolve(null);
    /* 只统计「玩家 P1 对战 C++」的完整对局：
       C++ 打 C++、C++ 打 LLM、LLM 打 LLM、玩家打 LLM 均不计入；
       托管中座位已换成模型，同样不计入。 */
    var seats = g.seats || [];
    var s0 = seats[0], s1 = seats[1];
    if (!s0 || s0.type !== 'human') return Promise.resolve(null);
    if (Array.isArray(g.trustees) && g.trustees.some(function (t) { return t && t.active; })) return Promise.resolve(null);
    var kind = s1 && String(s1.type || '').startsWith('bot-') ? String(s1.type).slice(4) : '';
    if (!kind || !(window.__billiards && window.__billiards.WASM_BOTS && window.__billiards.WASM_BOTS[kind])) return Promise.resolve(null);
    if (g.net || g.playerSandboxActive) return Promise.resolve(null);
    g.rankRecorded = true;
    return load().then(function () {
      var res = computeMatchScore(kind, g, state);
      state.n += 1;
      state.s += res.score;
      if (!state.b[kind] || res.score > state.b[kind]) state.b[kind] = res.score;
      if (res.won) state.w[kind] = (Number(state.w[kind]) || 0) + 1;
      else state.l[kind] = (Number(state.l[kind]) || 0) + 1;
      return save().then(function () { return submitBoards().then(function () { return res; }); });
    }).catch(function () { return null; });
  }

  /* ---------------- 排行榜弹窗 ---------------- */
  function buildModal() {
    if (modal) return modal;
    var el = document.createElement('div');
    el.className = 'overlay';
    el.id = 'toyRankModal';
    el.innerHTML =
      '<div class="modal protocol-modal rank-modal">' +
        '<div class="modal-head"><div><div class="eyebrow">RANKING</div><h2>桌球排行榜</h2></div><button class="x" data-close="toyRankModal">✕</button></div>' +
        '<div class="rank-tabs"><button class="active" data-rank-board="1">平均榜</button><button data-rank-board="2">最高累加榜</button><button data-rank-board="3">C++ 胜率榜</button></div>' +
        '<div class="settings-scroll" id="rankBody"><div class="room-empty">加载中…</div></div>' +
        '<div class="modal-actions"><button class="ghost" data-close="toyRankModal">关闭</button></div>' +
      '</div>';
    document.body.appendChild(el);
    el.addEventListener('click', function (e) {
      if (e.target.hasAttribute('data-close') || e.target === el) { el.classList.remove('show'); return; }
      var tab = e.target.closest('[data-rank-board]');
      if (tab) {
        el.querySelectorAll('[data-rank-board]').forEach(function (b) { b.classList.remove('active'); });
        tab.classList.add('active');
        renderBoard(Number(tab.dataset.rankBoard));
      }
    });
    modal = el;
    return el;
  }

  function renderBoard(board) {
    var body = document.getElementById('rankBody');
    if (!body) return;
    var t = toy();
    var my = '<div class="rank-summary">' +
      '完整对局 <b>' + state.n + '</b> 场 · 单局平均 <b>' + avgScore() + '</b> · 每 C++ 最高累加 <b>' + bestSum() + '</b>' +
      '</div>';
    if (board === 3) {
      var list = cppRankList();
      body.innerHTML = my + '<div class="room-empty">C++ 模型基础胜率（按强度分档，结合你的对战记录微调）</div>' +
        list.map(function (x, i) {
          return '<div class="room-client-row"><span class="grow"><b>' + (i + 1) + '. ' + esc(x.name) + '</b></span>' +
            '<span class="room-tag">' + Math.round(x.rate * 100) + '%</span></div>';
        }).join('');
      return;
    }
    body.innerHTML = my + '<div class="room-empty">加载中…</div>';
    if (!t || !inContainer() || typeof t.getRankList !== 'function') {
      body.innerHTML = my + '<div class="room-empty">请在 B站 App 内打开查看排行榜（当前为本地预览）</div>';
      return;
    }
    Promise.resolve(t.getRankList({ board: board, period: 'all', limit: 20 }))
      .then(function (res) {
        var arr = Array.isArray(res) ? res : (res && Array.isArray(res.list) ? res.list : []);
        if (!arr.length) { body.innerHTML = my + '<div class="room-empty">暂无上榜记录，打一局 C++ 完整对局即可上榜</div>'; return; }
        body.innerHTML = my + arr.map(function (x, i) {
          var name = x.name || x.nickname || x.userName || ('玩家 ' + (i + 1));
          return '<div class="room-client-row"><span class="grow"><b>' + (i + 1) + '. ' + esc(name) + '</b></span>' +
            '<span class="room-tag you">' + esc(x.score) + '</span></div>';
        }).join('');
      }).catch(function () {
        body.innerHTML = my + '<div class="room-empty">排行榜读取失败，请稍后再试</div>';
      });
  }

  function openRankModal() {
    var el = buildModal();
    el.classList.add('show');
    load().then(function () { renderBoard(Number((el.querySelector('[data-rank-board].active') || {}).dataset.rankBoard) || 1); });
  }

  function addRankButton() {
    if (document.getElementById('welcomeRank')) return;
    var acts = document.querySelector('#welcome .welcome-actions');
    if (acts) {
      var b = document.createElement('button');
      b.type = 'button'; b.id = 'welcomeRank'; b.className = 'ghost';
      b.textContent = '排行榜';
      b.addEventListener('click', openRankModal);
      acts.appendChild(b);
    }
  }

  window.ToyRank = {
    BASE: BASE, WIN_TIERS: WIN_TIERS, LOSS_TIERS: LOSS_TIERS,
    CPP_WIN_RATE: CPP_WIN_RATE,
    load: load, cppWinRate: cppWinRate, cppRankList: cppRankList,
    dominance: dominance, tierFor: tierFor, computeMatchScore: computeMatchScore,
    avgScore: avgScore, bestSum: bestSum, recordMatch: recordMatch,
    openRankModal: openRankModal, renderBoard: renderBoard, _state: function () { return state; }
  };

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', addRankButton);
  else addRankButton();
})();
