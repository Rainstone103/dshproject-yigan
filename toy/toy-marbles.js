/* ==========================================================================
 * toy-marbles.js — 打弹子的 Toy 门禁
 *
 * 打弹子是「点赞专属」内容：
 *   · 未点赞 → 大厅封红「点赞解锁」，点「开始对局」弹提示，进不去
 *   · 已点赞 → 正常游玩
 *
 * 其余封条沿用与台球/冰壶一致的规则：
 *   · 联机         红（PeerJS 需外网 / WiFi 需原生桥，永远不可用）
 *   · 回放         橙（三连解锁）
 *   · 沙箱         橙（点赞解锁，未解锁隐藏）
 *   · LLM 座位     红（无外部服务访问权限）
 *   · 导出         红（页面无文件系统权限）
 *
 * 打弹子是独立页面，不加载 toy-ui.js，所以这里自带一套精简实现，
 * 复用 toy-gate.css 的封条样式。
 * ========================================================================== */
(function () {
  'use strict';

  function $(s) { return document.querySelector(s); }
  function $$(s) { return Array.prototype.slice.call(document.querySelectorAll(s)); }

  /* ---------- 奖励状态 ---------- */

  function R() {
    return window.ToyRewards || {
      liked: false, coined: false, faved: false, followed: false,
      sandbox: false, extend: false, triple: false, power: false, openAll: false,
    };
  }

  /* 点赞状态：ToyRewards.sandbox 就是 raw.liked 推导出来的 */
  function liked() { return !!R().sandbox; }
  function triple() { return !!R().triple; }

  /* ---------- 提示 ---------- */

  function toast(msg, bad) {
    var el = $('#toyMarbleToast');
    if (!el) {
      el = document.createElement('div');
      el.id = 'toyMarbleToast';
      el.className = 'toy-toast';
      document.body.appendChild(el);
    }
    el.textContent = msg;
    el.classList.toggle('bad', !!bad);
    el.classList.add('show');
    clearTimeout(toast._t);
    toast._t = setTimeout(function () { el.classList.remove('show'); }, 2200);
  }

  /* ---------- 封条 ---------- */

  function sealItem(btn, label, tip, tone) {
    if (!btn) return;
    if (btn.dataset.toySealed === '1') {
      // 已封，只更新文案
      btn.setAttribute('data-seal', label);
      if (tip) btn.title = tip;
      return;
    }
    btn.dataset.toySealed = '1';
    btn.setAttribute('data-seal', label);
    if (tip) btn.title = tip;
    btn.classList.add('toy-menu-sealed');
    btn.classList.add(tone === 'red' ? 'toy-tone-red' : 'toy-tone-gold');
    // 拦住点击（capture 阶段，先于业务逻辑）。
    // 注意：监听器只挂一次，靠 dataset.toySealed 实时判断，
    // 这样 unsealItem 之后同一监听器会自动放行。
    if (btn.dataset.toyGuard !== '1') {
      btn.dataset.toyGuard = '1';
      btn.addEventListener('click', function (e) {
        if (btn.dataset.toySealed !== '1') return;
        e.preventDefault();
        e.stopImmediatePropagation();
        toast(btn.title || btn.getAttribute('data-seal') || '该功能不可用', true);
      }, true);
    }
  }

  function unsealItem(btn) {
    if (!btn || btn.dataset.toySealed !== '1') return;
    delete btn.dataset.toySealed;
    btn.removeAttribute('data-seal');
    btn.classList.remove('toy-menu-sealed', 'toy-tone-red', 'toy-tone-gold');
  }

  function disableOption(sel, values, suffix) {
    var el = $(sel);
    if (!el) return;
    Array.prototype.forEach.call(el.options, function (o) {
      if (values.indexOf(o.value) < 0) return;
      if (!o.dataset.baseLabel) o.dataset.baseLabel = o.textContent.replace(/\s*（[^）]*）$/, '');
      o.disabled = true;
      o.textContent = o.dataset.baseLabel + (suffix || '（不支持）');
    });
    if (values.indexOf(el.value) >= 0) el.value = el.options[0] ? el.options[0].value : '';
  }

  /* ---------- 各门禁 ---------- */

  /* 一、联机：永久不可用，红封 */
  function gateNet() {
    sealItem($('#mLobbyNet'), '不支持联机', '该版本不支持联机', 'red');
    sealItem($('#mNet'), '不支持联机', '该版本不支持联机', 'red');
    var modal = $('#mNetModal .modal');
    if (modal && !modal.querySelector('.toy-seal-overlay')) {
      var ov = document.createElement('div');
      ov.className = 'toy-seal-overlay';
      ov.innerHTML = '<b>该版本不支持此功能</b><small>该版本不支持联机</small>';
      modal.appendChild(ov);
    }
  }

  /* 二、回放：三连解锁，橙封 */
  function gateReplay() {
    var t = triple();
    ['#mLobbyReplay', '#mReplay', '#mOverReplay'].forEach(function (id) {
      var b = $(id);
      if (!b) return;
      if (t) unsealItem(b);
      else sealItem(b, '三连解锁', '三连后解锁', 'gold');
    });
  }

  /* 三、沙箱：点赞解锁，未解锁隐藏 */
  function gateSandbox() {
    var b = $('#mSandbox');
    if (!b) return;
    if (liked()) {
      unsealItem(b);
      b.hidden = false;
    } else {
      unsealItem(b);
      b.hidden = true;
    }
  }

  /* 四、LLM 座位：无外部服务访问权限，红封 */
  function gateAi() {
    disableOption('#mMode', ['llm'], '（不支持）');
    var mode = $('#mMode');
    if (mode && mode.value === 'llm') mode.value = 'ai';
  }

  /* 五、点赞门禁：整个打弹子需要点赞才能开局 */
  function gateLiked() {
    var start = $('#mStart');
    if (!start) return;
    if (liked()) {
      unsealItem(start);
      document.body.classList.remove('toy-marble-locked');
      var lock = $('#toyMarbleLock');
      if (lock) lock.remove();
    } else {
      sealItem(start, '点赞解锁', '点赞后解锁', 'gold');
      document.body.classList.add('toy-marble-locked');
      showLockBanner();
    }
  }  /** 未点赞时在大厅顶部显示一条说明横幅 */
  function showLockBanner() {
    if ($('#toyMarbleLock')) return;
    var card = $('#mLobby .game-select-card');
    if (!card) return;
    var el = document.createElement('div');
    el.id = 'toyMarbleLock';
    el.className = 'toy-marble-lock';
    el.innerHTML =
      '<b>点赞后解锁</b>' +
      '<small>打弹子是点赞专属内容。在视频页点赞后重新进入即可游玩。</small>' +
      '<button type="button" id="toyMarbleRefresh">我已点赞，刷新</button>';
    card.insertBefore(el, card.querySelector('.game-cards'));
    el.querySelector('#toyMarbleRefresh').addEventListener('click', function () {
      if (window.ToyBridge && typeof window.ToyBridge.refresh === 'function') {
        window.ToyBridge.refresh();
      } else {
        location.reload();
      }
    });
  }

  /* 六、开局按钮的二次校验已在 sealItem 的 capture 监听里完成
        （靠 dataset.toySealed 实时判断），无需额外 guard。 */

  /* ---------- 启动 ---------- */

  function boot() {
    gateNet();
    gateReplay();
    gateSandbox();
    gateAi();
    gateLiked();

    // 奖励状态变化时重新计算（用户点赞后不用刷新也能解锁）
    window.addEventListener('toyrewards', function () {
      gateReplay();
      gateSandbox();
      gateLiked();
    });
  }

  window.ToyMarbles = {
    refresh: boot,
    liked: liked,
    triple: triple,
  };

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else {
    boot();
  }
})();
