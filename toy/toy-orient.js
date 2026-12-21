/* ==========================================================================
 * toy-orient.js — 横屏适配
 *
 * 策略（三级降级）：
 *   1. 尝试锁定横屏（Screen Orientation API）—— 需全屏才生效
 *   2. 锁定失败则监听方向变化，竖屏时给 body 打 .toy-portrait 标记
 *   3. 竖屏下不旋转整个界面（那会破坏触摸坐标），而是压缩非核心区域，
 *      把球台尽量放大，并提示「横屏体验更佳」
 *
 * 注意：Toy 容器内 iframe 通常不允许 requestFullscreen，
 * 所以第 1 步大概率失败，实际走第 2、3 步。
 * ========================================================================== */
(function () {
  'use strict';

  var HINT_KEY = 'yigan.rotateHintShown.v1';
  var hintEl = null;

  /* 是否竖屏。
   *
   * 不能只信 matchMedia：手机「强制横屏」时系统把窗口转了，
   * 但 Toy 的 iframe 容器可能还是竖的（外层详情页没跟着转），
   * 这时 matchMedia 仍报 portrait，而页面实际可用宽度已经是横的了，
   * 结果就是「强制横屏后布局没变」。
   *
   * 所以以实际可视尺寸为准（和 game.js 的 h > w * 1.05 保持同一口径），
   * matchMedia 只作为拿不到尺寸时的兜底。
   */
  function isPortrait() {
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

  /* ---------- 1. 尝试锁定横屏 ---------- */

  function tryLockLandscape() {
    var so = screen.orientation;
    if (!so || typeof so.lock !== 'function') return Promise.resolve(false);
    // lock() 需要全屏上下文，非全屏会 reject
    return so.lock('landscape').then(function () { return true; })
      .catch(function () { return false; });
  }

  /* ---------- 2. 竖屏提示 ---------- */

  function buildHint() {
    if (hintEl) return hintEl;
    hintEl = document.createElement('div');
    hintEl.className = 'toy-rotate-hint';
    hintEl.innerHTML =
      '<div class="toy-rotate-card">' +
        '<div class="toy-rotate-icon">⟳</div>' +
        '<b>横屏体验更佳</b>' +
        '<small>球台在横屏下更大，瞄准和蓄力更精准。<br>当前竖屏也可正常游戏。</small>' +
        '<button type="button" class="toy-rotate-ok">继续竖屏游玩</button>' +
      '</div>';
    hintEl.querySelector('.toy-rotate-ok').addEventListener('click', function () {
      hintEl.classList.remove('show');
      try { sessionStorage.setItem(HINT_KEY, '1'); } catch (e) {}
    });
    document.body.appendChild(hintEl);
    return hintEl;
  }

  function showHintOnce() {
    var shown = false;
    try { shown = sessionStorage.getItem(HINT_KEY) === '1'; } catch (e) {}
    if (shown) return;
    var el = buildHint();
    // 延迟一点，避免和首屏动画抢
    setTimeout(function () { el.classList.add('show'); }, 900);
  }

  /* ---------- 3. 竖屏布局 ---------- */

  function applyOrientationClass() {
    var portrait = isPortrait();
    document.body.classList.toggle('toy-portrait', portrait);
    document.body.classList.toggle('toy-landscape', !portrait);
    document.body.classList.toggle('toy-touch', isTouch());
    /* 同时写到 <html> 上，供 CSS 用属性选择器判定方向 ——
     * 媒体查询在「强制横屏但容器仍是竖的」场景下不会更新，
     * 属性选择器跟着 JS 走，才和游戏布局口径一致。 */
    document.documentElement.setAttribute('data-toy-orient', portrait ? 'portrait' : 'landscape');

    // 竖屏时收紧顶部留白，把空间让给球台
    var root = document.documentElement;
    if (portrait) {
      root.style.setProperty('--toy-top-pad', '6px');
      root.style.setProperty('--toy-dock-w', '46px');
    } else {
      root.style.removeProperty('--toy-top-pad');
      root.style.removeProperty('--toy-dock-w');
    }

    // 触发一次 resize，让 game.js 重算 canvas
    window.dispatchEvent(new Event('resize'));
  }

  /* ---------- 启动 ---------- */

  function boot() {
    applyOrientationClass();

    // 方向变化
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
      // iOS 上尺寸更新有延迟
      setTimeout(onChange, 260);
    });
    /* resize 时重新判定方向。
     * 注意：applyOrientationClass 内部会再派发一次 resize 给 game.js，
     * 所以这里必须用「方向是否真的变了」做闸门，否则
     * resize → apply → dispatch resize → resize … 会自激，
     * 防抖互相抵消，表现为「转了屏但布局没变」。 */
    var lastOrient = isPortrait() ? 'portrait' : 'landscape';
    window.addEventListener('resize', function () {
      clearTimeout(boot._t);
      boot._t = setTimeout(function () {
        var now = isPortrait() ? 'portrait' : 'landscape';
        if (now === lastOrient) return;   // 方向没变，不重复布局
        lastOrient = now;
        applyOrientationClass();
      }, 120);
    });

    // 首次进入若是竖屏，尝试锁横屏；锁不上就提示
    if (isPortrait() && isTouch()) {
      tryLockLandscape().then(function (ok) {
        if (!ok) showHintOnce();
      });
    }

    // 用户点击页面时再试一次锁定（部分浏览器要求用户手势）
    document.addEventListener('click', function once() {
      document.removeEventListener('click', once);
      if (isPortrait()) tryLockLandscape();
    }, { once: true });
  }

  window.ToyOrient = {
    isPortrait: isPortrait,
    isTouch: isTouch,
    lock: tryLockLandscape,
    refresh: applyOrientationClass
  };

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else {
    boot();
  }
})();
