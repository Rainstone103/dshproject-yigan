/* ==========================================================================
 * toy-orient.js — 横竖屏适配
 *
 * 平台提供 setContainerMode({ orientation })（B站 App 9.9.0+）。竖屏打开时：
 *   1. 启动时请求容器进入 auto，让手机旋转真正带动容器转屏；
 *   2. 竖屏提示卡提供「转横屏」按钮，手动请求 landscape；老版本没有该接口时
 *      退回「全屏 + screen.orientation.lock」；
 *   3. 监听见容器 / 视口 / matchMedia 的方向变化后立即同步 body / html 方向标记
 *      并触发 resize，不再等 120ms/260ms，避免媒体查询已是横屏、JS 还是竖屏
 *      的半截布局。
 * ========================================================================== */
(function () {
  'use strict';

  var HINT_KEY = 'yigan.rotateHintShown.v2';
  var hintEl = null;
  var rotateBackEl = null;
  var lastOrient = '';
  var busy = false;
  var forcedByManual = false;

  /* 是否竖屏。以实际可视尺寸为准（和 game.js 的 h > w * 1.05 保持同一口径），
     matchMedia 只作为拿不到尺寸时的兜底。 */
  function isPortrait() {
    /* 容器视口（SDK getContainerState().viewport）优先：
       平台旋转/全屏后它比 window.innerWidth/innerHeight 更早、更准。 */
    try {
      var vp = window.ToyContainer && window.ToyContainer.viewport && window.ToyContainer.viewport();
      if (vp && vp.width > 0 && vp.height > 0) return vp.height > vp.width * 1.05;
    } catch (e) { /* ignore */ }
    var w = window.innerWidth || document.documentElement.clientWidth || 0;
    var h = window.innerHeight || document.documentElement.clientHeight || 0;
    if (w > 0 && h > 0) return h > w * 1.05;
    if (window.matchMedia) {
      return window.matchMedia('(orientation: portrait)').matches;
    }
    return true;
  }

  function isTouch() {
    return ('ontouchstart' in window) ||
           (navigator.maxTouchPoints > 0) ||
           /Android|iPhone|iPad|iPod|Mobile/i.test(navigator.userAgent);
  }

  /* ---------- 容器方向控制 ---------- */

  function setContainerOrientation(mode) {
    var t = window.toy;
    if (!t || typeof t.setContainerMode !== 'function') {
      return Promise.reject(new Error('setContainerMode 不可用'));
    }
    try {
      return Promise.resolve(t.setContainerMode({ orientation: mode }));
    } catch (e) {
      return Promise.reject(e);
    }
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

  function waitForOrientation(wantPortrait, timeoutMs) {
    return new Promise(function (resolve) {
      var start = Date.now();
      (function check() {
        if (isPortrait() === wantPortrait) { resolve(true); return; }
        if (Date.now() - start >= timeoutMs) { resolve(false); return; }
        setTimeout(check, 80);
      })();
    });
  }

  /* ---------- 提示卡 ---------- */

  function buildHint() {
    if (hintEl) return hintEl;
    hintEl = document.createElement('div');
    hintEl.className = 'toy-rotate-hint';
    hintEl.innerHTML =
      '<div class="toy-rotate-card">' +
        '<div class="toy-rotate-icon">⟳</div>' +
        '<b>横屏体验更佳</b>' +
        '<small>球台在横屏下更大，瞄准和蓄力更精准。<br>当前竖屏也可正常游戏。</small>' +
        '<button type="button" class="toy-rotate-go">转横屏</button>' +
        '<button type="button" class="toy-rotate-ok">继续竖屏游玩</button>' +
      '</div>';
    hintEl.querySelector('.toy-rotate-ok').addEventListener('click', function () {
      hintEl.classList.remove('show');
      try { sessionStorage.setItem(HINT_KEY, '1'); } catch (e) {}
    });
    hintEl.querySelector('.toy-rotate-go').addEventListener('click', rotateNow);
    document.body.appendChild(hintEl);
    return hintEl;
  }

  function showHintOnce() {
    var shown = false;
    try { shown = sessionStorage.getItem(HINT_KEY) === '1'; } catch (e) {}
    if (shown) return;
    var el = buildHint();
    /* 只在仍然竖屏时显示；启动时若容器已自动转横屏，别把提示盖在横屏上 */
    setTimeout(function () { if (isPortrait()) el.classList.add('show'); }, 900);
  }

  /* ---------- 手动切换横屏 ---------- */

  function rotateNow() {
    if (busy) return;
    busy = true;
    var btn = hintEl && hintEl.querySelector('.toy-rotate-go');
    if (btn) { btn.disabled = true; btn.textContent = '切换中…'; }

    function done(ok) {
      busy = false;
      if (btn) { btn.disabled = false; btn.textContent = '转横屏'; }
      if (ok) {
        forcedByManual = true;
        if (hintEl) hintEl.classList.remove('show');
        applyOrientationClass();
      } else {
        try {
          if (window.ToyUI && window.ToyUI.toast) window.ToyUI.toast('当前环境无法切换横屏，请手动旋转设备');
        } catch (e) { /* ignore */ }
      }
    }

    function fallback() {
      return fullscreenThenLock()
        .catch(function () { return lockOnly(); })
        .then(function () { return waitForOrientation(false, 1400); });
    }

    setContainerOrientation('landscape')
      .then(function () { return waitForOrientation(false, 1400); })
      .then(function (ok) { if (ok) return true; return fallback(); })
      .catch(function () { return fallback(); })
      .then(function (ok) { done(!!ok); })
      .catch(function () { done(false); });
  }

  /* 手动转横屏后给一个「恢复自动旋转」按钮，避免被强制横屏锁住 */
  function showRotateBack() {
    if (rotateBackEl) { rotateBackEl.hidden = false; return; }
    rotateBackEl = document.createElement('button');
    rotateBackEl.id = 'toyRotateBack';
    rotateBackEl.type = 'button';
    rotateBackEl.textContent = '恢复自动旋转';
    rotateBackEl.style.cssText =
      'position:fixed;right:10px;bottom:10px;z-index:99998;padding:7px 13px;border-radius:15px;' +
      'font:600 11px system-ui;color:#10141a;background:linear-gradient(180deg,#ffd86b,#f0b93a);' +
      'border:0;box-shadow:0 4px 14px rgba(0,0,0,.4);cursor:pointer';
    rotateBackEl.addEventListener('click', function () {
      rotateBackEl.hidden = true;
      forcedByManual = false;
      setContainerOrientation('auto').catch(function () {});
    });
    document.body.appendChild(rotateBackEl);
  }

  function hideRotateBack() {
    if (rotateBackEl) rotateBackEl.hidden = true;
  }

  /* ---------- 方向标记 + 立即重排 ---------- */

  function resetOverlayScroll() {
    try {
      var list = document.querySelectorAll('.welcome-card, .game-select-card, .settings-scroll, .modal, .replay-panel, .seat-type-list');
      for (var i = 0; i < list.length; i++) list[i].scrollTop = 0;
    } catch (e) { /* ignore */ }
  }

  function viewportSize() {
    try {
      var vp = window.ToyContainer && window.ToyContainer.viewport && window.ToyContainer.viewport();
      if (vp && vp.width > 0 && vp.height > 0) return { w: vp.width, h: vp.height };
    } catch (e) { /* ignore */ }
    return { w: window.innerWidth || document.documentElement.clientWidth || 0, h: window.innerHeight || document.documentElement.clientHeight || 0 };
  }

  function applyOrientationClass() {
    var portrait = isPortrait();
    var prevOrient = lastOrient;
    lastOrient = portrait ? 'portrait' : 'landscape';
    if (prevOrient && prevOrient !== lastOrient) resetOverlayScroll();
    /* 横屏手机可用高度往往只有 320~400px：用真实高度打 toy-short 标记，
       让欢迎页等弹层压缩到一屏内（不依赖可能滞后的媒体查询）。 */
    var vpSize = viewportSize();
    var shortViewport = vpSize.h > 0 && vpSize.h <= 480;
    document.documentElement.classList.toggle('toy-short', shortViewport);
    document.body.classList.toggle('toy-short', shortViewport);
    document.body.classList.toggle('toy-portrait', portrait);
    document.body.classList.toggle('toy-landscape', !portrait);
    document.body.classList.toggle('toy-touch', isTouch());
    /* 同时写到 <html> 上，供 CSS 用属性选择器判定方向 ——
     * 媒体查询在「强制横屏但容器仍是竖的」场景下不会更新，
     * 属性选择器跟着 JS 走，才和游戏布局口径一致。 */
    document.documentElement.setAttribute('data-toy-orient', portrait ? 'portrait' : 'landscape');

    var root = document.documentElement;
    if (portrait) {
      root.style.setProperty('--toy-top-pad', '6px');
      root.style.setProperty('--toy-dock-w', '46px');
    } else {
      root.style.removeProperty('--toy-top-pad');
      root.style.removeProperty('--toy-dock-w');
    }

    if (!portrait && hintEl) hintEl.classList.remove('show');
    if (portrait) {
      if (forcedByManual) { forcedByManual = false; hideRotateBack(); }
    } else if (forcedByManual) {
      showRotateBack();
    }

    /* 让 game.js 立刻按新方向重算 canvas */
    window.dispatchEvent(new Event('resize'));
  }

  /* ---------- 启动 ---------- */

  function boot() {
    applyOrientationClass();

    /* 请求容器跟随设备方向：手机旋转时容器才真的会转，
       以前只监听 resize，外层容器不转的话这里永远等不到横屏。 */
    setContainerOrientation('auto').catch(function (e) {
      console.warn('[ToyOrient] 容器 auto 方向请求失败:', e && e.message);
    });

    var onChange = function () {
      applyOrientationClass();
      if (isPortrait() && isTouch()) showHintOnce();
    };

    if (window.matchMedia) {
      var mq = window.matchMedia('(orientation: portrait)');
      if (mq.addEventListener) mq.addEventListener('change', onChange);
      else if (mq.addListener) mq.addListener(onChange);
    }

    window.addEventListener('orientationchange', function () {
      /* iOS / 部分 WebView 上 innerWidth/Height 更新有延迟：
         先立即同步一次，再补两次，保证最终状态正确。 */
      onChange();
      setTimeout(onChange, 120);
      setTimeout(onChange, 320);
    });

    /* resize 时立即同步方向（以前等 120ms 会让媒体查询和 JS 布局短暂错位）。
       applyOrientationClass 内部会再派发一次 resize，用 lastOrient 闸门防止自激。 */
    window.addEventListener('resize', function () {
      var now = isPortrait() ? 'portrait' : 'landscape';
      if (now === lastOrient) return;
      applyOrientationClass();
    });

    if (isPortrait() && isTouch()) showHintOnce();
  }

  window.ToyOrient = {
    isPortrait: isPortrait,
    isTouch: isTouch,
    lock: lockOnly,
    rotate: rotateNow,
    setMode: setContainerOrientation,
    refresh: applyOrientationClass
  };

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else {
    boot();
  }
})();
