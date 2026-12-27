/* ==========================================================================
 * toy-curling-orient.js — 冰壶竖屏处理
 *
 * 结论先说：冰壶用的就是台球那套 .stage / .panel 布局，
 * 竖屏下同样能正常游戏（场地等比缩放，右侧面板自动收窄），
 * 所以**不做强制旋转**，只在大厅给一次「建议横屏」提示，
 * 与一杆清台的行为保持一致。
 *
 * 唯一提供旋转的场合：玩家在大厅里主动点「转横屏」。
 * 那时依次尝试：
 *   1. 全屏 + screen.orientation.lock('landscape')   —— 真横屏，最理想
 *   2. 仅 screen.orientation.lock('landscape')        —— 部分移动端可行
 *   3. CSS transform 旋转大厅卡片                      —— 一定可行
 * 进入对局后不再旋转，避免画面被裁。
 * ========================================================================== */
(function () {
  'use strict';

  var HINT_KEY = 'yigan.curling.rotateHint.v3';
  var hintEl = null;
  var rotated = false;
  var busy = false;

  function isPortrait() {
    /* 容器视口优先（平台 setContainerMode 旋转后，媒体查询可能滞后） */
    try {
      var vp = window.ToyContainer && window.ToyContainer.viewport && window.ToyContainer.viewport();
      if (vp && vp.width > 0 && vp.height > 0) return vp.height > vp.width * 1.05;
    } catch (e) { /* ignore */ }
    if (window.matchMedia) return window.matchMedia('(orientation: portrait)').matches;
    return window.innerHeight > window.innerWidth;
  }

  function isTouch() {
    return ('ontouchstart' in window) ||
           (navigator.maxTouchPoints > 0) ||
           /Android|iPhone|iPad|iPod|Mobile/i.test(navigator.userAgent);
  }

  /* ---------- 尝试真横屏 ---------- */

  function setContainerOrientation(mode) {
    var t = window.toy;
    if (!t || typeof t.setContainerMode !== 'function') return Promise.reject(new Error('setContainerMode 不可用'));
    try { return Promise.resolve(t.setContainerMode({ orientation: mode })); }
    catch (e) { return Promise.reject(e); }
  }

  function waitForLandscape(ms) {
    return new Promise(function (resolve) {
      var start = Date.now();
      (function check() {
        if (!isPortrait()) { resolve(true); return; }
        if (Date.now() - start >= ms) { resolve(false); return; }
        setTimeout(check, 80);
      })();
    });
  }

  function lockOnly() {
    var so = screen.orientation;
    if (!so || typeof so.lock !== 'function') return Promise.reject(new Error('无 lock 接口'));
    return so.lock('landscape');
  }

  function fullscreenThenLock() {
    var el = document.documentElement;
    var req = el.requestFullscreen || el.webkitRequestFullscreen || el.msRequestFullscreen;
    if (!req) return Promise.reject(new Error('无全屏接口'));
    return req.call(el).then(function () { return lockOnly(); });
  }

  /* ---------- 大厅卡片的 CSS 旋转（最后兜底） ----------
   * 只转大厅，不转对局界面 —— 对局界面竖屏本来就能用，
   * 强行旋转反而会把 canvas 裁掉。 */

  function rotateLobby(on) {
    var lobby = document.getElementById('cLobby');
    if (!lobby) return false;
    if (!on) {
      lobby.style.transform = '';
      lobby.style.transformOrigin = '';
      lobby.style.width = '';
      lobby.style.height = '';
      rotated = false;
      document.body.classList.remove('toy-curling-rotated');
      return true;
    }
    var vw = window.innerWidth;
    var vh = window.innerHeight;
    lobby.style.position = 'fixed';
    lobby.style.left = '0';
    lobby.style.top = '0';
    lobby.style.width = vh + 'px';
    lobby.style.height = vw + 'px';
    lobby.style.transformOrigin = '0 0';
    lobby.style.transform = 'rotate(90deg) translateY(-' + vh + 'px)';
    lobby.style.overflow = 'auto';
    lobby.style.zIndex = '9000';
    rotated = true;
    document.body.classList.add('toy-curling-rotated');
    return true;
  }

  /* ---------- 提示卡 ---------- */

  function buildHint() {
    if (hintEl) return hintEl;
    hintEl = document.createElement('div');
    hintEl.className = 'toy-rotate-hint toy-curling-hint';
    hintEl.innerHTML =
      '<div class="toy-rotate-card">' +
        '<div class="toy-rotate-icon">⟳</div>' +
        '<b>横屏体验更佳</b>' +
        '<small>冰壶场地是横向的，横屏下场地更大、投壶更精准。<br>当前竖屏也可正常游戏。</small>' +
        '<button type="button" class="toy-rotate-go">转横屏</button>' +
        '<button type="button" class="toy-rotate-ok">继续竖屏游玩</button>' +
      '</div>';
    hintEl.querySelector('.toy-rotate-ok').addEventListener('click', function () {
      hintEl.classList.remove('show');
      try { sessionStorage.setItem(HINT_KEY, 'skip'); } catch (e) {}
    });
    hintEl.querySelector('.toy-rotate-go').addEventListener('click', rotateNow);
    document.body.appendChild(hintEl);
    return hintEl;
  }

  /** 点「转横屏」：先试真横屏，失败则转大厅 */
  function rotateNow() {
    if (busy) return;
    busy = true;
    var btn = hintEl && hintEl.querySelector('.toy-rotate-go');
    if (btn) { btn.disabled = true; btn.textContent = '切换中…'; }

    function done(ok) {
      busy = false;
      if (btn) { btn.disabled = false; btn.textContent = '转横屏'; }
      if (ok) {
        if (hintEl) hintEl.classList.remove('show');
        try { sessionStorage.setItem(HINT_KEY, 'skip'); } catch (e) {}
      }
    }

    function fallbackLock() {
      return fullscreenThenLock()
        .catch(function () { return lockOnly(); })
        .then(function () { return waitForLandscape(1400); });
    }

    setContainerOrientation('landscape')
      .then(function () { return waitForLandscape(1400); })
      .then(function (ok) { return ok ? true : fallbackLock(); })
      .catch(function () { return fallbackLock(); })
      .then(function (ok) {
        if (ok) {
          done(true);
          showRotateBack('container');
          return;
        }
        var r = rotateLobby(true);
        done(r);
        if (r) showRotateBack('css');
      })
      .catch(function () {
        var r = rotateLobby(true);
        done(r);
        if (r) showRotateBack('css');
      });
  }

  /** 手动转横屏后给一个恢复按钮：容器模式恢复 auto，CSS 旋转则转回竖屏 */
  function showRotateBack(kind) {
    var badge = document.getElementById('toyRotateBack');
    if (badge) {
      badge.hidden = false;
      badge.textContent = kind === 'container' ? '恢复自动旋转' : '转回竖屏';
      badge.dataset.kind = kind || 'css';
      return;
    }
    badge = document.createElement('button');
    badge.id = 'toyRotateBack';
    badge.type = 'button';
    badge.dataset.kind = kind || 'css';
    badge.textContent = kind === 'container' ? '恢复自动旋转' : '转回竖屏';
    badge.style.cssText =
      'position:fixed;right:10px;bottom:10px;z-index:99998;' +
      'padding:7px 13px;border-radius:15px;font:600 11px system-ui;' +
      'color:#10141a;background:linear-gradient(180deg,#ffd86b,#f0b93a);border:0;' +
      'box-shadow:0 4px 14px rgba(0,0,0,.4);cursor:pointer';
    badge.addEventListener('click', function () {
      if (badge.dataset.kind === 'container') setContainerOrientation('auto').catch(function () {});
      else rotateLobby(false);
      badge.hidden = true;
    });
    document.body.appendChild(badge);
  }

  function showHintOnce() {
    var state = '';
    try { state = sessionStorage.getItem(HINT_KEY) || ''; } catch (e) {}
    if (state === 'skip') return;
    var el = buildHint();
    setTimeout(function () { el.classList.add('show'); }, 900);
  }

  /* ---------- 主逻辑 ---------- */

  function boot() {
    /* 只在竖屏触屏设备上提示一次；桌面窄窗口不打扰 */
    if (isPortrait() && isTouch()) showHintOnce();

    /* 转成真横屏后撤掉大厅旋转 */
    var onOrient = function () {
      if (!isPortrait() && rotated) rotateLobby(false);
    };
    if (window.matchMedia) {
      var mq = window.matchMedia('(orientation: portrait)');
      if (mq.addEventListener) mq.addEventListener('change', onOrient);
      else if (mq.addListener) mq.addListener(onOrient);
    }
    window.addEventListener('orientationchange', function () { setTimeout(onOrient, 260); });

    /* 进入对局时，如果大厅还处于旋转状态，自动转回来 */
    var startBtn = document.getElementById('cStart');
    if (startBtn) {
      startBtn.addEventListener('click', function () {
        if (rotated) {
          rotateLobby(false);
          var b = document.getElementById('toyRotateBack');
          if (b) b.hidden = true;
        }
      }, true);
    }
  }

  window.ToyCurlingOrient = {
    isPortrait: isPortrait,
    isTouch: isTouch,
    rotateNow: rotateNow,
    isRotated: function () { return rotated; },
  };

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else {
    boot();
  }
})();
