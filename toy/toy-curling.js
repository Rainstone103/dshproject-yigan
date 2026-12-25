/* ============================================================
   冰壶页面的 Toy 门控
   ============================================================
   与一杆清台共用同一套封锁规则：

     红色封条 = 该版本永远无法实现
       · 联机（PeerJS 需外网、蓝牙/WiFi 需 Android 原生接口）
       · 大模型对手（需「外部服务访问」权限，未获批）
       · $shell 开发者终端以外的原生能力

     橙色封条 = 赞助/三连可解锁
       · 回放（三连）
       · 沙箱（点赞）
       · 32/64 壶模式（收藏）

   冰壶页面是独立的 HTML，不加载 toy-ui.js，所以这里自带
   一套精简的封条实现，样式复用 toy-gate.css。
   ============================================================ */
(function () {
  'use strict';

  var SEAL_TEXT = '该版本不支持此功能';

  function $(sel) {
    return typeof sel === 'string' ? document.querySelector(sel) : sel;
  }

  /* 读取奖励状态；未加载时全部锁定 */
  function R() {
    return window.ToyRewards || {
      ready: true, inContainer: false, degraded: true,
      sandbox: false, extend: false, triple: false, power: false, faved: false,
      raw: { liked: false, coined: false, faved: false, followed: false },
    };
  }

  function toast(msg) {
    var el = $('#toast');
    if (!el) {
      el = document.createElement('div');
      el.id = 'toast';
      el.className = 'toast';
      document.body.appendChild(el);
    }
    el.textContent = msg;
    el.classList.add('show');
    clearTimeout(toast._t);
    toast._t = setTimeout(function () { el.classList.remove('show'); }, 2200);
  }

  /** 菜单项封条：灰掉 + 横贯封条 */
  function sealItem(sel, label, tip, tone) {
    var el = $(sel);
    if (!el || el.dataset.toySealed === '1') return;
    el.dataset.toySealed = '1';
    el.classList.add('toy-menu-sealed');
    if (tone === 'gold') el.classList.add('toy-tone-gold');
    el.setAttribute('data-seal', label || SEAL_TEXT);
    el.setAttribute('aria-disabled', 'true');
    el.addEventListener('click', function (e) {
      e.preventDefault();
      e.stopImmediatePropagation();
      toast(tip || SEAL_TEXT);
    }, true);
  }

  function unsealItem(sel) {
    var el = $(sel);
    if (!el || el.dataset.toySealed !== '1') return;
    el.dataset.toySealed = '0';
    el.classList.remove('toy-menu-sealed', 'toy-tone-gold');
    el.removeAttribute('data-seal');
    el.removeAttribute('aria-disabled');
  }

  /** 下拉选项禁用 */
  function disableOption(sel, values, suffix) {
    var el = $(sel);
    if (!el) return;
    Array.prototype.forEach.call(el.options, function (opt) {
      if (values.indexOf(opt.value) < 0) return;
      opt.disabled = true;
      if (suffix && opt.textContent.indexOf(suffix) < 0) opt.textContent += suffix;
    });
  }

  /* ------------------------------------------------------------
     一、联机：永久不支持（红色）
     ------------------------------------------------------------ */
  function gateNet() {
    sealItem('#cLobbyNet', '不支持联机',
      '该版本不支持联机', 'red');
    sealItem('#cNet', '不支持联机',
      '该版本不支持联机', 'red');
    /* 联机弹窗整块封住 */
    var modal = document.getElementById('cNetModal');
    if (modal) {
      var card = modal.querySelector('.modal');
      if (card && card.dataset.toySealed !== '1') {
        card.dataset.toySealed = '1';
        var layer = document.createElement('div');
        layer.className = 'toy-seal-overlay';
        layer.innerHTML =
          '<div class="toy-seal">' +
            '<div class="toy-seal-kicker">UNAVAILABLE</div>' +
            '<h3 class="toy-seal-title">' + SEAL_TEXT + '</h3>' +
            '<p class="toy-seal-desc">联机需要外网通道或原生接口，Toy 容器内不可用。</p>' +
          '</div>';
        card.appendChild(layer);
      }
    }
  }

  /* ------------------------------------------------------------
     二、大模型对手：永久不支持（红色）
     ------------------------------------------------------------ */
  function gateAi() {
    disableOption('#cMode', ['llm'], '（不支持）');
    disableOption('#cSeat0', ['llm'], '（不支持）');
    disableOption('#cSeat1', ['llm'], '（不支持）');
    /* 当前若已选中 llm，回落到本地算法 */
    ['#cMode', '#cSeat0', '#cSeat1'].forEach(function (sel) {
      var el = $(sel);
      if (el && el.value === 'llm') el.value = (sel === '#cMode' ? 'ai' : 'local');
    });
  }

  /* ------------------------------------------------------------
     三、$shell 开发者终端：三连解锁（橙色）
     ------------------------------------------------------------ */
  function gateShell() {
    var apply = function () {
      var unlocked = R().triple;
      if (unlocked) unsealItem('#cShellBtn');
      else sealItem('#cShellBtn', '三连解锁', '三连后解锁', 'gold');
    };
    apply();
    window.addEventListener('toyrewards', apply);
  }

  /* ------------------------------------------------------------
     四、回放：三连解锁（橙色）
     ------------------------------------------------------------ */
  function gateReplay() {
    var apply = function () {
      var unlocked = R().triple;
      ['#cReplay', '#cLobbyReplay'].forEach(function (sel) {
        if (unlocked) unsealItem(sel);
        else sealItem(sel, '三连解锁', '三连后解锁', 'gold');
      });
    };
    apply();
    window.addEventListener('toyrewards', apply);
  }

  /* ------------------------------------------------------------
     五、沙箱：点赞解锁（橙色）
     ------------------------------------------------------------ */
  function gateSandbox() {
    var apply = function () {
      var btn = $('#cSandbox');
      if (!btn) return;
      if (R().sandbox) {
        unsealItem('#cSandbox');
        btn.hidden = false;
      } else {
        btn.hidden = true;   // 未解锁时直接隐藏，与台球一致
      }
    };
    apply();
    window.addEventListener('toyrewards', apply);
  }

  /* ------------------------------------------------------------
     六、32/64 壶模式：收藏解锁（橙色，由 curling.js 处理选项禁用）
     ------------------------------------------------------------ */
  function gateBigModes() {
    var apply = function () {
      var sel = $('#cSubMode');
      if (!sel) return;
      /* 收藏状态读 power —— toy-bridge 里 power = raw.faved，
         没有独立的 faved 字段。 */
      var unlocked = !!R().power;
      Array.prototype.forEach.call(sel.options, function (opt) {
        if (['double32', 'single32', 'single64'].indexOf(opt.value) < 0) return;
        opt.disabled = !unlocked;
      });
      if (!unlocked && ['double32', 'single32', 'single64'].indexOf(sel.value) >= 0) {
        sel.value = 'double8';
      }
    };
    apply();
    window.addEventListener('toyrewards', apply);
  }

  /* ------------------------------------------------------------
     启动
     ------------------------------------------------------------ */
    function bindShellSafety() {
    var cmd = document.getElementById('cShellCmd');
    var runBtn = document.getElementById('cShellRun');
    if (!cmd || cmd.dataset.toySafetyBound === '1') return;
    cmd.dataset.toySafetyBound = '1';
    var verify = function (text, done) {
      if (!window.ToySafety || typeof window.ToySafety.checkText !== 'function') {
        toast('内容安全校验不可用，请稍后再试');
        return;
      }
      window.ToySafety.checkText(text, 'command').then(function (r) {
        if (!r.ok) { toast(r.reason || '内容未通过安全校验，请修改后重试'); return; }
        done();
      });
    };
    if (runBtn) {
      runBtn.addEventListener('click', function (e) {
        if (runBtn.dataset.toySafetyPass === '1') { runBtn.dataset.toySafetyPass = ''; return; }
        var v = cmd.value;
        if (!v || !v.trim()) return;
        e.preventDefault();
        e.stopImmediatePropagation();
        verify(v, function () {
          runBtn.dataset.toySafetyPass = '1';
          runBtn.click();
        });
      }, true);
    }
    cmd.addEventListener('keydown', function (e) {
      if (e.key !== 'Enter') return;
      if (cmd.dataset.toySafetyPass === '1') { cmd.dataset.toySafetyPass = ''; return; }
      var v = cmd.value;
      if (!v || !v.trim()) return;
      e.preventDefault();
      e.stopImmediatePropagation();
      verify(v, function () {
        cmd.dataset.toySafetyPass = '1';
        cmd.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true, cancelable: true }));
      });
    }, true);
  }

function boot() {
    gateNet();
    gateAi();
    gateShell();
    bindShellSafety();
    gateReplay();
    gateSandbox();
    gateBigModes();
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else {
    boot();
  }

  /* 奖励状态可能晚于 DOM 就绪，再补一次 */
  window.addEventListener('toyrewards', function () {
    gateNet();
    gateAi();
  });

  window.ToyCurling = {
    R: R, toast: toast, sealItem: sealItem, unsealItem: unsealItem,
    gateNet: gateNet, gateAi: gateAi, gateShell: gateShell,
    gateReplay: gateReplay, gateSandbox: gateSandbox, gateBigModes: gateBigModes,
  };
})();
