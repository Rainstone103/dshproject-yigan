/* ==========================================================================
 * toy-safety.js — 用户自由输入的内容安全校验
 *
 * B站 Toy 规定：所有自由输入内容在写入/使用前必须调用
 *     toy.checkInputSafety({ text, scene })
 * 只有 passed === true 才放行；
 * rejected / unavailable / 环境不支持 / 调用异常 一律拦截（unavailable 不等于通过）。
 *
 * 约束：
 *   - text 非空且 UTF-8 不超过 16384 字节
 *   - scene 由 [A-Za-z0-9_.:-] 组成，不超过 64 字节
 *   - 提交/使用时调用一次，不要每次按键调用；命中限流会有 307044
 * ========================================================================== */
(function () {
  'use strict';

  var SCENES = {
    nickname: 'toy.game.nickname',
    text: 'toy.game.text',
    url: 'toy.game.url',
    command: 'toy.game.command',
    price: 'toy.game.price',
    code: 'toy.game.code',
    room: 'toy.game.room',
    apikey: 'toy.game.apikey',
    password: 'toy.game.password',
    number: 'toy.game.number'
  };

  var MAX_BYTES = 16384;

  /* ---------------- 本地格式校验 ---------------- */

  var VALIDATORS = {
    // API Key：不允许空白和换行，长度 8-512，只允许可见 ASCII
    apiKey: function (v) {
      var s = String(v == null ? '' : v).trim();
      if (!s) return { ok: true, value: '' };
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

  function getToy() {
    try { return window.toy || window.Toy || null; } catch (e) { return null; }
  }

  function byteLength(s) {
    if (typeof TextEncoder !== 'undefined') {
      try { return new TextEncoder().encode(s).length; } catch (e) { /* ignore */ }
    }
    var bytes = 0;
    for (var i = 0; i < s.length; i++) {
      var c = s.charCodeAt(i);
      bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
    }
    return bytes;
  }

  /* ---------------- 远端内容安全校验 ---------------- */

  /* 只有 passed === true 才算通过；rejected / unavailable / 其它都不放行。 */
  function isPassed(res) {
    if (!res || typeof res !== 'object') return false;
    if (res.passed !== true) return false;
    if (res.status && res.status !== 'ok') return false;
    return true;
  }

  function sceneFor(kind) {
    if (kind && SCENES[kind]) return SCENES[kind];
    if (typeof kind === 'string' && /^[A-Za-z0-9_.:-]{1,64}$/.test(kind)) return kind;
    return SCENES.text;
  }

  /**
   * 校验一段用户自由输入的文本。
   * @param {string} text
   * @param {string} kind SCENES 键，或直接给 scene 字符串
   * @returns {Promise<{ok:boolean, reason?:string, skipped?:boolean}>}
   */
  function checkText(text, kind) {
    var s = String(text == null ? '' : text);
    if (!s.trim()) return Promise.resolve({ ok: true, skipped: true });

    if (byteLength(s) > MAX_BYTES) {
      return Promise.resolve({ ok: false, reason: '输入内容过长（超过 16KB）' });
    }

    var TOY = getToy();
    if (!TOY || typeof TOY.checkInputSafety !== 'function') {
      return Promise.resolve({ ok: false, reason: '当前环境无法进行内容安全校验，请稍后再试' });
    }

    return Promise.resolve().then(function () {
      return TOY.checkInputSafety({ text: s, scene: sceneFor(kind) });
    }).then(function (res) {
      if (isPassed(res)) return { ok: true };
      if (res && res.status === 'rejected') {
        return { ok: false, reason: '内容未通过安全校验，请修改后重试' };
      }
      return { ok: false, reason: '内容安全校验暂不可用，请稍后再试' };
    }).catch(function (e) {
      var code = e && (e.code || (e.data && e.data.code));
      if (code === 307044 || /307044/.test(String(e && e.message))) {
        return { ok: false, reason: '内容校验过于频繁，请稍后再试' };
      }
      return { ok: false, reason: '内容安全校验失败，请稍后再试' };
    });
  }

  /* ---------------- 组合校验：格式 + 内容 ---------------- */

  /**
   * 校验一个字段。
   * @param {string} field VALIDATORS 的键，或 'text' 表示纯文本
   * @param {string} value
   * @param {string} [scene] 送审场景
   * @returns {Promise<{ok:boolean, value?:string, reason?:string}>}
   */
  function validateField(field, value, scene) {
    var fmt = VALIDATORS[field];
    if (fmt) {
      var r = fmt(value);
      if (!r.ok) return Promise.resolve(r);
      value = r.value;
    } else {
      value = String(value == null ? '' : value).trim();
    }

    return checkText(value, scene || field).then(function (c) {
      if (!c.ok) return { ok: false, reason: c.reason };
      return { ok: true, value: value, skipped: c.skipped };
    });
  }

  /* ---------------- 输入框绑定（提示用；真正提交时还要再校验） ---------------- */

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

    el.addEventListener('blur', function () {
      var v = el.value;
      if (!v || !v.trim()) { clearError(); return; }
      validateField(field, v, scene).then(function (r) {
        if (r.ok) clearError();
        else showError(r.reason);
      });
    });

    el.addEventListener('input', function () {
      if (el.style.borderColor) clearError();
    });
  }

  /* ---------------- 提交前批量校验 ---------------- */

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

  window.ToySafety = {
    get inContainer() { var t = getToy(); return !!(t && typeof t.checkInputSafety === 'function'); },
    scenes: SCENES,
    checkText: checkText,
    validateField: validateField,
    validateAll: validateAll,
    bindInput: bindInput,
    validators: VALIDATORS
  };
})();