/* ==========================================================================
 * toy-safety.js — 用户自由输入的内容安全校验
 *
 * B站 Toy 平台规定：凡接受用户自由输入的地方，必须接入内容安全校验。
 * 官方接口：toy.checkInputSafety(text, scene)
 *   - text  最长 16384 字节
 *   - scene 最长 64 字符，需匹配 /^[A-Za-z0-9_.:-]+$/
 *
 * 重要边界 —— 哪些该送审，哪些绝对不能送审：
 *
 *   ✅ 送审（UGC）：昵称、显示名、URL、模型名、终端命令、聊天内容
 *   ❌ 不送审（凭据）：API Key、存档密码、任何密钥类字段
 *
 * 凭据不是用户创作内容，把它们发给审核接口等于把密钥明文上传到
 * 第三方服务，比不校验更危险。凭据只做本地格式校验。
 *
 * 降级策略：
 *   - 不在 Toy 容器内（本地开发）→ 放行，避免开发时被卡死
 *   - 容器内校验接口不可用 → 放行但记警告（平台侧仍有兜底审核）
 *   - 校验明确判定不通过 → 拦截
 * ========================================================================== */
(function () {
  'use strict';

  var TOY = window.toy || null;
  var inContainer = !!(TOY && typeof TOY.checkInputSafety === 'function');

  // 送审场景标识（匹配 ^[A-Za-z0-9_.:-]+$）
  var SCENES = {
    nickname: 'toy.game.nickname',
    text: 'toy.game.text',
    url: 'toy.game.url',
    command: 'toy.game.command'
  };

  /* ---------------- 本地格式校验（凭据类） ---------------- */

  var VALIDATORS = {
    // API Key：不允许空白和换行，长度 8-512，只允许可见 ASCII
    apiKey: function (v) {
      var s = String(v == null ? '' : v).trim();
      if (!s) return { ok: true, value: '' };                 // 空 = 未配置，允许
      if (/\s/.test(s)) return { ok: false, reason: 'API Key 不能包含空格或换行' };
      if (!/^[\x21-\x7E]+$/.test(s)) return { ok: false, reason: 'API Key 含非法字符' };
      if (s.length < 8) return { ok: false, reason: 'API Key 太短（至少 8 位）' };
      if (s.length > 512) return { ok: false, reason: 'API Key 太长（最多 512 位）' };
      return { ok: true, value: s };
    },

    // 存档密码：4-32 位，不含控制字符
    password: function (v) {
      var s = String(v == null ? '' : v);
      if (!s) return { ok: true, value: '' };
      if (s.length < 4) return { ok: false, reason: '密码至少 4 位' };
      if (s.length > 32) return { ok: false, reason: '密码最多 32 位' };
      if (/[\x00-\x1F\x7F]/.test(s)) return { ok: false, reason: '密码含控制字符' };
      return { ok: true, value: s };
    },

    // Base URL：必须是 http(s)，不允许 javascript: / data: 等危险协议
    baseUrl: function (v) {
      var s = String(v == null ? '' : v).trim();
      if (!s) return { ok: true, value: '' };
      if (!/^https?:\/\//i.test(s)) return { ok: false, reason: 'Base URL 必须以 http:// 或 https:// 开头' };
      if (/[\s<>"']/.test(s)) return { ok: false, reason: 'Base URL 含非法字符' };
      if (s.length > 512) return { ok: false, reason: 'Base URL 太长' };
      return { ok: true, value: s };
    },

    // 显示名：1-24 字符
    nickname: function (v) {
      var s = String(v == null ? '' : v).trim();
      if (!s) return { ok: true, value: '' };
      if (s.length > 24) return { ok: false, reason: '名称最多 24 个字符' };
      if (/[\x00-\x1F\x7F]/.test(s)) return { ok: false, reason: '名称含控制字符' };
      return { ok: true, value: s };
    }
  };

  /* ---------------- 远端内容安全校验 ---------------- */

  /**
   * 从平台返回里判断是否通过。
   * 平台返回结构随版本可能变化，这里做兼容提取，且默认「不通过」更安全。
   */
  function isPassed(res) {
    if (!res) return false;
    // 明确失败状态
    if (res.status && res.status !== 'ok') return false;

    var d = res.data || res;
    // 常见字段名逐一检查
    if (typeof d === 'boolean') return d;
    if (typeof d.safe === 'boolean') return d.safe;
    if (typeof d.isSafe === 'boolean') return d.isSafe;
    if (typeof d.pass === 'boolean') return d.pass;
    if (typeof d.passed === 'boolean') return d.passed;
    if (typeof d.riskLevel === 'number') return d.riskLevel <= 0;
    if (typeof d.risk_level === 'number') return d.risk_level <= 0;
    // 有 block / reject 标记则拒绝
    if (d.block === true || d.reject === true || d.rejected === true) return false;

    // status === 'ok' 且没有明确的否定标记 → 认为通过
    return res.status === 'ok' || d.status === 'ok';
  }

  /**
   * 校验一段用户自由输入的文本。
   * @param {string} text
   * @param {string} kind  SCENES 里的键，或直接给 scene 字符串
   * @returns {Promise<{ok:boolean, reason?:string, skipped?:boolean}>}
   */
  function checkText(text, kind) {
    var s = String(text == null ? '' : text);
    if (!s.trim()) return Promise.resolve({ ok: true, skipped: true });

    // 超长直接拒（平台硬限制 16384 字节）
    var bytes = 0;
    for (var i = 0; i < s.length; i++) {
      var c = s.charCodeAt(i);
      bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
    }
    if (bytes > 16384) {
      return Promise.resolve({ ok: false, reason: '输入内容过长（超过 16KB）' });
    }

    if (!inContainer) {
      // 本地开发：放行
      return Promise.resolve({ ok: true, skipped: true, reason: 'not-in-container' });
    }

    var scene = SCENES[kind] || (typeof kind === 'string' && /^[A-Za-z0-9_.:-]+$/.test(kind) ? kind : SCENES.text);

    return Promise.resolve(TOY.checkInputSafety({ text: s, scene: scene }))
      .then(function (res) {
        if (isPassed(res)) return { ok: true };
        return { ok: false, reason: '内容未通过安全校验，请修改后重试' };
      })
      .catch(function (e) {
        // 接口异常不阻断游戏，但记录警告。平台侧仍有兜底审核。
        console.warn('[ToySafety] 校验接口异常，放行:', e && e.message);
        return { ok: true, skipped: true, reason: 'check-failed' };
      });
  }

  /* ---------------- 组合校验：格式 + 内容 ---------------- */

  /**
   * 校验一个字段。
   * @param {string} field   VALIDATORS 的键，或 'text' 表示纯文本
   * @param {string} value
   * @param {string} [scene] 送审场景
   * @returns {Promise<{ok:boolean, value?:string, reason?:string}>}
   */
  function validateField(field, value, scene) {
    // 1) 本地格式
    var fmt = VALIDATORS[field];
    if (fmt) {
      var r = fmt(value);
      if (!r.ok) return Promise.resolve(r);
      value = r.value;
    } else {
      value = String(value == null ? '' : value).trim();
    }

    // 2) 凭据类到此为止，绝不送审
    if (field === 'apiKey' || field === 'password') {
      return Promise.resolve({ ok: true, value: value, skipped: true });
    }

    // 3) 内容安全
    return checkText(value, scene || field).then(function (c) {
      if (!c.ok) return { ok: false, reason: c.reason };
      return { ok: true, value: value, skipped: c.skipped };
    });
  }

  /* ---------------- 输入框绑定 ---------------- */

  /**
   * 给输入框挂上失焦校验，不通过时标红并提示。
   * @param {string} sel     选择器
   * @param {string} field   校验类型
   * @param {string} [scene] 送审场景
   * @param {Function} [onFail] 失败回调
   */
  function bindInput(sel, field, scene, onFail) {
    var el = document.querySelector(sel);
    if (!el || el.dataset.toySafetyBound === '1') return;
    el.dataset.toySafetyBound = '1';

    var clearError = function () {
      el.style.borderColor = '';
      el.title = '';
      var tip = el.parentElement && el.parentElement.querySelector('.toy-safety-tip');
      if (tip) tip.remove();
    };

    var showError = function (msg) {
      el.style.borderColor = '#c8323c';
      el.title = msg;
      var tip = el.parentElement && el.parentElement.querySelector('.toy-safety-tip');
      if (!tip && el.parentElement) {
        tip = document.createElement('div');
        tip.className = 'toy-safety-tip';
        tip.style.cssText = 'margin-top:4px;font-size:11px;line-height:1.5;color:#e06a62';
        el.parentElement.appendChild(tip);
      }
      if (tip) tip.textContent = msg;
      if (onFail) onFail(msg);
    };

    // 失焦时校验（避免边打字边发请求）
    el.addEventListener('blur', function () {
      var v = el.value;
      if (!v || !v.trim()) { clearError(); return; }
      validateField(field, v, scene).then(function (r) {
        if (r.ok) clearError();
        else showError(r.reason);
      });
    });

    // 重新输入时先清错误
    el.addEventListener('input', function () {
      if (el.style.borderColor) clearError();
    });
  }

  /* ---------------- 提交前批量校验 ---------------- */

  /**
   * 校验一组字段，全部通过才 resolve true。
   * @param {Array<{sel:string, field:string, scene?:string}>} list
   * @returns {Promise<{ok:boolean, reason?:string, sel?:string}>}
   */
  function validateAll(list) {
    var tasks = list.map(function (item) {
      var el = document.querySelector(item.sel);
      if (!el) return Promise.resolve({ ok: true, sel: item.sel, skipped: true });
      return validateField(item.field, el.value, item.scene).then(function (r) {
        return { ok: r.ok, reason: r.reason, sel: item.sel };
      });
    });
    return Promise.all(tasks).then(function (results) {
      for (var i = 0; i < results.length; i++) {
        if (!results[i].ok) return { ok: false, reason: results[i].reason, sel: results[i].sel };
      }
      return { ok: true };
    });
  }

  /* ---------------- 导出 ---------------- */

  window.ToySafety = {
    inContainer: inContainer,
    scenes: SCENES,
    checkText: checkText,
    validateField: validateField,
    validateAll: validateAll,
    bindInput: bindInput,
    validators: VALIDATORS
  };
})();
