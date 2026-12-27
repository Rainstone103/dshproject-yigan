/* ==========================================================================
 * toy-container.js — 容器适配（新版详情页 / 沉浸模式 / 安全区）
 *
 * 背景：2026-12-16 平台更新，新上传或更新的 Toy 会走新版详情页。
 * 详情页会在顶部盖一层内容（标题、作者、操作按钮），底部也可能有
 * 互动条。如果页面把自己的顶栏贴着视口边缘放，就会被遮住。
 *
 * SDK 提供 getContainerState() 和 onContainerChange() 给出真实安全区：
 *
 *   {
 *     deviceType: 'ios' | 'android' | 'pc' | 'unknown',
 *     orientation: 'portrait' | 'landscape',
 *     immersive: boolean,
 *     viewport: { width, height },
 *     safeArea: { top, right, bottom, left },
 *     changedFields: [...]
 *   }
 *
 * 本文件把 safeArea 写进 CSS 变量 --toy-safe-top / -bottom / -left / -right，
 * 页面样式用 var() 取用，这样详情页高度变化时布局会自动跟随。
 *
 * 注意：getContainerState 在纯网页环境会抛 unsupported，
 * 所以整段逻辑都要能安静降级，不能影响游戏本身。
 * ========================================================================== */
(function (global) {
  'use strict';

  var root = document.documentElement;
  var lastKey = '';
  var lastLayoutKey = '';
  var unsub = null;
  var pollTimer = 0;
  var lastViewport = { width: 0, height: 0 };
  var lastMetaWidth = 0;

  /* 把 safeArea 写进 CSS 变量。
   * 值同时以 px 形式给出，方便 calc() 直接参与运算。 */
  function applySafeArea(sa) {
    if (!sa) return;
    var t = Math.max(0, Number(sa.top) || 0);
    var r = Math.max(0, Number(sa.right) || 0);
    var b = Math.max(0, Number(sa.bottom) || 0);
    var l = Math.max(0, Number(sa.left) || 0);

    var key = t + ',' + r + ',' + b + ',' + l;
    if (key === lastKey) return;      // 没变就不动 DOM
    lastKey = key;

    root.style.setProperty('--toy-safe-top', t + 'px');
    root.style.setProperty('--toy-safe-right', r + 'px');
    root.style.setProperty('--toy-safe-bottom', b + 'px');
    root.style.setProperty('--toy-safe-left', l + 'px');

    // 标记：详情页占了顶部时，顶栏要额外下移
    if (t > 0) root.setAttribute('data-toy-inset-top', '1');
    else root.removeAttribute('data-toy-inset-top');

    if (b > 0) root.setAttribute('data-toy-inset-bottom', '1');
    else root.removeAttribute('data-toy-inset-bottom');
  }

  /* 容器给出的可用视口（CSS px）。它比 window.innerWidth/innerHeight 更可信：
   * 平台 setContainerMode 旋转/全屏时，WebView 的布局视口可能晚一拍才更新，
   * 甚至停在旧方向；直接按容器视口同步 <meta viewport> 与 CSS 变量。 */
  function applyViewport(vp, orientation) {
    if (!vp) return false;
    var w = Math.round(Number(vp.width) || 0);
    var h = Math.round(Number(vp.height) || 0);
    if (!(w > 0 && h > 0)) return false;
    lastViewport = { width: w, height: h };
    root.style.setProperty('--toy-vw', w + 'px');
    root.style.setProperty('--toy-vh', h + 'px');
    /* 只有和当前窗口尺寸明显不符时才改写 meta —— 正常方向下 width=device-width 就够。
       旋转后布局视口卡在旧尺寸时，改写 width 会把布局视口拉到容器实际宽度，
       避免整页被 WebView 放大、按钮被挤出屏幕。 */
    var iw = window.innerWidth || 0;
    var ih = window.innerHeight || 0;
    var orientMismatch = (orientation === 'landscape' && ih > iw * 1.05) || (orientation === 'portrait' && iw > ih * 1.05);
    if (Math.abs(iw - w) > 2 || orientMismatch) {
      var meta = document.querySelector('meta[name="viewport"]');
      if (meta && lastMetaWidth !== w) {
        lastMetaWidth = w;
        meta.setAttribute('content', 'width=' + w + ',initial-scale=1,maximum-scale=1,user-scalable=no,viewport-fit=cover');
      }
    }
    return true;
  }

  /* 读一次容器状态。失败就静默返回 null。 */
  function readState() {
    var t = global.toy;
    if (!t || typeof t.getContainerState !== 'function') return Promise.resolve(null);
    return Promise.resolve(t.getContainerState()).then(function (st) {
      if (!st) return null;
      applySafeArea(st.safeArea);
      // 沉浸模式：横屏游戏可以让出更多空间
      if (st.immersive) root.setAttribute('data-toy-immersive', '1');
      else root.removeAttribute('data-toy-immersive');
      /* 方向优先采信容器 viewport（平台旋转/全屏后的真实可用尺寸），
         其次才用窗口尺寸，最后才用 SDK 的 orientation 字段。 */
      var vp = st.viewport || {};
      var vpW = Number(vp.width) || 0;
      var vpH = Number(vp.height) || 0;
      var haveVp = vpW > 0 && vpH > 0;
      var w = haveVp ? vpW : (window.innerWidth || root.clientWidth || 0);
      var h = haveVp ? vpH : (window.innerHeight || root.clientHeight || 0);
      var realPortrait = haveVp ? (vpH > vpW * 1.05)
        : ((w > 0 && h > 0) ? (h > w * 1.05) : (st.orientation === 'portrait'));
      if (haveVp) applyViewport(vp, realPortrait ? 'portrait' : 'landscape');
      root.setAttribute('data-toy-orient', realPortrait ? 'portrait' : 'landscape');
      root.classList.toggle('toy-short', h > 0 && h <= 520);
      /* 容器尺寸/安全区/沉浸/方向变化后，WebView 的实际尺寸可能晚一点才稳定。
         多推几次 resize，让 game.js 重新计算 canvas 的缩放与留白。 */
      var sa = st.safeArea || {};
      var layoutKey = [w, h, vp.width || 0, vp.height || 0, realPortrait ? 1 : 0, st.immersive ? 1 : 0, sa.top || 0, sa.bottom || 0, sa.left || 0, sa.right || 0].join(',');
      if (layoutKey !== lastLayoutKey) {
        lastLayoutKey = layoutKey;
        /* 容器已报告新尺寸/方向：立刻同步 body 方向标记与 canvas，不等下一次 resize 定时器。 */
        if (window.ToyOrient && typeof window.ToyOrient.refresh === 'function') {
          try { window.ToyOrient.refresh(); } catch (e) {}
        }
        [0, 80, 350, 900, 1500].forEach(function (d) {
          setTimeout(function () {
            try { window.dispatchEvent(new Event('resize')); } catch (e) {}
          }, d);
        });
      }
      return st;
    }).catch(function () { return null; });
  }

  /* 订阅容器变化。没有 SDK 时用轮询兜底（详情页展开/收起会变高度）。 */
  function subscribe() {
    var t = global.toy;
    if (t && typeof t.onContainerChange === 'function') {
      try {
        unsub = t.onContainerChange(function () { readState(); });
        if (typeof unsub === 'function') return;
      } catch (e) { /* 落到轮询 */ }
    }
    // 兜底：3 秒查一次，页面隐藏时跳过
    pollTimer = setInterval(function () {
      if (document.hidden) return;
      readState();
    }, 3000);
  }

  function applyWindowShort() {
    var h = window.innerHeight || root.clientHeight || 0;
    root.classList.toggle('toy-short', h > 0 && h <= 520);
  }

  function boot() {
    applyWindowShort();
    readState();
    subscribe();

    // 视口尺寸变化（旋转屏幕 / 详情页展开）也重读一次
    try {
      window.addEventListener('resize', function () {
        applyWindowShort();
        clearTimeout(boot._t);
        boot._t = setTimeout(readState, 250);
      });
      window.addEventListener('orientationchange', function () {
        setTimeout(readState, 350);
      });
    } catch (e) {}

    // 页面从后台回来时刷新一次，避免尺寸过期
    try {
      document.addEventListener('visibilitychange', function () {
        if (!document.hidden) readState();
      });
    } catch (e) {}
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else {
    boot();
  }

  global.ToyContainer = {
    refresh: readState,
    viewport: function () { return lastViewport; },
    applySafeArea: applySafeArea,
    stop: function () {
      if (pollTimer) { clearInterval(pollTimer); pollTimer = 0; }
      if (typeof unsub === 'function') { try { unsub(); } catch (e) {} }
      unsub = null;
    }
  };
})(window);
