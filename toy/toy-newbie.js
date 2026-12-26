/* ============================================================
 * toy-newbie.js — 新手 1 小时全功能体验
 *
 * 首次进入桌球系统时记录起始时间，1 小时内开放「桌球系统」全部功能
 * （内置 C++ 模型除外，仍然按投币解锁规则执行）：
 *   · 玩家沙箱、白球完整延长线、超长辅助线（更长 / 对标模式）
 *   · $shell 终端与回放、挥杆力度 ×1.5
 *   · 充电档配额与充电专属权益（不限局数、专家难度等）
 *
 * 1 小时后自动恢复真实三连 / 充电状态。
 * 计时保存在 localStorage，重新进入页面不重置。
 * ============================================================ */
(function () {
  'use strict';

  var KEY = 'yigan.newbie.v1';
  var TRIAL_MS = 60 * 60 * 1000;
  var state = null;
  var active = false;
  var timer = 0;
  var applying = false;

  function read() {
    try {
      var raw = localStorage.getItem(KEY);
      if (!raw) return null;
      var obj = JSON.parse(raw);
      if (obj && Number.isFinite(obj.firstAt) && obj.firstAt > 0) return obj;
    } catch (e) { /* ignore */ }
    return null;
  }

  function save() {
    try { localStorage.setItem(KEY, JSON.stringify(state)); } catch (e) { /* ignore */ }
  }

  function applyTrial() {
    var r = window.ToyRewards;
    if (!r || applying) return;
    applying = true;
    try {
      r.newbie = true;
      r.sandbox = true;
      r.extend = true;
      r.triple = true;
      r.power = true;
      r.ready = true;
      r.newbieUntil = state.firstAt + TRIAL_MS;
      if (window.ToyQuota && typeof window.ToyQuota.setTier === 'function') {
        window.ToyQuota.setTier('charge998');
        if (typeof window.ToyQuota.render === 'function') window.ToyQuota.render();
      }
      window.dispatchEvent(new CustomEvent('toyrewards', { detail: r }));
    } finally {
      applying = false;
    }
  }

  function endTrial() {
    active = false;
    var r = window.ToyRewards;
    if (r) {
      r.newbie = false;
      delete r.newbieUntil;
    }
    if (window.ToyBridge && typeof window.ToyBridge.refresh === 'function') {
      window.ToyBridge.refresh();
    }
    if (window.ToyQuota && typeof window.ToyQuota.checkCharge === 'function') {
      window.ToyQuota.checkCharge();
    }
    window.dispatchEvent(new CustomEvent('toyrewards', { detail: r }));
    try { showToast('新手体验已结束，感谢试玩'); } catch (e) { /* ignore */ }
  }

  function check() {
    if (!state) return false;
    var shouldBeActive = (Date.now() - state.firstAt) < TRIAL_MS;
    if (shouldBeActive && !active) {
      active = true;
      applyTrial();
    } else if (!shouldBeActive && active) {
      endTrial();
    } else if (shouldBeActive && active) {
      // 异步 SDK 回包可能覆盖奖励状态；新手期内持续兜底
      var r = window.ToyRewards;
      if (r && !(r.newbie && r.triple && r.extend && r.sandbox && r.power)) applyTrial();
    }
    return active;
  }

  state = read();
  if (!state) {
    state = { firstAt: Date.now() };
    save();
  }
  check();
  timer = setInterval(check, 30000);
  document.addEventListener('visibilitychange', function () { if (!document.hidden) check(); });
  window.addEventListener('toyrewards', function () { if (active) applyTrial(); });

  window.ToyNewbie = {
    TRIAL_MS: TRIAL_MS,
    isActive: function () { return check(); },
    firstAt: function () { return state ? state.firstAt : 0; },
    remainingMs: function () {
      if (!state) return 0;
      return Math.max(0, state.firstAt + TRIAL_MS - Date.now());
    },
    _endForTest: endTrial
  };
})();