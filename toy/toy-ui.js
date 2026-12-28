/* ==========================================================================
 * toy-ui.js — Toy 版界面改造
 *
 * 核心原则：不可用的功能不删除，而是**保留入口 + 红色封条**，
 * 让玩家清楚看到「这里原本有什么」「为什么现在不能用」。
 *
 * 封锁层级：
 *   1. 菜单项   → 整项灰掉 + 横贯红封条（.toy-menu-sealed）
 *   2. 弹窗/面板 → 整块去饱和 + 中央红封条（.toy-seal-overlay）
 *   3. 设置行   → 整行灰掉 + 右侧小封条（.toy-field-locked）
 *   4. 选项     → 置灰不可选 + 后缀标注
 * ========================================================================== */
(function () {
  'use strict';

  var SEAL_TEXT = '该版本不支持此功能';

  function $(sel, root) { return (root || document).querySelector(sel); }
  function $$(sel, root) { return Array.from((root || document).querySelectorAll(sel)); }

  /** 多语言取词：封条、提示、按钮文案统一走这里 */
  function T(s) {
    return (window.ToyI18n && window.ToyI18n.T) ? window.ToyI18n.T(s) : s;
  }

  /* ============================================================
     一、封锁原语
     ============================================================ */

  /** 面板级封条：整块去饱和 + 中央封条
   *  @param {string} tone 'red' = 该版本不支持；'gold' = 需三连解锁
   */
  function seal(host, reason, tone) {
    if (!host || host.dataset.toySealed === '1') return;
    host.dataset.toySealed = '1';
    if (getComputedStyle(host).position === 'static') host.style.position = 'relative';
    var gold = tone === 'gold';
    var layer = document.createElement('div');
    layer.className = 'toy-seal-overlay' + (gold ? ' toy-tone-gold' : '');
    layer.innerHTML =
      '<div class="toy-seal' + (gold ? ' toy-tone-gold' : '') + '">' +
        '<div class="toy-seal-kicker">' + (gold ? 'SPONSOR UNLOCK' : 'UNAVAILABLE') + '</div>' +
        '<h3 class="toy-seal-title">' + T(gold ? '三连后解锁' : SEAL_TEXT) + '</h3>' +
        '<p class="toy-seal-desc">' + (reason || '') + '</p>' +
      '</div>';
    host.appendChild(layer);
  }

  /** 控件置灰 + 角标 */
  function disableControls(targets, flagText, tip) {
    targets.forEach(function (t) {
      var el = typeof t === 'string' ? $(t) : t;
      if (!el || el.dataset.toyDisabled === '1') return;
      el.dataset.toyDisabled = '1';
      el.classList.add('toy-disabled');
      el.setAttribute('aria-disabled', 'true');
      if (flagText) {
        var flag = document.createElement('span');
        flag.className = 'toy-disabled-flag';
        flag.textContent = flagText;
        el.appendChild(flag);
      }
      el.addEventListener('click', function (e) {
        e.preventDefault();
        e.stopImmediatePropagation();
        toast(tip || SEAL_TEXT);
      }, true);
    });
  }

  /** 菜单项整项封锁：灰掉 + 横贯封条
   *  @param {string} tone 'red' = 该版本不支持；'gold' = 需三连解锁
   */
  function sealMenuItem(sel, sealLabel, tip, tone) {
    var el = typeof sel === 'string' ? $(sel) : sel;
    if (!el || el.dataset.toyMenuSealed === '1') return;
    el.dataset.toyMenuSealed = '1';
    el.classList.add('toy-menu-sealed');
    if (tone === 'gold') el.classList.add('toy-tone-gold');
    else el.classList.add('toy-tone-red');
    el.setAttribute('data-seal', sealLabel || SEAL_TEXT);
    el.setAttribute('aria-disabled', 'true');
    // 监听器只挂一次，靠 dataset.toyMenuSealed 实时判断，
    // 这样 unsealMenuItem 之后同一监听器会自动放行。
    if (el.dataset.toySealGuard !== '1') {
      el.dataset.toySealGuard = '1';
      el.addEventListener('click', function (e) {
        if (el.dataset.toyMenuSealed !== '1') return;
        e.preventDefault();
        e.stopImmediatePropagation();
        toast(el.title || tip || SEAL_TEXT);
      }, true);
    }
    if (tip) el.title = tip;
  }

  /** 解除菜单封条（用于点赞/三连后动态解锁） */
  function unsealMenuItem(sel) {
    var el = typeof sel === 'string' ? $(sel) : sel;
    if (!el) return;
    delete el.dataset.toyMenuSealed;
    el.classList.remove('toy-menu-sealed', 'toy-tone-gold', 'toy-tone-red');
    el.removeAttribute('data-seal');
    el.removeAttribute('aria-disabled');
    el.removeAttribute('title');
  }

  /** 设置行整行封锁：灰掉 + 右侧小封条
   *  @param {string} tone 'red' = 该版本不支持；'gold' = 需三连解锁
   */
  function sealField(el, sealLabel, tone) {
    var node = typeof el === 'string' ? $(el) : el;
    if (!node || node.dataset.toyFieldLocked === '1') return;
    node.dataset.toyFieldLocked = '1';
    node.classList.add('toy-field-locked');
    if (tone === 'gold') node.classList.add('toy-tone-gold');
    node.setAttribute('data-seal', sealLabel || SEAL_TEXT);
  }

  /** 下拉选项逐个置灰 */
  function disableOptions(selectEl, values, suffix) {
    var sel = typeof selectEl === 'string' ? $(selectEl) : selectEl;
    if (!sel) return;
    values.forEach(function (v) {
      var opt = sel.querySelector('option[value="' + v + '"]');
      if (!opt || opt.dataset.toyLocked === '1') return;
      opt.dataset.toyLocked = '1';
      opt.disabled = true;
      opt.textContent = opt.textContent.replace(/（.*?）$/, '') + (suffix || T('（不支持）'));
      opt.style.color = 'rgba(224,106,98,.62)';
    });
  }

  /* ============================================================
     二、toast
     ============================================================ */

  var toastTimer = null;
  function toast(msg) {
    var el = document.getElementById('toyToast');
    if (!el) {
      el = document.createElement('div');
      el.id = 'toyToast';
      el.style.cssText =
        'position:fixed;left:50%;bottom:96px;transform:translateX(-50%);z-index:9999;' +
        'max-width:min(440px,calc(100vw - 32px));padding:11px 18px;border-radius:8px;' +
        'font-size:12.5px;line-height:1.65;text-align:center;color:#fff;' +
        'background:rgba(209,58,68,.97);box-shadow:0 10px 30px rgba(0,0,0,.55);' +
        'opacity:0;transition:opacity .2s;pointer-events:none;';
      document.body.appendChild(el);
    }
    el.textContent = msg;
    el.style.opacity = '1';
    clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { el.style.opacity = '0'; }, 2600);
  }

  /* ============================================================
     三、联机封锁
     ============================================================ */

  var LAN_TIP = '该版本不支持联机：Toy 容器内无法建立局域网 / 蓝牙 / ADB 连接';
  var LAN_REASON =
    '联机需要自建信令服务器或局域网直连。Toy 页面运行在 B 站容器内，' +
    '无法开启本地 HTTP 服务，也无法使用蓝牙 / ADB 通道，因此本版本移除了联机能力。';

  function gateMultiplayer() {
    /* 「多人联机」入口本身要保留可点——里面还有「B站联机（民间）」。
     * 旧版本这里是封死的，现在改成：入口可进，弹窗里逐项封。 */

    /* 联机弹窗：只封旧的四个通道，保留「B站联机（民间）」。
     * 跨端 / 局域网 / 蓝牙 / ADB 都需要宿主 App 的原生能力
     * （PeerJS 信令、本地 HTTP 服务、蓝牙 RFCOMM、ADB 通道），
     * 网页容器里一律不可用，所以拉红条。 */
    var LEGACY_PROTO = ['cross', 'lan', 'bt', 'adb'];
    LEGACY_PROTO.forEach(function (proto) {
      var btn = document.querySelector('[data-proto="' + proto + '"]');
      if (btn) sealMenuItem(btn, T('本版本不支持'), T(LAN_TIP));
    });

    // 旧的三个子面板整体封掉（新的 xmetaModal 不在其中）
    ['btModal', 'adbModal', 'lanModal'].forEach(function (id) {
      var el = document.getElementById(id);
      if (!el) return;
      var card = el.querySelector('.modal');
      if (card) seal(card, LAN_REASON);
    });

    // 对手下拉里的联机选项
    disableOptions('#setOpponent', ['lan'], T('（不支持）'));
  }

  /* ============================================================
     三·五、打弹子：整页封红色「即将推出」
     ============================================================
     打弹子页面已经并入本 Toy，但本版本不开放任何模式。
     入口按钮整项封红，即使绕过按钮也进不去（game.js 里兜底拦截）。 */
  /* ------------------------------------------------------------
     打弹子：点赞专属
     ------------------------------------------------------------
     未点赞 → 橙封「点赞解锁」，点击提示需要点赞
     已点赞 → 解封，可正常进入

     注意：这里只做选择页入口的封条，实际的对局门禁在
     toy-marbles.js 里（打弹子是独立页面，不加载 toy-ui.js）。
     ------------------------------------------------------------ */
  function gateMarbles() {
    var btn = $('#pickMarbles');
    if (!btn) return;
    var liked = !!(window.ToyRewards && window.ToyRewards.sandbox);
    if (liked) {
      unsealMenuItem(btn);
    } else {
      sealMenuItem(
        btn,
        T('点赞解锁'),
        T('点赞后解锁'),
        'gold'
      );
    }
  }

  /* ============================================================
     四、大模型封锁
     ============================================================ */

  var AI_REASON =
    '大模型对手需要调用外部 AI 服务。本版本未开通「外部服务访问」能力，' +
    '且浏览器直连第三方接口受跨域策略限制，因此该功能暂不可用。' +
    '当前可使用「本地 AI」对手或「双人同机」。';

  function gateAi() {
    // 设置页「大模型」标签：整项灰掉，用橙色角标（保留文字可读，不压住标题）
    var apiTab = $('[data-tab="api"]');
    if (apiTab && apiTab.dataset.toyDisabled !== '1') {
      apiTab.dataset.toyDisabled = '1';
      apiTab.classList.add('toy-tab-locked');
      apiTab.setAttribute('aria-disabled', 'true');
      apiTab.setAttribute('data-seal', T('不支持'));
      apiTab.addEventListener('click', function (e) {
        e.preventDefault();
        e.stopImmediatePropagation();
        toast(T('该版本不支持大模型：外部服务访问能力未开通'));
      }, true);
    }

    // 大模型内容面板：整块盖封条
    var pane = $('[data-pane="api"]');
    if (pane) seal(pane, AI_REASON);

    // 对手下拉：大模型 API / C++ 三模型
    disableOptions('#setOpponent', ['api', 'bots'], T('（不支持）'));

    // 自定义 C++ 整行封锁：左边按钮和右边状态格都打封条
    var cppBtn = $('#customAlgoPick');
    if (cppBtn) {
      var btnField = cppBtn.closest('.field');
      if (btnField) sealField(btnField, T('不支持'));
    }
    var cppStatus = $('#customAlgoStatus');
    if (cppStatus) {
      var statusField = cppStatus.closest('.field');
      if (statusField) sealField(statusField, T('不支持'));
    }
  }

  /* ============================================================
     五、开发者终端（三连解锁）
     ============================================================ */

  function gateTerminal() {
    var apply = function () {
      var unlocked = window.ToyRewards && window.ToyRewards.triple;
      ['#menuTerm', '#devOpenTerm'].forEach(function (sel) {
        var el = $(sel);
        if (!el) return;
        if (unlocked) {
          if (el.dataset.toyMenuSealed === '1') {
            el.classList.remove('toy-menu-sealed', 'toy-tone-gold');
            el.removeAttribute('data-seal');
            el.dataset.toyMenuSealed = '0';
          }
          // 三连后解除隐藏（原版要连续点版本号 7 次才显示）
          el.hidden = false;
        } else if (el.dataset.toyMenuSealed !== '1') {
          // 橙色：赞助解锁，不是「不支持」
          sealMenuItem(el, T('三连解锁'), T('三连后解锁'), 'gold');
        }
      });
    };
    apply();
    window.addEventListener('toyrewards', apply);

    // game.js 是 IIFE，devEnabled 拿不到。这里拦截点击，
    // 三连已解锁时直接把终端拉起来，绕过开发者模式开关。
    ['#menuTerm', '#devOpenTerm'].forEach(function (sel) {
      var el = $(sel);
      if (!el || el.dataset.toyTermBound === '1') return;
      el.dataset.toyTermBound = '1';
      el.addEventListener('click', function (e) {
        if (!(window.ToyRewards && window.ToyRewards.triple)) return;  // 未解锁交给封条处理
        e.preventDefault();
        e.stopImmediatePropagation();
        openTerminalForced();
      }, true);
    });
  }

  /**
   * 三连解锁后直接打开 $shell。
   * 原版 openTerminal 会检查 devEnabled()，这里复刻它的初始化流程但跳过该检查。
   */
  function openTerminalForced() {
    var modal = document.getElementById('terminalModal');
    if (!modal) { toast(T('终端组件缺失')); return; }

    // 若 game.js 已把 openTerminal 暴露出来就直接用，否则手动开弹窗
    if (typeof window.__toyOpenTerminal === 'function') {
      window.__toyOpenTerminal();
      return;
    }

    modal.classList.add('show');
    var input = document.getElementById('termInput');
    if (input) {
      setTimeout(function () { input.focus(); }, 80);
      if (!input.value) input.placeholder = T('输入 help 查看命令');
    }
    // 补一条横幅，说明这是三连解锁的终端
    var out = document.getElementById('termOutput');
    if (out && !out.dataset.toyBanner) {
      out.dataset.toyBanner = '1';
      var line = document.createElement('div');
      line.style.cssText = 'color:#54d6a2;margin-bottom:6px';
      line.textContent = '# ' + T('三连解锁：$shell 已启用');
      out.appendChild(line);
    }
  }

  /* ============================================================
     六、回放与导出
     ============================================================ */

  var REPLAY_TIP = '三连后解锁';

  /**
   * 回放：三连解锁（橙色封条）
   * 导出：该版本永久不支持（红色封条）
   *
   * 回放数据存在 localStorage，Toy 容器内可用但会随会话清理；
   * 导出依赖文件下载，Toy 容器没有文件系统权限，永久不可用。
   */
  function gateReplay() {
    var applyReplay = function () {
      var unlocked = window.ToyRewards && window.ToyRewards.triple;

      // 主页「回放」按钮
      var wBtn = $('#welcomeReplay');
      if (wBtn) {
        if (unlocked) {
          if (wBtn.dataset.toyMenuSealed === '1') {
            wBtn.classList.remove('toy-menu-sealed', 'toy-tone-gold');
            wBtn.removeAttribute('data-seal');
            wBtn.dataset.toyMenuSealed = '0';
          }
        } else if (wBtn.dataset.toyMenuSealed !== '1') {
          sealMenuItem(wBtn, T('三连解锁'), T(REPLAY_TIP), 'gold');
        }
      }

      // 菜单里的「回放」：原版无记录时会 hidden，这里让它始终可见
      var mBtn = $('#menuReplay');
      if (mBtn) {
        mBtn.hidden = false;   // 始终显示，让玩家知道有这个功能
        if (unlocked) {
          if (mBtn.dataset.toyMenuSealed === '1') {
            mBtn.classList.remove('toy-menu-sealed', 'toy-tone-gold');
            mBtn.removeAttribute('data-seal');
            mBtn.dataset.toyMenuSealed = '0';
          }
        } else if (mBtn.dataset.toyMenuSealed !== '1') {
          sealMenuItem(mBtn, T('三连解锁'), T(REPLAY_TIP), 'gold');
        }
      }

      /* 过关页的「回放」按钮。
       *
       * 之前漏了这个入口 —— 主页和菜单都封了，但打完一局后
       * 过关弹窗里的「回放」还是能直接点，未三连也能看回放。
       * 三个入口必须一致。 */
      var oBtn = $('#overReplay');
      if (oBtn) {
        if (unlocked) {
          if (oBtn.dataset.toyMenuSealed === '1') {
            oBtn.classList.remove('toy-menu-sealed', 'toy-tone-gold');
            oBtn.removeAttribute('data-seal');
            oBtn.dataset.toyMenuSealed = '0';
          }
        } else if (oBtn.dataset.toyMenuSealed !== '1') {
          sealMenuItem(oBtn, T('三连解锁'), T(REPLAY_TIP), 'gold');
        }
      }
    };
    applyReplay();
    window.addEventListener('toyrewards', applyReplay);

    // game.js 是 IIFE，updateReplayUI 不在 window 上，无法直接覆盖。
    // 用 MutationObserver 盯住 hidden 属性，无记录时也保持可见。
    var mBtn0 = $('#menuReplay');
    if (mBtn0 && typeof MutationObserver === 'function') {
      var obs = new MutationObserver(function () {
        if (mBtn0.hidden) mBtn0.hidden = false;
      });
      obs.observe(mBtn0, { attributes: true, attributeFilter: ['hidden'] });
    }

    // 导出：永久红色封条
    // 回放面板里的「导出 JSON」按钮
    var expBtn = $('#replayExport');
    if (expBtn) {
      expBtn.classList.add('toy-field-locked');
      expBtn.setAttribute('data-seal', T('不支持导出'));
      expBtn.setAttribute('aria-disabled', 'true');
      expBtn.style.pointerEvents = 'auto';   // 保留点击，好弹提示
      expBtn.addEventListener('click', function (e) {
        e.preventDefault();
        e.stopImmediatePropagation();
        toast(T('该版本不支持导出：Toy 容器内没有文件系统权限'));
      }, true);
    }

    // 导出弹窗整块封住（万一从别处打开）
    var expModal = $('#exportModal .modal');
    if (expModal) {
      seal(expModal, T('导出需要把文件写到本地磁盘。Toy 页面运行在 B 站容器内，没有文件系统权限，无法保存 JSON 文件。'));
    }
  }

  /* ============================================================
     七、规则页封锁
     ============================================================ */

  function gateRules() {
    // 联机：该版本永久不支持 → 红色（标题与正文包在同一个封锁块里，只出一条封条）
    var lan = $('#toyRuleLan');
    if (lan) {
      lan.classList.add('toy-rule-locked');
      lan.setAttribute('data-seal', T('该版本不支持'));
    }

    // 辅助线说明：点赞解锁 → 橙色
    var aim = $('#toyRuleAim');
    if (aim) {
      aim.classList.add('toy-rule-locked', 'toy-tone-gold');
      aim.setAttribute('data-seal', T('点赞解锁'));

      // 点赞后解除封锁
      var applyAim = function () {
        var unlocked = window.ToyRewards && window.ToyRewards.sandbox;
        if (unlocked) {
          aim.classList.remove('toy-rule-locked', 'toy-tone-gold');
          aim.removeAttribute('data-seal');
        } else {
          aim.classList.add('toy-rule-locked', 'toy-tone-gold');
          aim.setAttribute('data-seal', T('点赞解锁'));
        }
      };
      applyAim();
      window.addEventListener('toyrewards', applyAim);
    }
  }

  /* ============================================================
     八、单机沙箱设置封锁（点赞解锁，橙色）
     ============================================================ */

  function gateSandboxSetting() {
    var sel = $('#setSandboxEnabled');
    var quotaInput = $('input[value="每回合 5 / 每杆 3"]');

    var apply = function () {
      var unlocked = window.ToyRewards && window.ToyRewards.sandbox;

      var field = sel ? sel.closest('.field') : null;
      if (field) {
        if (unlocked) {
          field.classList.remove('toy-field-locked', 'toy-tone-gold');
          field.removeAttribute('data-seal');
          field.dataset.toyFieldLocked = '0';
          if (sel) sel.disabled = false;
        } else {
          if (sel) sel.disabled = true;
          sealField(field, T('点赞解锁'), 'gold');
        }
      }

      var qField = quotaInput ? quotaInput.closest('.field') : null;
      if (qField) {
        if (unlocked) {
          qField.classList.remove('toy-field-locked', 'toy-tone-gold');
          qField.removeAttribute('data-seal');
          qField.dataset.toyFieldLocked = '0';
        } else {
          sealField(qField, T('点赞解锁'), 'gold');
        }
      }
    };
    apply();
    window.addEventListener('toyrewards', apply);
  }

  /* ============================================================
     七、内容安全校验
     ============================================================ */

  function bindSafetyChecks() {
    if (!window.ToySafety) return;
    var S = window.ToySafety;

    S.bindInput('#setAiName', 'nickname', 'nickname');
    S.bindInput('#setBase', 'baseUrl', 'url');
    S.bindInput('#setModel', 'text', 'text');
    S.bindInput('#lanJoinName', 'nickname', 'nickname');
    S.bindInput('#lanJoinAddr', 'text', 'room');
  S.bindInput('#xmCodeInput', 'text', 'code');
    S.bindInput('#setKey', 'apiKey', 'apikey');
    S.bindInput('#passwordInput', 'password', 'password');

    var term = $('#termInput');
    if (term && term.dataset.toySafetyBound !== '1') {
      term.dataset.toySafetyBound = '1';
      term.addEventListener('keydown', function (e) {
        if (e.key !== 'Enter') return;
        if (term.dataset.toySafetyPass === '1') { term.dataset.toySafetyPass = ''; return; }
        var v = term.value;
        if (!v || !v.trim()) return;
        e.preventDefault();
        e.stopImmediatePropagation();
        S.checkText(v, 'command').then(function (r) {
          if (!r.ok) { toast(r.reason); term.value = ''; return; }
          term.dataset.toySafetyPass = '1';
          term.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true, cancelable: true }));
        });
      }, true);
    }

    // 「执行」按钮也是提交入口，必须同样过安全校验
    var termRun = $('#termRun');
    if (term && termRun && termRun.dataset.toySafetyBound !== '1') {
      termRun.dataset.toySafetyBound = '1';
      termRun.addEventListener('click', function (e) {
        if (termRun.dataset.toySafetyPass === '1') { termRun.dataset.toySafetyPass = ''; return; }
        var v = term.value;
        if (!v || !v.trim()) return;
        e.preventDefault();
        e.stopImmediatePropagation();
        S.checkText(v, 'command').then(function (r) {
          if (!r.ok) { toast(r.reason); term.value = ''; return; }
          termRun.dataset.toySafetyPass = '1';
          termRun.click();
        });
      }, true);
    }
  }

  /* ============================================================
     八、奖励面板
     ============================================================ */

  var REWARD_ITEMS = [
    { key: 'sandbox', icon: '赞', name: '玩家沙箱', desc: '点赞解锁：玩家沙箱与标准辅助线' },
    { key: 'extend',  icon: '币', name: 'C++ 模型权限', desc: '投币解锁：GPT6.3 / GPT6.2 / Qwen4 Max 的 C++ 选用权限' },
    { key: 'triple',  icon: '三', name: '对标辅助线 + $shell', desc: '三连解锁：对标辅助线、最优解引导线、回放与终端' },
    { key: 'power',   icon: '藏', name: '挥杆力度 ×1.5', desc: '收藏解锁：力度上限从 100% 提升到 150%' }
  ];

  /**
   * 奖励面板底部提示语。
   *
   * 现在的策略是「读不到就放开」，所以正常情况不会出现「全部锁定」。
   * 只有确实绑了视频、且确实没三连时，才提示去点赞。
   */
  function noteFor(r) {
    if (r.error === 'debug-unlock') return T('调试解锁已生效');

    // 全功能开放：说明原因，避免玩家以为漏领了什么
    if (r.newbie) {
var mins = Math.ceil((window.ToyNewbie && window.ToyNewbie.remainingMs() || 0) / 60000);
return T('新手体验：约 ' + mins + ' 分钟内畅玩全部功能（内置模型除外）');
}
if (r.openAll) {
      var kind = r.account && r.account.kind;
      if (kind === 'preview') return T('预览页：全部功能已开放，便于自测');
      if (kind === 'local') return T('本地运行：全部功能已开放');
      return T('本版本全部功能已开放，无需三连');
    }

    return T('已点赞 / 投币 / 收藏 / 关注的项目会自动点亮');
  }

  /**
   * 渲染奖励面板。
   * 注意：不自动弹出 —— 只在玩家主动点「礼包」时打开，
   * 开屏不引导赞助。
   */
  function renderRewardPanel() {
    var old = document.getElementById('toyRewardPanel');
    if (old) old.remove();

    var r = window.ToyRewards || {};
    var panel = document.createElement('div');
    panel.className = 'toy-reward-panel';
    panel.id = 'toyRewardPanel';

    var head = document.createElement('div');
    head.className = 'toy-reward-head';
    // 副标题按账号环境区分：正式版未绑视频时不要假装有绑定对象
    var sub;
    if (r.openAll) {
      sub = T('本版本全部功能已开放');
    } else if (r.inContainer) {
      sub = T('对当前绑定视频');
    } else {
      sub = T('本地调试模式');
    }
    head.innerHTML =
      '<b>' + T('三连礼包') + '</b>' +
      '<span class="toy-reward-sub">' + sub + '</span>' +
      '<button class="toy-reward-close" aria-label="' + T('关闭') + '">✕</button>';
    panel.appendChild(head);

    var grid = document.createElement('div');
    grid.className = 'toy-reward-grid';
    REWARD_ITEMS.forEach(function (item) {
      var on = !!r[item.key];
      var cell = document.createElement('div');
      cell.className = 'toy-reward-item' + (on ? ' on' : '');
      cell.innerHTML =
        '<span class="tri">' + (on ? '✓' : item.icon) + '</span>' +
        '<div class="body"><b>' + T(item.name) + '</b><small>' + T(item.desc) + '</small></div>';
      grid.appendChild(cell);
    });
    panel.appendChild(grid);

    var foot = document.createElement('div');
    foot.className = 'toy-reward-foot';
    var note = document.createElement('span');
    note.className = 'toy-reward-note';
    note.textContent = noteFor(r);
    foot.appendChild(note);

    var refreshBtn = document.createElement('button');
    refreshBtn.className = 'ghost';
    refreshBtn.textContent = T('刷新');
    refreshBtn.addEventListener('click', function () {
      if (window.ToyBridge) {
        refreshBtn.textContent = T('检测中');
        window.ToyBridge.refresh().then(function () { renderRewardPanel(); });
      }
    });
    foot.appendChild(refreshBtn);

    var closeBtn = document.createElement('button');
    closeBtn.textContent = T('知道了');
    closeBtn.addEventListener('click', function () { panel.remove(); });
    foot.appendChild(closeBtn);

    panel.appendChild(foot);
    head.querySelector('.toy-reward-close').addEventListener('click', function () { panel.remove(); });
    document.body.appendChild(panel);
  }

  /** 主页礼包按钮：点击才打开面板 */
  function gateGiftButton() {
    var btn = document.getElementById('welcomeGift');
    if (!btn || btn.dataset.toyBound === '1') return;
    btn.dataset.toyBound = '1';
    btn.addEventListener('click', function (e) {
      e.preventDefault();
      e.stopImmediatePropagation();
      renderRewardPanel();
    });

    // 有未领取的奖励时点个小红点（不弹窗、不打断）
    var updateDot = function () {
      var r = window.ToyRewards || {};
      var anyLocked = !r.newbie && !(r.sandbox && r.extend && r.triple && r.power);
      var dot = document.getElementById('toyGiftDot');
      if (dot) dot.hidden = !anyLocked;
    };
    updateDot();
    window.addEventListener('toyrewards', updateDot);
  }

  /* ============================================================
     八·五、作者面板
     只有作者本人可见。用于模拟三连 / 充电状态，不写存档。
     ============================================================ */

  var OWNER_ITEMS = [
    { key: 'like',   label: '点赞' },
    { key: 'coin',   label: '投币' },
    { key: 'star',   label: '收藏' },
    { key: 'follow', label: '关注' },
    { key: 'elec',   label: '充电', tiers: true }
  ];

  /* 充电档位列表。作者调试面板里「充电」这一项要能区分档位，
   * 否则只能看到「已开启」，没法验证 6 元 / 30 元 / 88 元 / 998 元
   * 各自的配额差异。 */
  var CHARGE_TIER_LIST = [
    { tier: 'charge6',   label: '6 元',   fen: 600 },
    { tier: 'charge30',  label: '30 元',  fen: 3000 },
    { tier: 'charge88',  label: '88 元',  fen: 8800 },
    { tier: 'charge998', label: '998 元', fen: 99800 }
  ];

  function renderOwnerPanel() {
    var old = document.getElementById('toyOwnerPanel');
    if (old) old.remove();

    var o = window.ToyOwner;
    if (!o) return;

    var panel = document.createElement('div');
    panel.className = 'toy-reward-panel toy-owner-panel';
    panel.id = 'toyOwnerPanel';

    var head = document.createElement('div');
    head.className = 'toy-reward-head';
    head.innerHTML =
      '<b>' + T('作者调试') + '</b>' +
      '<span class="toy-reward-sub">' + T('不存档 · 刷新还原') + '</span>' +
      '<button class="toy-reward-close" aria-label="' + T('关闭') + '">✕</button>';
    panel.appendChild(head);

    /* 身份区：显示登录 mid 与作者 mid，供自检 */
    var idBox = document.createElement('div');
    idBox.className = 'toy-owner-id';
    var srcMap = {
      mid: T('账号 mid 匹配'),
      local: T('本地环境'),
      preview: T('预览环境'),
      anonymous: T('未登录'),
      'other-user': T('非作者账号')
    };
    var env = o.env || {};
    var rows = [
      '<div class="toy-owner-idrow"><span>' + T('作者 mid') + '</span><b>' + (o.authorMid || '—') + '</b></div>',
      '<div class="toy-owner-idrow"><span>' + T('登录 mid') + '</span><b>' + (o.loginMid || '—') + '</b></div>',
      '<div class="toy-owner-idrow"><span>' + T('识别状态') + '</span><b>' + (srcMap[o.source] || o.source || '—') + '</b></div>',
      '<div class="toy-owner-idrow"><span>' + T('运行环境') + '</span><b>' + (env.host || '—') + '</b></div>'
    ];
    idBox.innerHTML = rows.join('');
    panel.appendChild(idBox);

    /* 作者已通过校验但还没记录 toyOpenId 时，提供一次「记住本账号」，
       用于换设备后仍能识别。未通过校验的账号看不到这个按钮。 */
    if (o.isOwner && o.openId && !localStorage.getItem('yigan.owner.openid.v1')) {
      var claimRow = document.createElement('div');
      claimRow.className = 'toy-owner-claim';
      var claimBtn = document.createElement('button');
      claimBtn.className = 'primary';
      claimBtn.textContent = T('记住本账号（换设备也能识别）');
      claimBtn.addEventListener('click', function () {
        var r = o.claim();
        if (window.showToast) showToast(r.msg, !r.ok);
        renderOwnerPanel();
      });
      claimRow.appendChild(claimBtn);
      panel.appendChild(claimRow);
    }

    var grid = document.createElement('div');
    grid.className = 'toy-reward-grid';
    OWNER_ITEMS.forEach(function (item) {
      var v = o.override[item.key];
      var cell = document.createElement('div');
      cell.className = 'toy-reward-item' + (v === true ? ' on' : '');
      var stateText = v === null ? T('跟随真实') : (v ? T('已开启') : T('已取消'));

      /* 充电这一项额外显示当前档位 —— 只看「已开启」没法验证
       * 6 元 / 30 元 / 88 元 / 998 元各自的配额差异。 */
      var extra = '';
      if (item.tiers) {
        var cur = 'guest';
        try {
          if (window.ToyQuota) cur = window.ToyQuota.status().tier;
        } catch (e) {}
        var hit = CHARGE_TIER_LIST.filter(function (x) { return x.tier === cur; })[0];
        var curLabel = hit ? hit.label : '未充电';
        extra = '<small class="toy-owner-tier">' + T('当前档位') + '：' + curLabel + '</small>';
      }

      cell.innerHTML =
        '<span class="tri">' + (v === true ? '✓' : (v === false ? '✕' : '–')) + '</span>' +
        '<div class="body"><b>' + T(item.label) + '</b><small>' + stateText + '</small>' + extra + '</div>';

      cell.addEventListener('click', function () {
        // 三态循环：跟随真实 → 1 → 0 → 跟随真实
        var cur2 = o.override[item.key];
        var next = cur2 === null ? true : (cur2 === true ? false : null);
        o.override[item.key] = next;
        o.applyTo(window.ToyRewards || {});
        if (window.ToyBridge && window.ToyBridge.refresh) {
          try { window.ToyBridge.refresh(); } catch (e) {}
        }
        window.dispatchEvent(new CustomEvent('toyownerchange', { detail: o.snapshot() }));
        renderOwnerPanel();
      });
      grid.appendChild(cell);
    });
    panel.appendChild(grid);

    /* 充电档位切换条：作者验证各档位配额时用。
     * 点一下就把 ToyQuota 的档位强制切过去，不用真的去充电。 */
    var tierBar = document.createElement('div');
    tierBar.className = 'toy-owner-tiers';
    tierBar.innerHTML = '<span class="toy-owner-tierlabel">' + T('充电档位') + '</span>';
    var tierRow = document.createElement('div');
    tierRow.className = 'toy-owner-tierrow';

    var curTier = 'guest';
    try {
      if (window.ToyQuota) curTier = window.ToyQuota.status().tier;
    } catch (e) {}

    [{ tier: 'guest', label: '游客' }].concat(CHARGE_TIER_LIST).forEach(function (x) {
      var b = document.createElement('button');
      b.className = 'toy-owner-tierbtn' + (x.tier === curTier ? ' on' : '');
      b.textContent = T(x.label);
      b.addEventListener('click', function () {
        try {
          if (window.ToyQuota) {
            window.ToyQuota.setTier(x.tier);
            window.ToyQuota.render();
          }
        } catch (e) {}
        if (window.showToast) showToast('已切到 ' + x.label + ' 档位');
        renderOwnerPanel();
      });
      tierRow.appendChild(b);
    });
    tierBar.appendChild(tierRow);
    panel.appendChild(tierBar);

    var foot = document.createElement('div');
    foot.className = 'toy-reward-foot';
    var note = document.createElement('span');
    note.className = 'toy-reward-note';
    note.textContent = o.active
      ? T('已覆盖真实状态，点「全部还原」恢复')
      : T('点格子切换：跟随真实 → 开启 → 取消');
    foot.appendChild(note);

    var resetBtn = document.createElement('button');
    resetBtn.className = 'ghost';
    resetBtn.textContent = T('全部还原');
    resetBtn.addEventListener('click', function () {
      o.clear();
      renderOwnerPanel();
    });
    foot.appendChild(resetBtn);

    var closeBtn = document.createElement('button');
    closeBtn.textContent = T('知道了');
    closeBtn.addEventListener('click', function () { panel.remove(); });
    foot.appendChild(closeBtn);

    panel.appendChild(foot);
    head.querySelector('.toy-reward-close').addEventListener('click', function () { panel.remove(); });
    document.body.appendChild(panel);
  }

  /** 主页作者按钮：仅作者本人可见（靠 DedeUserID Cookie 判定，无法伪造） */
  function gateOwnerButton() {
    var host = document.querySelector('.welcome-actions');
    if (!host || document.getElementById('welcomeOwner')) return;

    var o = window.ToyOwner;
    if (!o || !o.isOwner) return;

    var btn = document.createElement('button');
    btn.className = 'ghost';
    btn.id = 'welcomeOwner';
    btn.title = T('作者调试：模拟三连状态');
    btn.textContent = '🔧 ' + T('作者');
    btn.addEventListener('click', function (e) {
      e.preventDefault();
      e.stopImmediatePropagation();
      renderOwnerPanel();
    });
    host.appendChild(btn);
  }

  /* ============================================================
     九、版本徽标
     ============================================================ */
  function addVersionBadge(version) {
    if (document.getElementById('toyVersionBadge')) return;
    var el = document.createElement('div');
    el.id = 'toyVersionBadge';
    el.className = 'toy-version-badge';
    el.textContent = 'v' + version + ' · Toy';
    document.body.appendChild(el);
  }

  /* ============================================================
     十、启动
     ============================================================ */

  /* Toy 版里外部 AI、联机、授权码、存档密码等功能都不可用；
   它们遗留的输入框全部锁掉，避免出现未接入内容安全校验的“自由输入”。
   唯一保留的自由输入是开发者终端 termInput（提交前走 ToySafety）。 */
function lockFreeInputs() {
  var sel = 'input:not([type]), input[type="text"], input[type="url"], input[type="password"], input[type="number"], input[type="search"], input[type="email"], input[type="tel"]';
  var lock = function (el) {
    if (!el || el.id === 'termInput') return;
    el.disabled = true;
    el.setAttribute('aria-disabled', 'true');
  };
  Array.prototype.forEach.call(document.querySelectorAll(sel), lock);
  var host = document.getElementById('priceRows');
  if (host) {
    Array.prototype.forEach.call(host.querySelectorAll('input'), lock);
    if (window.MutationObserver && host.dataset.toyInputLock !== '1') {
      host.dataset.toyInputLock = '1';
      new MutationObserver(function () {
        Array.prototype.forEach.call(host.querySelectorAll('input'), lock);
      }).observe(host, { childList: true, subtree: true });
    }
  }
}

/* 辅助线模式解锁：标准=点赞，更长=充电≥6元，对标=三连；新手体验全部解锁。
   未解锁时保留「更短 / 标准」，避免直接改动存档。 */
function gateAimMode() {
  var sel = document.getElementById('setAimMode');
  if (!sel) return;
  var field = sel.closest('.field');
  var apply = function () {
    var A = window.ToyAim;
    var r = window.ToyRewards || {};
    var allowed = function (m) {
      if (A) return A.allowed(m);
      return m === 'short' || !!(r.triple || r.newbie);
    };
    ['short', 'normal', 'long', 'pocket'].forEach(function (v) {
      var opt = sel.querySelector('option[value="' + v + '"]');
      if (opt) opt.disabled = !allowed(v);
    });
    if (!allowed(sel.value)) sel.value = allowed('normal') ? 'normal' : 'short';
    if (field) {
      var locked = !allowed('normal') || !allowed('long') || !allowed('pocket');
      if (locked) {
        field.setAttribute('data-seal', T('标准：点赞 / 更长：充电6元 / 对标：三连'));
        field.classList.add('toy-field-locked', 'toy-tone-gold');
      } else {
        field.removeAttribute('data-seal');
        field.classList.remove('toy-field-locked', 'toy-tone-gold');
      }
    }
  };
  apply();
  window.addEventListener('toyrewards', apply);
  if (window.ToyQuota && typeof window.ToyQuota.onChange === 'function') window.ToyQuota.onChange(apply);
  if (window.ToyQuota && typeof window.ToyQuota.checkCharge === 'function') {
    try { window.ToyQuota.checkCharge(); } catch (e) {}
    apply();
  }
}

function notifyNewbie() {
  var nw = window.ToyNewbie;
  if (!nw || !nw.isActive()) return;
  try {
    if (Date.now() - nw.firstAt() < 10000) {
      showToast('新手体验：1 小时内畅玩桌球全部功能（内置模型除外）');
    }
  } catch (e) { /* ignore */ }
}

/* 更多游戏：跳转到「花雨桐的toys合集」Toy 首页（hub-toy）。
   站内跳转必须走 toy.navigate；没有 SDK 时在普通网页里直接访问。 */
var MORE_GAMES_SLUG = 'hub-toy';
function openMoreGames() {
  try {
    if (window.toy && typeof window.toy.navigate === 'function') {
      var p = window.toy.navigate({ type: 'toy', id: MORE_GAMES_SLUG });
      if (p && typeof p.catch === 'function') {
        p.catch(function (e) {
          console.warn('[ToyUI] navigate hub-toy 失败:', e && e.message);
          if (window.ToyBridge && window.ToyBridge.inContainer) toast('无法跳转，请在 B站 App 内打开后重试');
        });
      }
      return;
    }
  } catch (e) { console.warn('[ToyUI] navigate hub-toy 异常:', e && e.message); }
  if (window.ToyBridge && window.ToyBridge.inContainer) { toast('请在 B站 App 内打开后点击「更多游戏」'); return; }
  try { location.href = 'https://www.bilibili.com/toy/' + MORE_GAMES_SLUG + '/index.html'; } catch (e) {}
}
function addMoreGamesButton() {
  var foot = document.querySelector('#gameSelect .game-select-foot');
  if (foot && !foot.querySelector('.toy-more-games')) {
    var b = document.createElement('button');
    b.type = 'button'; b.id = 'gameSelectMoreGames'; b.className = 'ghost toy-more-games';
    b.textContent = T('更多游戏');
    b.addEventListener('click', openMoreGames);
    foot.appendChild(b);
  }
  var actions = document.querySelector('#welcome .welcome-actions');
  if (actions && !actions.querySelector('.toy-more-games')) {
    var w = document.createElement('button');
    w.type = 'button'; w.id = 'welcomeMoreGames'; w.className = 'ghost toy-more-games';
    w.textContent = T('更多游戏');
    w.addEventListener('click', openMoreGames);
    var homeBtn = document.getElementById('welcomeHome');
    if (homeBtn && homeBtn.parentNode === actions) actions.insertBefore(w, homeBtn);
    else actions.appendChild(w);
  }
}

function boot() {
    lockFreeInputs();
    gateMultiplayer();
    gateAi();
    gateTerminal();
    gateReplay();
    gateRules();
    gateSandboxSetting();
  gateAimMode();
  notifyNewbie();
    bindSafetyChecks();
    gateGiftButton();
    gateOwnerButton();
    gateMarbles();
    addMoreGamesButton();

    var versionBtn = document.getElementById('versionTap');
    if (versionBtn) versionBtn.textContent = 'v' + (window.TOY_VERSION || '3.2.1.139');

    // 奖励状态变化：更新礼包按钮红点 + 重算打弹子入口封条
    // （不自动弹面板 —— 开屏不引导赞助）
    window.addEventListener('toyrewards', function () {
      if (document.getElementById('toyRewardPanel')) renderRewardPanel();
      gateMarbles();
    });

    // 作者身份是异步识别的，识别出来再补按钮
    window.addEventListener('toyownerchange', function () {
      gateOwnerButton();
      if (document.getElementById('toyOwnerPanel')) renderOwnerPanel();
    });

    // 作者识别可能晚于 boot，轮询几次兜底
    var tries = 0;
    var timer = setInterval(function () {
      tries++;
      gateOwnerButton();
      if (document.getElementById('welcomeOwner') || tries > 20) clearInterval(timer);
    }, 300);

    addVersionBadge(window.TOY_VERSION || '3.2.1.139');
  }

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot);
  else boot();

  window.ToyUI = {
    seal: seal,
    disableControls: disableControls,
    sealMenuItem: sealMenuItem,
    sealField: sealField,
    toast: toast,
    renderRewardPanel: renderRewardPanel
  };
})();
