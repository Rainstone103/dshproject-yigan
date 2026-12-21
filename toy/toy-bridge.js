/* ==========================================================================
 * toy-bridge.js — B站 Toy 平台接入层
 *
 * 职责：
 *   1. 探测是否运行在 Toy 容器内（window.toy 存在）
 *   2. 读取当前用户对「三连检测视频」的互动状态（点赞 / 投币 / 收藏 / 关注）
 *   3. 把奖励状态广播给 game.js
 *
 * 设计原则：
 *   - 不在容器内（本地开发 / GitHub Pages）时优雅降级，所有奖励按「未解锁」处理，
 *     但提供 ?unlock=all 调试参数方便本地验证。
 *   - 任何 SDK 调用失败都不阻断游戏，只是对应奖励保持锁定。
 * ========================================================================== */
(function () {
  'use strict';

  // 三连检测对象。后续换视频只改这里。
  // 未绑定视频时（下面 account.detected 为 false）会走「全功能开放」分支，
  // 不再用这个 BVID 去查互动状态。
  var TARGET_BVID = 'BV1xM1izkEiq';

  var TOY = window.toy || null;
  var inContainer = !!(TOY && typeof TOY.getVideoUserActions === 'function');

  /* ----------------------------------------------------------------------
   * 账号检测
   *
   * 区分三种运行环境，决定奖励策略。
   *
   *   official  正式版（在 B 站站内打开）
   *             → 按三连真实状态解锁；读不到就锁定，绝不白送。
   *   preview   预览页（/toy/preview/...）
   *             → SDK 拒绝一切写操作，互动状态读不到，全功能开放供自测。
   *   local     本地开发 / 直接双击打开
   *             → 全功能开放，便于排查。
   *
   * 判定依据不能是域名。Toy 有 shell 渲染模式（__TOY_PERF__.layer='shell'），
   * 内容可能从 bilibilitoy.com / bebox.net 加载，hostname 不是 bilibili.com。
   * 早期按域名判断，导致线上也走 local 分支 —— 结果所有玩家都全功能开放。
   * 现在改用平台注入的 __TOY_META__ 作为「是否在真实 Toy 环境」的依据。
   * -------------------------------------------------------------------- */
  var PREVIEW_RE = /^\/toy\/preview(?:\/|$)/;
  var OFFICIAL_RE = /^\/toy\/(?!preview(?:\/|$))[A-Za-z0-9_-]+\//;

  function detectAccount() {
    var path = '';
    var host = '';
    try { path = location.pathname || ''; } catch (e) {}
    try { host = location.hostname || ''; } catch (e) {}

    var isPreview = PREVIEW_RE.test(path);
    var hasToy = !!TOY;
    var canRead = !!(TOY && typeof TOY.getVideoUserActions === 'function');

    // 平台注入标记：只有真实 Toy 环境才有
    var hasMeta = false;
    try {
      var mm = window.__TOY_META__;
      hasMeta = !!(mm && mm.toy_id);
    } catch (e) {}

    var kind;
    if (!hasToy && !hasMeta) {
      // 既无 SDK 也无平台注入 → 本地开发
      kind = 'local';
    } else if (isPreview) {
      kind = 'preview';
    } else if (hasMeta || OFFICIAL_RE.test(path)) {
      // 有平台注入标记，或在 /toy/<slug>/ 路径下 → 正式版
      kind = 'official';
    } else {
      // 有 SDK 但不像线上（本地注入 SDK 自测）→ 按本地处理
      kind = 'local';
    }

    return {
      kind: kind,
      isOfficial: kind === 'official',
      isPreview: kind === 'preview',
      isLocal: kind === 'local',
      hasToy: hasToy,
      hasMeta: hasMeta,
      canReadActions: canRead,
      path: path,
      host: host,
      // 是否已绑定检测视频（下面 load() 里会更新）
      videoBound: false
    };
  }

  var account = detectAccount();

  // 奖励状态。game.js 读取 window.ToyRewards 决定解锁哪些能力。
  var rewards = {
    ready: false,          // 是否已完成一次探测
    inContainer: inContainer,
    degraded: false,       // 探测失败
    // 四档奖励
    sandbox: false,        // 玩家沙箱
    extend: false,         // 白球延长线恢复原版
    triple: false,         // $shell + 超长辅助线
    power: false,          // 挥杆力度 1.5x
    // 原始状态（供 UI 显示）
    raw: { liked: false, coined: false, faved: false, followed: false },
    // 账号环境
    account: account,
    // 是否走「全功能开放」策略
    openAll: false,
    error: null
  };

  window.ToyRewards = rewards;

  /* ---- 把三连 / 充电状态同步到 AI 配额档位 ----
   *
   *   充电 998 元  → 平台限制（本地不限）
   *   充电 30 元   → 35 次/分，每天平台限制
   *   充电 6 元    → 25 次/分，666 次/天
   *   三连         → 25 次/分，300 次/天
   *   其他         → 15 次/分，150 次/天
   *
   * 注意：充电档位由 ToyQuota 自己按金额判定（它会逐个价位查 SDK），
   * 判定是异步的。这里只在「当前还不是充电档」时按三连状态兜底，
   * 避免把已经查到的充电用户降级回游客。 */
  function syncQuotaTier() {
    if (!window.ToyQuota) return;
    var cur = window.ToyQuota.status().tier;
    var isCharge = cur === 'charge6' || cur === 'charge30' || cur === 'charge88' || cur === 'charge998';
    if (isCharge) {
      window.ToyQuota.render();
      return;
    }
    window.ToyQuota.setTier(rewards.triple ? 'triple' : 'guest');
    window.ToyQuota.render();
  }

  /* 充电档位是异步查出来的（ToyQuota 要逐个价位问 SDK）。
   * 查到 30 元及以上时要回头把奖励重新算一遍 —— 否则玩家先看到锁定态，
   * 档位到了也不会自动解锁。这里挂 ToyQuota 的 onChange 兜住这个时序。 */
  function bindChargeWatch() {
    if (!window.ToyQuota || typeof window.ToyQuota.onChange !== 'function') return;
    var last = null;
    window.ToyQuota.onChange(function () {
      var tier = '';
      try { tier = window.ToyQuota.status().tier; } catch (e) { return; }
      if (tier === last) return;
      last = tier;
      if (tier === 'charge30' || tier === 'charge88' || tier === 'charge998') {
        applyState();
        emit();
      }
    });
  }

  /* 全功能开放：四档奖励一次性全给。
     只用于 预览页 / 本地开发 两种「不是真实玩家」的场景。
     正式环境绝不能用 —— 那等于对所有人解锁。 */
  function openEverything(reason) {
    rewards.sandbox = true;
    rewards.extend = true;
    rewards.triple = true;
    rewards.power = true;
    rewards.openAll = true;
    rewards.ready = true;
    rewards.degraded = false;
    rewards.error = reason || 'open-all';
    // 作者覆盖优先：作者想验证「未三连」界面时，全开必须让位
    if (window.ToyOwner && typeof window.ToyOwner.applyTo === 'function') {
      window.ToyOwner.applyTo(rewards);
    }
    window.dispatchEvent(new CustomEvent('toyrewards', { detail: rewards }));
    console.info('[ToyBridge] 全功能开放:', reason, '| 环境:', account.kind);
  }

  /* 全部锁定：正式环境的默认状态。
     在读到真实三连状态之前，谁都不给解锁。
     这样即使接口慢、失败、未绑定视频，玩家看到的也是「锁着」而不是「全开」。 */
  function lockEverything(reason) {
    rewards.sandbox = false;
    rewards.extend = false;
    rewards.triple = false;
    rewards.power = false;
    rewards.elec = false;
    rewards.openAll = false;
    rewards.chargeAll = false;
    /* 充电 30 元及以上是付费权益，不参与「全部锁定」——
     * 否则查三连状态失败时会把付费用户的权益一起清掉。 */
    if (chargeUnlocksAll()) {
      rewards.sandbox = true;
      rewards.extend = true;
      rewards.triple = true;
      rewards.power = true;
      rewards.chargeAll = true;
    }
    rewards.ready = true;
    rewards.degraded = false;
    rewards.error = reason || 'locked';
    // 作者覆盖仍可生效（作者有权把自己调成已三连）
    if (window.ToyOwner && typeof window.ToyOwner.applyTo === 'function') {
      window.ToyOwner.applyTo(rewards);
    }
    window.dispatchEvent(new CustomEvent('toyrewards', { detail: rewards }));
    console.info('[ToyBridge] 全部锁定:', reason, '| 环境:', account.kind);
  }

  // 调试开关：?unlock=all 或 ?unlock=sandbox,extend
  var params = new URLSearchParams(location.search);
  var debugUnlock = params.get('unlock');
  if (debugUnlock) {
    var want = debugUnlock === 'all'
      ? ['sandbox', 'extend', 'triple', 'power']
      : debugUnlock.split(',').map(function (s) { return s.trim(); });
    want.forEach(function (k) { if (k in rewards) rewards[k] = true; });
    rewards.ready = true;
    rewards.degraded = true;
    rewards.error = 'debug-unlock';
    console.info('[ToyBridge] 调试解锁:', want.join(','));
    window.dispatchEvent(new CustomEvent('toyrewards', { detail: rewards }));
    return;
  }

  // 预览页 / 本地：SDK 写操作全被拒，读不到互动，直接全开。
  if (account.kind === 'preview' || account.kind === 'local') {
    openEverything(account.kind === 'preview' ? 'preview-page' : 'not-in-toy-container');
    return;
  }

  /* 正式版：先锁死，等 load() 读到真实三连状态再逐项解锁。
   *
   * 这里曾经是 openEverything('official-pending')，先全开再回落。
   * 那个设计有个致命问题：本 Toy 没有绑定视频，getVideoUserActions
   * 永远返回空，于是回落分支永远走不到，结果所有人都全功能开放。
   *
   * 现在改成默认锁定：宁可让作者自己也先看到锁着的界面，
   * 也不能对普通玩家白送功能。作者要调试就用 🔧 面板或 #root 覆盖。 */
  lockEverything('official-pending');

  /* ---------------------------------------------------------------------- */

  function asBool(v) {
    if (v === true || v === 1) return true;
    if (typeof v === 'number') return v > 0;
    return false;
  }

  // getVideoUserActions 返回结构在不同版本略有差异，这里做兼容提取。
  function pickAction(item, keys) {
    if (!item || typeof item !== 'object') return false;
    for (var i = 0; i < keys.length; i++) {
      if (asBool(item[keys[i]])) return true;
    }
    return false;
  }

  function normalizeActions(res) {
    // 期望：{ status:'ok', items:[{ bvid, liked, coin, favorite }] }
    var items = (res && (res.items || res.data || res.list)) || [];
    if (!Array.isArray(items)) items = [items];
    var target = null;
    for (var i = 0; i < items.length; i++) {
      var it = items[i];
      if (!it) continue;
      var id = it.bvid || it.bv || it.id;
      if (!id || id === TARGET_BVID) { target = it; break; }
    }
    if (!target) target = items[0] || {};
    return {
      liked: pickAction(target, ['liked', 'like', 'hasLike', 'has_like', 'isLiked']),
      // 投币数量：可能是 coin / coins / coinCount
      coined: asBool(target.coin) || asBool(target.coins) || asBool(target.coinCount) ||
              asBool(target.coin_count) || asBool(target.hasCoin),
      faved: pickAction(target, ['favorite', 'fav', 'faved', 'hasFav', 'has_favorite', 'isFavorite'])
    };
  }

  function normalizeRelation(res) {
    // 期望：{ status:'ok', data:{ followed:true } } 或 { followed:true }
    var d = (res && (res.data || res)) || {};
    return {
      followed: asBool(d.followed) || asBool(d.follow) || asBool(d.attended) ||
                asBool(d.attention) || asBool(d.isFollowed) || asBool(d.is_following)
    };
  }

  /* 充电 30 元及以上：解锁所有「三连 / 点赞 / 关注 / 投币 / 收藏」能解锁的权限。
   *
   * 判定依据是 ToyQuota 已经查到的充电档位（它按金额逐个价位查 SDK），
   * 不重复查一次，避免多打一轮接口。
   * 30 / 88 / 998 三档都算 —— 只要 ≥30 元，权益等同「全解锁」。
   */
  function chargeUnlocksAll() {
    try {
      if (!window.ToyQuota || typeof window.ToyQuota.status !== 'function') return false;
      var tier = window.ToyQuota.status().tier;
      return tier === 'charge30' || tier === 'charge88' || tier === 'charge998';
    } catch (e) { return false; }
  }

  function applyState() {
    var r = rewards.raw;
    // 点赞解锁沙箱
    rewards.sandbox = r.liked;
    // 投币解锁延长线
    rewards.extend = r.coined;
    // 三连（点赞+投币+收藏+关注）解锁 $shell 与超长辅助线
    rewards.triple = r.liked && r.coined && r.faved && r.followed;
    // 收藏提升挥杆力度
    rewards.power = r.faved;

    /* 充电 30 元及以上：一次性给全部四档权益，不需要玩家再点赞投币收藏关注。
     * 这是付费权益，优先级高于免费互动，所以在作者覆盖之前应用。 */
    if (chargeUnlocksAll()) {
      rewards.sandbox = true;
      rewards.extend = true;
      rewards.triple = true;
      rewards.power = true;
      rewards.chargeAll = true;
    } else {
      rewards.chargeAll = false;
    }

    // 作者覆盖：把作者手动设置的三连状态盖上去（不写存档）
    if (window.ToyOwner && typeof window.ToyOwner.applyTo === 'function') {
      window.ToyOwner.applyTo(rewards);
    }
  }

  function emit() {
    rewards.ready = true;
    window.dispatchEvent(new CustomEvent('toyrewards', { detail: rewards }));
    if (typeof window.onToyRewards === 'function') {
      try { window.onToyRewards(rewards); } catch (e) { /* 忽略 */ }
    }
    /* 三连状态变了就同步 AI 配额档位。
     * 放这里是因为所有奖励变更都走 emit()，不会漏。 */
    try { syncQuotaTier(); } catch (e) { /* 配额模块未加载时忽略 */ }
    console.info('[ToyBridge] 奖励状态:', JSON.stringify({
      raw: rewards.raw,
      sandbox: rewards.sandbox,
      extend: rewards.extend,
      triple: rewards.triple,
      power: rewards.power
    }));
  }

  function safe(promise, fallback) {
    return Promise.resolve(promise).catch(function (e) {
      // 307044 = 请求过于频繁（Toy 云存储/排行榜按 Toy 共享额度）
      // 这类错误要指数退避后重试，不能原样立刻重试，否则会把偶发限流放大成持续限流。
      if (e && (e.code === 307044 || e.code === '307044')) {
        console.warn('[ToyBridge] 触发频率限制 307044，稍后重试');
        return backoffRetry(promise, 1).catch(function () { return fallback; });
      }
      console.warn('[ToyBridge] 调用失败:', e && e.message);
      return fallback;
    });
  }

  // 指数退避重试：1s → 2s → 4s，最多 3 次
  function backoffRetry(fn, attempt) {
    var MAX = 3;
    if (attempt > MAX) return Promise.reject(new Error('307044 限流重试已用尽'));
    var delay = Math.pow(2, attempt - 1) * 1000;
    return new Promise(function (resolve, reject) {
      setTimeout(function () {
        Promise.resolve(typeof fn === 'function' ? fn() : fn)
          .then(resolve)
          .catch(function (e) {
            if (e && (e.code === 307044 || e.code === '307044')) {
              backoffRetry(fn, attempt + 1).then(resolve, reject);
            } else {
              reject(e);
            }
          });
      }, delay);
    });
  }

  function load() {
    var tasks = [];

    // 1) 视频互动：点赞 / 投币 / 收藏
    //    返回值决定「视频是否已绑定」。
    //    未绑定 → 锁定（不能白送功能）；已绑定 → 按真实三连状态解锁。
    tasks.push(
      safe(TOY.getVideoUserActions({ videos: [TARGET_BVID] }), null).then(function (res) {
        var ok = res && (!res.status || res.status === 'ok');
        var items = ok && ((res.items || res.data || res.list) || []);
        if (!ok || (Array.isArray(items) && items.length === 0)) {
          // 视频未绑定 / 接口不可用 → 锁定，不放开
          account.videoBound = false;
          rewards.error = (res && res.status) || 'video-not-bound';
          return;
        }
        account.videoBound = true;
        var a = normalizeActions(res);
        rewards.raw.liked = a.liked;
        rewards.raw.coined = a.coined;
        rewards.raw.faved = a.faved;
      })
    );

    // 2) 关注作者
    if (typeof TOY.getAuthorRelation === 'function') {
      tasks.push(
        safe(TOY.getAuthorRelation(), null).then(function (res) {
          if (!res || (res.status && res.status !== 'ok')) return;
          rewards.raw.followed = normalizeRelation(res).followed;
        })
      );
    }

    Promise.all(tasks).then(function () {
      // 视频没绑 → 锁定
      if (!account.videoBound) {
        lockEverything(rewards.error || 'video-not-bound');
        return;
      }
      // 视频已绑 → 按三连真实状态回落
      rewards.openAll = false;
      applyState();
      emit();
    }).catch(function (e) {
      // 异常同样锁定，不能因为报错就全开
      rewards.error = (e && e.message) || 'unknown';
      lockEverything('load-failed');
    });
  }

  // 对外：允许 UI 主动刷新
  window.ToyBridge = {
    bvid: TARGET_BVID,
    rewards: rewards,
    account: account,
    inContainer: inContainer,

    /* ---------------- 共享存档：保存 AI 配置 ----------------
       用 Toy 的「共享存档」(getSharedStorage/setSharedStorage) 存 API Key：
         - 共享存档按 storageId 归属，同一玩家在不同 Toy 之间可延续
         - Key 先用 toy-crypto.js 的辗转计数混淆，再写入
         - 不经过任何开发者服务器
       storageId 必须是 st_ + 16 位小写字母数字（SDK 正则 /^st_[a-z0-9]{16}$/）。
    */
    STORAGE_ID: 'st_ncpucfzrwk4u9liv',
    CLOUD_KEY: 'ai_cfg_v1',

    // 内部：读共享存档里的原始配置
    _readShared: function () {
      if (!inContainer || typeof TOY.getSharedStorage !== 'function') {
        return Promise.resolve(null);
      }
      return safe(TOY.getSharedStorage(this.STORAGE_ID, [this.CLOUD_KEY]), null).then(function (res) {
        if (!res) return null;
        var raw = res[window.ToyBridge.CLOUD_KEY];
        if (!raw) return null;
        try {
          var obj = JSON.parse(raw);
          // 解密 Key
          if (obj.k && window.ToyCrypto) {
            try { obj.apiKey = window.ToyCrypto.decrypt(obj.k); } catch (e) {
              console.warn('[ToyBridge] Key 解密失败，忽略云端配置');
              return null;
            }
          }
          return obj;
        } catch (e) {
          console.warn('[ToyBridge] 共享存档配置解析失败');
          return null;
        }
      });
    },

    loadAiConfig: function () {
      return this._readShared();
    },

    saveAiConfig: function (cfg) {
      if (!inContainer || typeof TOY.setSharedStorage !== 'function') {
        return Promise.resolve(false);
      }
      if (!cfg || !cfg.apiKey) return Promise.resolve(false);
      if (!window.ToyCrypto) {
        console.warn('[ToyBridge] toy-crypto.js 未加载，无法加密 Key');
        return Promise.resolve(false);
      }

      var payload = {};
      payload[this.CLOUD_KEY] = JSON.stringify({
        provider: cfg.provider,
        protocol: cfg.protocol,
        baseUrl: cfg.baseUrl,
        model: cfg.model,
        k: window.ToyCrypto.encrypt(cfg.apiKey),   // 密文，字段名缩短以省空间
        t: Date.now()
      });

      return safe(TOY.setSharedStorage(this.STORAGE_ID, payload), null)
        .then(function () { return true; })
        .catch(function () { return false; });
    },

    clearAiConfig: function () {
      if (!inContainer || typeof TOY.removeSharedStorage !== 'function') {
        return Promise.resolve(false);
      }
      return safe(TOY.removeSharedStorage(this.STORAGE_ID, [this.CLOUD_KEY]), null)
        .then(function () { return true; })
        .catch(function () { return false; });
    },

    refresh: function () {
      // 预览页 / 本地：读不到互动，保持全开即可
      if (account.kind === 'preview' || account.kind === 'local') {
        openEverything(account.kind === 'preview' ? 'preview-page' : 'not-in-toy-container');
        return Promise.resolve(rewards);
      }
      rewards.ready = false;
      return new Promise(function (resolve) {
        var handler = function () {
          window.removeEventListener('toyrewards', handler);
          resolve(rewards);
        };
        window.addEventListener('toyrewards', handler);
        load();
      });
    },
    /* 供 UI 调用：跳转到三连检测视频
     *
     * 按 26.12.16 新规：Toy 内不能跳站外网页，跳视频必须走 toy.navigate。
     * 所以这里不再用 window.open 兜底 —— 那个路径现在会被平台拦截，
     * 表现是「点了没反应」。拿不到 navigate 就明确告诉用户去 App 内打开。 */
    openVideo: function () {
      try {
        if (typeof TOY.navigate === 'function') {
          TOY.navigate({ type: 'video', id: TARGET_BVID }).catch(function (e) {
            console.warn('[Toy] navigate video 失败:', e && e.message);
          });
          return true;
        }
      } catch (e) { /* 落到下面 */ }

      // 没有 SDK（普通网页调试）：开新标签
      if (!inContainer) {
        try {
          window.open('https://www.bilibili.com/video/' + TARGET_BVID, '_blank', 'noopener');
          return true;
        } catch (e) {}
      }

      // 容器内但无 navigate：给可见提示，不要静默失败
      try {
        if (typeof toast === 'function') {
          toast('请在 B站 App 内打开本 Toy 后点击');
        }
      } catch (e) {}
      return false;
    }
  };

  bindChargeWatch();
  load();
})();
