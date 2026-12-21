/* ==========================================================================
 * toy-llm.js — 官方模型调用层（toy.llmChat）
 *
 * 平台托管 API Key：玩家不用自备 key，Toy 前端也拿不到 key、厂商和
 * 模型名。作者在发布后台「AI 接口」配好即可。
 *
 * 关键约束（来自官方文档）：
 *   · 需玩家已登录；预览页不可用（预览拿不到 toy id）
 *   · isSupport('llmChat') 为 false 的旧环境不要调用
 *   · 传入的 messages 会过平台内容审核，不通过抛 content_rejected
 *   · 模型输出不经平台审核 → 必须在 system 提示词里约束输出
 *   · 限额：作者配的「每位玩家每分钟」「每 Toy 每天」+ 平台固定频率限制
 *     前者超限 → rate_limited；后者用完 → up_quota_exceeded
 *   · messages 1~50 条、合计 ≤20000 字符，至少一条 user
 *   · maxTokens 1~2048（默认 2048），temperature 0~2
 *
 * 错误码（error.llmCode）：
 *   no_credential       作者未开放
 *   not_login           未登录
 *   rate_limited        超出每分钟或频率限制
 *   up_quota_exceeded   今日总次数用完
 *   content_rejected    输入未过审
 *   invalid_key         作者 Key 无效或过期
 *   insufficient_quota  作者账户欠费
 *   model_unavailable   模型下线
 *   vendor_rate_limited 厂商限流
 *   vendor_error        模型服务暂不可用
 *   bad_request         参数不合法
 * ========================================================================== */
(function (global) {
  'use strict';

  var OFFICIAL_MODEL = 'deepseek-v4.1-flash';

  /* 支持的判定是异步的，缓存一次结果避免重复探测 */
  var supportCache = null;

  function sdk() {
    return global.toy || null;
  }

  /* 是否可用。旧环境返回 false，调用方据此隐藏入口。 */
  function isSupported() {
    if (supportCache !== null) return Promise.resolve(supportCache);
    var t = sdk();
    if (!t || typeof t.isSupport !== 'function') {
      supportCache = false;
      return Promise.resolve(false);
    }
    return Promise.resolve(t.isSupport('llmChat')).then(function (ok) {
      supportCache = !!ok;
      return supportCache;
    }).catch(function () {
      supportCache = false;
      return false;
    });
  }

  /* 把错误码翻译成玩家能看懂的话。
   * 文档说 error.message 可直接展示，但有些码（比如作者侧问题）
   * 直接抛给玩家不合适，这里做一层收敛。 */
  function friendly(err) {
    var code = err && err.llmCode;
    switch (code) {
      case 'not_login':
        return '登录后才能使用 AI 对手';
      case 'no_credential':
        return '本 Toy 未开放 AI 能力';
      case 'rate_limited':
        return 'AI 调用太频繁，请稍等一会';
      case 'up_quota_exceeded':
        return '今天的 AI 次数已用完，明天再来';
      case 'content_rejected':
        return '输入内容未通过审核';
      case 'invalid_key':
      case 'insufficient_quota':
        return 'AI 服务配置异常，已切换本地算法';
      case 'model_unavailable':
      case 'vendor_rate_limited':
      case 'vendor_error':
        return 'AI 服务暂时不可用，已切换本地算法';
      case 'bad_request':
        return 'AI 请求参数有误';
      default:
        return (err && err.message) || 'AI 暂时不可用';
    }
  }

  /* 判断是否属于「作者侧 / 服务侧故障」——
   * 这类错误应当直接降级到本地算法，而不是反复重试。 */
  function isFatal(err) {
    var code = err && err.llmCode;
    return code === 'no_credential' ||
           code === 'invalid_key' ||
           code === 'insufficient_quota' ||
           code === 'model_unavailable' ||
           code === 'up_quota_exceeded' ||
           code === 'not_login';
  }

  /* 判断是否值得退避重试 */
  function isRetryable(err) {
    var code = err && err.llmCode;
    return code === 'rate_limited' || code === 'vendor_rate_limited' || code === 'vendor_error';
  }

  /* 消息裁剪：保证 1~50 条、合计 ≤20000 字符、至少一条 user。
   * 超长时从最早的对话开始丢，system 永远保留。 */
  function fitMessages(messages) {
    var list = (messages || []).filter(function (m) {
      return m && typeof m.content === 'string' && m.content.length > 0;
    }).map(function (m) {
      return { role: m.role || 'user', content: m.content };
    });

    if (!list.length) return [];

    var sys = list.filter(function (m) { return m.role === 'system'; });
    var rest = list.filter(function (m) { return m.role !== 'system'; });

    // 至少一条 user
    var hasUser = rest.some(function (m) { return m.role === 'user'; });
    if (!hasUser) rest.push({ role: 'user', content: '请给出你的选择。' });

    // 条数上限 50
    var keep = sys.slice(0, 2).concat(rest);
    if (keep.length > 50) {
      keep = sys.slice(0, 2).concat(rest.slice(rest.length - (50 - sys.slice(0, 2).length)));
    }

    // 字符上限 20000：从后往前累加，保证最新的对话优先保留
    var MAX = 20000;
    var total = 0;
    var out = [];
    for (var i = keep.length - 1; i >= 0; i--) {
      var m = keep[i];
      if (total + m.content.length > MAX) {
        if (m.role === 'system' && out.length === 0) {
          // 连 system 都放不下：截断
          out.unshift({ role: m.role, content: m.content.slice(0, MAX) });
        }
        break;
      }
      total += m.content.length;
      out.unshift(m);
    }

    // 确保最后仍有 user
    if (!out.some(function (m) { return m.role === 'user'; })) {
      out.push({ role: 'user', content: '请给出你的选择。' });
    }
    return out;
  }

  /* 主调用。
   * opt: { messages, maxTokens, temperature }
   * 返回 { content, finishReason, usage }
   * 失败抛原始错误（带 llmCode），调用方用 friendly()/isFatal() 处理。 */
  function chat(opt) {
    opt = opt || {};
    var t = sdk();

    if (!t || typeof t.llmChat !== 'function') {
      var e1 = new Error('当前环境不支持 AI 对话');
      e1.llmCode = 'unsupported';
      return Promise.reject(e1);
    }

    var messages = fitMessages(opt.messages);
    if (!messages.length) {
      var e2 = new Error('消息为空');
      e2.llmCode = 'bad_request';
      return Promise.reject(e2);
    }

    var req = { messages: messages };

    if (opt.maxTokens != null) {
      req.maxTokens = Math.max(1, Math.min(2048, Math.floor(Number(opt.maxTokens) || 512)));
    }
    if (opt.temperature != null) {
      req.temperature = Math.max(0, Math.min(2, Number(opt.temperature)));
    }

    return Promise.resolve(t.llmChat(req));
  }

  /* 带退避的重试封装。
   * 只对 rate_limited / vendor_rate_limited / vendor_error 重试，
   * 其他错误立刻抛出，避免把偶发限流放大成持续限流。 */
  function chatRetry(opt, maxTries) {
    var tries = maxTries || 2;

    function attempt(n) {
      return chat(opt).catch(function (err) {
        if (n >= tries || !isRetryable(err)) throw err;
        // 指数退避：600ms、1200ms
        var wait = 600 * Math.pow(2, n - 1);
        return new Promise(function (res) { setTimeout(res, wait); })
          .then(function () { return attempt(n + 1); });
      });
    }

    return attempt(1);
  }

  global.ToyLlm = {
    MODEL: OFFICIAL_MODEL,
    isSupported: isSupported,
    chat: chat,
    chatRetry: chatRetry,
    friendly: friendly,
    isFatal: isFatal,
    isRetryable: isRetryable,
    fitMessages: fitMessages
  };
})(window);
