/* ============================================================
 * toy-limits.js — 主页「限制表」
 *
 * 把本 Toy 的所有档位与限制集中列出，方便玩家随时查阅：
 *   · 档位总览（游客 / 三连 / 充电 6 / 30 / 88 / 998 + 新手体验）
 *   · 功能解锁（辅助线 / 回放 / 投币 C++ / 终端 / 联机 / 排行榜）
 *   · 充电档位映射与平台实际价位
 * ============================================================ */
(function () {
  'use strict';

  var modal = null;
  var TIERS = [
    { key: 'guest',     name: '游客',       gamesDay: '1 局',  gamesWeek: '2 局',  call: '1.0×', master: '3 次/周',  exhard: '不开放',   low: '4 次/周', high: '0',       max: '0',     comp: '50 分' },
    { key: 'triple',    name: '三连',       gamesDay: '2 局',  gamesWeek: '12 局', call: '1.2×', master: '9 次/周',  exhard: '不开放',   low: '5 次/周', high: '3 次/周', max: '0',     comp: '50 分' },
    { key: 'charge6',   name: '充电 6 元',  gamesDay: '3 局',  gamesWeek: '不限',  call: '1.5×', master: '不限',     exhard: '不开放',   low: '不限',    high: '9 次/周', max: '1 次/周', comp: '300 分' },
    { key: 'charge30',  name: '充电 30 元', gamesDay: '不限',  gamesWeek: '不限',  call: '不限', master: '不限',     exhard: '2 局/周',  low: '不限',    high: '不限',    max: '5 次/周', comp: '800 分' },
    { key: 'charge88',  name: '充电 88 元', gamesDay: '不限',  gamesWeek: '不限',  call: '不限', master: '不限',     exhard: '4 局/周',  low: '不限',    high: '不限',    max: '不限',   comp: '800 分' },
    { key: 'charge998', name: '充电 998 元',gamesDay: '不限',  gamesWeek: '不限',  call: '不限', master: '不限',     exhard: '不限',     low: '不限',    high: '不限',    max: '不限',   comp: '800 分' }
  ];
  var COLS = [
    ['name', '档位'], ['gamesDay', '每日 AI 局'], ['gamesWeek', '每周局数'],
    ['call', '单局调用'], ['master', '专家难度'], ['exhard', '极限难度'],
    ['low', '思考·低'], ['high', '思考·高'], ['max', '思考·Max'], ['comp', '打断补偿']
  ];
  var FEATURES = [
    ['更短辅助线', '默认免费', '所有玩家'],
    ['标准辅助线', '点赞解锁', 'ToyRewards.sandbox'],
    ['更长辅助线', '充电 ≥6 元', 'ToyQuota tier ≥ charge6'],
    ['对标辅助线', '三连解锁', 'ToyRewards.triple'],
    ['玩家沙箱', '点赞解锁', 'ToyRewards.sandbox'],
    ['挥杆力度 ×1.5', '收藏解锁', 'ToyRewards.power'],
    ['回放播放', '三连解锁', 'ToyRewards.triple'],
    ['回放继续 / 打一杆 / 保存残局 / 摆球', '充电 ≥6 元；节日窗口下放至点赞', '10/1~10/7、1/1~1/3、12/25、7/1、8/29~8/31、6/8~6/10（北京时间）'],
    ['C++ 投币模型', '需投币解锁', 'GPT6.3 Astra、GPT6.2 Sol、Qwen4 Max；Qwen4 35B-a3b 不封'],
    ['C++ 三连模型', '需三连解锁', 'WorkbuddyGlobal AutoMax cpp 2.7（完整版，36 人混跑第 4 / 89.5% 胜率）'],
    ['官方模型', '免费使用', 'DeepSeek V4.1 Flash（平台托管，走 ToyQuota 局数）'],
    ['LLM 外部接口', '未开放', '平台未授予外部服务访问，整组封锁'],
    ['联机 / 局域网 / 蓝牙 / ADB', '未开放', 'Toy 容器内无法建立局域网或蓝牙连接'],
    ['$shell 开发者终端 / 冰壶 $shell', '三连解锁 + 内容安全', '所有自由输入必须经 toy.checkInputSafety，仅 passed===true 放行'],
    ['新手 1 小时体验', '首次进入', '开放桌球系统全部功能（含充电档配额与回放），内置 C++ 投币模型除外'],
    ['作者模式', '作者本人', '可覆盖三连与档位状态用于调试'],
    ['桌球排行榜', '完整对局均有分', '基准 100，18 档胜场程度 × C++ 胜率；平均榜 + 每 C++ 最高累加榜']
  ];

  function esc(s) {
    return String(s == null ? '' : s).replace(/[&<>"']/g, function (c) {
      return ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c];
    });
  }
  function currentTier() {
    try {
      if (window.ToyNewbie && window.ToyNewbie.isActive()) return '新手体验（1 小时全功能）';
      if (window.ToyQuota && window.ToyQuota.status) return window.ToyQuota.status().label || '游客';
    } catch (e) { /* ignore */ }
    return '游客';
  }
  function build() {
    if (modal) return modal;
    var el = document.createElement('div');
    el.className = 'overlay';
    el.id = 'toyLimitsModal';
    el.innerHTML =
      '<div class="modal protocol-modal limits-modal">' +
        '<div class="modal-head"><div><div class="eyebrow">LIMITS</div><h2>限制表</h2></div><button class="x" data-close="toyLimitsModal">✕</button></div>' +
        '<div class="settings-scroll" id="limitsBody"></div>' +
        '<div class="modal-actions"><button class="ghost" data-close="toyLimitsModal">关闭</button></div>' +
      '</div>';
    document.body.appendChild(el);
    el.addEventListener('click', function (e) {
      if (e.target.hasAttribute('data-close') || e.target === el) el.classList.remove('show');
    });
    modal = el;
    return el;
  }
  function render() {
    var body = document.getElementById('limitsBody');
    if (!body) return;
    var cur = esc(currentTier());
    var head = '<div class="limits-note">当前档位：<b>' + cur + '</b> · 充电实际价位 6 / 18 / 30 / 50 / 88 / 128 / 238 / 288 / 588 / 998 元；6~18 归 6 元档，30~50 归 30 元档，88~588 归 88 元档，998 为最高档。</div>';
    var table = '<div class="limits-wrap"><table class="limits-table"><thead><tr>' +
      COLS.map(function (c) { return '<th>' + c[1] + '</th>'; }).join('') +
      '</tr></thead><tbody>' +
      TIERS.map(function (t) {
        var cls = t.key === 'charge998' ? ' class="limits-top"' : '';
        return '<tr' + cls + '>' + COLS.map(function (c) { return '<td>' + esc(t[c[0]]) + '</td>'; }).join('') + '</tr>';
      }).join('') +
      '</tbody></table></div>';
    var feat = '<h3 class="limits-h">功能解锁与限制</h3><div class="limits-wrap"><table class="limits-table limits-feat"><thead><tr><th>功能</th><th>解锁条件</th><th>说明</th></tr></thead><tbody>' +
      FEATURES.map(function (f) { return '<tr><td>' + esc(f[0]) + '</td><td>' + esc(f[1]) + '</td><td>' + esc(f[2]) + '</td></tr>'; }).join('') +
      '</tbody></table></div>';
    body.innerHTML = head + table + feat;
  }
  function open() {
    var el = build();
    render();
    el.classList.add('show');
  }
  function addButton() {
    if (document.getElementById('gameSelectLimits')) return;
    var foot = document.querySelector('#gameSelect .game-select-foot');
    if (!foot) return;
    var b = document.createElement('button');
    b.type = 'button'; b.id = 'gameSelectLimits'; b.className = 'ghost';
    b.textContent = '限制表';
    b.addEventListener('click', open);
    foot.appendChild(b);
  }
  window.ToyLimits = { open: open, render: render, TIERS: TIERS, FEATURES: FEATURES };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', addButton);
  else addButton();
})();
