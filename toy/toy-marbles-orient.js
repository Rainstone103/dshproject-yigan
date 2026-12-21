/* ==========================================================================
 * toy-marbles-orient.js — 打弹子竖屏适配
 *
 * 2.1.8 把打弹子重构成了和台球、冰壶同一套布局：
 *   #marbleApp.app  →  .stage（canvas）+  .panel（计分板）
 * 所以竖屏适配可以复用台球那套思路：不做强制旋转，靠 CSS 自适应，
 * 场地等比缩放，右侧面板收窄。
 *
 * 关键修复点（与冰壶同源）：
 *   marbles.css 里 #marbleApp 写的是 width:100vw，
 *   移动端 100vw 包含滚动条宽度，会比视口宽出几十像素，
 *   导致右侧面板被裁。改成 100% 即可。
 *
 * 另外打弹子场地是正方形（1000×550 的 canvas 里画正方形圈），
 * 竖屏下宽度受限，需要保证场地仍能完整显示。
 * ========================================================================== */
(function () {
  'use strict';

  var HINT_KEY = 'yigan.marbles.rotateHint.v1';
  var hintEl = null;
  var busy = false;
  var rotated = false;

  function isPortrait() {
    if (window.matchMedia) return window.matchMedia('(orientation: portrait)').matches;
    return window.innerHeight > window.innerWidth;
  }

  function isTouch() {
    return ('ontouchstart' in window) ||
           (navigator.maxTouchPoints > 0) ||
           /Android|iPhone|iPad|iPod|Mobile/i.test(navigator.userAgent);
  }

  /* ---------- 修复 100vw 溢出 ---------- */

  function fixWidth() {
    var app = document.getElementById('marbleApp');
    if (app) {
      app.style.width = '100%';
      app.style.maxWidth = '100%';
    }
  }

  /* ---------- 尝试真横屏 ---------- */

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

  /* ---------- 大厅旋转（兜底） ---------- */

  function rotateLobby(on) {
    var lobby = document.getElementById('mLobby');
    if (!lobby) return false;
    if (!on) {
      lobby.style.transform = '';
      lobby.style.transformOrigin = '';
      lobby.style.width = '';
      lobby.style.height = '';
      lobby.style.position = '';
      lobby.style.left = '';
      lobby.style.top = '';
      lobby.style.overflow = '';
      lobby.style.zIndex = '';
      rotated = false;
      document.body.classList.remove('toy-marbles-rotated');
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
    document.body.classList.add('toy-marbles-rotated');
    return true;
  }

  /* ---------- 提示卡 ---------- */

  function buildHint() {
    if (hintEl) return hintEl;
    hintEl = document.createElement('div');
    hintEl.className = 'toy-rotate-hint toy-marbles-hint';
    hintEl.innerHTML =
      '<div class="toy-rotate-card">' +
        '<div class="toy-rotate-icon">⟳</div>' +
        '<b>横屏体验更佳</b>' +
        '<small>打弹子是正方形场地，横屏下场地更大、瞄准更准。<br>当前竖屏也可正常游戏。</small>' +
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

    fullscreenThenLock()
      .then(function () { done(true); })
      .catch(function () { return lockOnly().then(function () { done(true); }); })
      .catch(function () {
        var ok = rotateLobby(true);
        done(ok);
        if (ok) showRotateBack();
      });
  }

  function showRotateBack() {
    var badge = document.getElementById('toyMarbleRotateBack');
    if (badge) { badge.hidden = false; return; }
    badge = document.createElement('button');
    badge.id = 'toyMarbleRotateBack';
    badge.type = 'button';
    badge.textContent = '转回竖屏';
    badge.style.cssText =
      'position:fixed;right:10px;bottom:10px;z-index:99998;' +
      'padding:7px 13px;border-radius:15px;font:600 11px system-ui;' +
      'color:#10141a;background:linear-gradient(180deg,#ffd86b,#f0b93a);border:0;' +
      'box-shadow:0 4px 14px rgba(0,0,0,.4);cursor:pointer';
    badge.addEventListener('click', function () {
      rotateLobby(false);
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
    fixWidth();

    /* 只在竖屏触屏设备上提示一次 */
    if (isPortrait() && isTouch()) showHintOnce();

    /* 转成真横屏后撤掉大厅旋转 */
    var onOrient = function () {
      if (!isPortrait() && rotated) rotateLobby(false);
      if (!isPortrait()) {
        var b = document.getElementById('toyMarbleRotateBack');
        if (b) b.hidden = true;
      }
      fixWidth();
    };
    if (window.matchMedia) {
      var mq = window.matchMedia('(orientation: portrait)');
      if (mq.addEventListener) mq.addEventListener('change', onOrient);
      else if (mq.addListener) mq.addListener(onOrient);
    }
    window.addEventListener('orientationchange', function () { setTimeout(onOrient, 260); });
    window.addEventListener('resize', function () {
      clearTimeout(boot._t);
      boot._t = setTimeout(fixWidth, 140);
    });

    /* 进入对局时把大厅旋转撤掉 */
    var start = document.getElementById('mStart');
    if (start) {
      start.addEventListener('click', function () {
        if (rotated) {
          rotateLobby(false);
          var b = document.getElementById('toyMarbleRotateBack');
          if (b) b.hidden = true;
        }
      }, true);
    }
  }

  window.ToyMarblesOrient = {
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
