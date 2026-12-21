/* ==========================================================================
 * toy-quota.js — AI 局数配额（按玩家分档）
 *
 * 花的是作者的钱，所以按「局」限流，而不是按调用次数：
 *
 *   游客         每天 1 局
 *   三连         每天 2 局
 *   充电 6 元    每天 3 局
 *   充电 30 元+  不限
 *
 * 为什么按局而不是按次数：
 *   · 玩家能理解「今天还能玩 2 局」，理解不了「还剩 87 次调用」
 *   · 一局的调用量随杆数波动很大（8球 40~130 次，斯诺克 70~250 次），
 *     按次数限制会让快打完的玩家突然被切断，体验很差
 *   · 按局限制预算可预测：游客最多 1 局 ≈ 130 次调用
 *
 * 局内调用次数按模式和档位设上限（详见 MODE_BASE 与 TIERS），
 * 防止某局因 bug 死循环把预算烧光。
 *
 * 计数存在 localStorage，按本地日期分桶，跨天自动重置。
 * 为什么不用云存档：云存档有频率限制，且配额是体验优化不是计费凭证，
 * 被绕过不影响资金安全（真正的兜底是发布后台的每日总次数）。
 * ========================================================================== */
(function (global) {
  'use strict';

  var KEY = 'yigan:ai-quota';

  /* ---------- 单局调用上限 ----------
   *
   * 基准 = 「5 次沙箱模式」下的理论最高调用次数。
   *
   * 每杆最多 8 次调用（askModelWithSandbox 的 maxCalls = limit + 3）：
   *   1 次初始方案 + 最多 5 次沙箱验证 + 2 次修正/重试
   *   沙箱预算按回合重置，所以每杆都能吃满 8 次。
   *
   * 每局杆数上限按「最坏情况」估：目标球数 × 2（进 + 不进重打）+ 6 杆犯规余量。
   *
   *   8球     15 球 → 36 杆 → 288 次
   *   9球      9 球 → 24 杆 → 192 次
   *   10球    10 球 → 26 杆 → 208 次
   *   轮转    15 球 → 36 杆 → 288 次
   *   斯诺克  21 球 → 48 杆 → 384 次
   *
   * 再按档位加余量：
   *   游客 / 三连     120%
   *   充电 6 元       150%
   *   充电 30 元以上  不限
   */
  var PER_SHOT_CALLS = 8;        // limit + 3

  /* 每个模式的基准调用数（5 次沙箱下的理论最高值） */
  var MODE_BASE = {
    '8ball':    288,
    '9ball':    192,
    '10ball':   208,
    'rotation': 288,
    'snooker':  384
  };

  /* 取基准。未知模式按 8球 算，避免漏配时无上限。 */
  function baseForMode(mode) {
    if (!mode) return MODE_BASE['8ball'];
    // snooker6 是 6 红球版，杆数少很多，但保守起见仍按 snooker 算
    if (mode === 'snooker6') return MODE_BASE['snooker'];
    return MODE_BASE[mode] || MODE_BASE['8ball'];
  }

  /* 配额分档。
   *
   *   games     每天局数
   *   gamesWeek 每周局数（null = 不设周限）
   *   callRatio 单局调用倍数
   *
   * 游客和三连有周限，充电档没有 —— 付费用户不需要再被周限约束。
   * 日限和周限同时生效，任一打满就降级到本地算法。 */
  var TIERS = {
    /* 游客：每周 2 局；官方模型调用次数按沙箱基础值 1.0 倍（无加成） */
  guest:     { games: 1,        gamesWeek: 2,    callRatio: 1.0,      label: '游客' },
    triple:    { games: 2,        gamesWeek: 12,   callRatio: 1.2,      label: '三连' },
    charge6:   { games: 3,        gamesWeek: null, callRatio: 1.5,      label: '充电 6 元' },
    charge30:  { games: Infinity, gamesWeek: null, callRatio: Infinity, label: '充电 30 元' },
    charge88:  { games: Infinity, gamesWeek: null, callRatio: Infinity, label: '充电 88 元' },
    charge998: { games: Infinity, gamesWeek: null, callRatio: Infinity, label: '充电 998 元' }
  };

  /* 绝对上限覆盖表：某些「模式 × 档位」组合用固定值，不走比例计算。
   *
   * 斯诺克 6 元档 = 488。按 384 × 1.5 会算出 576，但那超过了
   * 平台单日额度的合理占比；488 是手调的定值。
   * 键格式：'模式|档位'。 */
  var CAP_OVERRIDE = {
    'snooker|charge6': 488,
    'snooker6|charge6': 488
  };

  /* 算某模式某档位的单局调用上限 */
  function capFor(mode, tierKey) {
    var t = TIERS[tierKey] || TIERS.guest;
    if (t.callRatio === Infinity) return Infinity;

    var key = mode + '|' + tierKey;
    if (Object.prototype.hasOwnProperty.call(CAP_OVERRIDE, key)) {
      return CAP_OVERRIDE[key];
    }
    return Math.ceil(baseForMode(mode) * t.callRatio);
  }

  /* 充电金额 → 档位。
   * 30 元及以上不限局数；88 元档额外放宽极限难度（4 局/周）。
   * 中间档（18/50/128/238/288/588）都归到相邻的已定义档位。 */
  function tierForCharge(fen) {
    if (fen >= 99800) return 'charge998';
    if (fen >= 8800) return 'charge88';
    if (fen >= 3000) return 'charge30';
    if (fen > 0) return 'charge6';
    return null;
  }

  var tier = 'guest';
  var mem = null;          // { day, gamesUsed, week, weekUsed }
  var gameActive = false;  // 当前是否在 AI 对局中
  var gameOfficial = false;// 本局是否允许用官方模型
  var gameCalls = 0;       // 本局已调用次数（安全阀用）
  var listeners = [];

  /* ---------- 日期桶 ---------- */

  function today() {
    var d = new Date();
    return d.getFullYear() + '-' + (d.getMonth() + 1) + '-' + d.getDate();
  }

  /* 周桶的键：取「本周一」的日期。
   *
   * 用周一而不是周日，符合中文语境的「这周」。
   * 算法：getDay() 周日是 0，需要特殊处理成 7，再往前退。
   *
   * 注意跨年：12 月 30 日（周一）算 2025 年最后一周，
   * 1 月 1 日归入同一周 —— 用日期字符串做键天然处理了这点，
   * 不需要 ISO 周编号那套复杂逻辑。 */
  function weekKey() {
    var d = new Date();
    var day = d.getDay();          // 0=周日 1=周一 ... 6=周六
    var back = day === 0 ? 6 : day - 1;   // 距本周一几天
    var monday = new Date(d.getFullYear(), d.getMonth(), d.getDate() - back);
    return monday.getFullYear() + '-' + (monday.getMonth() + 1) + '-' + monday.getDate();
  }

  function load() {
    var d = today();
    var w = weekKey();
    var raw = null;
    try { raw = JSON.parse(localStorage.getItem(KEY) || 'null'); } catch (e) {}

    mem = {
      // 日桶：跨天归零
      day: d,
      gamesUsed: (raw && raw.day === d) ? (Number(raw.gamesUsed) || 0) : 0,
      // 周桶：跨周归零，跨天不动
      week: w,
      weekUsed: (raw && raw.week === w) ? (Number(raw.weekUsed) || 0) : 0,
      // 未转正局累计的调用次数，跨天也保留（否则可以靠改日期清零）
      pendingCalls: Number(raw && raw.pendingCalls) || 0,
      // Low/High/Max 档位本周已用次数（跨周归零）
      thinkLow: (raw && raw.week === w) ? (Number(raw.thinkLow) || 0) : 0,
      thinkHigh: (raw && raw.week === w) ? (Number(raw.thinkHigh) || 0) : 0,
      thinkMax: (raw && raw.week === w) ? (Number(raw.thinkMax) || 0) : 0,
      // 专家难度本周已用局数
      masterUsed: (raw && raw.week === w) ? (Number(raw.masterUsed) || 0) : 0,
      // 极限难度本周已用局数
      exhardUsed: (raw && raw.week === w) ? (Number(raw.exhardUsed) || 0) : 0
    };
    return mem;
  }

  function save() {
    try { localStorage.setItem(KEY, JSON.stringify(mem)); } catch (e) {}
  }

  function emit() {
    var st = status();
    listeners.forEach(function (fn) {
      try { fn(st); } catch (e) {}
    });
  }

  /* ---------- 状态 ---------- */

  function status() {
    if (!mem) load();
    var t = TIERS[tier] || TIERS.guest;
    var unlimited = t.games === Infinity;
    var left = unlimited ? Infinity : Math.max(0, t.games - mem.gamesUsed);

    // 周限：null 表示不设
    var hasWeek = t.gamesWeek != null && t.gamesWeek !== Infinity;
    var weekLeft = hasWeek ? Math.max(0, t.gamesWeek - mem.weekUsed) : Infinity;

    return {
      tier: tier,
      label: t.label,
      gamesPerDay: t.games,
      gamesUsed: mem.gamesUsed,
      gamesLeft: left,
      unlimited: unlimited,

      gamesPerWeek: hasWeek ? t.gamesWeek : null,
      weekUsed: mem.weekUsed,
      weekLeft: weekLeft,
      weekExhausted: hasWeek && weekLeft === 0,

      // 日限或周限任一打满，都算用完
      exhausted: (!unlimited && left === 0) || (hasWeek && weekLeft === 0),
      dayExhausted: !unlimited && left === 0,

      // 未转正局累计的调用次数
      pendingCalls: mem.pendingCalls,
      // 当前这局是否可用官方模型
      gameActive: gameActive,
      gameOfficial: gameOfficial,
      gameCalls: gameCalls
    };
  }

  /* ---------- 开局 / 结束 ----------
   *
   * 计费规则（防止「开局→调一次→退出→再开局」无限白嫖）：
   *
   *   · 开局先进入「试用态」，不立刻扣局数
   *   · 打满 2 回合（换手两次）→ 立刻转正，扣 1 局
   *   · 没到 2 回合就退出 → 不扣局，但本局的 AI 调用次数累计到
   *     「未转正调用池」，下次开局继续算，直到累计够一局的量
   *
   * 「累计够一局」的判定：未转正调用数 ≥ 本局调用上限。
   * 这样即使玩家反复开局-退出，只要累计消耗了一局的量，
   * 就相当于用掉了一局，无法绕过。 */

  var TRIAL_TURNS = 2;        // 打满几回合算一局
  var gameCallCap = 0;        // 本局调用上限，开局时算好
  var gameNeed = 1;           // 本局要扣几份额度（双官方 LLM = 2）

  /* 当前档位还能打几局（取日限和周限的较小值） */
  function quotaLeft(t) {
    t = t || TIERS[tier] || TIERS.guest;
    var dayLeft = t.games === Infinity ? Infinity : Math.max(0, t.games - mem.gamesUsed);
    var hasWeek = t.gamesWeek != null && t.gamesWeek !== Infinity;
    var weekLeft = hasWeek ? Math.max(0, t.gamesWeek - mem.weekUsed) : Infinity;
    return Math.min(dayLeft, weekLeft);
  }
  var gameTurns = 0;          // 本局已换手次数
  var gameCharged = false;    // 本局是否已扣局数
  // pendingCalls 存在 mem.pendingCalls 里，跨会话保留

  /* 开一局 AI 对局。
   * 返回 true 表示本局可用官方模型，false 表示只能用本地算法。
   * 注意：无论返回什么，游戏都要照常开 —— 只是 AI 走哪条路径的区别。
   *
   * 第二参数 wantThink 是玩家选的思考档位（none/low/high/max）。
   * 返回值通过 getThinkLevel() 读取实际生效的档位（可能被降级）。 */
  function beginGame(mode, wantThink, need) {
    if (!mem) load();
    // 跨天或跨周都要重新载入，避免用旧桶计数
    if (mem.day !== today() || mem.week !== weekKey()) load();

    var t = TIERS[tier] || TIERS.guest;
    var unlimited = t.games === Infinity;
    var hasWeek = t.gamesWeek != null && t.gamesWeek !== Infinity;

    // 本局要扣几份额度。双官方 LLM = 2，其余 = 1。
    gameNeed = Math.max(1, Number(need) || 1);

    gameActive = true;
    gameCalls = 0;
    gameTurns = 0;
    gameCharged = false;
    gameThinkLevel = 'none';

    /* 算本局调用上限：走 capFor，它会先看绝对覆盖表再按比例算。
     * 30 元以上档 callRatio 是 Infinity，capFor 直接返回 Infinity。 */
    gameCallCap = capFor(mode, tier);

    /* 上一次没打完就退出，遗留的调用次数要先还账。
     * 如果累计已经够一局，这次开局就先扣一局。 */
    if (mem.pendingCalls > 0 && gameCallCap !== Infinity && mem.pendingCalls >= gameCallCap) {
      if (!unlimited && mem.gamesUsed < t.games && (!hasWeek || mem.weekUsed < t.gamesWeek)) {
        mem.gamesUsed++;
        if (hasWeek) mem.weekUsed++;
        mem.pendingCalls = 0;
        save();
      }
    }

    if (unlimited && !hasWeek) {
      gameOfficial = true;
      emit();
      return true;
    }

    // 额度不够本局所需份数 → 降级
    if (quotaLeft(t) < gameNeed) {
      gameOfficial = false;
      emit();
      return false;
    }

    /* 注意：这里不再立刻扣局数。
     * 局数要等打满 TRIAL_TURNS 回合才扣（见 noteTurn）。
     * 但「本局可用官方模型」要现在决定，否则 AI 无法思考。 */
    gameOfficial = true;

    /* 占用思考档位额度。可能被降级（游客 High/Max 直接降到 low）。
     * 实际生效的档位通过 getThinkLevel() 读。 */
    takeThink(wantThink || 'none');

    emit();
    return true;
  }

  /* 本局实际生效的思考档位 */
  function getThinkLevel() { return gameThinkLevel; }

  /* 换手时调用。打满 TRIAL_TURNS 回合就立刻扣一局。
   * 只扣一次，重复调用无副作用。 */
  function noteTurn() {
    if (!gameActive || gameCharged) return;
    gameTurns++;
    if (gameTurns < TRIAL_TURNS) return;

    var t = TIERS[tier] || TIERS.guest;
    var unlimited = t.games === Infinity;
    var hasWeek = t.gamesWeek != null && t.gamesWeek !== Infinity;

    // 无限档不需要扣
    if (unlimited && !hasWeek) {
      gameCharged = true;
      mem.pendingCalls = 0;
      return;
    }

    /* 按本局所需份数扣。双官方 LLM 的局要扣 2 份。
     * 额度不够 2 份时只扣现有的，避免扣成负数。 */
    var canPay = quotaLeft(t);
    if (canPay <= 0) {
      gameOfficial = false;
      gameCharged = true;
      return;
    }
    var pay = Math.min(gameNeed, canPay);
    if (!unlimited) mem.gamesUsed += pay;
    if (hasWeek) mem.weekUsed += pay;
    gameCharged = true;
    mem.pendingCalls = 0;
    save();
    emit();
  }

  /* ---------- 平台上限中断的补偿 ----------
   *
   * 玩家正用道具卡或免费额度打一局，中途平台返回
   * up_quota_exceeded（每日总次数用完），这一局打不完了。
   * 这不是玩家的错，所以：
   *   1. 返还用掉的道具卡 / 思考额度 / 已扣局数
   *   2. 补一点积分当歉意
   *
   * 补偿标准：
   *   游客 / 三连   50 积分
   *   充电 6 元     300 积分
   *   充电 30 元+   800 积分
   *
   * 思考额度返还规则：
   *   单座位         按实际占用返还
   *   双座位都思考   只返还最高档位的 1 次（不是 2 次）
   */
  var COMPENSATION = {
    guest: 50, triple: 50, charge6: 300, charge30: 800, charge88: 800, charge998: 800
  };

  var gameAbortedByPlatform = false;   // 本局是否被平台上限打断
  var gameCardUsed = null;             // 本局用掉的道具卡类型

  /* callLLM 收到 up_quota_exceeded 时调用 */
  function markPlatformLimit() {
    if (gameActive) gameAbortedByPlatform = true;
  }

  function wasAborted() { return gameAbortedByPlatform; }

  /* 记下本局用掉的道具卡，被打断时返还 */
  function noteCardUsed(kind) { gameCardUsed = kind; }

  /* 结算补偿。返回 null 表示不需要补偿。
   * 返回 { points, refunded, maxLevelOnly, gamesRefunded, card } */
  function settleCompensation() {
    if (!gameActive || !gameAbortedByPlatform) return null;

    var t = TIERS[tier] || TIERS.guest;
    var pts = COMPENSATION[tier] != null ? COMPENSATION[tier] : 50;

    /* 思考额度返还：取本局占用过的最高档位 */
    var refunded = [];
    var maxLevelOnly = false;

    if (gameThinkTaken.length) {
      var order = { none: 0, low: 1, high: 2, max: 3 };
      var highest = gameThinkTaken.slice().sort(function (a, b) {
        return (order[b] || 0) - (order[a] || 0);
      })[0];

      if (gameThinkTaken.length > 1) {
        /* 多座位：只返还最高档位的 1 次 */
        maxLevelOnly = true;
        refunded.push(highest);
        if (highest === 'low' && mem.thinkLow > 0) mem.thinkLow--;
        else if (highest === 'high' && mem.thinkHigh > 0) mem.thinkHigh--;
        else if (highest === 'max' && mem.thinkMax > 0) mem.thinkMax--;
      } else {
        refunded = gameThinkTaken.slice();
        gameThinkTaken.forEach(function (lv) {
          if (lv === 'low' && mem.thinkLow > 0) mem.thinkLow--;
          else if (lv === 'high' && mem.thinkHigh > 0) mem.thinkHigh--;
          else if (lv === 'max' && mem.thinkMax > 0) mem.thinkMax--;
        });
      }
      gameThinkTaken = [];
      save();
    }

    /* 已转正扣过的局数退还（没打完） */
    var gamesRefunded = 0;
    if (gameCharged && gameNeed > 0) {
      gamesRefunded = Math.min(gameNeed, mem.gamesUsed);
      mem.gamesUsed -= gamesRefunded;
      if (t.gamesWeek != null && t.gamesWeek !== Infinity) {
        mem.weekUsed = Math.max(0, mem.weekUsed - gamesRefunded);
      }
      gameCharged = false;
      save();
    }

    /* 道具卡返还 */
    var card = gameCardUsed;
    gameCardUsed = null;

    return {
      points: pts,
      refunded: refunded,
      maxLevelOnly: maxLevelOnly,
      gamesRefunded: gamesRefunded,
      card: card
    };
  }
  /* ---------- 专家难度周限 ----------
   *
   * 专家模式（master）的沙箱次数最多、思考轮数最高，单局成本远高于
   * 休闲/标准，所以单独限周次数：
   *
   *   游客      3 局/周
   *   三连      9 局/周
   *   充电用户  不限
   *
   * 按「局」算，和思考档位共用「2 回合转正」规则：
   * 开局时选专家就占额度，未转正退出则归还。 */
  var MASTER_QUOTA = {
    guest: 3, triple: 9, charge6: Infinity, charge30: Infinity, charge88: Infinity, charge998: Infinity
  };

  /* 极限难度（exhard）周限：
   *   游客 / 三连 / 6 元    不开放（0）
   *   30 元                 2 局/周
   *   88 元                 4 局/周
   *   998 元                不限
   *
   * 平台实际档位是 6/18/30/50/88/128/238/288/588/998。
   * 中间档（18/50/128/238/288/588）按 30 元档的 2 局处理，
   * 88 元及以上（不足 998）给 4 局。 */
  var EXHARD_QUOTA = {
    guest: 0, triple: 0, charge6: 0,
    charge30: 2, charge88: 4, charge998: Infinity
  };
  /* 本周还剩几次专家模式 */
  function masterLeft() {
    if (!mem) load();
    var cap = MASTER_QUOTA[tier] != null ? MASTER_QUOTA[tier] : 3;
    if (cap === Infinity) return Infinity;
    return Math.max(0, cap - (mem.masterUsed || 0));
  }

  function masterAllowed() { return masterLeft() > 0; }

  /* 极限难度本周还剩几次 */
  function exhardLeft() {
    if (!mem) load();
    var cap = EXHARD_QUOTA[tier] != null ? EXHARD_QUOTA[tier] : 0;
    if (cap === Infinity) return Infinity;
    return Math.max(0, cap - (mem.exhardUsed || 0));
  }

  function exhardAllowed() { return exhardLeft() > 0; }

  /* 占用一次极限额度。返回实际生效的难度。 */
  function takeExhard(difficulty) {
    if (!mem) load();
    if (difficulty !== 'exhard') return difficulty;
    if (exhardLeft() <= 0) return 'master';
    mem.exhardUsed = (mem.exhardUsed || 0) + 1;
    save();
    return 'exhard';
  }

  function refundExhard() {
    if (!mem) load();
    if (mem.exhardUsed > 0) { mem.exhardUsed--; save(); }
  }

  /* 占用一次专家额度。返回实际生效的难度。
   * 额度用完时降到 normal。 */
  function takeMaster(difficulty) {
    if (!mem) load();
    if (difficulty !== 'master') return difficulty;
    if (masterLeft() <= 0) return 'normal';
    mem.masterUsed = (mem.masterUsed || 0) + 1;
    save();
    return 'master';
  }

  /* 未转正退出时归还 */
  function refundMaster() {
    if (!mem) load();
    if (mem.masterUsed > 0) { mem.masterUsed--; save(); }
  }
  /* 结束本局。
   *
   * 如果这一局没打满 TRIAL_TURNS 回合（中途退出），不扣局数，
   * 但要把本局消耗的调用次数累计进 pendingCalls —— 下次开局继续算，
   * 防止反复「开局→调用→退出」白嫖。 */
  function endGame() {
    /* 先看是不是被平台上限打断 —— 这种情况走补偿流程，
     * 不按「中途退出」处理（不累计 pendingCalls）。 */
    var comp = settleCompensation();

    if (comp) {
      gameAbortedByPlatform = false;
      gameActive = false;
      gameOfficial = false;
      gameCalls = 0;
      gameCallCap = 0;
      gameTurns = 0;
      gameCharged = false;
      gameThinkLevel = 'none';
      gameThinkTaken = [];
      emit();
      return comp;
    }

    if (gameActive && !gameCharged) {
      // 未转正就退出：局数不扣，但调用次数累计还账
      if (gameCalls > 0) {
        mem.pendingCalls += gameCalls;
        save();
      }
      refundThink();
      refundMaster();
      refundExhard();
    }
    gameActive = false;
    gameOfficial = false;
    gameCalls = 0;
    gameCallCap = 0;
    gameTurns = 0;
    gameCharged = false;
    gameThinkLevel = 'none';
    gameThinkTaken = [];
    gameAbortedByPlatform = false;
    gameCardUsed = null;
    emit();
    return null;
  }

  /* 局内调用计数。返回 false 表示本局调用超限，应切本地。 */
  function countCall() {
    if (!gameActive) return false;
    gameCalls++;
    if (gameCallCap !== Infinity && gameCalls > gameCallCap) {
      gameOfficial = false;
      return false;
    }
    return gameOfficial;
  }

  /* 当前是否允许调用官方模型 */
  function allowed() {
    if (!gameActive || !gameOfficial) return false;
    if (gameCallCap === Infinity) return true;
    return gameCalls < gameCallCap;
  }

  /* 当前局的上限值（供界面显示） */
  function callCap() { return gameCallCap; }

  /* ---------- 思考档位配额 ----------
   *
   * High / Max 按「座位」核销：一局两个座位都用 High，就核销 2 次。
   *
   *   游客      low 4 局/周    High ✗          Max ✗
   *   三连      low 5 局/周    High 3 局/周    Max ✗
   *   充电 6 元 low 不限       High 9 局/周    Max 1 局/周
   *   充电 30 元 low 不限      High 不限       Max 5 局/周
   *   充电 60 元 low 不限      High 不限       Max 不限
   *
   * 「60 元以上不限 Max」—— 平台实际最高档是 998 元，
   * 没有 60 元这一档，所以按 998 元档（charge998）执行不限。
   *
   * 计数按「局 × 座位」算，和局数配额共用「2 回合转正」规则：
   * 开局时选 High/Max 就占用额度，未转正退出则归还。 */
  var THINK_QUOTA = {
    guest:     { low: 4,        high: 0,        max: 0 },
    triple:    { low: 5,        high: 3,        max: 0 },
    charge6:   { low: Infinity, high: 9,        max: 1, highFallback: 10 },
    charge30:  { low: Infinity, high: Infinity, max: 5 },
    charge88:  { low: Infinity, high: Infinity, max: Infinity },
    charge998: { low: Infinity, high: Infinity, max: Infinity }
  };

  /* 本局占用的思考档位（可能多个座位），用于未转正退出时归还。
   * 每项是 { level: 'high'|'max' }。 */
  var gameThinkTaken = [];
  var gameThinkLevel = 'none';

  /* 查某档位本周还剩几局。返回 Infinity 表示不限。 */
  /* 某档位本周还剩几次。level: 'low' | 'high' | 'max' */
  function thinkLeft(level) {
    if (!mem) load();
    var q = THINK_QUOTA[tier] || THINK_QUOTA.guest;
    if (level === 'low') {
      if (q.low === Infinity) return Infinity;
      return Math.max(0, q.low - (mem.thinkLow || 0));
    }
    if (level === 'high') {
      if (q.high === Infinity) return Infinity;
      return Math.max(0, q.high - (mem.thinkHigh || 0));
    }
    if (level === 'max') {
      if (q.max === Infinity) return Infinity;
      return Math.max(0, q.max - (mem.thinkMax || 0));
    }
    return Infinity;   // none 不限
  }

  /* 该档位当前是否可用（用于 UI 置灰） */
  function thinkAllowed(level) {
    if (level === 'none') return true;
    var q = THINK_QUOTA[tier] || THINK_QUOTA.guest;
    var cap = level === 'low' ? q.low : level === 'high' ? q.high : level === 'max' ? q.max : Infinity;
    if (cap === 0) return false;
    return thinkLeft(level) > 0;
  }

  /* 占用一个座位的思考额度。
   *
   * 返回实际生效的档位（可能被降级）。
   * 降级顺序：max → high → low → none。
   *
   * 注意：low 也有限额（游客 4 局/周、三连 5 局/周），
   * low 用完就降到 none（不思考，走本地算法）。 */
  function takeThink(level, useCard) {
    if (!mem) load();
    level = level || 'none';
    if (level === 'none') { gameThinkLevel = 'none'; return 'none'; }

    var q = THINK_QUOTA[tier] || THINK_QUOTA.guest;

    /* 依次尝试：请求的档位 → 降级链 */
    var chain = level === 'max' ? ['max', 'high', 'low', 'none']
              : level === 'high' ? ['high', 'low', 'none']
              : ['low', 'none'];

    for (var i = 0; i < chain.length; i++) {
      var lv = chain[i];
      if (lv === 'none') { gameThinkLevel = 'none'; return 'none'; }

      var cap = lv === 'low' ? q.low : lv === 'high' ? q.high : q.max;
      if (cap === 0) continue;                  // 该档位不可用
      if (thinkLeft(lv) <= 0) continue;         // 本周额度用完

      // 核销
      if (lv === 'low') mem.thinkLow = (mem.thinkLow || 0) + 1;
      else if (lv === 'high') mem.thinkHigh = (mem.thinkHigh || 0) + 1;
      else mem.thinkMax = (mem.thinkMax || 0) + 1;

      gameThinkTaken.push(lv);
      gameThinkLevel = lv;
      save();
      return lv;
    }

    gameThinkLevel = 'none';
    return 'none';
  }

  /* 一局有多个 AI 座位时，每个座位各核销一次。
   * levels 是座位档位数组，返回实际生效的数组。 */
  function takeThinkSeats(levels) {
    var out = [];
    for (var i = 0; i < (levels || []).length; i++) {
      out.push(takeThink(levels[i]));
    }
    return out;
  }

  /* 未转正就退出时归还所有思考额度 */
  function refundThink() {
    if (!gameThinkTaken.length) return;
    gameThinkTaken.forEach(function (lv) {
      if (lv === 'low' && mem.thinkLow > 0) mem.thinkLow--;
      else if (lv === 'high' && mem.thinkHigh > 0) mem.thinkHigh--;
      else if (lv === 'max' && mem.thinkMax > 0) mem.thinkMax--;
    });
    gameThinkTaken = [];
    save();
  }
  function setTier(next) {
    if (!TIERS[next]) next = 'guest';
    if (tier === next) return tier;
    tier = next;
    emit();
    return tier;
  }

  /* ---------- 充电档位 ----------
   *
   * SDK 的 getChargeUnlock({minPrice}) 一次只查一个价位，
   * 只回 { status:'ok', data:{ unlocked: boolean } }，没有档位列表。
   * 所以必须逐个价位查。从高往低查，第一个命中的就是最高档。
   *
   * 平台实际档位（元/月）：6、18、30、50、88、128、238、288、588、998
   * 必须用真实存在的价位 —— 传不存在的价位永远返回 false，
   * 会把充电用户误判成游客。 */
  var CHARGE_TIERS = [
    99800,  // 998 元
    58800,  // 588 元
    28800,  // 288 元
    23800,  // 238 元
    12800,  // 128 元
    8800,   //  88 元
    5000,   //  50 元
    3000,   //  30 元
    1800,   //  18 元
    600     //   6 元
  ];
  var chargeCache = null;
  var chargeQuerying = false;

  function checkCharge() {
    var t = global.toy;
    if (!t || typeof t.getChargeUnlock !== 'function') {
      chargeCache = 0;
      return Promise.resolve(0);
    }
    if (chargeQuerying) return Promise.resolve(chargeCache || 0);
    if (chargeCache !== null) return Promise.resolve(chargeCache);

    chargeQuerying = true;

    function step(i) {
      if (i >= CHARGE_TIERS.length) return Promise.resolve(0);
      var price = CHARGE_TIERS[i];
      return Promise.resolve(t.getChargeUnlock({ minPrice: price }))
        .then(function (r) {
          if (r && r.status === 'ok' && r.data && r.data.unlocked === true) return price;
          return step(i + 1);
        })
        .catch(function () { return step(i + 1); });
    }

    return step(0).then(function (fen) {
      chargeQuerying = false;
      chargeCache = fen;
      if (fen > 0) {
        var t2 = tierForCharge(fen);
        if (t2) setTier(t2);
      }
      return fen;
    });
  }

  function watchCharge() {
    var t = global.toy;
    if (!t || typeof t.onChargeUnlockChange !== 'function') return;
    try {
      t.onChargeUnlockChange(function (r) {
        var on = !!(r && r.status === 'ok' && r.data && r.data.unlocked === true);
        if (on) {
          chargeCache = null;
          checkCharge();
        } else {
          chargeCache = 0;
          setTier(window.ToyRewards && window.ToyRewards.triple ? 'triple' : 'guest');
        }
      });
    } catch (e) {}
  }

  /* ---------- 界面 ---------- */

  function render() {
    var st = status();
    var el = document.getElementById('aiQuotaLine');
    if (el) {
      var dayPart = st.unlimited
        ? '今日不限'
        : '今日 ' + st.gamesLeft + '/' + st.gamesPerDay + ' 局';
      var weekPart = st.gamesPerWeek != null
        ? ' · 本周 ' + st.weekLeft + '/' + st.gamesPerWeek + ' 局'
        : '';

      if (st.unlimited && st.gamesPerWeek == null) {
        el.textContent = st.label + ' · AI 不限局';
        el.className = 'ai-quota ok';
      } else if (st.exhausted) {
        el.textContent = st.label + ' · ' +
          (st.weekExhausted ? '本周' : '今日') + '局数已用完 · ' +
          (st.weekExhausted ? '下周一恢复' : '明日再来');
        el.className = 'ai-quota bad';
      } else {
        el.textContent = st.label + ' · ' + dayPart + weekPart;
        el.className = st.tier === 'guest' ? 'ai-quota' : 'ai-quota ok';
      }
    }
    return st;
  }

  function warn(msg) {
    try {
      if (typeof showToast === 'function') showToast(msg, true);
    } catch (e) {}
  }

  global.ToyQuota = {
    TIERS: TIERS,
    CHARGE_TIERS: CHARGE_TIERS,
    callCap: callCap,
    capFor: capFor,
    CAP_OVERRIDE: CAP_OVERRIDE,
    MODE_BASE: MODE_BASE,
    baseForMode: baseForMode,
    status: status,
    beginGame: beginGame,
    noteTurn: noteTurn,
    takeThink: takeThink,
    takeThinkSeats: takeThinkSeats,
    markPlatformLimit: markPlatformLimit,
    wasAborted: wasAborted,
    noteCardUsed: noteCardUsed,
    settleCompensation: settleCompensation,
    COMPENSATION: COMPENSATION,
    masterLeft: masterLeft,
    MASTER_QUOTA: MASTER_QUOTA,
    EXHARD_QUOTA: EXHARD_QUOTA,
    exhardLeft: exhardLeft,
    exhardAllowed: exhardAllowed,
    takeExhard: takeExhard,
    refundExhard: refundExhard,
    masterAllowed: masterAllowed,
    takeMaster: takeMaster,
    refundMaster: refundMaster,
    thinkLeft: thinkLeft,
    thinkAllowed: thinkAllowed,
    getThinkLevel: getThinkLevel,
    THINK_QUOTA: THINK_QUOTA,
    endGame: endGame,
    countCall: countCall,
    allowed: allowed,
    setTier: setTier,
    checkCharge: checkCharge,
    watchCharge: watchCharge,
    render: render,
    warn: warn,
    onChange: function (fn) { listeners.push(fn); },
    _reset: function () {
      mem = null;
      try { localStorage.removeItem(KEY); } catch (e) {}
      load();
      emit();
    }
  };

  load();
  checkCharge();
  watchCharge();
})(window);
