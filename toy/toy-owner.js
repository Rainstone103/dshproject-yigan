/* ==========================================================================
 * toy-owner.js — 作者特权：三连 / 充电状态模拟
 *
 * 目的：作者需要在不取消真实点赞的情况下，验证「未三连 / 已三连」两种
 * 界面表现。本模块只改内存里的状态，不写任何存档，刷新即还原。
 *
 * 两层入口：
 *   1. 玩家是作者本人 → 主页多一个「作者」按钮，点开是可视化开关
 *   2. #root 之后 → 终端里直接敲 like=1 / coin=0 / all=1 / elec=1 等
 *
 * 注意：这是本地模拟，不伪造真实互动数据。
 * 真实的点赞/投币/收藏/关注仍然由 ToyBridge 向平台查询；
 * 这里只是在查询结果之上盖一层「作者手动覆盖」，用于调试。
 * ========================================================================== */
(function () {
  'use strict';

  var OVERRIDE_KEY = 'yigan.owner.override.v1';
  /* 作者 toyOpenId 记录键（作者校准后写入，用于跨设备识别） */
  var OPENID_KEY = 'yigan.owner.openid.v1';

  /* 当前登录账号信息 */
  var loginMid = '';
  var metaAuthorMid = '';
  var currentOpenId = '';
  var currentNick = '';
  /* 环境诊断信息 */
  var envHost = '', envPath = '', envHasMeta = false;

  /* 覆盖状态。null = 不覆盖，跟随真实值；true/false = 强制 */
  var ov = {
    like: null,
    coin: null,
    star: null,     // 收藏
    follow: null,   // 关注
    elec: null      // 充电
  };

  /* 是否已确认是作者本人 */
  var isOwner = false;
  /* 作者身份来源：'uid' | 'manual' | null */
  var ownerSource = null;

  /* 作者账号信息（发布时已确认 uid 1510143749 / -花雨桐-） */
  var OWNER_UID = '1510143749';
  var OWNER_NAME = '-花雨桐-';

  /* ---------------- 覆盖状态持久化 ----------------
   *
   * 作者用 $shell 调 `owner like=1` 这类命令改的是内存里的 ov，
   * 刷新一次就丢，作者每次进游戏都得重设一遍。
   * 这里把 ov 落到 localStorage，启动时读回来。
   *
   * 只存作者自己的覆盖，不影响真实玩家 —— 非作者即使伪造这条记录，
   * applyTo 也只改「奖励门」的显示，不会绕过平台的充电校验。
   */
  function saveOverride() {
    try {
      var any = hasAny();
      if (!any) {
        localStorage.removeItem(OVERRIDE_KEY);
        return;
      }
      localStorage.setItem(OVERRIDE_KEY, JSON.stringify(ov));
    } catch (e) { /* 隐私模式下 localStorage 可能不可写，忽略 */ }
  }

  function loadOverride() {
    try {
      var raw = localStorage.getItem(OVERRIDE_KEY);
      if (!raw) return;
      var o = JSON.parse(raw);
      if (!o || typeof o !== 'object') return;
      ['like', 'coin', 'star', 'follow', 'elec'].forEach(function (k) {
        if (o[k] === true || o[k] === false) ov[k] = o[k];
      });
    } catch (e) { /* 坏数据就当没有 */ }
  }

  function emit() {
    // 先同步把覆盖盖到现有奖励上，让调用方立刻读到新状态
    if (window.ToyRewards && typeof applyTo === 'function') {
      applyTo(window.ToyRewards);
      window.dispatchEvent(new CustomEvent('toyrewards', { detail: window.ToyRewards }));
    }
    window.dispatchEvent(new CustomEvent('toyownerchange', { detail: snapshot() }));
    // 再异步向平台刷新真实值（覆盖会在回调里再次生效）
    if (window.ToyBridge && typeof window.ToyBridge.refresh === 'function') {
      try { window.ToyBridge.refresh(); } catch (e) { /* ignore */ }
    }
  }

  function snapshot() {
    return {
      isOwner: isOwner,
      source: ownerSource,
      loginMid: loginMid,
      authorMid: metaAuthorMid || authorMidOf(),
      override: { like: ov.like, coin: ov.coin, star: ov.star, follow: ov.follow, elec: ov.elec },
      active: hasAny()
    };
  }

  function hasAny() {
    return ov.like !== null || ov.coin !== null || ov.star !== null ||
           ov.follow !== null || ov.elec !== null;
  }

  /* ---------------- 作者身份识别 ----------------
   *
   * 多路判定，从强到弱，任一命中即为作者：
   *
   *   1. DedeUserID Cookie === author_mid
   *      B站主站登录 Cookie，官方 toy-host.js 的 Vo() 就用它判身份。
   *      注意：它可能是 HttpOnly，跨域 iframe 里读不到 —— 所以不能只靠它。
   *
   *   2. toy.getUserProfile() 的 toyOpenId 与作者曾记录的值一致
   *      平台 API，一定能拿到（只要不是预览页）。
   *      作者第一次访问时把自己的 toyOpenId 记到 localStorage；
   *      但这里有个问题：如果作者从没来过，就没有记录。
   *
   *   3. 昵称 === 作者昵称
   *      平台 API 返回 nickname，可与作者昵称比对。可被冒用，
   *      但这只是调试入口（root 仍需 TOTP），风险可接受。
   *
   *   4. 预览页 / 本地开发
   *      视为作者，方便调试。
   *
   * 关键：正式环境下如果全部落空，就锁定 —— 绝不因为「读不到」
   * 而放开。这是上一版的 bug：域名判断失败 → 所有人都成了作者。
   */
  function readLoginMid() {
    try {
      var m = /(?:^|;\s*)DedeUserID=(\d+)/.exec(document.cookie || '');
      return m ? m[1] : '';
    } catch (e) {
      return '';
    }
  }

  function detectOwner(envOverride) {
    var path = '', host = '';
    if (envOverride && typeof envOverride === 'object') {
      path = envOverride.path || '';
      host = envOverride.host || '';
    } else {
      try { path = location.pathname || ''; } catch (e) {}
      try { host = location.hostname || ''; } catch (e) {}
    }

    /* 环境判定不能看域名。
     * Toy 有 shell 渲染模式，内容可能从 bilibilitoy.com 加载，
     * hostname 不是 bilibili.com。改用平台注入的 __TOY_META__。 */
    var hasMeta = false;
    try {
      var mm = window.__TOY_META__;
      hasMeta = !!(mm && mm.toy_id);
    } catch (e) {}

    var previewPath = /^\/toy\/preview(?:\/|$)/.test(path);
    var toyPath = /^\/toy\/[A-Za-z0-9_-]+\//.test(path);

    isOwner = false;
    ownerSource = null;

    var mid = readLoginMid();
    var authorMid = authorMidOf();
    loginMid = mid;
    metaAuthorMid = authorMid;
    envHost = host;
    envPath = path;
    envHasMeta = hasMeta;

    // 本地开发
    if (!hasMeta && !toyPath && !previewPath) {
      isOwner = true;
      ownerSource = 'local';
      emit();
      return Promise.resolve(true);
    }

    // 预览页：只有作者能进
    if (previewPath) {
      isOwner = true;
      ownerSource = 'preview';
      emit();
      return Promise.resolve(true);
    }

    /* ---- 正式环境判定 ----
     *
     * Cookie 能读到 mid 时，它是权威依据，一锤定音：
     *   等于作者 mid  → 作者
     *   不等于        → 确定的非作者，直接返回，不再用昵称兜底
     *                   （否则改了昵称就能冒充作者）
     *
     * 只有 Cookie 读不到（HttpOnly / 跨域 iframe）时，
     * 才退到平台 API：toyOpenId 记录 → 昵称比对。
     */
    if (mid) {
      if (authorMid && mid === authorMid) {
        isOwner = true;
        ownerSource = 'mid';
        emit();
        return Promise.resolve(true);
      }
      ownerSource = 'other-user';
      emit();
      return Promise.resolve(false);
    }

    // Cookie 读不到：走平台 API
    return Promise.resolve()
      .then(function () {
        var TOY = window.toy;
        if (!TOY || typeof TOY.getUserProfile !== 'function') return null;
        return TOY.getUserProfile();
      })
      .then(function (p) {
        if (!p) {
          ownerSource = 'anonymous';
          return false;
        }
        var oid = p.toyOpenId || p.toy_open_id || '';
        var nick = p.nickname || p.uname || p.name || '';
        currentOpenId = oid;
        currentNick = nick;

        // toyOpenId 与作者曾记录的一致
        var known = readKnownOpenId();
        if (oid && known && oid === known) {
          isOwner = true;
          ownerSource = 'openid';
          return true;
        }

        // 昵称与作者昵称一致
        if (nick && String(nick).trim() === OWNER_NAME) {
          isOwner = true;
          ownerSource = 'nickname';
          return true;
        }

        ownerSource = 'anonymous';
        return false;
      })
      .catch(function () {
        ownerSource = 'anonymous';
        return false;
      });
  }

  /* 作者校准：把自己的 toyOpenId 记为作者标识。
     只有在已经通过昵称或 Cookie 认出的情况下才允许调用，
     避免任意用户自封作者。 */
  function claimOwner() {
    if (!isOwner) {
      return { ok: false, msg: '当前账号未通过作者校验' };
    }
    if (!currentOpenId) {
      return { ok: false, msg: '平台未返回账号标识，无法记录' };
    }
    writeKnownOpenId(currentOpenId);
    return { ok: true, msg: '已记住本账号（' + currentOpenId.slice(0, 10) + '…）' };
  }

  function readKnownOpenId() {
    try { return localStorage.getItem(OPENID_KEY) || ''; } catch (e) { return ''; }
  }
  function writeKnownOpenId(v) {
    try { localStorage.setItem(OPENID_KEY, String(v)); } catch (e) {}
  }

  /* 作者 mid：从 __TOY_META__ 直接读 */
  function authorMidOf() {
    try {
      var m = window.__TOY_META__;
      if (m && m.author_mid) return String(m.author_mid);
    } catch (e) {}
    return OWNER_UID;
  }

  /* 对外暴露 authorMid() */
  function authorMid() {
    return authorMidOf();
  }

  /* ---------------- 应用到奖励状态 ----------------
   * ToyBridge 算出真实值后调用本函数，把覆盖盖上去。
   *
   * 两种模式都要处理：
   *   1. 三连门槛模式（视频已绑定）—— 按 raw 重算四档
   *   2. 全功能开放模式（openAll）—— 必须让覆盖能把它关掉，
   *      否则作者想验证「未三连」的界面就永远看不到。
   *      一旦作者主动覆盖，就把 openAll 让位给真实判定。
   */
  function applyTo(rewards) {
    if (!rewards) return rewards;
    if (!hasAny()) return rewards;

    var raw = rewards.raw || (rewards.raw = {});
    if (ov.like !== null) raw.liked = ov.like;
    if (ov.coin !== null) raw.coined = ov.coin;
    if (ov.star !== null) raw.faved = ov.star;
    if (ov.follow !== null) raw.followed = ov.follow;

    // 作者显式覆盖后，不再享受「全开」兜底，按覆盖值算
    rewards.openAll = false;
    rewards.overridden = true;

    rewards.sandbox = !!raw.liked;
    rewards.extend = !!raw.coined;
    rewards.triple = !!(raw.liked && raw.coined && raw.faved && raw.followed);
    rewards.power = !!raw.faved;
    if (ov.elec !== null) rewards.elec = ov.elec;

    return rewards;
  }

  /* ---------------- 命令解析 ----------------
   * 支持：
   *   like=1 like=0
   *   coin=1 coin=0
   *   star=1 star=0
   *   follow=1 follow=0
   *   elec=1 elec=0
   *   all=1 all=0
   * 也接受 -1 / +1 之类的简写？
   *   不。明确用 =1 / =0，避免歧义。
   */
  var ALIAS = {
    like: 'like', liked: 'like', 赞: 'like', 点赞: 'like',
    coin: 'coin', coins: 'coin', 币: 'coin', 投币: 'coin',
    star: 'star', fav: 'star', favorite: 'star', 藏: 'star', 收藏: 'star',
    follow: 'follow', sub: 'follow', 关注: 'follow',
    elec: 'elec', charge: 'elec', 电: 'elec', 充电: 'elec',
    all: 'all', 全部: 'all', 三连: 'all'
  };

  function parseBool(v) {
    var s = String(v).trim().toLowerCase();
    if (s === '1' || s === 'true' || s === 'on' || s === 'yes' || s === '是') return true;
    if (s === '0' || s === 'false' || s === 'off' || s === 'no' || s === '否') return false;
    return undefined;
  }

  /* 返回 { ok, msg } */
  function run(cmd) {
    var m = String(cmd || '').trim().match(/^([a-zA-Z\u4e00-\u9fa5]+)\s*=\s*(\S+)$/);
    if (!m) {
      return { ok: false, msg: '用法：like=1 | coin=0 | star=1 | follow=0 | elec=1 | all=0' };
    }
    var key = ALIAS[m[1].toLowerCase()];
    if (!key) {
      return { ok: false, msg: '未知项：' + m[1] + '（可用 like/coin/star/follow/elec/all）' };
    }
    var val = parseBool(m[2]);
    if (val === undefined) {
      return { ok: false, msg: '值只能是 1 或 0' };
    }

    if (key === 'all') {
      ov.like = val; ov.coin = val; ov.star = val; ov.follow = val; ov.elec = val;
    } else {
      ov[key] = val;
    }
    saveOverride();
    emit();

    var names = { like: '点赞', coin: '投币', star: '收藏', follow: '关注', elec: '充电', all: '全部' };
    return { ok: true, msg: names[key] + ' = ' + (val ? '1（已开启）' : '0（已取消）') };
  }

  function clear() {
    ov.like = ov.coin = ov.star = ov.follow = ov.elec = null;
    saveOverride();
    // 覆盖撤销后，把「全开」兜底还回去（若本环境本来是全开的）
    if (window.ToyRewards) {
      window.ToyRewards.overridden = false;
      if (window.ToyRewards.openAll !== true && window.ToyBridge &&
          typeof window.ToyBridge.refresh === 'function') {
        try { window.ToyBridge.refresh(); } catch (e) { /* ignore */ }
      }
    }
    emit();
  }

  /* 当前状态的可读文本，供终端 status 使用 */
  function describe() {
    function f(v) { return v === null ? '跟随真实' : (v ? '1' : '0'); }
    return 'like=' + f(ov.like) + ' coin=' + f(ov.coin) + ' star=' + f(ov.star) +
           ' follow=' + f(ov.follow) + ' elec=' + f(ov.elec);
  }

  window.ToyOwner = {
    get isOwner() { return isOwner; },
    get source() { return ownerSource; },
    get override() { return ov; },
    get active() { return hasAny(); },
    get loginMid() { return loginMid; },
    get authorMid() { return metaAuthorMid || authorMidOf(); },
    get openId() { return currentOpenId; },
    get nick() { return currentNick; },
    get env() { return { host: envHost, path: envPath, hasMeta: envHasMeta }; },
    detect: detectOwner,
    claim: claimOwner,
    applyTo: applyTo,
    run: run,
    clear: clear,
    describe: describe,
    snapshot: snapshot,
    OWNER_UID: OWNER_UID,
    OWNER_NAME: OWNER_NAME
  };

  // 启动时先恢复上次的作者覆盖，再识别身份
  loadOverride();
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', function () { detectOwner(); });
  } else {
    detectOwner();
  }
})();
