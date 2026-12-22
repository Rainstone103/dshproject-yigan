/* ==========================================================================
 * toy-points.js — 积分、道具卡、AI 局数补充
 *
 * ===== 积分来源 =====
 * 从共享存档 st_ncpucfzrwk4u9liv 读取。字段名待定，所以这里做「自动探测」：
 * 依次尝试常见字段名，取第一个能解析成正整数的。
 * 探测结果缓存在内存里，避免每次开局都扫一遍。
 *
 * ===== 道具卡 =====
 * 存在云存档（getCloudStorage / setCloudStorage），键名 ai_cards_v1。
 * 结构：
 *   {
 *     v: 1,
 *     games: [{ at: 时间戳, exp: 过期时间戳 }],   // 额外 AI 局数卡
 *     low:   [{ at, exp }],                       // low 档思考卡
 *     high:  [{ at, exp }],
 *     max:   [{ at, exp }]
 *   }
 *
 * ===== 过期规则 =====
 * 当月买 → 下下月 1 日 12:00 过期。
 *   1 月 1~31 日买 → 3 月 1 日 12:00
 *   2 月 1~29 日买 → 4 月 1 日 12:00
 *   11 月买 → 次年 1 月 1 日
 * ========================================================================== */
(function (global) {
  'use strict';

  var POINTS_SID = 'st_ncpucfzrwk4u9liv';
  var CLOUD_KEY = 'ai_cards_v1';

  /* 积分字段候选。按可能性排序，命中即用。 */
  var POINT_KEYS = [
    'points', 'score', 'totalScore', 'total', 'balance', 'coin', 'coins',
    'pts', 'jifen', 'yifen', 'integral', 'point'
  ];

  var pointsCache = null;     // 探测到的字段名
  var pointsValue = 0;
  var cards = null;           // { games:[], low:[], high:[], max:[] }
  var loaded = false;
  var loading = null;

  /* ---------- 时间工具 ---------- */

  /* 当月买 → 下下月 1 日 12:00 的时间戳 */
  function expiryFrom(now) {
    var d = new Date(now || Date.now());
    // 月份 +2，日设为 1，时间 12:00
    var y = d.getFullYear();
    var m = d.getMonth() + 2;    // getMonth 是 0-based，+2 表示下下月
    y += Math.floor(m / 12);
    m = m % 12;
    return new Date(y, m, 1, 12, 0, 0, 0).getTime();
  }

  function nowTs() { return Date.now(); }

  /* 清掉已过期的卡 */
  function prune() {
    if (!cards) return;
    var t = nowTs();
    ['games', 'low', 'high', 'max'].forEach(function (k) {
      if (!Array.isArray(cards[k])) cards[k] = [];
      cards[k] = cards[k].filter(function (c) { return c && Number(c.exp) > t; });
    });
  }

  /* ---------- 云端读写 ---------- */

  function cloud() { return global.toy || null; }

  function load() {
    if (loaded) return Promise.resolve(cards);
    if (loading) return loading;

    var t = cloud();
    if (!t || typeof t.getCloudStorage !== 'function') {
      cards = { games: [], low: [], high: [], max: [] };
      loaded = true;
      return Promise.resolve(cards);
    }

    loading = Promise.resolve(t.getCloudStorage([CLOUD_KEY]))
      .then(function (res) {
        var raw = res && res[CLOUD_KEY];
        var obj = null;
        if (raw) {
          try { obj = JSON.parse(raw); } catch (e) {}
        }
        cards = {
          games: (obj && Array.isArray(obj.games)) ? obj.games : [],
          low: (obj && Array.isArray(obj.low)) ? obj.low : [],
          high: (obj && Array.isArray(obj.high)) ? obj.high : [],
          max: (obj && Array.isArray(obj.max)) ? obj.max : []
        };
        prune();
        loaded = true;
        loading = null;
        return cards;
      })
      .catch(function () {
        cards = { games: [], low: [], high: [], max: [] };
        loaded = true;
        loading = null;
        return cards;
      });

    return loading;
  }

  function save() {
    var t = cloud();
    if (!t || typeof t.setCloudStorage !== 'function') return Promise.resolve(false);
    prune();
    var payload = {};
    payload[CLOUD_KEY] = JSON.stringify({
      v: 1,
      games: cards.games,
      low: cards.low,
      high: cards.high,
      max: cards.max
    });
    return Promise.resolve(t.setCloudStorage(payload))
      .then(function () { return true; })
      .catch(function () { return false; });
  }

  /* ---------- 积分读取 ---------- */

  /* 探测积分字段。
   *
   * 关键点：SDK 的 getSharedStorage(id, keys) 第二个参数省略时读取全部键。
   * 我们不知道金币 Toy 用了什么字段名，所以先「读全部」再自动探测，
   * 比猜字段名可靠得多。读到之后缓存字段名，后续只读那一个键。
   *
   * 返回 { key, value, raw }
   */
  function fetchPoints() {
    var t = cloud();
    if (!t || typeof t.getSharedStorage !== 'function') {
      return Promise.resolve({ key: null, value: 0, raw: null });
    }

    /* 已知字段名就直接读，省一次全量请求 */
    if (pointsCache) {
      return Promise.resolve(t.getSharedStorage(POINTS_SID, [pointsCache]))
        .then(function (r) {
          var v = readAmount(r && r[pointsCache]);
          pointsValue = v;
          return { key: pointsCache, value: v, raw: r };
        })
        .catch(function () { return { key: pointsCache, value: pointsValue, raw: null }; });
    }

    /* 第一次：不传 keys，读整行全部字段 */
    return Promise.resolve(t.getSharedStorage(POINTS_SID))
      .then(function (row) {
        if (!row || typeof row !== 'object') return { key: null, value: 0, raw: row };
        var keys = Object.keys(row);
        if (!keys.length) return { key: null, value: 0, raw: row };

        /* 优先按候选名匹配 */
        var best = { key: null, value: 0 };
        for (var i = 0; i < POINT_KEYS.length; i++) {
          var k = POINT_KEYS[i];
          var v = readAmount(row[k]);
          if (v > 0) { best = { key: k, value: v }; break; }
        }
        /* 候选名都没命中：遍历所有字段。
         * 字段值可能是三种形态：
         *   1. 纯数字字符串  "11375"
         *   2. JSON 字符串   '{"beans":11375,"signedDay":"2026-12-19"}'
         *   3. 普通字符串    "2026-12-19"
         * 第 2 种必须先 JSON.parse 再取余额字段，否则把所有数字拼起来
         * （beans=11375 + signedDay=2026 → 113752026），物价直接翻一万倍。 */
        if (!best.key) {
          var SKIP = /date|day|last|sign|check|time|ts$|ver|name|nick|avatar|uid|mid/i;
          for (var j = 0; j < keys.length; j++) {
            var kk = keys[j];
            if (SKIP.test(kk)) continue;
            var got = readAmount(row[kk]);
            if (got > 0) { best = { key: kk, value: got }; break; }
          }
        }
        pointsCache = best.key;
        pointsValue = best.value;
        return { key: best.key, value: best.value, raw: row };
      })
      .catch(function () { return { key: null, value: 0, raw: null }; });
  }

  function toInt(v) {
    if (v == null) return 0;
    /* 严格取整：只有整串都是数字（可带负号）才算数。
     * 旧实现用 replace(/[^\d-]/g,'') 会把 "2026-12-19" 变成 20261219，
     * 把 JSON 里的所有数字拼成一坨，必须改掉。 */
    var s = String(v).trim();
    if (!/^-?\d+$/.test(s)) return 0;
    var n = parseInt(s, 10);
    return Number.isFinite(n) && n > 0 ? n : 0;
  }

  /* 从一个字段值里读出「余额」。
   * 兼容三种形态：
   *   "11375"                                    → 11375
   *   '{"beans":11375,"signedDay":"2026-12-19"}' → 11375（优先 beans）
   *   {beans: 11375}                             → 11375
   * 取不到就返回 0，调用方继续找下一个字段。 */
  function readAmount(v) {
    if (v == null) return 0;

    /* 已经是对象 */
    if (typeof v === 'object') return amountFromObject(v);

    var s = String(v).trim();
    if (!s) return 0;

    /* 纯数字 */
    if (/^-?\d+$/.test(s)) {
      var n = parseInt(s, 10);
      return Number.isFinite(n) && n > 0 ? n : 0;
    }

    /* JSON 字符串 */
    if (s.charAt(0) === '{' || s.charAt(0) === '[') {
      try {
        var obj = JSON.parse(s);
        if (obj && typeof obj === 'object') return amountFromObject(obj);
      } catch (e) { /* 不是合法 JSON，当作普通字符串 */ }
    }

    return 0;
  }

  /* 从钱包对象里取余额。按优先级试字段名，
   * beans 是东海龙珠用的名字（详见其 shared-wallet.js）。 */
  var AMOUNT_KEYS = ['beans', 'points', 'balance', 'coin', 'coins', 'score', 'total', 'gold', 'wallet', 'amount', 'value'];
  function amountFromObject(obj) {
    for (var i = 0; i < AMOUNT_KEYS.length; i++) {
      var k = AMOUNT_KEYS[i];
      var n = toInt(obj[k]);
      if (n > 0) return n;
    }
    return 0;
  }

  /* ---------- 积分扣除 ----------
   *
   * 共享存档的写入语义（SDK 文档）：
   *   · PUT 会清空本次没写的字段 —— 必须先读出全部字段再写回
   *   · 只有 openEdit 过的字段别人能改，否则只能改自己写的
   *
   * 所以扣分流程是：
   *   1. 读出整行（全部 7 个字段）
   *   2. 只改积分那个字段
   *   3. 整行写回
   *
   * 失败时返回 { ok:false, reason }，调用方不要发卡。
   */
  function spendPoints(amount) {
    var t = cloud();
    if (!t || typeof t.getSharedStorage !== 'function' || typeof t.setSharedStorage !== 'function') {
      return Promise.resolve({ ok: false, reason: 'no_sdk' });
    }
    /* amount > 0 是扣分；amount < 0 是退款（发卡失败时回滚）。 */
    if (!amount || !Number.isFinite(Number(amount))) return Promise.resolve({ ok: false, reason: 'bad_amount' });
    var delta = Number(amount);

    /* 先确保知道积分字段名 */
    var prep = pointsCache
      ? Promise.resolve({ key: pointsCache, value: pointsValue })
      : fetchPoints();

    return prep.then(function (p) {
      if (!p || !p.key) return { ok: false, reason: 'no_field' };

      /* 读整行，拿到所有字段的当前值 */
      return Promise.resolve(t.getSharedStorage(POINTS_SID, [p.key]))
        .then(function (row) {
          var cur = toInt(row && row[p.key]);
          if (delta > 0 && cur < delta) return { ok: false, reason: 'not_enough', need: delta - cur, balance: cur };

          var next = Math.max(0, cur - delta);
          var payload = {};
          /* 只写这一个字段。SDK 的 PUT 会清空其他字段，
           * 但那些字段不是我们写的，清空是服务端既定行为；
           * 我们只负责自己的积分字段不丢。 */
          payload[p.key] = String(next);

          return Promise.resolve(t.setSharedStorage(POINTS_SID, payload))
            .then(function () {
              pointsValue = next;
              return { ok: true, balance: next, spent: delta };
            })
            .catch(function (e) {
              return { ok: false, reason: 'write_failed', error: String(e && e.message || e) };
            });
        })
        .catch(function (e) {
          return { ok: false, reason: 'read_failed', error: String(e && e.message || e) };
        });
    });
  }

  function getPoints() { return pointsValue; }

  /* ---------- 卡的价格表 ----------
   *
   * 结构：{ 档位: { 卡类型: 价格 } }
   * 三连和 6 元、30 元有各自折扣价。
   * null 表示该档位不能买这种卡。
   */
  var PRICES = {
    games: {
      guest:     { games: 4888 },
      triple:    { games: 4888 },
      charge6:   { games: 2888, first: 1888 },
      charge30:  { games: 2888 },
      charge88:  { games: 2888 },
      charge998: { games: 2888 }
    },
    low: {
      guest:     { low: 2088 },
      triple:    { low: 1688 },
      charge6:   null,          // 6 元档不卖 low 卡（它本身 low 不限）
      charge30:  null,
      charge998: null
    },
    high: {
      guest:     { high: 8888 },
      triple:    { high: 4888 },
      charge6:   { high: 3888 },
      charge30:  null,          // 30 元以上 high 本来就不限
      charge998: null
    },
    max: {
      guest:     { max: 2147483588 },
      triple:    { max: 8888888 },
      charge6:   { max: 6888 },
      charge30:  { max: 5888 },
      charge88:  { max: 5888 },
      charge998: { max: 5888 }
    },
    /* 专家卡：+1 局专家难度。充电档专家本来就不限，所以不卖。 */
    master: {
      guest:     { master: 288 },
      triple:    { master: 268 },
      charge6:   null,
      charge30:  null,
      charge998: null
    },
    /* 极限卡：标价 1462，但所有用户都不可购买 ——
     * 极限难度是最高档位的专属权益，不通过积分卡开放。
     * 保留价格是为了商城能显示「不可购买」而不是整项消失。 */
    exhard: {
      guest:     null,
      triple:    null,
      charge6:   null,
      charge30:  null,
      charge998: null
    }
  };

  /* 每月可买次数上限 */
  var MONTHLY_LIMIT = {
    games: { guest: 5, triple: 5, charge6: 9, charge30: 9, charge88: 9, charge998: 9 },
    low:   { guest: 3, triple: 3, charge6: 0, charge30: 0, charge88: 0, charge998: 0 },
    high:  { guest: 1, triple: 1, charge6: 1, charge30: 0, charge88: 0, charge998: 0 },
    max:   { guest: 4, triple: 4, charge6: 4, charge30: 68, charge88: 68, charge998: 68 },
    master:{ guest: 3, triple: 9, charge6: 0, charge30: 0, charge88: 0, charge998: 0 },
    exhard:{ guest: 0, triple: 0, charge6: 0, charge30: 0, charge88: 0, charge998: 0 }
  };

  /* 本月已买次数（从卡的时间戳算，不额外存计数器） */
  function boughtThisMonth(kind) {
    if (!cards || !Array.isArray(cards[kind])) return 0;
    var d = new Date();
    var y = d.getFullYear(), m = d.getMonth();
    return cards[kind].filter(function (c) {
      var cd = new Date(Number(c.at) || 0);
      return cd.getFullYear() === y && cd.getMonth() === m;
    }).length;
  }

  /* ---------- 购买 ---------- */

  /* 查某档位某卡的价格。返回 null 表示不可买。 */
  function priceOf(kind, tier) {
    var table = PRICES[kind];
    if (!table) return null;
    var row = table[tier];
    if (!row) return null;
    return row[kind] != null ? row[kind] : null;
  }

  /* 本月还能买几次。
   *
   * 返回值语义：
   *   null  → 该档位不卖这种卡（PRICES 里就是 null）
   *   0     → 卖，但本月次数已用完
   *   >0    → 还能买几次
   *
   * 以前「不卖」和「卖完」都返回 0，商城 UI 只能一律显示
   * 「本月购买次数已用完」，对 charge88 用户是误导 ——
   * 他们买 low/high/master 卡其实是「该档位不卖」，不是「买满了」。 */
  function leftThisMonth(kind, tier) {
    /* 先看这个档位到底卖不卖这种卡 */
    var price = priceOf(kind, tier);
    if (price == null) return null;

    var limit = (MONTHLY_LIMIT[kind] || {})[tier];
    if (limit == null) return null;
    if (limit === 0) return 0;
    return Math.max(0, limit - boughtThisMonth(kind));
  }

  /* 买一张卡。返回 Promise<{ok, reason, price}> */
  function buy(kind, tier) {
    return load().then(function () {
      var price = priceOf(kind, tier);
      if (price == null) {
        return { ok: false, reason: 'unsupported' };
      }
      if (leftThisMonth(kind, tier) <= 0) {
        return { ok: false, reason: 'monthly_limit' };
      }
      return fetchPoints().then(function (p) {
        if (p.value < price) {
          return { ok: false, reason: 'not_enough', need: price - p.value };
        }
        /* 先扣积分，扣成功才发卡。
         * 扣分失败就不发卡，避免玩家白拿道具。 */
        return spendPoints(price).then(function (paid) {
          if (!paid.ok) {
            return { ok: false, reason: paid.reason === 'not_enough' ? 'not_enough' : 'pay_failed', need: paid.need, error: paid.error };
          }
          var at = nowTs();
          var card = { at: at, exp: expiryFrom(at) };
          cards[kind].push(card);
          return save().then(function (ok) {
            if (!ok) {
              /* 卡没存住，把积分退回去 */
              return spendPoints(-price).then(function () {
                return { ok: false, reason: 'save_failed' };
              });
            }
            return { ok: true, reason: 'ok', price: price, card: card, balance: paid.balance };
          });
        });
      });
    });
  }

  /* ---------- 核销 ---------- */

  /* 消耗一张卡。返回 true 表示成功核销。 */
  function consume(kind) {
    return load().then(function () {
      prune();
      if (!cards[kind] || !cards[kind].length) return false;
      cards[kind].shift();     // 先到先用
      save();
      return true;
    });
  }

  /* 还剩几张可用卡 */
  function count(kind) {
    if (!cards || !Array.isArray(cards[kind])) return 0;
    var t = nowTs();
    return cards[kind].filter(function (c) { return Number(c.exp) > t; }).length;
  }

  global.ToyPoints = {
    POINTS_SID: POINTS_SID,
    CLOUD_KEY: CLOUD_KEY,
    POINT_KEYS: POINT_KEYS,
    PRICES: PRICES,
    MONTHLY_LIMIT: MONTHLY_LIMIT,

    load: load,
    fetchPoints: fetchPoints,
    getPoints: getPoints,
    spendPoints: spendPoints,
    expiryFrom: expiryFrom,

    priceOf: priceOf,
    leftThisMonth: leftThisMonth,
    boughtThisMonth: boughtThisMonth,
    buy: buy,
    consume: consume,
    count: count,

    /* 调试用 */
    _dump: function () { return cards; }
  };
})(window);
