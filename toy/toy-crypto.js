/* ==========================================================================
 * toy-crypto.js — API Key 自研加密（Base64 → 二进制 → 辗转计数）
 *
 * 编码链路：
 *   明文 ──Base64──> Base64 文本 ──逐字符转 8 位二进制──> 位串
 *        ──游程编码(RLE)──> 每段长度序列
 *        ──辗转计数──> 密码字符串
 *
 * 辗转计数（自定义数制）：用「一组字母+数字的组合」表示数值，第一个符号代表 1。
 *
 *   符号取值表：
 *     1-9              → 1..9
 *     A-Z              → 10,20,...,260   （A=10, Z=260）
 *     a-z              → 270,...,520     （a=270, z=520）
 *     ! @ # $ % ^ & *  → 530,...,600     （!=530, *=600）
 *     '0'              → 10              （非首位的简写）
 *
 *   编码（贪心累加）：取不超过余数的最大符号，逐个扣减，
 *   余数 1-9 放在末尾作为该段的结束符。
 *     10  → "0"        （特例）
 *     11  → "A1"       （10+1）
 *     20  → "B"        （无余数，末尾自动结束）
 *     115 → "AAAAAAAAAAA5"  （11×10 + 5）
 *     609 → "*9"       （600+9）
 *     615 → "*A5"      （600+10+5）
 *
 *   解码（段的边界）：字母/符号累加到当前段；数字 1-9 累加后**结束**该段；
 *   '0' 非首位时是独立一段（值 10）。段末未闭合的自动闭合。
 *
 * 游程编码：位串按连续相同位切段；以 0 开头时最前面加 "0" 作为起始标记。
 *
 * 注意：这是「混淆」不是「加密」。可被逆向，只能防止存档被一眼看穿。
 * ========================================================================== */
(function () {
  'use strict';

  /* ---------------- 符号表 ---------------- */

  // 降序，便于贪心。不含 '0'（10 由特例处理）
  var SYMBOLS = (function () {
    var list = [];
    var i;
    for (i = 0; i < 26; i++) list.push({ ch: String.fromCharCode(65 + i), v: (i + 1) * 10 });   // A-Z: 10..260
    for (i = 0; i < 26; i++) list.push({ ch: String.fromCharCode(97 + i), v: 270 + i * 10 });   // a-z: 270..520
    var syms = '!@#$%^&*';
    for (i = 0; i < syms.length; i++) list.push({ ch: syms[i], v: 530 + i * 10 });              // 530..600
    return list.sort(function (a, b) { return b.v - a.v; });
  })();

  var VALUE_OF = (function () {
    var m = Object.create(null);
    SYMBOLS.forEach(function (s) { m[s.ch] = s.v; });
    m['0'] = 10;
    return m;
  })();

  /* ---------------- 辗转计数：数值 → 密码段 ---------------- */

  function encodeNumber(n) {
    if (!Number.isFinite(n) || n < 0) throw new Error('辗转计数只接受非负整数: ' + n);
    n = Math.floor(n);
    if (n === 0) return '0';
    if (n === 10) return '0';        // 特例：10 写作 0

    var out = '';
    for (var i = 0; i < SYMBOLS.length; i++) {
      var s = SYMBOLS[i];
      while (n >= s.v) {
        if (n === 10) { out += '0'; n = 0; break; }
        out += s.ch;
        n -= s.v;
      }
      if (n === 0) break;
    }
    if (n === 10) { out += '0'; n = 0; }
    else if (n > 0) out += String(n);   // 余数 1-9 作结束符
    return out;
  }

  /* ---------------- 辗转计数：密码体 → 数值序列 ---------------- */

  function decodeNumbers(body) {
    var runs = [];
    var cur = null;   // 当前段累加值

    for (var i = 0; i < body.length; i++) {
      var c = body.charAt(i);

      // 数字 1-9：累加后结束当前段
      if (c >= '1' && c <= '9') {
        if (cur === null) {
          runs.push(Number(c));      // 独立数字自成一段
        } else {
          runs.push(cur + Number(c)); // 闭合当前段
          cur = null;
        }
        continue;
      }

      // '0'：非首位时是独立一段（值 10）
      if (c === '0') {
        if (cur !== null) { runs.push(cur); cur = null; }
        runs.push(10);
        continue;
      }

      // 字母 / 符号：累加到当前段
      var v = VALUE_OF[c];
      if (v === undefined) throw new Error('密码串含非法字符: ' + JSON.stringify(c));
      cur = (cur === null ? 0 : cur) + v;
    }

    if (cur !== null) runs.push(cur);  // 末尾未闭合的段
    return runs;
  }

  /* ---------------- Base64 ←→ 二进制 ---------------- */

  function textToBase64(text) {
    var bytes = new TextEncoder().encode(text);
    var bin = '';
    for (var i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
    return btoa(bin);
  }

  function base64ToText(b64) {
    var bin = atob(b64);
    var bytes = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
    return new TextDecoder('utf-8').decode(bytes);
  }

  function base64ToBits(b64) {
    var out = '';
    for (var i = 0; i < b64.length; i++) out += b64.charCodeAt(i).toString(2).padStart(8, '0');
    return out;
  }

  function bitsToBase64(bits) {
    if (bits.length % 8 !== 0) throw new Error('位串长度不是 8 的倍数: ' + bits.length);
    var out = '';
    for (var i = 0; i < bits.length; i += 8) out += String.fromCharCode(parseInt(bits.slice(i, i + 8), 2));
    return out;
  }

  /* ---------------- 游程编码 ---------------- */

  function bitsToRuns(bits) {
    if (!bits.length) return { leadZero: false, runs: [] };
    var leadZero = bits.charAt(0) === '0';
    var runs = [];
    var cur = bits.charAt(0);
    var count = 1;
    for (var i = 1; i < bits.length; i++) {
      if (bits.charAt(i) === cur) count++;
      else { runs.push(count); cur = bits.charAt(i); count = 1; }
    }
    runs.push(count);
    return { leadZero: leadZero, runs: runs };
  }

  function runsToBits(leadZero, runs) {
    var out = '';
    for (var i = 0; i < runs.length; i++) {
      var bit = (i % 2 === 0) ? (leadZero ? '0' : '1') : (leadZero ? '1' : '0');
      out += bit.repeat(runs[i]);
    }
    return out;
  }

  /* ---------------- 顶层 ---------------- */

  function encrypt(plain) {
    if (typeof plain !== 'string') throw new Error('encrypt 需要字符串');
    if (!plain) return '';
    var r = bitsToRuns(base64ToBits(textToBase64(plain)));
    var out = r.leadZero ? '0' : '';
    for (var i = 0; i < r.runs.length; i++) out += encodeNumber(r.runs[i]);
    return out;
  }

  function decrypt(cipher) {
    if (typeof cipher !== 'string') throw new Error('decrypt 需要字符串');
    if (!cipher) return '';
    var leadZero = cipher.charAt(0) === '0';
    var runs = decodeNumbers(leadZero ? cipher.slice(1) : cipher);
    if (!runs.length) return '';
    return base64ToText(bitsToBase64(runsToBits(leadZero, runs)));
  }

  /* ---------------- 位串层（便于单独测试） ---------------- */

  function bitsToCipher(bits) {
    var r = bitsToRuns(bits);
    var out = r.leadZero ? '0' : '';
    for (var i = 0; i < r.runs.length; i++) out += encodeNumber(r.runs[i]);
    return out;
  }

  function cipherToBits(cipher) {
    var leadZero = cipher.charAt(0) === '0';
    return runsToBits(leadZero, decodeNumbers(leadZero ? cipher.slice(1) : cipher));
  }

  /* ---------------- 自测 ---------------- */

  function selfTest() {
    var cases = [
      { name: '样例1', src: '1110001110', want: '3331' },
      { name: '样例2', src: '0011111001', want: '02521' },
      { name: '样例3', src: '0000000000011101', want: '0A1311' },
      { name: '样例4', src: '0'.repeat(609) + '1'.repeat(10) + '0'.repeat(6) + '10', want: '0*90611' }
    ];
    var out = cases.map(function (c) {
      var got = bitsToCipher(c.src);
      return {
        name: c.name,
        encodeOk: got === c.want,
        decodeOk: cipherToBits(c.want) === c.src,
        want: c.want,
        got: got
      };
    });

    var sample = 'sk-test-0123456789abcdef';
    var enc = encrypt(sample);
    out.push({
      name: '端到端',
      encodeOk: decrypt(enc) === sample,
      decodeOk: decrypt(enc) === sample,
      want: sample,
      got: decrypt(enc),
      cipherLen: enc.length
    });
    return out;
  }

  window.ToyCrypto = {
    encrypt: encrypt,
    decrypt: decrypt,
    selfTest: selfTest,
    bitsToCipher: bitsToCipher,
    cipherToBits: cipherToBits,
    _encodeNumber: encodeNumber,
    _decodeNumbers: decodeNumbers,
    _symbols: SYMBOLS
  };
})();
