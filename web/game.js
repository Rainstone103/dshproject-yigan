(() => {
'use strict';

/* ============================================================
   一杆清台 · HTML5 台球
   单文件逻辑：物理、规则、AI、渲染、UI、大模型接入
   ============================================================ */

const $ = (sel, root = document) => root.querySelector(sel);
const $$ = (sel, root = document) => Array.from(root.querySelectorAll(sel));

const WORLD = { w: 1000, h: 550 };
const TABLE = { x: 50, y: 50, w: 900, h: 450 };
const POCKETS = [
  { id: 'tl', name: '左上角袋', x: TABLE.x, y: TABLE.y, corner: true },
  { id: 'tm', name: '上中袋', x: TABLE.x + TABLE.w / 2, y: TABLE.y, corner: false },
  { id: 'tr', name: '右上角袋', x: TABLE.x + TABLE.w, y: TABLE.y, corner: true },
  { id: 'bl', name: '左下角袋', x: TABLE.x, y: TABLE.y + TABLE.h, corner: true },
  { id: 'bm', name: '下中袋', x: TABLE.x + TABLE.w / 2, y: TABLE.y + TABLE.h, corner: false },
  { id: 'br', name: '右下角袋', x: TABLE.x + TABLE.w, y: TABLE.y + TABLE.h, corner: true },
];
const POCKET_R = 23.5;
const PHYS = { friction: 470, cushion: 0.79, ballE: 0.945, capture: 0.82, contain: 0.9, pocketCorner: 1.5, pocketSide: 1.2 };
function pocketScale(p) { return p && p.corner ? (Number(PHYS.pocketCorner) || 1.5) : (Number(PHYS.pocketSide) || 1.2); }
function pocketMouth(p) { return POCKET_R * pocketScale(p); }
function pocketCapture(p) { return pocketMouth(p) * PHYS.capture; }
function pocketContain(p) { return pocketMouth(p) * PHYS.contain; }
const POCKET_PASS_TIME = 0.8;
// 袋口吸附：按标准数学角度（y 向上）计算球的方向。
// 边袋：上中袋 30°~150°、下中袋 -150°~-30°。
// 角袋：以左下角袋 -235°~-45° 为例，其余角袋按同宽角度窗旋转。
const POCKET_SUCTION_CORNERS = {
  bl: { center: -140, half: 95 },
  br: { center: -50, half: 95 },
  tr: { center: 40, half: 95 },
  tl: { center: 130, half: 95 },
};
function pocketSuctionDir(p, vx, vy) {
  if (!p || !Number.isFinite(vx) || !Number.isFinite(vy)) return false;
  const deg = Math.atan2(-vy, vx) * 180 / Math.PI;
  const eps = 1e-6;
  if (p.corner) {
    const c = POCKET_SUCTION_CORNERS[p.id];
    if (!c) return false;
    const diff = Math.abs(((deg - c.center + 540) % 360) - 180);
    return diff <= c.half + eps;
  }
  if (p.id === 'tm') return deg >= 30 - eps && deg <= 150 + eps;
  if (p.id === 'bm') return deg >= -150 - eps && deg <= -30 + eps;
  return false;
}
function pocketSuction(b, p) {
  if (!b || !p) return false;
  return pocketSuctionDir(p, b.vx, b.vy);
}

function pocketPassesThrough(b, p) {
  if (pocketSuction(b, p)) return false;
  if (!b || !p) return false;
  const r = pocketCapture(p);
  const d = Math.hypot(b.x - p.x, b.y - p.y);
  if (d >= r || d < r * 0.35) return false;
  const sp = Math.hypot(b.vx || 0, b.vy || 0);
  if (sp < 1) return false;
  const dx = b.vx / sp, dy = b.vy / sp;
  const rx = b.x - p.x, ry = b.y - p.y;
  const proj = rx * dx + ry * dy;
  const perp2 = Math.max(0, d * d - proj * proj);
  const half = Math.sqrt(Math.max(0, r * r - perp2));
  return (2 * half) / sp <= POCKET_PASS_TIME;
}
const CUE_POWER_STEPS = 32;

const clamp = (v, a, b) => Math.max(a, Math.min(b, v));
const lerp = (a, b, t) => a + (b - a) * t;
const len = (x, y) => Math.hypot(x, y);
const norm = (x, y) => { const l = Math.hypot(x, y) || 1; return { x: x / l, y: y / l }; };
const dist2 = (a, b) => Math.hypot(a.x - b.x, a.y - b.y);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function segDist(ax, ay, bx, by, px, py) {
  const dx = bx - ax, dy = by - ay;
  const l2 = dx * dx + dy * dy;
  if (l2 < 1e-6) return Math.hypot(px - ax, py - ay);
  let t = ((px - ax) * dx + (py - ay) * dy) / l2;
  t = clamp(t, 0, 1);
  return Math.hypot(px - (ax + dx * t), py - (ay + dy * t));
}

function rayCircle(ox, oy, dx, dy, cx, cy, r) {
  const mx = ox - cx, my = oy - cy;
  const b = mx * dx + my * dy;
  const c = mx * mx + my * my - r * r;
  const disc = b * b - c;
  if (disc < 0) return null;
  const sq = Math.sqrt(disc);
  const t1 = -b - sq, t2 = -b + sq;
  if (t2 < 0) return null;
  return t1 >= 0 ? t1 : 0;
}

function shuffle(a) {
  for (let i = a.length - 1; i > 0; i--) {
    const j = Math.floor(Math.random() * (i + 1));
    [a[i], a[j]] = [a[j], a[i]];
  }
  return a;
}

function esc(s) {
  return String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
}

/* ---------------- providers ---------------- */
const PROVIDERS = {
  deepseek: { name: 'DeepSeek', short: 'DS', protocol: 'openai', base: 'https://api.deepseek.com/v1', models: ['deepseek-v4.1-flash', 'deepseek-v4-pro', 'deepseek-v4-flash', 'deepseek-chat'] },
  openai: { name: 'OpenAI GPT', short: 'GPT', protocol: 'openai', base: 'https://api.openai.com/v1', models: ['gpt-5.2', 'gpt-5.1', 'gpt-5', 'gpt-5-mini', 'gpt-5-nano', 'o3'] },
  claude: { name: 'Claude', short: 'Claude', protocol: 'anthropic', base: 'https://api.anthropic.com/v1', models: ['claude-opus-5-5', 'claude-sonnet-5-5', 'claude-haiku-5-5', 'claude-fable-5-2'] },
  gemini: { name: '哈基米 Gemini', short: 'Gemini', protocol: 'openai', base: 'https://generativelanguage.googleapis.com/v1beta/openai', models: ['gemini-3.8-flash', 'gemini-3.1-pro-preview', 'gemini-3.7-flash', 'gemini-2.5-flash'] },
  zhipu: { name: '智谱 GLM', short: 'GLM', protocol: 'openai', base: 'https://open.bigmodel.cn/api/paas/v4', models: ['glm-5.3', 'glm-5.1', 'glm-4.7', 'glm-4.5'] },
  qwen: { name: '通义千问', short: 'Qwen', protocol: 'openai', base: 'https://dashscope.aliyuncs.com/compatible-mode/v1', models: ['qwen3.8-flash', 'qwen3.8-max', 'qwen3.7-plus', 'qwen3.5-plus', 'qwen-long'] },
  volc: { name: '火山方舟', short: '火山', protocol: 'openai', base: 'https://ark.cn-beijing.volces.com/api/v3', models: ['doubao-seed-2-0-lite-260428', 'doubao-seed-2-0-pro-260215', 'doubao-seed-1-6-250615'] },
  moonshot: { name: '月之暗面 Kimi', short: 'Kimi', protocol: 'openai', base: 'https://api.moonshot.cn/v1', models: ['kimi-k3', 'kimi-k2.7-code', 'kimi-k2.6', 'kimi-k2.5'] },
  step: { name: '阶跃 StepFun', short: 'Step', protocol: 'openai', base: 'https://api.stepfun.com/v1', models: ['step-5-preview', 'step-3.7-flash', 'step-3.5-flash', 'step-2-16k'] },
  mimo: { name: '小米 MiMo', short: 'MiMo', protocol: 'openai', base: 'https://api.xiaomimimo.com/v1', models: ['mimo-v2.6-pro', 'mimo-v2.6-flash', 'mimo-v2.6-pro-ultraspeed'] },
  custom: { name: '自定义', short: 'API', protocol: 'openai', base: '', models: [] },
};

function priceTier(v) {
  return { input: v[0], output: v[1], cacheRead: v[2] === undefined ? v[0] : v[2], cacheWrite: v[3] === undefined ? v[0] : v[3] };
}

function pricePair(cny, usd) {
  return { cny: priceTier(cny), usd: priceTier(usd) };
}

function deepseekPricePair(peakCny, offCny, peakUsd, offUsd) {
  return {
    cny: { peak: priceTier(peakCny), offPeak: priceTier(offCny) },
    usd: { peak: priceTier(peakUsd), offPeak: priceTier(offUsd) },
  };
}

// 官方/目录价目快照（2026-12-20 校准，每百万 Token）。
// 来源：厂商官方定价页；OpenAI/Anthropic/Google/Kimi/StepFun/MiMo 等同时对照 models.dev。
// CNY 与 USD 各自为官方价或按 7:1 汇率折算的参考价；实际扣费以官方账单为准。
// DeepSeek 官方分高峰/空闲时段：北京时间工作日 9:00-12:00、14:00-18:00 为高峰，其余为空闲（半价）。
const OFFICIAL_PRICES = {
  deepseek: {
    'deepseek-v4.1-flash': deepseekPricePair([2, 8, 0.04], [1, 4, 0.02], [0.30, 1.20, 0.006], [0.15, 0.60, 0.003]),
    'deepseek-v4-pro': deepseekPricePair([9, 27, 0.30], [4.5, 13.5, 0.15], [1.32, 3.96, 0.044], [0.66, 1.98, 0.022]),
    'deepseek-v4-flash': deepseekPricePair([2, 8, 0.04], [1, 4, 0.02], [0.30, 1.20, 0.006], [0.15, 0.60, 0.003]),
    'deepseek-chat': deepseekPricePair([2, 8, 0.04], [1, 4, 0.02], [0.30, 1.20, 0.006], [0.15, 0.60, 0.003]),
  },
  openai: {
    'gpt-5.2': pricePair([12.25, 98, 1.225], [1.75, 14, 0.175]),
    'gpt-5.1': pricePair([8.75, 70, 0.875], [1.25, 10, 0.125]),
    'gpt-5': pricePair([8.75, 70, 0.875], [1.25, 10, 0.125]),
    'gpt-5-mini': pricePair([1.75, 14, 0.175], [0.25, 2, 0.025]),
    'gpt-5-nano': pricePair([0.35, 2.8, 0.035], [0.05, 0.4, 0.005]),
    'o3': pricePair([14, 56, 3.5], [2, 8, 0.5]),
  },
  claude: {
    'claude-opus-5-5': pricePair([28, 140, 1.4, 35], [4, 20, 0.2, 5]),
    'claude-sonnet-5-5': pricePair([14, 70, 0.7, 17.5], [2, 10, 0.1, 2.5]),
    'claude-haiku-5-5': pricePair([0.7, 3.5, 0.07, 0.875], [0.1, 0.5, 0.01, 0.125]),
    'claude-fable-5-2': pricePair([56, 280, 1.4, 70], [8, 40, 0.2, 10]),
  },
  gemini: {
    'gemini-3.8-flash': pricePair([10.5, 52.5, 1.05], [1.5, 7.5, 0.15]),
    'gemini-3.1-pro-preview': pricePair([14, 84, 1.4], [2, 12, 0.2]),
    'gemini-3.7-flash': pricePair([10.5, 52.5, 1.05], [1.5, 7.5, 0.15]),
    'gemini-2.5-flash': pricePair([2.1, 17.5, 0.21], [0.3, 2.5, 0.03]),
  },
  zhipu: {
    'glm-5.3': pricePair([8, 28, 2], [1.4, 4.4, 0.26]),
    'glm-5.1': pricePair([6, 24, 1.3], [0.89637, 3.58548, 0.19421]),
    'glm-4.7': pricePair([2, 8, 0.4], [0.44819, 2.09153, 0.08964]),
    'glm-4.5': pricePair([4, 16, 0.8], [0.6, 2.2, 0.11]),
  },
  qwen: {
    'qwen3.8-flash': pricePair([0.8, 2.7, 0.1], [1.094, 3.427, 0.117]),
    'qwen3.8-max': pricePair([12, 36, 1.5], [1.65, 4.951, 0.206]),
    'qwen3.7-plus': pricePair([2, 8, 0.2], [0.276, 1.101, 0.056]),
    'qwen3.5-plus': pricePair([0.8, 4.8, 0.08], [0.115, 0.688, 0.012]),
    'qwen-long': pricePair([0.5, 2, 0.5], [0.072, 0.287, 0.07]),
  },
  volc: {
    'doubao-seed-2-0-lite-260428': pricePair([0.6, 3.6, 0.12], [0.085714, 0.514286, 0.017143]),
    'doubao-seed-2-0-pro-260215': pricePair([3.2, 16, 0.64], [0.457143, 2.285714, 0.091429]),
    'doubao-seed-1-6-250615': pricePair([0.8, 2, 0.16], [0.114286, 0.285714, 0.022857]),
  },
  moonshot: {
    'kimi-k3': pricePair([20, 100, 2, 20], [3, 15, 0.3, 3]),
    'kimi-k2.7-code': pricePair([6.65, 28, 1.33], [0.95, 4, 0.19]),
    'kimi-k2.6': pricePair([6.65, 28, 1.12], [0.95, 4, 0.16]),
    'kimi-k2.5': pricePair([4.018, 21.077, 0.8036], [0.574, 3.011, 0.1148]),
  },
  step: {
    'step-5-preview': pricePair([7, 20, 0.7], [1, 2.7, 0.1]),
    'step-3.7-flash': pricePair([1.4, 8.05, 0.28], [0.2, 1.15, 0.04]),
    'step-3.5-flash': pricePair([0.7, 2.1, 0.14], [0.1, 0.3, 0.02]),
    'step-2-16k': pricePair([0.7, 2.1, 0.14], [0.1, 0.3, 0.02]),
  },
  mimo: {
    'mimo-v2.6-pro': pricePair([3.045, 6.09, 0.0252], [0.435, 0.87, 0.0036]),
    'mimo-v2.6-flash': pricePair([1, 2, 0.02], [0.14, 0.28, 0.0028]),
    'mimo-v2.6-pro-ultraspeed': pricePair([30.45, 60.9, 0.252], [4.35, 8.7, 0.036]),
  },
};

const AVATAR_BY_PROVIDER = {
  deepseek: 'avatars/deepseek.png',
  openai: 'avatars/gpt.png',
  claude: 'avatars/claude.png',
  gemini: 'avatars/gemini.png',
  zhipu: 'avatars/glm.png',
  qwen: 'avatars/qwen.png',
  moonshot: 'avatars/kimi.png',
  minimax: 'avatars/minimax.png',
  doubao: 'avatars/doubao.png',
  volc: 'avatars/doubao.png',
  step: 'avatars/stepfun.png',
  mimo: 'avatars/mimo.png',
  stepfun: 'avatars/stepfun.png',
};
function avatarForProvider(provider, model, name) {
  const key = String(provider || '').toLowerCase();
  const text = (String(model || '') + ' ' + String(name || '')).toLowerCase();
  if (key === 'claude' || key === 'anthropic') return /haiku/.test(text) ? 'avatars/claude.png' : 'avatars/claude-large.png';
  if (key === 'qwen' || key === 'dashscope' || key === 'aliyun') return /qwen4|千问4/.test(text) ? 'avatars/qwen-large.png' : 'avatars/qwen.png';
  if (key === 'baidu' || key === 'wenxin') return 'avatars/ernie.png';
  if (key === 'hunyuan' || key === 'tencent') return 'avatars/hunyuan.png';
  if (key === 'muse') return 'avatars/muse.png';
  if (AVATAR_BY_PROVIDER[key]) return AVATAR_BY_PROVIDER[key];
  if (text.includes('deepseek')) return 'avatars/deepseek.png';
  if (text.includes('qwen4') || text.includes('千问4')) return 'avatars/qwen-large.png';
  if (text.includes('qwen') || text.includes('千问') || text.includes('通义')) return 'avatars/qwen.png';
  if (text.includes('gpt') || text.includes('openai')) return 'avatars/gpt.png';
  if (text.includes('claude')) return /haiku/.test(text) ? 'avatars/claude.png' : 'avatars/claude-large.png';
  if (text.includes('gemini')) return 'avatars/gemini.png';
  if (text.includes('glm') || text.includes('智谱')) return 'avatars/glm.png';
  if (text.includes('kimi') || text.includes('moonshot')) return 'avatars/kimi.png';
  if (text.includes('grok')) return 'avatars/grok.png';
  if (text.includes('minimax')) return 'avatars/minimax.png';
  if (text.includes('doubao') || text.includes('豆包') || text.includes('seed')) return 'avatars/doubao.png';
  if (text.includes('ernie') || text.includes('wenxin') || text.includes('文心')) return 'avatars/ernie.png';
  if (text.includes('workbuddy') || text.includes('hunyuan') || text.includes('混元')) return 'avatars/hunyuan.png';
  if (text.includes('muse')) return 'avatars/muse.png';
  if (text.includes('mimo')) return 'avatars/mimo.png';
  if (text.includes('stepfun') || text.includes('阶跃')) return 'avatars/stepfun.png';
  return '';
}
function avatarForSeat(seat) {
  if (!seat) return '';
  if (seat.type === 'local') return 'avatars/local.png';
  if (seat.type === 'bot-deepseek' || seat.type === 'bot-deepseek-low' || seat.type === 'bot-deepseek-v4pro' || seat.type === 'bot-deepseek-v4.1-flash-1017-xhigh') return 'avatars/deepseek.png';
  if (seat.type === 'bot-qwen') return 'avatars/qwen.png';
  if (seat.type === 'bot-ernie55') return 'avatars/ernie.png';
  if (seat.type === 'bot-hy4' || seat.type === 'bot-hy41') return 'avatars/hunyuan.png';
  if (seat.type === 'bot-muse13') return 'avatars/muse.png';
  if (seat.type === 'bot-minimax') return 'avatars/minimax.png';
  if (seat.type === 'bot-doubao') return 'avatars/doubao.png';
  if (seat.type === 'bot-mimo' || seat.type === 'bot-mimo-v2.6-pro-high') return 'avatars/mimo.png';
  if (seat.type === 'bot-step5') return 'avatars/stepfun.png';
  if (seat.type === 'bot-glm' || seat.type === 'bot-glm53flash') return 'avatars/glm.png';
  if (seat.type === 'bot-gpt-astra' || seat.type === 'bot-gpt-astra-new' || seat.type === 'bot-gpt6-luna') return 'avatars/gpt.png';
  if (seat.type === 'bot-gemini4' || seat.type === 'bot-gemini4-helium' || seat.type === 'bot-gemini4-neon') return 'avatars/gemini.png';
  if (seat.type === 'bot-gpt62sol') return 'avatars/gpt.png';
  if (seat.type === 'bot-kimi' || seat.type === 'bot-kimi-k2.5' || seat.type === 'bot-kimi-k2.7-code') return 'avatars/kimi.png';
  if (seat.type === 'bot-qwen4' || seat.type === 'bot-qwen4-35b') return 'avatars/qwen-large.png';
  if (seat.type === 'bot-qwen37' || seat.type === 'bot-qwen38' || seat.type === 'bot-qwen35flash' || seat.type === 'bot-qwen35-397b' || seat.type === 'bot-qwen-long') return 'avatars/qwen.png';
  if (seat.type === 'bot-grok47') return 'avatars/grok.png';
  if (seat.type === 'bot-workbuddy-fast' || seat.type === 'bot-workbuddy-max') return 'avatars/hunyuan.png';
  if (seat.type === 'bot-doubao-2.2' || seat.type === 'bot-doubao-code' || seat.type === 'bot-doubao-code-new' || seat.type === 'bot-seedcode') return 'avatars/doubao.png';
  if (seat.type === 'bot-claude55' || seat.type === 'bot-claude55-relay') return 'avatars/claude.png';
  if (seat.type === 'bot-minimax27' || seat.type === 'bot-minimax31flash') return 'avatars/minimax.png';
  if (seat.type === 'ai') {
    const p = getAiProfile(seat.aiId);
    if (p) return avatarForProvider(p.provider, p.model, p.name);
  }
  return '';
}
function avatarTextForSeat(seat) {
  if (!seat) return 'AI';
  if (seat.type === 'human') return '你';
  if (seat.type === 'local') return 'AI';
  if (seat.type === 'custom') return 'C++';
  if (seat.type === 'bot-deepseek' || seat.type === 'bot-deepseek-low') return 'DS';
  if (seat.type === 'bot-deepseek-v4.1-flash-1017-xhigh') return 'D17';
  if (seat.type === 'bot-minimax') return 'MM';
  if (seat.type === 'bot-qwen') return 'QW';
  if (seat.type === 'bot-doubao') return 'DB';
  if (seat.type === 'bot-hy4') return 'HY';
  if (seat.type === 'bot-mimo') return 'MI';
  if (seat.type === 'bot-mimo-v2.6-pro-high') return 'MP';
  if (seat.type === 'bot-step5') return 'S5';
  if (seat.type === 'bot-glm') return 'GL';
  if (seat.type === 'bot-glm53flash') return 'G53';
  if (seat.type === 'bot-gpt-astra' || seat.type === 'bot-gpt-astra-new') return 'G6';
  if (seat.type === 'bot-gpt6-luna') return 'L6';
  if (seat.type === 'bot-gemini4') return 'GM';
  if (seat.type === 'bot-gemini4-helium') return 'GH';
  if (seat.type === 'bot-gemini4-neon') return 'GN';
  if (seat.type === 'bot-grok47') return 'G47';
  if (seat.type === 'bot-qwen37') return 'Q37';
  if (seat.type === 'bot-deepseek-v4pro') return 'D4';
  if (seat.type === 'bot-kimi-k2.5') return 'K25';
  if (seat.type === 'bot-qwen-long') return 'QL';
  if (seat.type === 'bot-qwen4-35b') return 'Q4B';
  if (seat.type === 'bot-qwen35flash') return 'Q35';
  if (seat.type === 'bot-qwen35-397b') return 'Q3B';
  if (seat.type === 'bot-qwen38') return 'Q38';
  if (seat.type === 'bot-workbuddy-fast') return 'WF';
  if (seat.type === 'bot-workbuddy-max') return 'WM';
  if (seat.type === 'bot-gpt62sol') return 'G2';
  if (seat.type === 'bot-hy41') return 'H4';
  if (seat.type === 'bot-ernie55') return 'BE';
  if (seat.type === 'bot-kimi') return 'KM';
  if (seat.type === 'bot-kimi-k2.7-code') return 'K27';
  if (seat.type === 'bot-qwen4') return 'Q4';
  if (seat.type === 'bot-doubao-2.2') return 'D2';
  if (seat.type === 'bot-doubao-code') return 'DC';
  if (seat.type === 'bot-doubao-code-new' || seat.type === 'bot-seedcode') return 'SC';
  if (seat.type === 'bot-claude55') return 'C5';
  if (seat.type === 'bot-claude55-relay') return 'CR';
  if (seat.type === 'bot-muse13') return 'MS';
  if (seat.type === 'bot-minimax27') return 'M2';
  if (seat.type === 'bot-minimax31flash') return 'M31';
  if (seat.type === 'ai') {
    const p = getAiProfile(seat.aiId);
    if (!p) return 'LLM';
    const short = (PROVIDERS[p.provider] || {}).short;
    if (short && short !== 'API') return String(short).slice(0, 2).toUpperCase();
    const name = String(p.name || p.model || 'LLM');
    const ascii = name.replace(/[^A-Za-z0-9+]/g, '');
    return (ascii ? ascii.slice(0, 2) : name.slice(0, 1)).toUpperCase();
  }
  return 'AI';
}
function avatarForValue(value) {
  if (value === 'local' || value === 'custom') return 'avatars/local.png';
  if (String(value).startsWith('bot-')) return avatarForSeat({ type: value });
  if (String(value).startsWith('ai:')) return avatarForSeat({ type: 'ai', aiId: String(value).slice(3) });
  return '';
}

const DEFAULT_SETTINGS = {
  mode: '8ball',
  opponent: 'local',
  difficulty: 'normal',
  provider: 'deepseek',
  protocol: 'openai',
  baseUrl: PROVIDERS.deepseek.base,
  model: PROVIDERS.deepseek.models[0],
  apiKey: '',
  aim: true,
  aimMode: 'normal',
  sound: true,
  freeBallLocal: false,
  sandboxEnabled: true,
  sandboxLimit: null,
  sandboxTurn: 5,
  sandboxShot: 3,
  customAlgoName: '',
  customAlgoLoaded: false,
  developer: false,
  priceCurrency: 'CNY',
  priceTable: [],
  tokenUsage: { calls: 0, input: 0, output: 0, cached: 0, cacheWrite: 0, estimated: 0, cost: {} },
  modelCache: {},
  aiProfiles: [],
  activeAiId: 'ai1',
  translateAiId: null,
  seats: null,
};

function lsGet(k){ try{ if(window.Android&&typeof window.Android.storeGet==='function'){ const v=window.Android.storeGet(k); if(v){ try{localStorage.removeItem(k);}catch(e){} return String(v); } } }catch(e){} try{return localStorage.getItem(k)||'';}catch(e){return '';} }
function lsSet(k,v){ const s=String(v); try{ if(window.Android&&typeof window.Android.storeSet==='function'){ window.Android.storeSet(k,s); try{localStorage.removeItem(k);}catch(e){} return; } }catch(e){} try{localStorage.setItem(k,s);}catch(e){} }
function loadSettings() {
  const s = { ...DEFAULT_SETTINGS };
  let raw = '';
  try {
    if (window.Android && typeof window.Android.loadPrefs === 'function') raw = window.Android.loadPrefs() || '';
  } catch (e) { /* ignore */ }
  if (!raw) {
    try { raw = lsGet('yigan.settings.v1') || ''; } catch (e) { /* ignore */ }
  }
  if (raw) {
    try { Object.assign(s, JSON.parse(raw)); } catch (e) { /* ignore */ }
  }
  if (!PROVIDERS[s.provider]) s.provider = 'custom';
  if (!['8ball', '9ball', '10ball', 'rotation', 'snooker', 'snooker6', '3ball', '6ball'].includes(s.mode)) s.mode = '8ball';
  if (!['local', 'api', 'human', 'lan'].includes(s.opponent)) s.opponent = 'local';
  if (!['easy', 'normal', 'middle', 'master', 'extreme', 'break', 'ultimate'].includes(s.difficulty)) s.difficulty = 'normal';
  if (!['short', 'normal', 'long', 'pocket'].includes(s.aimMode)) s.aimMode = 'normal';
  if (!['CNY', 'USD'].includes(s.priceCurrency)) s.priceCurrency = 'CNY';
  if (!Array.isArray(s.priceTable)) s.priceTable = [];
  if (!s.tokenUsage || typeof s.tokenUsage !== 'object') s.tokenUsage = { calls: 0, input: 0, output: 0, cached: 0, cacheWrite: 0, estimated: 0, cost: {} };
  if (!s.tokenUsage.cost || typeof s.tokenUsage.cost !== 'object') s.tokenUsage.cost = {};
  if (!['openai', 'anthropic'].includes(s.protocol)) s.protocol = 'openai';
  if (!Array.isArray(s.aiProfiles) || !s.aiProfiles.length) {
    s.aiProfiles = [{
      id: 'ai1', name: 'AI 1', provider: s.provider, protocol: s.protocol,
      baseUrl: s.baseUrl, model: s.model, apiKey: s.apiKey,
    }];
  }
  s.aiProfiles = s.aiProfiles.filter((p) => p && p.id).map((p, i) => ({
    id: p.id || ('ai' + (i + 1)), name: p.name || ('AI ' + (i + 1)),
    provider: p.provider || 'custom', protocol: p.protocol || 'openai',
    baseUrl: p.baseUrl || '', model: p.model || '', apiKey: p.apiKey || '',
  }));
  if (!s.aiProfiles.some((p) => p.id === s.activeAiId)) s.activeAiId = s.aiProfiles[0].id;
  if (!s.translateAiId || !s.aiProfiles.some((p) => p.id === s.translateAiId)) s.translateAiId = s.activeAiId;
  if (!Array.isArray(s.seats) || s.seats.length !== 2) {
    const diff = s.difficulty || 'normal';
    if (s.opponent === 'human') s.seats = [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'human', difficulty: diff, thinkLevel: 'none' }];
    else if (s.opponent === 'api') s.seats = [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'ai', aiId: s.activeAiId, difficulty: diff, thinkLevel: 'low' }];
    else if (s.opponent === 'lan') s.seats = [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'lan', difficulty: diff, thinkLevel: 'none' }];
    else s.seats = [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'local', difficulty: diff, thinkLevel: 'none' }];
  }
  s.seats = s.seats.slice(0, 2).map((seat, i) => {
    if (!seat || typeof seat !== 'object') seat = {};
    const type = ['human', 'local', 'ai', 'lan'].includes(seat.type) ? seat.type : (i === 0 ? 'human' : 'local');
    if (type === 'lan') seat.type = 'human';
    return {
      type: seat.type === 'lan' ? 'human' : type,
      aiId: seat.aiId && s.aiProfiles.some((p) => p.id === seat.aiId) ? seat.aiId : s.activeAiId,
      difficulty: ['easy', 'normal', 'middle', 'master', 'extreme', 'break', 'ultimate'].includes(seat.difficulty) ? seat.difficulty : s.difficulty,
      thinkLevel: ['none', 'low', 'high', 'max'].includes(seat.thinkLevel) ? seat.thinkLevel : (seat.think !== null && seat.think !== undefined && seat.think !== '' && Number.isFinite(Number(seat.think)) ? (Number(seat.think) <= 0 ? 'none' : Number(seat.think) <= 1 ? 'low' : Number(seat.think) <= 3 ? 'high' : 'max') : (type === 'ai' ? 'low' : 'none')),
    };
  });
  return s;
}

function getAiProfile(id) {
  return (S.aiProfiles || []).find((p) => p.id === id) || S.aiProfiles[0] || null;
}

function seatName(seat, index) {
  if (!seat) return index === 0 ? '你' : '对手';
  if (seat.type === 'human') return index === 0 ? '你' : '玩家 2';
  if (seat.type === 'lan') return '远程玩家';
  if (seat.type === 'local') return '本地 AI';
  if (seat.type === 'custom') return 'C++ 算法';
  if (String(seat.type).startsWith('bot-')) return (WASM_BOTS[String(seat.type).slice(4)] || { name: 'C++ 算法' }).name;
  const p = getAiProfile(seat.aiId);
  return p ? p.name : 'AI';
}


const S = loadSettings();
let MODEL_CACHE = (S.modelCache && typeof S.modelCache === 'object') ? S.modelCache : {};
S.modelCache = MODEL_CACHE;
function saveSettings() {
  const raw = JSON.stringify(S);
  try { lsSet('yigan.settings.v1', raw); } catch (e) { /* ignore */ }
  try { if (window.Android && typeof window.Android.savePrefs === 'function') window.Android.savePrefs(raw); } catch (e) { /* ignore */ }
}

/* ---------------- game state ---------------- */
let G = null;
let paused = false;
let booted = false;
let audioCtx = null;
let noisePattern = null;
let bannerTimer = 0, toastTimer = 0, aiTimer = 0, aiToken = 0;
let SB = false;
let AI_THINK_OVERRIDE = null;
let AI_SHOT_LIMIT_OVERRIDE = null;
let PHYS_ACC = 0;
const PHYS_STEP = 1 / 240;
const LAN_NET_VERSION = '3.2.6';
let RECORDER = null;
let REPLAYS = [];
let REPLAY_ACTIVE = false;
let REPLAY_LIVE = null;
let REPLAY_STATE = null;
let REPLAY_ANIM = 0;
let REPLAY_TINT = null;
let SANDBOX_TINT = null;
let SANDBOX_COLOR_INDEX = 0;
let PLAYER_SANDBOX = null;
let REPLAY_THINK_MODE = null;
let REPLAY_THINK_CACHE = new Map();
let REPLAY_THINK_BUSY = false;
let REPLAY_THINK_RESERVE = 0;
let REPLAY_GUIDE_ENABLED = true;
let REPLAY_GUIDE = null;
const SANDBOX_TINTS = [
  { name: '蓝', color: '#2f74d0' },
  { name: '橙', color: '#e08a2e' },
  { name: '红', color: '#d4473f' },
  { name: '玫红', color: '#d84f8d' },
  { name: '紫', color: '#8452c8' },
];
let logSeq = 0;

const canvas = $('#felt');
let ctx = canvas.getContext('2d', { alpha: false, desynchronized: true });
let tableCache = null;
let bgCache = null, vignetteCache = null, screenCacheKey = '';
const TABLE_CACHE_SCALE = 1.75;
let view = { scale: 1, ox: 0, oy: 0, dpr: 1, w: 0, h: 0 };
let dpr = 1;

const BALL_COLORS = {
  1: '#f0c84b', 2: '#2f71c9', 3: '#d64b43', 4: '#8e54b8', 5: '#e8873c',
  6: '#2f9b65', 7: '#8f3d42', 8: '#171b1a',
  9: '#f0c84b', 10: '#2f71c9', 11: '#d64b43', 12: '#8e54b8', 13: '#e8873c',
  14: '#2f9b65', 15: '#8f3d42',
};
const SNOOKER_COLORS = {
  red: '#c83232', yellow: '#e9c43f', green: '#2d8d4f', brown: '#7a4a26',
  blue: '#2868b5', pink: '#d98aa4', black: '#161a19',
};
const COLOR_VALUES = { yellow: 2, green: 3, brown: 4, blue: 5, pink: 6, black: 7 };

function isEightBall() { return G && G.mode === '8ball'; }
function isAI(player = G.current) {
  if (!G) return false;
  if (G.shellAI && G.shellAI[player] === true) return true;
  if (G.shellAI && G.shellAI[player] === false) return false;
  const seat = G.seats && G.seats[player];
  if (seat) return seat.type === 'local' || seat.type === 'ai' || seat.type === 'custom' || String(seat.type).startsWith('bot-');
  if (G.opponent === 'human' || G.opponent === 'lan') return false;
  return player === 1;
}

function currentSeat() {
  return G && G.seats ? G.seats[G.current] : null;
}

function seatDifficulty(player = G.current) {
  const seat = G && G.seats ? G.seats[player] : null;
  return (seat && seat.difficulty) || (G && G.aiLevel && G.aiLevel[player]) || (G && G.difficulty) || 'normal';
}

const CPP_SUPPORTED_MODES = ['8ball', '9ball', '10ball', 'rotation', 'snooker', 'snooker6'];
// 近期上游模型显式支持三球/六球；GLM5.3 Flash 没有三/六模式分支，保持旧模式列表。
const CPP_SUPPORTED_MODES_3_6 = [...CPP_SUPPORTED_MODES, '3ball', '6ball'];
const WASM_BOTS = {
  deepseek: { name: 'DeepSeek V4.1 Flash high cpp 2.7', factory: 'createDeepseekHighBot', modes: CPP_SUPPORTED_MODES },
  'deepseek-low': { name: 'DeepSeek V4.1 Flash low cpp 2.7', factory: 'createDeepseekLowBot', modes: CPP_SUPPORTED_MODES },
  minimax: { name: 'MiniMax M4 low cpp 2.7', factory: 'createMinimaxBot', modes: CPP_SUPPORTED_MODES },
  qwen: { name: 'Qwen-C++ 1.0', factory: 'createQwenBot', modes: CPP_SUPPORTED_MODES, hidden: true },
  doubao: { name: 'Doubao Seed 2.1 Turbo cpp 2.7', factory: 'createDoubaoBot', modes: CPP_SUPPORTED_MODES },
  hy4: { name: 'HY4 Max cpp 2.7', factory: 'createHy4Bot', modes: CPP_SUPPORTED_MODES },
  mimo: { name: 'MiMo V2.6 Flash low cpp 2.7', factory: 'createMimoBot', modes: CPP_SUPPORTED_MODES },
  step5: { name: 'Step5 low cpp 2.7', factory: 'createStep5Bot', modes: CPP_SUPPORTED_MODES },
  glm: { name: 'GLM 5.4 low cpp 2.7', factory: 'createGlmBot', modes: CPP_SUPPORTED_MODES },
  'gpt-astra': { name: 'GPT6.3 Astra low cpp 2.7', factory: 'createGptAstraBot', modes: CPP_SUPPORTED_MODES },
  'gpt-astra-new': { name: 'GPT6.3 Astra new low cpp 2.7', factory: 'createGptAstraNewBot', modes: CPP_SUPPORTED_MODES, hidden: true },
  'freeball-minimax': { name: 'MiniMax M3.1-C++ 自由球', factory: 'createFreeballMinimaxBot', modes: CPP_SUPPORTED_MODES, hidden: true },
  'doubao-2.2': { name: 'Doubao Seed 2.2 Turbo high cpp 2.7', factory: 'createDoubao22Bot', modes: CPP_SUPPORTED_MODES },
  'doubao-code': { name: 'Doubao SeedCode high cpp 2.7', factory: 'createDoubaoCodeBot', modes: CPP_SUPPORTED_MODES, hidden: true },
  'gpt6-luna': { name: 'GPT6 Luna medium cpp 2.7', factory: 'createGpt6LunaBot', modes: CPP_SUPPORTED_MODES },
  'gemini4': { name: 'Gemini 4 Hydrogen low cpp 2.7', factory: 'createGemini4Bot', modes: CPP_SUPPORTED_MODES },
  'kimi': { name: 'Kimi K3.2 Flash high cpp 2.7', factory: 'createKimiBot', modes: CPP_SUPPORTED_MODES },
  'qwen4': { name: 'Qwen4 Max low cpp 2.7', factory: 'createQwen4Bot', modes: CPP_SUPPORTED_MODES },
  'claude55': { name: 'Claude Haiku 5.5 cpp 2.7', factory: 'createClaude55Bot', modes: CPP_SUPPORTED_MODES },
  'claude55-relay': { name: 'Claude Haiku 5.5 老版 cpp 2.7', factory: 'createClaude55RelayBot', modes: CPP_SUPPORTED_MODES, hidden: true },
  'muse13': { name: 'Muse Spark 1.3 cpp 2.7', factory: 'createMuse13Bot', modes: CPP_SUPPORTED_MODES },
  'minimax27': { name: 'MiniMax M2.7 cpp 2.7', factory: 'createMinimax27Bot', modes: CPP_SUPPORTED_MODES },
  'seedcode': { name: 'seedcode', factory: 'createDoubaoCodeNewBot', modes: CPP_SUPPORTED_MODES },
  'doubao-code-new': { name: 'seedcode', factory: 'createDoubaoCodeNewBot', modes: CPP_SUPPORTED_MODES, hidden: true },
  'ernie55': { name: 'Baidu Ernie 5.5 Flash Preview cpp 2.7', factory: 'createErnie55Bot', modes: CPP_SUPPORTED_MODES },
  'gpt62sol': { name: 'GPT6.2 Sol high cpp 2.7', factory: 'createGpt62SolBot', modes: CPP_SUPPORTED_MODES },
  'gemini4-helium': { name: 'Gemini 4 Helium cpp 2.7', factory: 'createGemini4HeliumBot', modes: CPP_SUPPORTED_MODES },
  'gemini4-neon': { name: 'Gemini 4 Neon cpp 2.7', factory: 'createGemini4NeonBot', modes: CPP_SUPPORTED_MODES },
  'hy41': { name: 'HY4.1 High cpp 2.7', factory: 'createHy41Bot', modes: CPP_SUPPORTED_MODES },
  'grok47': { name: 'Grok 4.7 cpp 2.7', factory: 'createGrok47Bot', modes: CPP_SUPPORTED_MODES },
  'qwen37': { name: 'Qwen3.7 Flash cpp 2.7', factory: 'createQwen37Bot', modes: CPP_SUPPORTED_MODES },
  'qwen38': { name: 'Qwen3.8 Flash high cpp 2.7', factory: 'createQwen38Bot', modes: CPP_SUPPORTED_MODES },
  'workbuddy-fast': { name: 'WorkbuddyGlobal AutoFast cpp 2.7', factory: 'createWorkbuddyFastBot', modes: CPP_SUPPORTED_MODES },
  'workbuddy-max': { name: 'WorkbuddyGlobal AutoMax cpp 2.7（半成品）', factory: 'createWorkbuddyMaxBot', modes: CPP_SUPPORTED_MODES },
  'deepseek-v4pro': { name: 'DeepSeek V4 Pro cpp 2.7', factory: 'createDeepseekV4ProBot', modes: CPP_SUPPORTED_MODES },
  'kimi-k2.5': { name: 'Kimi K2.5 cpp 2.7', factory: 'createKimiK25Bot', modes: CPP_SUPPORTED_MODES },
  'qwen-long': { name: 'Qwen Long cpp 2.7', factory: 'createQwenLongBot', modes: CPP_SUPPORTED_MODES },
  'qwen4-35b': { name: 'Qwen4 35B-a3b cpp 2.7', factory: 'createQwen435bBot', modes: CPP_SUPPORTED_MODES },
  'qwen35flash': { name: 'Qwen3.5 Flash cpp 2.7', factory: 'createQwen35FlashBot', modes: CPP_SUPPORTED_MODES },
  'qwen35-397b': { name: 'Qwen3.5 397B-a17b cpp 2.7', factory: 'createQwen35397bBot', modes: CPP_SUPPORTED_MODES },
  glm53flash: { name: 'GLM5.3 Flash cpp 2.7', factory: 'createGlm53FlashBot', modes: CPP_SUPPORTED_MODES },
  'kimi-k2.7-code': { name: 'Kimi K2.7 Code cpp 2.7', factory: 'createKimiK27CodeBot', modes: CPP_SUPPORTED_MODES_3_6 },
  'mimo-v2.6-pro-high': { name: 'MiMo V2.6 Pro high cpp 2.7', factory: 'createMimoV26ProHighBot', modes: CPP_SUPPORTED_MODES_3_6 },
  'deepseek-v4.1-flash-1017-xhigh': { name: 'DeepSeek V4.1 Flash 1017 xhigh cpp 2.7', factory: 'createDeepseekV41Flash1017XhighBot', modes: CPP_SUPPORTED_MODES_3_6 },
  minimax31flash: { name: 'MiniMax M3.1 Flash cpp 2.7', factory: 'createMinimax31FlashBot', modes: CPP_SUPPORTED_MODES_3_6 },
};
const CPP_VENDORS = [
  { id: 'builtin', name: '内置', sub: 'local', avatar: 'avatars/local.png' },
  { id: 'deepseek', name: '深度求索', sub: 'deepseek', avatar: 'avatars/deepseek.png', bots: ['deepseek-v4.1-flash-1017-xhigh', 'deepseek', 'deepseek-low', 'deepseek-v4pro'] },
  { id: 'qwen', name: '阿里云', sub: 'qwen', avatar: 'avatars/qwen-large.png', bots: ['qwen4', 'qwen4-35b', 'qwen38', 'qwen37', 'qwen35flash', 'qwen35-397b', 'qwen-long'] },
  { id: 'moonshot', name: '月之暗面', sub: 'kimi', avatar: 'avatars/kimi.png', bots: ['kimi', 'kimi-k2.7-code', 'kimi-k2.5'] },
  { id: 'minimax', name: '稀宇科技', sub: 'minimax', avatar: 'avatars/minimax.png', bots: ['minimax', 'minimax31flash', 'minimax27'] },
  { id: 'doubao', name: '字节跳动', sub: 'doubao', avatar: 'avatars/doubao.png', bots: ['seedcode', 'doubao-2.2', 'doubao', 'doubao-code'] },
  { id: 'claude', name: 'Anthropic', sub: 'claude', avatar: 'avatars/claude-large.png', bots: ['claude55'] },
  { id: 'gemini', name: 'Google', sub: 'gemini', avatar: 'avatars/gemini.png', bots: ['gemini4-helium', 'gemini4-neon', 'gemini4'] },
  { id: 'gpt', name: 'OpenAI', sub: 'gpt', avatar: 'avatars/gpt.png', bots: ['gpt-astra', 'gpt62sol', 'gpt6-luna'] },
  { id: 'glm', name: '智谱', sub: 'glm', avatar: 'avatars/glm.png', bots: ['glm', 'glm53flash'] },
  { id: 'mimo', name: '小米', sub: 'mimo', avatar: 'avatars/mimo.png', bots: ['mimo-v2.6-pro-high', 'mimo'] },
  { id: 'step', name: '阶跃星辰', sub: 'step', avatar: 'avatars/stepfun.png', bots: ['step5'] },
  { id: 'ernie', name: '百度', sub: 'ernie', avatar: 'avatars/ernie.png', bots: ['ernie55'] },
  { id: 'tencent', name: 'workbuddy', sub: '混元', avatar: 'avatars/hunyuan.png', bots: ['hy41', 'hy4', 'workbuddy-max', 'workbuddy-fast'] },
  { id: 'xai', name: 'xAI', sub: 'grok', avatar: 'avatars/grok.png', bots: ['grok47'] },
  { id: 'muse', name: 'Meta', sub: 'muse', avatar: 'avatars/muse.png', bots: ['muse13'] },
];
const CPP_VENDOR_BY_BOT = {};
for (const v of CPP_VENDORS) for (const k of (v.bots || [])) CPP_VENDOR_BY_BOT[k] = v.id;

const BOT_MODULES = {};

const THINK_LEVELS = { none: 0, low: 1, high: 3, max: 5 };
const THINK_LABELS = { none: '不思考', low: '低', high: '高', max: '最高' };

function seatThinkLevel(player = G.current) {
  const seat = G && G.seats ? G.seats[player] : null;
  if (!seat || seat.type !== 'ai') return 'none';
  const level = String(seat.thinkLevel || '').toLowerCase();
  if (THINK_LEVELS[level] !== undefined) return level;
  const n = Number(seat.think);
  if (Number.isFinite(n)) return n <= 0 ? 'none' : n <= 1 ? 'low' : n <= 3 ? 'high' : 'max';
  return 'low';
}

function seatThink(player = G.current) {
  if (!G || !G.seats || !G.seats[player] || G.seats[player].type !== 'ai') return null;
  return THINK_LEVELS[seatThinkLevel(player)] ?? 0;
}

function aiSandboxUsedFor(player = G.current) {
  if (!G) return 0;
  const v = G.aiSandboxUsed;
  return Array.isArray(v) ? (v[player] || 0) : (v || 0);
}

function setAiSandboxUsedFor(n, player = G.current) {
  if (!G) return;
  if (Array.isArray(G.aiSandboxUsed)) G.aiSandboxUsed[player] = n;
  else G.aiSandboxUsed = n;
}

function apiConnCount(player = G.current) {
  if (!G) return 0;
  return Array.isArray(G.apiConnFailures) ? (G.apiConnFailures[player] || 0) : (G.apiConnFailures || 0);
}

function apiRespCount(player = G.current) {
  if (!G) return 0;
  return Array.isArray(G.apiRespFailures) ? (G.apiRespFailures[player] || 0) : (G.apiRespFailures || 0);
}

function apiFailureError(message, type) {
  const e = new Error(message);
  e.apiFailureType = type;
  return e;
}

function classifyApiFailure(err) {
  if (err && err.apiFailureType) return err.apiFailureType;
  const msg = String(err && err.message || err || '');
  if (/请求超时|timeout|timed out|network|failed to fetch|fetch failed|连接失败|无法连接|ECONN|ENOTFOUND|socket|TLS|GnuTLS/i.test(msg)) return 'connection';
  return 'response';
}

function recordApiFailure(error, player = G.current) {
  if (!G) return { type: 'response', connection: 0, response: 0, limit: false };
  const type = classifyApiFailure(error);
  if (type === 'connection') {
    if (!Array.isArray(G.apiConnFailures)) G.apiConnFailures = [0, 0];
    G.apiConnFailures[player] = (G.apiConnFailures[player] || 0) + 1;
  } else {
    if (!Array.isArray(G.apiRespFailures)) G.apiRespFailures = [0, 0];
    G.apiRespFailures[player] = (G.apiRespFailures[player] || 0) + 1;
  }
  if (!Array.isArray(G.apiFailureLog)) G.apiFailureLog = [[], []];
  if (!Array.isArray(G.apiFailureLog[player])) G.apiFailureLog[player] = [];
  G.apiFailureLog[player].push({ type, at: new Date().toISOString(), error: String(error && error.message || error || '').slice(0, 300) });
  if (G.apiFailureLog[player].length > 20) G.apiFailureLog[player].shift();
  return { type, connection: apiConnCount(player), response: apiRespCount(player), limit: apiConnCount(player) >= 3 || apiRespCount(player) >= 15 };
}

function seatProfile(player = G.current) {
  const seat = G && G.seats ? G.seats[player] : null;
  if (!seat || seat.type !== 'ai') return null;
  return getAiProfile(seat.aiId);
}
function isHumanTurn() {
  if (!G) return false;
  if (G.net) return !!G.net.connected && G.net.localPlayer >= 0 && G.current === G.net.localPlayer && !G.net.pendingShot && !(trusteeAt(G.current) && trusteeAt(G.current).active);
  return !isAI(G.current);
}
function cueBall() { return G ? G.balls.find((b) => b.id === 0) : null; }
function activeBalls() { return G ? G.balls.filter((b) => b.active) : []; }
function groupName(g) { return g === 'solid' ? '全色 1–7' : g === 'stripe' ? '花色 9–15' : '未分组'; }
function shortGroup(g) { return g === 'solid' ? '全色' : g === 'stripe' ? '花色' : '开放'; }
function modeName(mode = G && (G.replayMode || G.mode)) {
  return ({ '8ball': '经典八球', '9ball': '九球', '10ball': '十球', rotation: '轮转追分', snooker: '斯诺克', snooker6: '6 红球斯诺克', '3ball': '三球', '6ball': '六球' })[mode] || '经典八球';
}
function modeTag(mode = G && (G.replayMode || G.mode)) {
  return ({ '8ball': '经典八球 · 8-BALL', '9ball': '九球 · 9-BALL', '10ball': '十球 · 10-BALL', rotation: '轮转追分 · ROTATION', snooker: '斯诺克 · SNOOKER', snooker6: '6 红球斯诺克 · 6-RED', '3ball': '三球 · 3-BALL', '6ball': '六球 · 6-BALL' })[mode] || '经典八球 · 8-BALL';
}
function modeShortTag(mode = G && (G.replayMode || G.mode)) {
  return ({ '8ball': '8-BALL', '9ball': '9-BALL', '10ball': '10-BALL', rotation: 'ROTATION', snooker: 'SNOOKER', snooker6: '6-RED SNOOKER', '3ball': '3-BALL', '6ball': '6-BALL' })[mode] || '8-BALL';
}
function lowestActiveBall() {
  if (!G) return null;
  const balls = G.balls.filter((b) => b.active && b.id !== 0);
  if (!balls.length) return null;
  return balls.reduce((a, b) => (a.num <= b.num ? a : b));
}
function colorForBall(b) {
  if (b.type === 'cue') return '#f2eee1';
  if (b.type === 'red') return SNOOKER_COLORS.red;
  if (b.type === 'color') return SNOOKER_COLORS[b.colorName] || '#888';
  if (b.type === 'eight') return '#171b1a';
  return BALL_COLORS[b.num] || '#999';
}
function textColorFor(hex) {
  const h = hex.replace('#', '');
  const r = parseInt(h.slice(0, 2), 16), g = parseInt(h.slice(2, 4), 16), b = parseInt(h.slice(4, 6), 16);
  return (r * 0.299 + g * 0.587 + b * 0.114) > 150 ? '#152018' : '#f7f4e8';
}

/* ---------------- rack / new game ---------------- */
function makeBall(id, num, type, x, y, extra = {}) {
  return {
    id, num, type, x, y, vx: 0, vy: 0, active: true, pocketed: false,
    x0: x, y0: y, ...extra,
  };
}

function rackEightBall(R) {
  const balls = [];
  const cueX = TABLE.x + TABLE.w * 0.22;
  const cueY = TABLE.y + TABLE.h / 2;
  balls.push(makeBall(0, 0, 'cue', cueX, cueY));

  const slots = new Array(15).fill(null);
  slots[4] = 8;
  const solids = shuffle([1, 2, 3, 4, 5, 6, 7]);
  const stripes = shuffle([9, 10, 11, 12, 13, 14, 15]);
  slots[10] = solids.pop();
  slots[14] = stripes.pop();
  const rest = shuffle([...solids, ...stripes]);
  let k = 0;
  for (let i = 0; i < 15; i++) if (slots[i] === null) slots[i] = rest[k++];

  const apexX = TABLE.x + TABLE.w * 0.75;
  const cy = TABLE.y + TABLE.h / 2;
  const dx = 2 * R * 0.866 + 0.35;
  const dy = 2 * R + 0.45;
  let idx = 0;
  for (let row = 0; row < 5; row++) {
    for (let j = 0; j <= row; j++) {
      const num = slots[idx];
      const x = apexX + row * dx;
      const y = cy + (j - row / 2) * dy;
      const type = num === 8 ? 'eight' : num < 8 ? 'solid' : 'stripe';
      balls.push(makeBall(idx + 1, num, type, x, y));
      if (row === 0 && j === 0) balls.rackApexId = idx + 1;
      idx++;
    }
  }
  balls.rackApexId = 1; // 1..15 ids follow rack slots; slot 0 is apex
  return balls;
}

function rackSmall(R, count) {
  const balls = [];
  const cy = TABLE.y + TABLE.h / 2;
  const cueX = TABLE.x + TABLE.w * 0.22;
  balls.push(makeBall(0, 0, 'cue', cueX, cy));
  const apexX = TABLE.x + TABLE.w * 0.75;
  const dx = 2 * R * 0.866 + 0.35;
  const dy = 2 * R + 0.45;
  const rows = count === 3 ? [1, 2] : [1, 2, 3];
  const rest = shuffle(Array.from({ length: count - 1 }, (_, i) => i + 2));
  let nums;
  if (count === 3) nums = [1, 3, 2];
  else { nums = [1, ...rest]; const pos = nums.indexOf(6); if (pos >= 0) nums.splice(pos, 1); nums.splice(4, 0, 6); }
  let idx = 0;
  for (let row = 0; row < rows.length; row++) {
    for (let j = 0; j < rows[row]; j++) {
      const num = nums[idx++];
      balls.push(makeBall(num, num, num === 8 ? 'eight' : num < 8 ? 'solid' : 'stripe', apexX + row * dx, cy + (j - (rows[row] - 1) / 2) * dy));
    }
  }
  balls.rackApexId = nums[0];
  return balls;
}

function rackNineBall(R) {
  const balls = [];
  const cy = TABLE.y + TABLE.h / 2;
  const cueX = TABLE.x + TABLE.w * 0.22;
  balls.push(makeBall(0, 0, 'cue', cueX, cy));

  const apexX = TABLE.x + TABLE.w * 0.75;
  const dx = 2 * R * 0.866 + 0.35;
  const dy = 2 * R + 0.45;
  const rows = [1, 2, 3, 2, 1];
  const positions = [];
  for (let row = 0; row < rows.length; row++) {
    for (let j = 0; j < rows[row]; j++) {
      positions.push({ x: apexX + row * dx, y: cy + (j - (rows[row] - 1) / 2) * dy });
    }
  }
  const order = new Array(9).fill(null);
  order[0] = 1;
  order[4] = 9;
  const rest = shuffle([2, 3, 4, 5, 6, 7, 8]);
  let k = 0;
  for (let i = 0; i < 9; i++) if (order[i] === null) order[i] = rest[k++];
  for (let i = 0; i < 9; i++) {
    const num = order[i];
    const type = num === 8 ? 'eight' : num < 8 ? 'solid' : 'stripe';
    balls.push(makeBall(num, num, type, positions[i].x, positions[i].y));
  }
  balls.rackApexId = 1;
  return balls;
}

function rackTenBall(R) {
  const balls = [];
  const cy = TABLE.y + TABLE.h / 2;
  const cueX = TABLE.x + TABLE.w * 0.22;
  balls.push(makeBall(0, 0, 'cue', cueX, cy));
  const apexX = TABLE.x + TABLE.w * 0.75;
  const dx = 2 * R * 0.866 + 0.35;
  const dy = 2 * R + 0.45;
  const rows = [1, 2, 3, 4];
  const positions = [];
  for (let row = 0; row < rows.length; row++) {
    for (let j = 0; j < rows[row]; j++) {
      positions.push({ x: apexX + row * dx, y: cy + (j - (rows[row] - 1) / 2) * dy });
    }
  }
  const order = new Array(10).fill(null);
  order[0] = 1;
  order[6] = 10;
  const rest = shuffle([2, 3, 4, 5, 6, 7, 8, 9]);
  let k = 0;
  for (let i = 0; i < 10; i++) if (order[i] === null) order[i] = rest[k++];
  for (let i = 0; i < 10; i++) {
    const num = order[i];
    const type = num === 8 ? 'eight' : num < 8 ? 'solid' : 'stripe';
    balls.push(makeBall(num, num, type, positions[i].x, positions[i].y));
  }
  balls.rackApexId = 1;
  return balls;
}

function rackRotation(R) {
  const balls = [];
  const cy = TABLE.y + TABLE.h / 2;
  const cueX = TABLE.x + TABLE.w * 0.22;
  balls.push(makeBall(0, 0, 'cue', cueX, cy));

  const slots = new Array(15).fill(null);
  slots[0] = 1;
  slots[4] = 15;
  slots[10] = 2;
  slots[14] = 3;
  const rest = shuffle([4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14]);
  let k = 0;
  for (let i = 0; i < 15; i++) if (slots[i] === null) slots[i] = rest[k++];

  const apexX = TABLE.x + TABLE.w * 0.75;
  const dx = 2 * R * 0.866 + 0.35;
  const dy = 2 * R + 0.45;
  let idx = 0;
  for (let row = 0; row < 5; row++) {
    for (let j = 0; j <= row; j++) {
      const num = slots[idx];
      const type = num === 8 ? 'eight' : num < 8 ? 'solid' : 'stripe';
      balls.push(makeBall(num, num, type, apexX + row * dx, cy + (j - row / 2) * dy));
      idx++;
    }
  }
  balls.rackApexId = 1;
  return balls;
}

function rackSnooker(R, redCount = 15) {
  const balls = [];
  const cy = TABLE.y + TABLE.h / 2;
  const baulkX = TABLE.x + TABLE.w * 0.206;
  const dR = 74;
  const cueX = baulkX - 26, cueY = cy + 30;
  balls.push(makeBall(0, 0, 'cue', cueX, cueY));

  const pinkX = TABLE.x + TABLE.w * 0.75;
  const blackX = TABLE.x + TABLE.w * 0.925;
  const spots = {
    yellow: { x: baulkX, y: cy + dR },
    green: { x: baulkX, y: cy - dR },
    brown: { x: baulkX, y: cy },
    blue: { x: TABLE.x + TABLE.w * 0.5, y: cy },
    pink: { x: pinkX, y: cy },
    black: { x: blackX, y: cy },
  };

  let id = 1;
  const apexX = pinkX + 2 * R + 4;
  const dx = 2 * R * 0.866 + 0.3;
  const dy = 2 * R + 0.35;
  const redRows = redCount <= 6 ? 3 : 5;
  for (let row = 0; row < redRows; row++) {
    for (let j = 0; j <= row; j++) {
      balls.push(makeBall(id++, 0, 'red', apexX + row * dx, cy + (j - row / 2) * dy));
    }
  }
  const exposed = balls.filter((b) => b.type === 'red').sort((a, b) => (b.x + b.y * 0.2) - (a.x + a.y * 0.2))[0];
  if (exposed) balls.rackApexId = exposed.id;
  const order = ['yellow', 'green', 'brown', 'blue', 'pink', 'black'];
  for (const c of order) {
    balls.push(makeBall(id++, COLOR_VALUES[c], 'color', spots[c].x, spots[c].y, {
      colorName: c, spotX: spots[c].x, spotY: spots[c].y, value: COLOR_VALUES[c],
    }));
  }
  return balls;
}

function thinkPriority(level) {
  return ({ max: 4, high: 3, low: 2, none: 1 })[level] || 0;
}

function difficultyPriority(level) {
  return ({ ultimate: 6, break: 5, extreme: 4, master: 3, normal: 2, easy: 1 })[level] || 0;
}

function seatSuffix(n) {
  let s = '';
  n = Math.max(0, Math.floor(n));
  do { s = String.fromCharCode(65 + (n % 26)) + s; n = Math.floor(n / 26) - 1; } while (n >= 0);
  return s;
}

function computeSeatNames(seats) {
  const bases = seats.map((seat, i) => seatName(seat, i));
  const groups = new Map();
  bases.forEach((base, i) => {
    const key = String(base).toLowerCase();
    if (!groups.has(key)) groups.set(key, []);
    groups.get(key).push(i);
  });
  const names = bases.slice();
  for (const idxs of groups.values()) {
    if (idxs.length < 2) continue;
    idxs.sort((a, b) => {
      const sa = seats[a], sb = seats[b];
      return thinkPriority(seatThinkLevelForSeat(sb)) - thinkPriority(seatThinkLevelForSeat(sa)) ||
        difficultyPriority(sb.difficulty) - difficultyPriority(sa.difficulty) ||
        a - b;
    });
    idxs.forEach((idx, n) => { names[idx] = `${bases[idx]} ${seatSuffix(n)}`; });
  }
  return names;
}

function seatThinkLevelForSeat(seat) {
  if (!seat) return 'none';
  if (seat.type !== 'ai') return 'none';
  return ['none', 'low', 'high', 'max'].includes(seat.thinkLevel) ? seat.thinkLevel : 'low';
}

function seatDisplayName(index) {
  if (G && Array.isArray(G.seatNames) && G.seatNames[index]) return G.seatNames[index];
  return seatName(G && G.seats ? G.seats[index] : null, index);
}

function legacySeats(opponent) {
  const diff = S.difficulty || 'normal';
  const aiId = (S.aiProfiles && S.aiProfiles[0] && S.aiProfiles[0].id) || 'ai1';
  if (opponent === 'human') return [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'human', difficulty: diff, thinkLevel: 'none' }];
  if (opponent === 'api') return [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'ai', aiId, difficulty: diff, thinkLevel: 'low' }];
  if (opponent === 'custom') return [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'custom', difficulty: diff, thinkLevel: 'none' }];
  if (opponent === 'bots') return [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'bot-deepseek', difficulty: diff, thinkLevel: 'none' }];
  if (opponent === 'lan') return [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'lan', difficulty: diff, thinkLevel: 'none' }];
  return [{ type: 'human', difficulty: diff, thinkLevel: 'none' }, { type: 'local', difficulty: diff, thinkLevel: 'none' }];
}

function seatsOpponent(seats) {
  if (seats.some((x) => x.type === 'lan')) return 'lan';
  if (seats.every((x) => x.type === 'human')) return 'human';
  if (seats.some((x) => String(x.type).startsWith('bot-'))) return 'bots';
  if (seats.some((x) => x.type === 'custom')) return 'custom';
  if (seats.some((x) => x.type === 'ai')) return 'api';
  return 'local';
}

function newGame(opts = {}) {
  if (!opts.preview && !REPLAY_ACTIVE && RECORDER && !RECORDER.finalized) finalizeReplay(null);
  if (G && G.net && G.net.stateTimer) clearTimeout(G.net.stateTimer);
  clearTimeout(aiTimer);
  clearTimeout(bannerTimer);
  aiToken++;
  hideSimNotice();
  PHYS_ACC = 0;
  const requestedMode = opts.mode || S.mode;
  const mode = requestedMode === 'snooker6' ? 'snooker' : requestedMode;
  let seats;
  if (Array.isArray(opts.seats)) seats = opts.seats.map((x) => ({ ...x }));
  else if (opts.opponent) seats = legacySeats(opts.opponent);
  else if (Array.isArray(S.seats)) seats = S.seats.map((x) => ({ ...x }));
  else seats = legacySeats(S.opponent);
  const opponent = seatsOpponent(seats);
  const R = mode === 'snooker' ? 9.4 : 11.2;
  const balls = requestedMode === 'snooker6' ? rackSnooker(R, 6)
    : mode === 'snooker' ? rackSnooker(R)
    : mode === '3ball' ? rackSmall(R, 3)
    : mode === '6ball' ? rackSmall(R, 6)
    : mode === '10ball' ? rackTenBall(R)
    : mode === '9ball' ? rackNineBall(R)
    : mode === 'rotation' ? rackRotation(R)
    : rackEightBall(R);
  const seatNames = computeSeatNames(seats);
  const p0Name = seatNames[0];
  const p1Name = seatNames[1];
  G = {
    mode, replayMode: requestedMode, opponent, difficulty: seats[1].difficulty || S.difficulty, R,
    trustees: [null, null],
    costStart: !opts.preview && !REPLAY_ACTIVE ? { ...(S.tokenUsage && S.tokenUsage.cost || {}) } : null,
    playerCosts: [{ calls: 0, cost: {} }, { calls: 0, cost: {} }],
    balls,
    seats,
    seatNames,
    players: [
      { name: p0Name, isAI: seats[0].type === 'local' || seats[0].type === 'ai' || seats[0].type === 'custom' || String(seats[0].type).startsWith('bot-'), group: null, score: 0 },
      { name: p1Name, isAI: seats[1].type === 'local' || seats[1].type === 'ai' || seats[1].type === 'custom' || String(seats[1].type).startsWith('bot-'), group: null, score: 0 },
    ],
    current: 0,
    lastShownTurn: null,
    phase: 'aim',
    winner: null,
    breakShot: true,
    openTable: mode === '8ball',
    ballInHand: false,
    freeBallDrag: false,
    firstContact: null,
    pottedThisShot: [],
    pocketAnims: [],
    shotActive: false,
    shotIndex: 0,
    aimAngle: 0,
    fineDelta: 0,
    power: 0.1,
    aiThinking: false,
    aiPlan: null,
    aimHint: null,
    draggingCue: false,
    lastValidCue: null,
    log: [],
    snooker: null,
    paused: false,
    startedAt: Date.now(),
    resolvePending: false,
    shake: 0,
    targetsHit: 0,
    overReason: '',
    aiRetry: 0,
    shellAI: { 0: null, 1: null },
    aiLevel: { 0: seats[0].difficulty || S.difficulty, 1: seats[1].difficulty || S.difficulty },
    aiThinkLimit: AI_THINK_OVERRIDE,
    aiShotThinkLimit: AI_SHOT_LIMIT_OVERRIDE,
    aiSandboxUsed: [0, 0],
    aiAdvancedUsed: [0, 0],
    cppSandboxUsed: [0, 0],
    aiAdvancedMarks: [[], []],
    playerSandboxUsed: [0, 0],
    playerSandboxShotUsed: [0, 0],
    apiConnFailures: [0, 0],
    apiRespFailures: [0, 0],
    apiFailureLog: [[], []],
    _hintKey: null,
    _hint: null,
  };
  tableCache = null;
  if (mode === 'snooker') {
    G.snooker = {
      ballOn: 'red',
      redsLeft: requestedMode === 'snooker6' ? 6 : 15,
      colorsPhase: false,
      lastColor: false,
      breakScore: 0,
      bestBreak: 0,
    };
  }
  // aim at rack apex initially
  const cue = cueBall();
  const apex = balls.find((b) => b.id === balls.rackApexId) || balls.find((b) => b.active && b.id !== 0);
  if (apex && cue) G.aimAngle = Math.atan2(apex.y - cue.y, apex.x - cue.x);
  if (!opts.silent) {
    addLog(`新一局${modeName(mode)}，你先开球`, true);
    showToast(`${modeName(mode)} · 你先开球`);
  }
  updateHUD();
  updatePowerUI();
  saveSettings();
  drawStatic();
  if (!opts.preview && !REPLAY_ACTIVE) startReplayRecording(requestedMode, G.opponent);
  if (!opts.preview && !REPLAY_ACTIVE) setTimeout(() => maybeAi(), 220);
}

function apiShortName() {
  const p = PROVIDERS[S.provider] || PROVIDERS.custom;
  return 'AI · ' + (S.model || p.short).replace(/^.*\//, '').slice(0, 14);
}

/* ---------------- HUD ---------------- */
function updatePowerUI() {
  updateCueDock();
}

function ballChip(b, extraClass = '') {
  const col = colorForBall(b);
  if (b.type === 'stripe') {
    return `<span class="mini stripe ${extraClass}" style="--c:${col}"><span>${b.num}</span></span>`;
  }
  return `<span class="mini ${extraClass}" style="background:${col};color:${textColorFor(col)}">${b.num || ''}</span>`;
}

function countGroup(pidx, group) {
  return G.balls.filter((b) => b.active && b.type === group).length;
}

function activeReds() {
  return G.balls.filter((b) => b.active && b.type === 'red').length;
}

function activeColors() {
  return G.balls.filter((b) => b.active && b.type === 'color');
}

function lowestColor() {
  const cs = activeColors();
  if (!cs.length) return null;
  return cs.reduce((a, b) => (a.value <= b.value ? a : b));
}

function ballOnLabel() {
  if (!G) return '';
  if (G.mode === 'snooker') {
    const on = G.snooker.ballOn;
    if (on === 'red') return '红球';
    if (on === 'color') return '任意彩球';
    if (on === 'last-color') return '最后一颗红球后的彩球';
    const c = G.balls.find((b) => b.type === 'color' && b.value === on);
    if (c) return `${cnColor(c.colorName)}（${c.value} 分）`;
    return '彩球';
  }
  if (G.mode === '9ball' || G.mode === '10ball' || G.mode === '3ball' || G.mode === '6ball' || G.mode === 'rotation') {
    const low = lowestActiveBall();
    return low ? `${low.num} 号球` : '—';
  }
  const p = G.players[G.current];
  if (!p.group) return '任意非黑八球';
  if (countGroup(G.current, p.group) === 0) return '黑八';
  return groupName(p.group);
}

function cnColor(c) {
  return { yellow: '黄球', green: '绿球', brown: '咖啡球', blue: '蓝球', pink: '粉球', black: '黑球' }[c] || c;
}

function playerSandboxUsedFor(p = G ? G.current : 0) {
  return Array.isArray(G && G.playerSandboxUsed) ? (G.playerSandboxUsed[p] || 0) : 0;
}

function playerSandboxShotUsedFor(p = G ? G.current : 0) {
  return Array.isArray(G && G.playerSandboxShotUsed) ? (G.playerSandboxShotUsed[p] || 0) : 0;
}

function updateSandboxButton() {
  const btn = $('#sandboxBtn');
  if (!btn) return;
  if (!G || SB || REPLAY_ACTIVE || G.phase !== 'aim' || G.ballInHand || !isHumanTurn() || G.aiThinking) {
    btn.hidden = true; return;
  }
  const turn = aiThinkRounds();
  const shot = aiSandboxPerShot();
  const used = playerSandboxUsedFor();
  const shotUsed = playerSandboxShotUsedFor();
  btn.hidden = false;
  btn.disabled = used >= turn || shotUsed >= shot;
  btn.textContent = btn.disabled ? '沙箱已用完' : `进入沙箱 ${Math.max(0, turn - used)}/${turn}`;
}

function sandboxResultSummary(first, potted, cuePotted, foul, foulReason, scores) {
  const parts = [];
  parts.push(`首碰 ${first ? (first.num || first.type) : '未碰球'}`);
  parts.push(`进球 ${(potted || []).map((b) => b.num || b.type).join('、') || '无'}`);
  if (cuePotted) parts.push('白球落袋');
  if (foul) parts.push(`犯规 ${foulReason || ''}`);
  parts.push(`比分 ${(scores || []).join(' : ')}`);
  return parts.join(' · ');
}

function updateSandboxButton() {
  const btn = $('#sandboxBtn');
  if (!btn) return;
  if (PLAYER_SANDBOX) {
    btn.hidden = false;
    btn.disabled = !!G.playerSandboxDone;
    btn.textContent = G.playerSandboxDone ? '沙箱结果 · 即将返回' : '取消沙箱';
    return;
  }
  if (!G || SB || REPLAY_ACTIVE || G.phase !== 'aim' || G.ballInHand || !isHumanTurn() || G.aiThinking) {
    btn.hidden = true; return;
  }
  const turn = aiThinkRounds();
  const shot = aiSandboxPerShot();
  const used = playerSandboxUsedFor();
  const shotUsed = playerSandboxShotUsedFor();
  btn.hidden = false;
  btn.disabled = used >= turn || shotUsed >= shot;
  btn.textContent = btn.disabled ? '沙箱已用完' : `进入沙箱 ${Math.max(0, turn - used)}/${turn}`;
}

function trusteeAt(seat) {
  return G && Array.isArray(G.trustees) ? G.trustees[seat] : null;
}

function trusteeSeatIndex() {
  if (!G || SB || REPLAY_ACTIVE || isLanGame()) return -1;
  return 0;
}

function trusteeChoiceLabel(choice) {
  if (!choice || choice === 'human') return '自己打';
  if (choice === 'local') return '内置算法';
  if (choice === 'custom') return '外部 C++';
  if (choice.startsWith('cpp:')) {
    const cfg = WASM_BOTS[choice.slice(4)];
    return 'C++ · ' + ((cfg && cfg.name) || choice.slice(4));
  }
  if (choice.startsWith('llm:')) {
    const id = choice.slice(4);
    const p = (S.aiProfiles || []).find((x) => x.id === id);
    return 'LLM · ' + ((p && (p.name || p.id)) || id);
  }
  return '托管';
}

function trusteeSeatForChoice(choice, base) {
  if (!base) return null;
  if (choice === 'local') return { ...base, type: 'local', thinkLevel: 'none' };
  if (choice === 'custom') {
    if (!S.customAlgoLoaded) return null;
    return { ...base, type: 'custom', thinkLevel: 'none' };
  }
  if (choice.startsWith('cpp:')) {
    const kind = choice.slice(4);
    const cfg = WASM_BOTS[kind];
    if (!cfg || (Array.isArray(cfg.modes) && !cfg.modes.includes(G.replayMode || G.mode))) return null;
    return { ...base, type: 'bot-' + kind, thinkLevel: 'none' };
  }
  if (choice.startsWith('llm:')) {
    const id = choice.slice(4);
    if (!(S.aiProfiles || []).some((p) => p.id === id)) return null;
    return { ...base, type: 'ai', aiId: id, thinkLevel: 'low' };
  }
  return null;
}

function updateTrusteeUI() {
  const menu = $('#menuTrustee');
  const note = $('#menuTrusteeNote');
  const t = trusteeAt(0);
  const active = !!(t && t.active);
  const show = !!(G && !REPLAY_ACTIVE && !SB && G.phase !== 'over' && G.phase !== 'shooting' && !isLanGame() && !$('#welcome').classList.contains('show'));
  if (menu) menu.hidden = !show;
  if (note) note.textContent = active ? '托管中 · ' + trusteeChoiceLabel(t.choice) : '选择 C++/LLM 代打';
}

function openSeatCard(seatIndex) {
  if (!G || REPLAY_ACTIVE || SB) return;
  if (isLanGame()) {
    if (G.net && lanSeatOfClient(localNetId()) < 0) {
      openRoomModal();
      return;
    }
    openTrusteePicker(seatIndex);
    return;
  }
  openTrusteePicker(seatIndex);
}

function setTrusteeChoice(choice, seatIndex = trusteeSeatIndex()) {
  if (!G || REPLAY_ACTIVE || SB) return false;
  const idx = seatIndex === 0 || seatIndex === 1 ? seatIndex : -1;
  if (idx < 0) { showToast('请选择要更换的座位', true); return false; }
  if (G.net) {
    if (choice === 'human') {
      if (!trusteeAt(idx) || !trusteeAt(idx).active) return true;
      if (!lanMayCancelTrustee(localNetId(), idx)) { showToast('你不能取消这个托管', true); return false; }
      lanRequestRoomAction({ type: 'trustee-cancel', seat: idx });
      return true;
    }
    if (!lanMayTrustee(localNetId())) { showToast('当前规则不允许你托管', true); return false; }
    if (G.phase === 'over') return false;
    const res = lanRequestRoomAction({ type: 'trustee', seat: idx, choice, label: trusteeChoiceLabel(choice) });
    if (G.net.role === 'host') {
      // local host action is synchronous
    }
    return true;
  }
  if (choice === 'human') {
    const t = trusteeAt(idx);
    if (t && t.active) return stopTrustee(idx);
    if (isLanGame()) return false;
    const old = G.seats[idx] || {};
    if (!Array.isArray(G.trustees)) G.trustees = [null, null];
    G.trustees[idx] = null;
    G.seats[idx] = { ...old, type: 'human', thinkLevel: 'none' };
    delete G.seats[idx].aiId;
    G.seatNames = computeSeatNames(G.seats);
    if (G.seatNames[idx]) G.players[idx].name = G.seatNames[idx];
    G.players[idx].isAI = false;
    G.opponent = seatsOpponent(G.seats);
    G.lastShownTurn = null;
    updateHUD();
    showToast(idx === 0 ? '已切回自己打' : '已切回玩家');
    return true;
  }
  if (G.phase === 'over') return false;
  if (isLanGame()) return false;
  const existing = trusteeAt(idx);
  const base = existing && existing.active ? existing.originalSeat : G.seats[idx];
  if (!base) return false;
  const seat = trusteeSeatForChoice(choice, base);
  if (!seat) { showToast('这个模型不能用于当前模式', true); return false; }
  clearTimeout(aiTimer);
  aiToken++;
  G.aiThinking = false;
  G.aiPlan = null;
  G.aiRetry = 0;
  G.seats[idx] = seat;
  if (!Array.isArray(G.trustees)) G.trustees = [null, null];
  G.trustees[idx] = { active: true, choice, seatIndex: idx, owner: 'local', originalSeat: { ...base } };
  G.seatNames = computeSeatNames(G.seats);
  if (G.seatNames[idx]) G.players[idx].name = G.seatNames[idx];
  G.players[idx].isAI = true;
  G.opponent = seatsOpponent(G.seats);
  G.lastShownTurn = null;
  updateHUD();
  showToast((idx === 0 ? '' : 'P2 ') + '已更换为 ' + trusteeChoiceLabel(choice));
  if (!paused && G.current === idx && G.phase !== 'over' && G.phase !== 'shooting') maybeAi();
  return true;
}

function stopTrustee(seatIndex = trusteeSeatIndex()) {
  const t = trusteeAt(seatIndex);
  if (!G || !t || !t.active) return false;
  clearTimeout(aiTimer);
  aiToken++;
  G.aiThinking = false;
  G.aiPlan = null;
  G.aiRetry = 0;
  G.trustees[seatIndex] = null;
  G.seats[seatIndex] = { ...t.originalSeat };
  G.seatNames = computeSeatNames(G.seats);
  if (G.seatNames[seatIndex]) G.players[seatIndex].name = G.seatNames[seatIndex];
  G.players[seatIndex].isAI = isAI(seatIndex);
  G.opponent = seatsOpponent(G.seats);
  G.lastShownTurn = null;
  updateHUD();
  showToast('已取消托管，恢复原座位');
  return true;
}

const ROOM_RULE_TEXT = [
  '仅房主可以安排托管、换座和邀请；成员不能自助托管，也不能操作别人。',
  '局内成员可以托管；只有房主可以安排换座和邀请。',
  '局内成员可以托管、换座和邀请；观众由房主或局内成员安排入座。',
  '局内成员可以托管、换座和邀请；观众可以申请入座，需房主和目标座位成员同时同意。',
  '局内成员可以托管、换座和邀请；观众可以申请入座，只需目标座位成员同意。',
];

function roomInfoNow() {
  if (!G || !G.net) return null;
  return G.net.role === 'host' ? lanRoomInfo() : (LAN.room || null);
}

function roomSeatOf(room, id) {
  if (!room || !id) return -1;
  for (let s = 0; s < 2; s++) if ((room.controllers[s] || []).includes(id)) return s;
  return -1;
}

function roomClientName(room, id) {
  const c = room && Array.isArray(room.clients) ? room.clients.find((x) => x.id === id) : null;
  return c ? c.name : (id === 'host' ? '房主' : (id || '空座'));
}

function maybePromptPending() {
  if (!G || !G.net) return;
  const room = roomInfoNow();
  if (!room) return;
  const id = localNetId();
  const p = (room.pending || []).find((x) => (x.required || []).includes(id));
  if (!p) { if (LAN.shownPending) LAN.shownPending = ''; return; }
  if (LAN.shownPending === p.id) return;
  LAN.shownPending = p.id;
  showToast(`有观众申请坐 P${p.seat + 1}，请在房间中处理`, true);
  if (!anyModalOpen()) openRoomModal();
}

function updateRoomUI() {
  const modal = $('#roomModal');
  if (!modal || !modal.classList.contains('show')) return;
  if (!G || !G.net) return;
  const room = roomInfoNow();
  if (!room) return;
  const host = G.net.role === 'host';
  const localId = localNetId();
  const localSeat = roomSeatOf(room, localId);
  const selectedRule = Number(room.seatRule || LAN.seatRule || 0);
  const rule = $('#roomRule');
  if (rule) {
    rule.innerHTML = ROOM_RULE_TEXT.map((t, i) => `<option value="${i}">${i}. ${esc(t.slice(0, 22))}${t.length > 22 ? '…' : ''}</option>`).join('');
    rule.value = String(selectedRule);
    rule.disabled = !host || !!LAN.bt;
    if (typeof window.refreshSelectLabels === 'function') window.refreshSelectLabels();
  }
  const ruleWrap = $('#roomRuleWrap');
  if (ruleWrap) ruleWrap.hidden = !host || !!LAN.bt;
  const note = $('#roomRuleNote');
  if (note) note.textContent = ROOM_RULE_TEXT[selectedRule] || '';
  const canTrustee = host || (selectedRule >= 1 && localSeat >= 0);
  const canArrange = !LAN.bt && (host || (selectedRule >= 2 && localSeat >= 0));
  const seats = $('#roomSeats');
  if (seats) {
    seats.innerHTML = [0, 1].map((s) => {
      const cid = (room.controllers[s] || [])[0] || null;
      const t = trusteeAt(s);
      const name = t && t.active ? (t.label || trusteeChoiceLabel(t.choice)) : (cid ? roomClientName(room, cid) : '空座');
      const owner = t && t.active ? roomClientName(room, t.owner) : '';
      return `<div class="room-seat-row">
        <span class="room-tag">P${s + 1}</span>
        <span class="grow"><b>${esc(name)}</b>${t && t.active ? ` <span class="room-tag ai">托管</span> <small>${esc(owner)} 付费</small>` : ` <span class="room-tag">${cid ? '玩家' : '空座'}</span>`}</span>
        ${canTrustee ? `<button class="room-btn primary" data-room-ai="${s}">托管 / 换 AI</button>` : ''}
        ${t && t.active && lanMayCancelTrustee(localId, s) ? `<button class="room-btn danger" data-room-cancel-ai="${s}">取消托管</button>` : ''}
        ${host && !LAN.bt ? `<button class="room-btn" data-room-empty="${s}">清空座位</button>` : ''}
      </div>`;
    }).join('');
  }
  const clients = $('#roomClients');
  if (clients) {
    clients.innerHTML = `<div class="room-seat-row"><b>房间成员</b></div>` + (room.clients || []).map((c) => {
      const s = roomSeatOf(room, c.id);
      const tags = [
        c.isHost ? '房主' : '',
        c.id === localId ? '你' : '',
        s >= 0 ? `P${s + 1}` : '观众',
      ].filter(Boolean);
      const buttons = [];
      if (canArrange) {
        for (const seat of [0, 1]) {
          if (seat !== s) buttons.push(`<button class="room-btn" data-room-client="${esc(c.id)}" data-room-seat="${seat}">${s >= 0 ? '换到' : '请坐'} P${seat + 1}</button>`);
        }
        if (s >= 0 && host) buttons.push(`<button class="room-btn" data-room-client="${esc(c.id)}" data-room-seat="-1">观众</button>`);
      }
      if (!s && localSeat < 0 && c.id === localId && selectedRule >= 3) {
        buttons.push('<button class="room-btn primary" data-room-sit="0">申请 P1</button><button class="room-btn primary" data-room-sit="1">申请 P2</button>');
      }
      return `<div class="room-client-row"><span class="grow"><b>${esc(c.name)}</b> ${tags.map((x) => `<span class="room-tag ${x === '你' ? 'you' : ''}">${esc(x)}</span>`).join(' ')}</span>${buttons.join('')}</div>`;
    }).join('');
  }
  const pending = $('#roomPending');
  if (pending) {
    const list = Array.isArray(room.pending) ? room.pending : [];
    pending.innerHTML = list.length ? list.map((p) => {
      const requiredNames = (p.required || []).map((id) => roomClientName(room, id)).join('、');
      const canAct = host || (p.required || []).includes(localId);
      const canApprove = (p.required || []).includes(localId) || (host && !(p.required || []).length);
      const done = (p.approvals || []).map((id) => roomClientName(room, id)).join('、');
      return `<div class="room-pending-row"><span class="grow"><b>${esc(roomClientName(room, p.clientId))}</b> 申请 P${p.seat + 1} · 需 ${esc(requiredNames || '无需审批')}${done ? `（已同意：${esc(done)}）` : ''}</span>
        ${canApprove ? `<button class="room-btn primary" data-room-pending="${esc(p.id)}" data-room-approve="1">同意</button>` : ''}
        ${canAct ? `<button class="room-btn danger" data-room-pending="${esc(p.id)}" data-room-approve="0">拒绝</button>` : ''}
      </div>`;
    }).join('') : '<div class="room-empty">没有待处理的入座申请</div>';
  }
}

function openRoomModal() {
  if (!G || !G.net) { showToast('当前不在联机房间', true); return; }
  openModal('roomModal');
  updateRoomUI();
}

function openTrusteePicker(seatIndex = trusteeSeatIndex()) {
  if (!G || REPLAY_ACTIVE || SB) return;
  if (G.phase === 'over' || G.phase === 'shooting') return;
  if (G.net && !lanMayTrustee(localNetId())) { showToast('当前规则不允许你托管', true); return; }
  const idx = seatIndex === 0 || seatIndex === 1 ? seatIndex : -1;
  if (idx < 0) return;
  const t = trusteeAt(idx);
  clearTimeout(aiTimer);
  aiToken++;
  if (G.aiThinking) G.aiThinking = false;
  G.aiPlan = null;
  updateHUD();
  SEAT_PICKER_REPLAY = null;
  SEAT_PICKER_TRUSTEE = { choice: t && t.active ? t.choice : 'human', seatIndex: idx, online: !!G.net };
  const title = $('#seatTypeTitle');
  if (title) title.textContent = idx === 0 ? '更换 P1 座位' : '更换 P2 座位';
  const cur = seatValueFromReplayChoice(SEAT_PICKER_TRUSTEE.choice);
  if (String(cur).startsWith('bot-')) {
    const vid = CPP_VENDOR_BY_BOT[String(cur).slice(4)];
    if (vid) SEAT_VENDOR_ACTIVE = vid;
  } else if (cur === 'local' || cur === 'custom') {
    SEAT_VENDOR_ACTIVE = 'builtin';
  }
  renderSeatTypeList(idx);
  const tabsEl = $('#seatTypeList .vendor-tabs');
  const activeTab = tabsEl && tabsEl.querySelector('.vendor-tab.active');
  if (tabsEl && activeTab) {
    const tr = tabsEl.getBoundingClientRect(), ar = activeTab.getBoundingClientRect();
    if (ar.left < tr.left || ar.right > tr.right) tabsEl.scrollLeft = Math.max(0, tabsEl.scrollLeft + ar.left - tr.left - 12);
  }
  paused = true;
  const modal = $('#seatTypeModal');
  if (modal) modal.classList.add('show');
}


function enterPlayerSandbox() {
  if (PLAYER_SANDBOX) { cancelPlayerSandbox(); return; }
  if (!G || SB || G.phase !== 'aim' || G.ballInHand || !isHumanTurn() || G.aiThinking) return;
  const turn = aiThinkRounds();
  const shot = aiSandboxPerShot();
  const used = playerSandboxUsedFor();
  const shotUsed = playerSandboxShotUsedFor();
  if (used >= turn) { showToast('本回合沙箱次数已用完', true); return; }
  if (shotUsed >= shot) { showToast('本杆沙箱次数已用完', true); return; }
  const real = G;
  let clone;
  try { clone = JSON.parse(JSON.stringify(G)); } catch (e) { showToast('沙箱复制失败：' + e.message, true); return; }
  real.playerSandboxUsed[real.current] = used + 1;
  real.playerSandboxShotUsed[real.current] = shotUsed + 1;
  clone.net = null;
  clone.playerSandboxActive = true;
  clone.playerSandboxDone = false;
  clone.aiThinking = false;
  clone.phase = 'aim';
  PLAYER_SANDBOX = { real, used: used + 1, shotUsed: shotUsed + 1, turn, shot, angle: clone.aimAngle, power: clone.power, timer: null };
  G = clone;
  SANDBOX_TINT = SANDBOX_TINTS[(SANDBOX_COLOR_INDEX++) % SANDBOX_TINTS.length].color;
  tableCache = null;
  showBanner('沙箱模式', '只允许 1 杆，打完 5 秒自动返回', 'good', 5000);
  updateHUD();
}

function finishPlayerSandboxShot() {
  if (!PLAYER_SANDBOX || G.playerSandboxDone) return;
  G.playerSandboxDone = true;
  const first = G.playerSandboxFirst || G.firstContact;
  const potted = [...(G.playerSandboxPotted || G.pottedThisShot || [])];
  const cuePotted = potted.some((b) => b.id === 0);
  const foul = !!G.lastFoul;
  const scores = G.players.map((p) => p.score);
  const summary = sandboxResultSummary(first, potted, cuePotted, foul, G.lastFoul, scores);
  replayRecordSandbox({
    call: PLAYER_SANDBOX.used, used: PLAYER_SANDBOX.used, limit: PLAYER_SANDBOX.turn,
    shotUsed: PLAYER_SANDBOX.shotUsed, shotLimit: PLAYER_SANDBOX.shot,
    player: true, source: 'player',
    shot: { angleDeg: Math.round(PLAYER_SANDBOX.angle * 1800 / Math.PI) / 10, power: Math.round(PLAYER_SANDBOX.power * 100) },
    result: {
      first: first ? { num: first.num, type: first.type } : null,
      potted: potted.map((b) => ({ id: b.id, num: b.num, type: b.type })),
      cuePotted, foul, foulReason: G.lastFoul || '', scores,
      nextPlayer: G.current, ballInHand: !!G.ballInHand, frames: [],
    },
  });
  showBanner('沙箱结果', summary, foul ? 'bad' : '', 5000);
  updateHUD();
  clearTimeout(PLAYER_SANDBOX.timer);
  PLAYER_SANDBOX.timer = setTimeout(restorePlayerSandbox, 5000);
}

function restorePlayerSandbox() {
  if (!PLAYER_SANDBOX) return;
  const s = PLAYER_SANDBOX;
  clearTimeout(s.timer);
  G = s.real;
  G.playerSandboxActive = false;
  G.playerSandboxDone = false;
  SANDBOX_TINT = null;
  PLAYER_SANDBOX = null;
  updateHUD();
  showToast('已返回正式球局');
}

function cancelPlayerSandbox() {
  if (!PLAYER_SANDBOX) return;
  const s = PLAYER_SANDBOX;
  if (!G.playerSandboxDone) {
    s.real.playerSandboxUsed[s.real.current] = Math.max(0, playerSandboxUsedFor() - 1);
    s.real.playerSandboxShotUsed[s.real.current] = Math.max(0, playerSandboxShotUsedFor() - 1);
  }
  G = s.real;
  G.playerSandboxActive = false;
  G.playerSandboxDone = false;
  SANDBOX_TINT = null;
  PLAYER_SANDBOX = null;
  updateHUD();
  showToast('已取消沙箱');
}


function updateHUD() {
  if (!G || SB) return;
  const logo = document.querySelector('.logo-ball span');
  if (logo) logo.textContent = ({ '8ball': '8', '9ball': '9', '10ball': '10', '3ball': '3', '6ball': '6', 'snooker': G.replayMode === 'snooker6' ? '6' : 'S', 'rotation': 'R' })[G.mode] || '8';
  $('#modeTag').textContent = modeTag();
  $('#ruleTag').textContent = modeShortTag();
  const board = $('#scoreboard');
  board.innerHTML = G.players.map((p, i) => {
    const active = G.current === i && G.phase !== 'over';
    const isAi = isAI(i);
    const isLocal = G.net ? i === G.net.localPlayer : i === 0;
    const trusteeActive = !!(trusteeAt(i) && trusteeAt(i).active);
    const trusteeClickable = (!!G.net || !isLanGame()) && !REPLAY_ACTIVE && !SB && G.phase !== 'over' && G.phase !== 'shooting';
    let tag = '', chips = '', big = '', small = '';
    if (G.mode === '8ball') {
      if (p.group) tag = `<span class="ptag ${p.group}">${shortGroup(p.group)}</span>`;
      else tag = `<span class="ptag">待分组</span>`;
      if (p.group) {
        const remain = G.balls.filter((b) => b.active && b.type === p.group).sort((a, b) => a.num - b.num);
        chips = remain.map((b) => ballChip(b)).join('');
        if (remain.length === 0) chips = ballChip(G.balls.find((b) => b.num === 8));
        big = String(remain.length === 0 ? 1 : remain.length);
        small = '剩余';
      } else {
        const solids = G.balls.filter((b) => b.active && b.type === 'solid').length;
        const stripes = G.balls.filter((b) => b.active && b.type === 'stripe').length;
        chips = `<span class="open-hint"><i style="background:#f0c84b"></i><em>${solids}</em><i style="background:#9ec8e8"></i><em>${stripes}</em></span>`;
        big = String(solids + stripes); small = '在台';
      }
    } else if (G.mode === 'snooker') {
      tag = `<span class="ptag">${isLocal ? '你' : isAi ? 'AI' : '玩家'}</span>`;
      const reds = activeReds();
      chips = `<span class="mini" style="background:${SNOOKER_COLORS.red};color:#fff">${reds}</span><span class="log-line" style="font-size:7.5px;color:#7f9489">红球剩余</span>`;
      big = String(p.score);
      small = '分';
    } else if (G.mode === '9ball' || G.mode === '10ball' || G.mode === '3ball' || G.mode === '6ball') {
      tag = `<span class="ptag">${G.mode === '10ball' ? '10 球' : G.mode === '9ball' ? '9 球' : G.mode === '6ball' ? '6 球' : '3 球'}</span>`;
      const remain = G.balls.filter((b) => b.active && b.id !== 0).sort((a, b) => a.num - b.num);
      chips = remain.map((b) => ballChip(b)).join('');
      big = String(remain.length);
      small = '剩余';
    } else {
      tag = `<span class="ptag">轮转</span>`;
      const low = lowestActiveBall();
      chips = `${low ? ballChip(low) : ''}<span class="log-line" style="font-size:7.5px;color:#7f9489">最低球</span>`;
      big = String(p.score);
      small = '分';
    }
    return `<div class="pcard ${active ? 'active' : ''} ${isAi ? 'ai' : ''} ${G.winner === i ? 'winner' : ''}${trusteeClickable ? ' trustee-seat' : ''}"${trusteeClickable ? ` data-trustee-seat="${i}"` : ''}>
      <div class="pava">${avatarForSeat(G.seats[i]) ? `<img src="${avatarForSeat(G.seats[i])}" alt="">` : (isAi ? avatarTextForSeat(G.seats[i]) : isLocal ? '你' : (i === 0 ? 'P1' : 'P2'))}</div>
      <div class="pmain">
        <div class="ptop"><b>${esc(p.name)}</b>${tag}${trusteeActive ? `<span class="ptag trustee-tag active" title="点击更换托管模型或取消托管">托管中</span>` : ''}</div>
        <div class="pballs">${chips}</div>
      </div>
      <div class="pnum"><b>${big}</b><small>${small}</small><span class="pcost" data-player="${i}"></span></div>
    </div>`;
  }).join('');
  updateGameCostHUD();

  const localIdx = G.net ? G.net.localPlayer : 0;
  const localTurn = isHumanTurn();
  const currentName = (G.players[G.current] && G.players[G.current].name) || '对手';
  let status = '';
  if (G.phase === 'over') {
    status = G.winner === -1 ? '平局' : G.winner === localIdx ? '你赢下了这一局' : `${G.players[G.winner].name} 获胜`;
  } else if (G.net && !G.net.connected) status = '联机已断开';
  else if (G.net && G.net.pendingShot) status = '等待主机确认…';
  else if (G.aiThinking) status = `${G.players[G.current].name} 正在思考…`;
  else if (G.phase === 'shooting') status = '球在滚动…';
  else if (G.ballInHand) status = (localTurn ? '自由球：拖动白球' : currentName + ' 自由球');
  else if (G.freeBallDrag) status = localTurn ? '自由球：可拖白球调整' : `${currentName} 自由球`;
  else if (G.breakShot) status = localTurn ? '你的回合 · 开球' : `${currentName} 开球`;
  else status = localTurn ? '你的回合' : `${currentName} 的回合`;
  if (G.mode === 'snooker' && G.phase !== 'over' && G.snooker.breakScore > 0) {
    status += ` · 本杆 ${G.snooker.breakScore}`;
  }
  $('#matchStatus').textContent = status;

  let dot = '#d9c08a';
  if (G.mode === 'snooker') {
    const on = G.snooker.ballOn;
    if (on === 'red') dot = SNOOKER_COLORS.red;
    else if (typeof on === 'number') {
      const c = G.balls.find((b) => b.type === 'color' && b.value === on);
      dot = c ? SNOOKER_COLORS[c.colorName] : '#ddd';
    } else dot = '#d9c08a';
  } else if (G.mode === '9ball' || G.mode === '10ball' || G.mode === '3ball' || G.mode === '6ball' || G.mode === 'rotation') {
    const low = lowestActiveBall();
    dot = low ? colorForBall(low) : '#d9c08a';
  } else if (G.players[G.current].group === 'solid') dot = '#f0c84b';
  else if (G.players[G.current].group === 'stripe') dot = '#9ec8e8';
  const onLabel = ballOnLabel();
  const redNote = G.mode === 'snooker' ? (onLabel === '红球' ? ` · 剩 ${activeReds()} 颗` : ` · 红球 ${activeReds()} 颗`) : '';
  $('#targetLine').innerHTML = `<span class="target-dot" style="background:${dot}"></span><span>目标：${esc(onLabel)}${redNote}</span>`;

  $('#btnAim').classList.toggle('on', S.aim);
  $('#btnAim').classList.toggle('off', !S.aim);
  $('#btnSound').classList.toggle('off', !S.sound);
  $('#btnSound').setAttribute('aria-pressed', String(!!S.sound));
  $('#btnAim').setAttribute('aria-pressed', String(!!S.aim));
  $('#handHint').classList.toggle('show', (G.ballInHand || G.freeBallDrag) && isHumanTurn() && G.phase !== 'over');
  const fbBtn = $('#freeBallBtn');
  if (fbBtn) fbBtn.hidden = !((G.ballInHand || G.freeBallDrag) && isHumanTurn() && G.phase !== 'shooting' && G.phase !== 'over');
  $('#hintBar').classList.toggle('hide', G.phase === 'shooting' || G.aiThinking || G.phase === 'over');
  if (G.net && G.net.pendingShot) $('#hintBar').textContent = '等待主机确认击球…';
  else if (G.net && G.net.localPlayer < 0) $('#hintBar').textContent = '观战中 · 等待入座或等待击球';
  else if (G.net && G.current !== G.net.localPlayer) $('#hintBar').textContent = '等待对方击球…';
  else if (G.ballInHand && isHumanTurn()) $('#hintBar').textContent = '拖动白球到合法位置，然后瞄准击球';
  else if (G.freeBallDrag && isHumanTurn()) $('#hintBar').textContent = '自由球：点白球可继续拖动调整，点其他地方瞄准';
  else if (G.aiThinking) $('#hintBar').textContent = 'AI 正在计算走位…';
  else if (trusteeAt(G.current) && trusteeAt(G.current).active) $('#hintBar').textContent = '托管中 · ' + ((G.players[G.current] && G.players[G.current].name) || 'AI') + ' 代打';
  else $('#hintBar').textContent = '拖动桌面瞄准 · 右侧球杆下滑击球';
  if (G.phase !== 'over' && !REPLAY_ACTIVE && !$('#welcome').classList.contains('show') && G.lastShownTurn !== G.current) {
    G.lastShownTurn = G.current;
    const myTurn = G.net ? G.current === G.net.localPlayer : G.current === 0;
    const who = (G.players[G.current] && G.players[G.current].name) || '对手';
    const trusteeTurn = !!(trusteeAt(G.current) && trusteeAt(G.current).active);
    if (trusteeTurn) showBanner('托管回合', `${who} 代打`, '', 1100);
    else showBanner(myTurn ? '你的回合' : `${who} 的回合`, myTurn ? '请击球' : '等待对方击球', myTurn ? 'good' : '', 1100);
    updatePowerUI();
    updateCueDock();
  }
  updateSandboxButton();
  updateTrusteeUI();
  renderLog();
  renderAiBadge();
  updateCueDock();
  updateDevUI();
}

function renderLog() {
  if (SB) return;
  const el = $('#log');
  if (!G || !el) return;
  el.innerHTML = G.log.slice(-4).map((l) => `<div class="log-line">${l.hl ? '<b>' + esc(l.text) + '</b>' : esc(l.text)}</div>`).join('');
}

function addLog(text, hl = false) {
  if (!G) return;
  G.log.push({ text, hl, seq: ++logSeq });
  if (G.log.length > 30) G.log.shift();
  renderLog();
}

function renderAiBadge() {
  if (SB) return;
  const badge = $('#aiBadge');
  if (!G) { badge.classList.remove('show'); return; }
  const show = G.aiThinking;
  badge.classList.toggle('show', show);
  if (show) badge.querySelector('span').textContent = seatProfile(G.current) ? '大模型正在选杆…' : 'AI 正在计算…';
}

function showBanner(title, sub = '', tone = '', ms = 1700) {
  if (SB) return;
  const el = $('#banner');
  el.querySelector('b').textContent = title;
  el.querySelector('span').textContent = sub;
  el.className = 'banner show ' + tone;
  clearTimeout(bannerTimer);
  bannerTimer = setTimeout(() => el.classList.remove('show'), ms);
}

function showToast(text, bad = false) {
  if (SB) return;
  const el = $('#toast');
  el.textContent = text;
  el.className = 'toast show' + (bad ? ' bad' : '');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => el.classList.remove('show'), 2200);
}

/* ---------------- audio ---------------- */
function ensureAudio() {
  if (!S.sound) return null;
  try {
    if (!audioCtx) audioCtx = new (window.AudioContext || window.webkitAudioContext)();
    if (audioCtx.state === 'suspended') audioCtx.resume();
    return audioCtx;
  } catch (e) { return null; }
}

function tone(freq, dur = 0.08, type = 'sine', vol = 0.08, slide = 0) {
  const ac = ensureAudio();
  if (!ac) return;
  const o = ac.createOscillator();
  const g = ac.createGain();
  o.type = type;
  o.frequency.setValueAtTime(freq, ac.currentTime);
  if (slide) o.frequency.exponentialRampToValueAtTime(Math.max(40, freq + slide), ac.currentTime + dur);
  g.gain.setValueAtTime(vol, ac.currentTime);
  g.gain.exponentialRampToValueAtTime(0.0001, ac.currentTime + dur);
  o.connect(g).connect(ac.destination);
  o.start();
  o.stop(ac.currentTime + dur + 0.02);
}

let lastClickSound = 0;
function sfx(name, power = 0.5) {
  if (SB || !S.sound) return;
  const now = performance.now();
  if (name === 'click') {
    if (now - lastClickSound < 28) return;
    lastClickSound = now;
    tone(560 + Math.random() * 260, 0.035, 'triangle', 0.025 + power * 0.05, -120);
  } else if (name === 'cushion') {
    tone(190 + Math.random() * 40, 0.07, 'sine', 0.035 + power * 0.04, -50);
  } else if (name === 'pocket') {
    tone(150, 0.16, 'sine', 0.08, -80);
    setTimeout(() => tone(82, 0.18, 'sine', 0.06, -20), 50);
  } else if (name === 'cue') {
    tone(920, 0.05, 'square', 0.035, -300);
    tone(220, 0.1, 'sine', 0.06, -80);
  } else if (name === 'foul') {
    tone(220, 0.16, 'sawtooth', 0.035, -80);
    setTimeout(() => tone(170, 0.2, 'sawtooth', 0.03, -50), 90);
  } else if (name === 'win') {
    [523, 659, 784, 1047].forEach((f, i) => setTimeout(() => tone(f, 0.3, 'sine', 0.07), i * 110));
  } else if (name === 'lose') {
    [330, 277, 220].forEach((f, i) => setTimeout(() => tone(f, 0.25, 'sine', 0.055), i * 120));
  }
}

function vibrate(ms = 10) {
  if (SB) return;
  try { if (window.Android && window.Android.vibrate) window.Android.vibrate(ms); } catch (e) { /* ignore */ }
}

/* ============================================================
   物理引擎
   ============================================================ */
function resetShotTracking() {
  G.firstContact = null;
  G.pottedThisShot = [];
  G.resolvePending = false;
  G.targetsHit = 0;
}

function showSimNotice(text) {
  const el = $('#simNotice');
  if (!el) return;
  el.textContent = text || '演算中 · 最终以回合方结果为准';
  el.hidden = false;
}

function hideSimNotice() {
  const el = $('#simNotice');
  if (el) el.hidden = true;
}

function shoot(force = false) {
  if (!G || G.phase === 'over' || G.phase === 'shooting' || G.playerSandboxDone) return false;
  if (!force && !isHumanTurn()) return false;
  if (G.phase !== 'aim' && G.phase !== 'ai') return false;
  const cue = cueBall();
  if (!cue || !cue.active || G.ballInHand) return false;
  if (isHumanTurn()) snapAimPocket();
  G.freeBallDrag = false;
  if (G && Array.isArray(G.playerSandboxShotUsed)) G.playerSandboxShotUsed[G.current] = 0;

  const sandboxShot = !!G.playerSandboxActive;
  if (sandboxShot) {
    G.playerSandboxAngle = G.aimAngle;
    G.playerSandboxPower = G.power;
  }
  if (!sandboxShot && G.net && G.net.role === 'guest' && !G.net.applyingRemote) {
    G.net.localShot = true;
    G.net.pendingShot = false;
    G.net.shotId = 's' + Date.now().toString(36) + Math.random().toString(36).slice(2, 5);
    const c0 = cueBall();
    lanPost({
      clientId: G.net.clientId || 'guest',
      action: { type: 'shot-start', shotId: G.net.shotId, angle: G.aimAngle, power: G.power, cue: c0 ? { x: c0.x, y: c0.y } : null },
    }).catch(() => {});
  }

  clampBallsToTable();
  if (!sandboxShot) startReplayShot();
  resetShotTracking();
  G.phase = 'shooting';
  PHYS_ACC = 0;
  G.shotActive = true;
  G.shotIndex++;
  G.aiPlan = null;
  G._hintKey = null;
  G._hint = null;
  const speed = 230 + G.power * 1270;
  cue.vx = Math.cos(G.aimAngle) * speed;
  cue.vy = Math.sin(G.aimAngle) * speed;
  if (!sandboxShot && G.net && G.net.role === 'host' && G.net.connected && !G.net.provisional) {
    lanQueueEvent({ type: 'shot', angle: G.aimAngle, power: G.power, cue: { x: cue.x, y: cue.y } });
  }
  G.shake = G.power > 0.82 ? 4.5 : 1.5;
  G.shakeUntil = performance.now() + 220;
  sfx('cue', G.power);
  vibrate(G.power > 0.8 ? 18 : 8);
  updateHUD();
  return true;
}

function updatePhysics(dt) {
  if (!G || G.phase !== 'shooting') return;
  const moving = activeBalls().filter((b) => Math.hypot(b.vx, b.vy) > 0.5);
  if (!moving.length) {
    PHYS_ACC = 0;
    checkShotFinished();
    return;
  }
  PHYS_ACC += Math.min(0.05, Math.max(0, dt));
  let steps = 0;
  const maxSteps = 60;
  while (PHYS_ACC >= PHYS_STEP && steps < maxSteps) {
    simulateStep(PHYS_STEP);
    PHYS_ACC -= PHYS_STEP;
    steps++;
  }
  if (steps >= maxSteps) PHYS_ACC = 0;
  checkShotFinished();
  replayRecordFrame();
}

function simulateStep(dt) {
  const balls = activeBalls();
  for (const b of balls) {
    if (!b.active) continue;
    b.x += b.vx * dt;
    b.y += b.vy * dt;
    const sp = Math.hypot(b.vx, b.vy);
    if (sp > 0) {
      const dec = PHYS.friction * dt;
      if (sp <= dec) { b.vx = 0; b.vy = 0; }
      else { const ns = (sp - dec) / sp; b.vx *= ns; b.vy *= ns; }
    }
  }

  // pocket capture before cushion reflect
  for (const b of activeBalls()) {
    if (!b.active) continue;
    const p = nearestPocket(b.x, b.y);
    if (p && Math.hypot(b.x - p.x, b.y - p.y) < pocketCapture(p) && !pocketPassesThrough(b, p)) {
      pocketBall(b, p);
    }
  }

  // ball-ball collisions
  const list = activeBalls();
  const e = PHYS.ballE;
  for (let i = 0; i < list.length; i++) {
    const a = list[i];
    if (!a.active) continue;
    for (let j = i + 1; j < list.length; j++) {
      const b = list[j];
      if (!b.active) continue;
      let dx = b.x - a.x, dy = b.y - a.y;
      let d = Math.hypot(dx, dy);
      if (d >= 2 * G.R) continue;
      if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
      const nx = dx / d, ny = dy / d;
      const overlap = 2 * G.R - d;
      a.x -= nx * overlap * 0.5;
      a.y -= ny * overlap * 0.5;
      b.x += nx * overlap * 0.5;
      b.y += ny * overlap * 0.5;
      const rvx = b.vx - a.vx, rvy = b.vy - a.vy;
      const rel = rvx * nx + rvy * ny;
      if (rel < 0) {
        const imp = -(1 + e) * rel * 0.5;
        a.vx -= imp * nx;
        a.vy -= imp * ny;
        b.vx += imp * nx;
        b.vy += imp * ny;
        if (!G.firstContact && (a.id === 0 || b.id === 0)) {
          const other = a.id === 0 ? b : a;
          G.firstContact = other;
        }
        if (Math.abs(rel) > 40) sfx('click', Math.min(1, Math.abs(rel) / 900));
      }
    }
  }

  // cushions
  for (const b of activeBalls()) {
    if (!b.active) continue;
    // safety: if escaped table, put back
    if (b.x < TABLE.x - G.R * 2 || b.x > TABLE.x + TABLE.w + G.R * 2 ||
        b.y < TABLE.y - G.R * 2 || b.y > TABLE.y + TABLE.h + G.R * 2) {
      const p = nearestPocket(b.x, b.y);
      if (p && Math.hypot(b.x - p.x, b.y - p.y) < pocketMouth(p) * 3.2) { pocketBall(b, p); continue; }
      b.x = clamp(b.x, TABLE.x + G.R, TABLE.x + TABLE.w - G.R);
      b.y = clamp(b.y, TABLE.y + G.R, TABLE.y + TABLE.h - G.R);
      b.vx = 0; b.vy = 0;
      continue;
    }
    let hit = false;
    const rest = PHYS.cushion;
    if (b.x < TABLE.x + G.R) { b.x = TABLE.x + G.R; b.vx = Math.abs(b.vx) * rest; hit = true; }
    if (b.x > TABLE.x + TABLE.w - G.R) { b.x = TABLE.x + TABLE.w - G.R; b.vx = -Math.abs(b.vx) * rest; hit = true; }
    if (b.y < TABLE.y + G.R) { b.y = TABLE.y + G.R; b.vy = Math.abs(b.vy) * rest; hit = true; }
    if (b.y > TABLE.y + TABLE.h - G.R) { b.y = TABLE.y + TABLE.h - G.R; b.vy = -Math.abs(b.vy) * rest; hit = true; }
    if (hit && Math.hypot(b.vx, b.vy) > 25) {
      sfx('cushion', Math.min(1, Math.hypot(b.vx, b.vy) / 900));
      G.targetsHit++;
    }
  }
  containBalls();
}

function clampBallsToTable() {
  if (!G) return;
  const R = G.R;
  for (const b of G.balls) {
    if (!b.active) continue;
    b.x = clamp(b.x, TABLE.x + R, TABLE.x + TABLE.w - R);
    b.y = clamp(b.y, TABLE.y + R, TABLE.y + TABLE.h - R);
  }
}

function containBalls() {
  const R = G.R;
  const minX = TABLE.x + R, maxX = TABLE.x + TABLE.w - R;
  const minY = TABLE.y + R, maxY = TABLE.y + TABLE.h - R;
  for (const b of activeBalls()) {
    if (!b.active) continue;
    const p = nearestPocket(b.x, b.y);
    if (p && Math.hypot(b.x - p.x, b.y - p.y) < pocketContain(p) && !pocketPassesThrough(b, p)) {
      pocketBall(b, p);
      continue;
    }
    if (!isFinite(b.x) || !isFinite(b.y)) {
      b.x = TABLE.x + TABLE.w * 0.5; b.y = TABLE.y + TABLE.h * 0.5;
      b.vx = 0; b.vy = 0;
      continue;
    }
    if (b.x < minX) { b.x = minX; b.vx = Math.abs(b.vx) * 0.4; }
    else if (b.x > maxX) { b.x = maxX; b.vx = -Math.abs(b.vx) * 0.4; }
    if (b.y < minY) { b.y = minY; b.vy = Math.abs(b.vy) * 0.4; }
    else if (b.y > maxY) { b.y = maxY; b.vy = -Math.abs(b.vy) * 0.4; }
  }
}

function nearestPocket(x, y) {
  let best = null, bd = Infinity;
  for (const p of POCKETS) {
    const d = Math.hypot(x - p.x, y - p.y);
    if (d < bd) { bd = d; best = p; }
  }
  return best;
}

function nearPocketMouth(x, y, extra = 0) {
  for (const p of POCKETS) {
    if (Math.hypot(x - p.x, y - p.y) < pocketMouth(p) * 2.05 + extra) return true;
  }
  return false;
}

function pocketBall(b, p) {
  if (!b.active) return;
  b.active = false;
  b.pocketed = true;
  b.vx = 0; b.vy = 0;
  G.pottedThisShot.push(b);
  if (!SB) {
    G.pocketAnims.push({ ball: b, pocket: p, start: performance.now() });
    sfx('pocket');
    vibrate(6);
  }
}

function checkShotFinished() {
  if (!G || G.phase !== 'shooting' || G.resolvePending) return;
  const still = activeBalls().some((b) => Math.hypot(b.vx, b.vy) > 1.2);
  if (still) return;
  for (const b of activeBalls()) { b.vx = 0; b.vy = 0; }
  G.resolvePending = true;
  setTimeout(() => {
    if (!G || G.phase !== 'shooting') return;
    resolveShot();
  }, 240);
}

/* ============================================================
   规则
   ============================================================ */
function resolveShot() {
  if (!G) return;
  const sandboxShot = !!G.playerSandboxActive;
  if (sandboxShot) {
    G.playerSandboxFirst = G.firstContact;
    G.playerSandboxPotted = [...G.pottedThisShot];
  }
  G.phase = 'resolving';
  G.shotActive = false;
  const potted = [...G.pottedThisShot];
  const cuePotted = potted.some((b) => b.id === 0);
  const replayFirst = G.firstContact;
  if (G.mode === 'snooker') resolveSnooker(potted, cuePotted);
  else if (G.mode === '9ball' || G.mode === '10ball' || G.mode === '3ball' || G.mode === '6ball') resolveNineBall(potted, cuePotted);
  else if (G.mode === 'rotation') resolveRotation(potted, cuePotted);
  else resolveEightBall(potted, cuePotted);
  if (G && G.replayOneShot) restoreReplayOneShotSeat();
  if (!SB) {
    if (!sandboxShot) {
      finishReplayShot({ first: replayFirst, potted });
      if (G.phase === 'over') finalizeReplay(G.winner);
    }
  }
}

function numberedBeforeShot(objectPotted) {
  const activeNums = G.balls.filter((b) => b.active && b.id !== 0).map((b) => b.num);
  const pottedNums = objectPotted.map((b) => b.num);
  const nums = activeNums.concat(pottedNums);
  return nums.length ? Math.min(...nums) : null;
}

function resolveNineBall(potted, cuePotted) {
  const shooter = G.current;
  const opp = 1 - shooter;
  const player = G.players[shooter];
  const first = G.firstContact;
  const objectPotted = potted.filter((b) => b.id !== 0);
  const lowBefore = numberedBeforeShot(objectPotted);
  const targetNum = G.mode === '10ball' ? 10 : G.mode === '6ball' ? 6 : G.mode === '3ball' ? 3 : 9;
  const keyBall = objectPotted.find((b) => b.num === targetNum);
  let foul = false;
  const reasons = [];
  if (!first) { foul = true; reasons.push('空杆'); }
  else if (lowBefore !== null && first.num !== lowBefore) { foul = true; reasons.push(`应先碰 ${lowBefore} 号球`); }
  if (cuePotted) { foul = true; reasons.push('白球落袋'); }
  G.breakShot = false;

  if (keyBall && !foul) {
    winGame(shooter, `${targetNum} 号球入袋`);
    return;
  }
  if (foul) {
    if (keyBall) respotBall(keyBall);
    sfx('foul');
    playerFoul(shooter, reasons.join('、'), objectPotted.length);
    return endShot({ continueTurn: false, foul: true, ballInHand: true, banner: '犯规', sub: reasons.join('、') });
  }

  const cont = objectPotted.length > 0;
  if (cont) showBanner('好球', `入袋 ${objectPotted.length} 颗，继续击球`, 'good', 1200);
  else showBanner('未进球', '交换球权', '', 1000);
  endShot({ continueTurn: cont, foul: false, ballInHand: false });
}

function finishRotation() {
  const a = G.players[0].score, b = G.players[1].score;
  if (a === b) {
    G.phase = 'over';
    G.winner = -1;
    G.overReason = '轮转追分平局';
    addLog(`轮转平局 ${a}:${b}`, true);
    updateHUD();
    showOver();
    if (G.net && G.net.role === 'host') lanQueueStateSoon(100);
    if (G.net && G.net.role === 'guest') lanApplyPendingGuestState();
    return;
  }
  const w = a > b ? 0 : 1;
  endGame(w, `轮转 ${a}:${b}，${G.players[w].name} 获胜`);
}

function resolveRotation(potted, cuePotted) {
  const shooter = G.current;
  const opponent = 1 - shooter;
  const player = G.players[shooter];
  const first = G.firstContact;
  const objectPotted = potted.filter((b) => b.id !== 0);
  const lowBefore = numberedBeforeShot(objectPotted);
  let foul = false;
  const reasons = [];
  if (!first) { foul = true; reasons.push('空杆'); }
  else if (lowBefore !== null && first.num !== lowBefore) { foul = true; reasons.push(`应先碰 ${lowBefore} 号球`); }
  if (cuePotted) { foul = true; reasons.push('白球落袋'); }
  G.breakShot = false;

  if (foul) {
    // Balls potted on a foul are spotted back; no score.
    for (const b of objectPotted) respotBall(b);
    sfx('foul');
    playerFoul(shooter, reasons.join('、'), objectPotted.length);
    return endShot({ continueTurn: false, foul: true, ballInHand: true, banner: '犯规', sub: reasons.join('、') });
  }

  let points = 0;
  for (const b of objectPotted) {
    points += b.num;
    addLog(`${player.name} 打进 ${b.num} 号，得 ${b.num} 分`);
  }
  if (points > 0) {
    player.score += points;
    showBanner(`+${points} 分`, `${player.name}：${player.score} 分`, 'good', 1300);
  } else {
    showBanner('未进球', '交换球权', '', 1000);
  }

  if (player.score >= 61) {
    endGame(shooter, `轮转追分达到 ${player.score} 分，${player.name} 获胜`);
    return;
  }
  const remaining = G.balls.filter((b) => b.active && b.id !== 0);
  if (!remaining.length) {
    finishRotation();
    return;
  }

  endShot({ continueTurn: points > 0, foul: false, ballInHand: false });
}

function typeOfNum(num) {
  return num === 8 ? 'eight' : num < 8 ? 'solid' : 'stripe';
}

function resolveEightBall(potted, cuePotted) {
  const shooter = G.current;
  const opp = 1 - shooter;
  const player = G.players[shooter];
  const first = G.firstContact;
  const eight = potted.find((b) => b.num === 8 && b.id !== 0);
  const objectPotted = potted.filter((b) => b.id !== 0 && b.num !== 8);

  // break shot: black is spotted, no early loss
  if (G.breakShot) {
    let foul = false;
    const reasons = [];
    if (eight) { respotBall(eight); showBanner('黑八回摆', '开球黑八不判负', '', 1500); }
    if (!first) { foul = true; reasons.push('空杆'); }
    if (cuePotted) { foul = true; reasons.push('白球落袋'); }
    G.breakShot = false;
    if (foul) {
      sfx('foul');
      playerFoul(shooter, reasons.join('、'), objectPotted.length);
      return endShot({ continueTurn: false, foul: true, ballInHand: true, banner: '开球犯规', sub: reasons.join('、') });
    }
    const cont = objectPotted.length > 0;
    if (cont) showBanner('开球成功', `入袋 ${objectPotted.length} 颗，球桌仍开放`, 'good');
    else showBanner('开球完成', '球桌开放，继续进攻', '', 1200);
    return endShot({ continueTurn: cont, foul: false, ballInHand: false });
  }

  const group = player.group;
  const ownLeft = group ? countGroup(shooter, group) : 0;
  const cleared = !!group && ownLeft === 0;
  // Own group count at the START of this shot. The last group ball is allowed
  // to be hit first; only the next shot must hit the 8 first.
  const ownPottedBeforeCheck = group ? objectPotted.filter((b) => typeOfNum(b.num) === group).length : 0;
  const ownBefore = ownLeft + ownPottedBeforeCheck;

  if (eight) {
    if (cleared && !cuePotted && first && first.num === 8) {
      winGame(shooter, '黑八入袋，清台成功');
    } else {
      let why = '黑八提前入袋';
      if (cleared && cuePotted) why = '打黑八时白球落袋';
      else if (cleared && first && first.num !== 8) why = '打黑八时先碰了别的球';
      loseGame(shooter, why);
    }
    return;
  }

  let foul = false;
  const reasons = [];
  if (!first) { foul = true; reasons.push('空杆'); }
  else if (G.openTable && first.num === 8) { foul = true; reasons.push('开放球桌先碰黑八'); }
  else if (group) {
    if (ownBefore > 0) {
      if (typeOfNum(first.num) !== group) {
        foul = true;
        reasons.push(first.num === 8 ? '本组球未清，不能先碰黑八' : '先碰对方球');
      }
    } else if (first.num !== 8) {
      foul = true;
      reasons.push('应先碰黑八');
    }
  }
  if (cuePotted) { foul = true; reasons.push('白球落袋'); }

  if (!foul && G.openTable && objectPotted.length > 0) {
    const assigned = typeOfNum(objectPotted[0].num);
    player.group = assigned;
    G.players[opp].group = assigned === 'solid' ? 'stripe' : 'solid';
    G.openTable = false;
    showBanner('分组确定', `${player.name}：${groupName(assigned)}`, 'good', 1600);
  }

  if (objectPotted.length) {
    addLog(`${player.name} 打进 ${objectPotted.map((b) => targetName(b)).join('、')}`, false);
  }

  let ownPotted = 0, oppPotted = 0;
  for (const b of objectPotted) {
    if (player.group && typeOfNum(b.num) === player.group) ownPotted++;
    else if (player.group) oppPotted++;
  }

  if (foul) {
    sfx('foul');
    playerFoul(shooter, reasons.join('、'), objectPotted.length);
    return endShot({ continueTurn: false, foul: true, ballInHand: true, banner: '犯规', sub: reasons.join('、') });
  }

  const cont = ownPotted > 0;
  if (ownPotted > 0) showBanner('好球', `入袋 ${ownPotted} 颗${oppPotted ? '，另送对手 ' + oppPotted + ' 颗' : ''}`, 'good', 1400);
  else if (oppPotted > 0) showBanner('交换球权', `打进对手 ${oppPotted} 颗`, '', 1400);
  else if (!G.openTable) showBanner('未进球', '交换球权', '', 1100);
  endShot({ continueTurn: cont, foul: false, ballInHand: false, pottedOwn: ownPotted });
}

function playerFoul(shooter, reason, count) {
  G.lastFoul = reason;
  addLog(`犯规：${reason}`, true);
  vibrate(16);
}

function endShot({ continueTurn = false, foul = false, ballInHand = false, banner = '', sub = '', pottedOwn = 0 }) {
  if (!G || G.phase === 'over') return;
  const shooter = G.current;
  const opp = 1 - shooter;
  if (!continueTurn) {
    G.current = opp;
    // Sandbox budget is per turn: reset only when this player starts a new turn.
    if (Array.isArray(G.aiSandboxUsed)) G.aiSandboxUsed[opp] = 0;
    else G.aiSandboxUsed = 0;
    if (Array.isArray(G.aiAdvancedUsed)) G.aiAdvancedUsed[opp] = 0;
    else G.aiAdvancedUsed = [0, 0];
    if (Array.isArray(G.aiAdvancedMarks)) G.aiAdvancedMarks[opp] = [];
    else G.aiAdvancedMarks = [[], []];
    if (Array.isArray(G.playerSandboxUsed)) G.playerSandboxUsed[opp] = 0;
    else G.playerSandboxUsed = 0;
    if (Array.isArray(G.playerSandboxShotUsed)) G.playerSandboxShotUsed[opp] = 0;
    else G.playerSandboxShotUsed = 0;
    if (Array.isArray(G.apiConnFailures)) G.apiConnFailures[opp] = 0;
    else G.apiConnFailures = 0;
    if (Array.isArray(G.apiRespFailures)) G.apiRespFailures[opp] = 0;
    else G.apiRespFailures = 0;
    if (Array.isArray(G.apiFailureLog)) G.apiFailureLog[opp] = [];
    else G.apiFailureLog = [];
  }
  G.ballInHand = !!ballInHand;
  G.freeBallDrag = false;
  G.phase = G.ballInHand ? 'ballInHand' : 'aim';
  G.pottedThisShot = [];
  G.firstContact = null;
  G.resolvePending = false;
  G.aiPlan = null;
  G.aiThinking = false;
  G.aimHint = null;
  G.fineDelta = 0;
  G.power = 0.1;
  G._hintKey = null;
  G._hint = null;
  if (!continueTurn) {
    G.snooker && (G.snooker.breakScore = 0);
  }
  if (G.ballInHand) prepareCueForHand();
  if (G.mode === 'snooker' && !continueTurn) {
    G.snooker.lastColor = false;
    G.snooker.colorsPhase = activeReds() === 0;
    G.snooker.ballOn = G.snooker.colorsPhase ? (lowestColor()?.value ?? null) : 'red';
  }
  if (banner) showBanner(banner, sub, foul ? 'bad' : '');
  updateHUD();
  if (G.playerSandboxActive) { finishPlayerSandboxShot(); return; }
  if (G.net && G.net.role === 'guest' && G.net.localShot) lanGuestSendFinal();
  if (G.phase === 'over') return;
  if (G.replayOneShot) restoreReplayOneShotSeat();
  maybeAi();
  if (G.net && G.net.role === 'host') lanQueueStateSoon();
  if (G.net && G.net.role === 'guest') lanApplyPendingGuestState();
}

/* ---------------- snooker rules ---------------- */
function snookerOnValue() {
  const on = G.snooker.ballOn;
  if (on === 'red') return 1;
  if (on === 'color' || on === 'last-color') return 7;
  return Number(on) || 1;
}

function ballMatchesOn(b) {
  const on = G.snooker.ballOn;
  if (!b) return false;
  if (on === 'red') return b.type === 'red';
  if (on === 'color' || on === 'last-color') return b.type === 'color';
  return b.type === 'color' && b.value === Number(on);
}

function resolveSnooker(potted, cuePotted) {
  G.breakShot = false;
  const shooter = G.current;
  const opp = 1 - shooter;
  const player = G.players[shooter];
  const sn = G.snooker;
  const first = G.firstContact;
  const on = sn.ballOn;
  const objectPotted = potted.filter((b) => b.id !== 0);
  const onVal = snookerOnValue();

  let foul = false;
  const reasons = [];
  if (!first) { foul = true; reasons.push('空杆'); }
  else if (!ballMatchesOn(first)) { foul = true; reasons.push('先碰错球'); }
  if (cuePotted) { foul = true; reasons.push('白球落袋'); }

  let wrongValue = 0;
  for (const b of objectPotted) {
    if (!ballMatchesOn(b)) { foul = true; wrongValue = Math.max(wrongValue, b.value || 1); }
  }
  if (on === 'color' || on === 'last-color') {
    const colorsPotted = objectPotted.filter((b) => b.type === 'color');
    if (colorsPotted.length > 1) { foul = true; reasons.push('一杆打进多颗彩球'); }
    if (objectPotted.some((b) => b.type === 'red')) { foul = true; }
  }
  if (on === 'red') {
    if (objectPotted.some((b) => b.type === 'color')) foul = true;
  }
  if (typeof on === 'number') {
    if (objectPotted.some((b) => b.type !== 'color' || b.value !== on)) foul = true;
  }

  if (foul) {
    const penalty = Math.max(4, onVal, wrongValue || 0);
    G.players[opp].score += penalty;
    // colors potted on a foul are respotted
    for (const b of objectPotted) if (b.type === 'color') respotColor(b, true);
    // if cue potted, it stays inactive until hand placement
    sfx('foul');
    addLog(`犯规：${reasons.join('、') || '击球犯规'}，对手 +${penalty} 分`, true);
    return endShot({
      continueTurn: false, foul: true, ballInHand: cuePotted,
      banner: '犯规', sub: `${reasons.join('、') || '击球犯规'} · 对手 +${penalty} 分`,
    });
  }

  // scoring
  let points = 0;
  if (on === 'red') {
    points = objectPotted.filter((b) => b.type === 'red').length;
  } else {
    points = objectPotted.reduce((s, b) => s + (b.value || 0), 0);
  }

  if (points > 0) {
    player.score += points;
    sn.breakScore += points;
    sn.bestBreak = Math.max(sn.bestBreak || 0, sn.breakScore);
    addLog(`${player.name} 打进 ${objectPotted.map((b) => targetName(b)).join('、')}，得 ${points} 分`, true);
    showBanner(`+${points} 分`, `本杆 ${sn.breakScore} 分`, 'good', 1200);
  } else {
    showBanner('未进球', '交换球权', '', 1000);
  }

  // next ball on + respot
  const redsNow = activeReds();
  if (on === 'red') {
    if (redsNow > 0) {
      sn.ballOn = 'color';
      sn.colorsPhase = false;
    } else {
      sn.ballOn = 'last-color';
      sn.lastColor = true;
      sn.colorsPhase = false;
    }
  } else if (on === 'color') {
    for (const b of objectPotted) if (b.type === 'color') respotColor(b, true);
    if (redsNow > 0) { sn.ballOn = 'red'; sn.colorsPhase = false; }
    else { sn.ballOn = 'last-color'; sn.lastColor = true; sn.colorsPhase = false; }
  } else if (on === 'last-color') {
    for (const b of objectPotted) if (b.type === 'color') respotColor(b, true);
    sn.lastColor = false;
    sn.colorsPhase = true;
    const low = lowestColor();
    if (!low) { finishSnookerFrame(); return; }
    sn.ballOn = low.value;
    addLog('红球清完，进入彩球阶段，按分值从低到高', true);
  } else {
    // colors phase: potted colors stay down
    sn.colorsPhase = true;
    const low = lowestColor();
    if (!low) { finishSnookerFrame(); return; }
    sn.ballOn = low.value;
  }

  const cont = points > 0;
  endShot({ continueTurn: cont, foul: false, ballInHand: false });
}

function finishSnookerFrame() {
  const a = G.players[0].score, b = G.players[1].score;
  if (a === b) {
    G.phase = 'over';
    G.winner = -1;
    G.overReason = '斯诺克平局';
    addLog('平局，斯诺克落下帷幕', true);
    updateHUD();
    showOver();
    if (G.net && G.net.role === 'host') lanQueueStateSoon(100);
    if (G.net && G.net.role === 'guest') lanApplyPendingGuestState();
    return;
  }
  const w = a > b ? 0 : 1;
  endGame(w, `斯诺克 ${G.players[w].score}:${G.players[1 - w].score}，${G.players[w].name} 获胜`);
}

function respotColor(b, force = false) {
  if (!force && b.active) return;
  b.active = true;
  b.pocketed = false;
  b.vx = 0; b.vy = 0;
  const pos = findFreeSpot(b.spotX, b.spotY, G.R, b);
  b.x = pos.x;
  b.y = pos.y;
}

function respotBall(b) {
  b.active = true;
  b.pocketed = false;
  b.vx = 0; b.vy = 0;
  const footX = TABLE.x + TABLE.w * 0.75;
  const footY = TABLE.y + TABLE.h / 2;
  const pos = findFreeSpot(footX, footY, G.R, b);
  b.x = pos.x; b.y = pos.y;
}

function findFreeSpot(px, py, R, ignore) {
  const margin = R + 2;
  const valid = (x, y) => {
    if (x < TABLE.x + margin || x > TABLE.x + TABLE.w - margin ||
        y < TABLE.y + margin || y > TABLE.y + TABLE.h - margin) return false;
    for (const b of G.balls) {
      if (!b.active || b === ignore) continue;
      if (Math.hypot(b.x - x, b.y - y) < 2 * R + 2) return false;
    }
    if (nearestPocket(x, y) && Math.hypot(x - nearestPocket(x, y).x, y - nearestPocket(x, y).y) < pocketMouth(nearestPocket(x, y)) + R) return false;
    return true;
  };
  if (valid(px, py)) return { x: px, y: py };
  for (let r = 2 * R + 4; r < 260; r += 2 * R + 4) {
    for (let a = 0; a < Math.PI * 2; a += Math.PI / 10) {
      const x = px + Math.cos(a) * r, y = py + Math.sin(a) * r;
      if (valid(x, y)) return { x, y };
    }
  }
  // last resort: center
  for (let y = TABLE.y + 80; y < TABLE.y + TABLE.h - 80; y += 12) {
    for (let x = TABLE.x + 80; x < TABLE.x + TABLE.w - 80; x += 12) {
      if (valid(x, y)) return { x, y };
    }
  }
  return { x: px, y: py };
}

function prepareCueForHand() {
  const cue = cueBall();
  if (!cue) return;
  if (!cue.active) {
    cue.active = true;
    cue.pocketed = false;
    cue.vx = 0; cue.vy = 0;
    let sx, sy;
    if (G.mode === 'snooker') {
      sx = TABLE.x + TABLE.w * 0.18;
      sy = TABLE.y + TABLE.h * 0.55;
    } else {
      sx = TABLE.x + TABLE.w * 0.25;
      sy = TABLE.y + TABLE.h * 0.5;
    }
    const pos = findFreeSpot(sx, sy, G.R, cue);
    cue.x = pos.x; cue.y = pos.y;
  }
  G.lastValidCue = { x: cue.x, y: cue.y };
}

function endGame(winner, reason) {
  if (!G) return;
  if (G.playerSandboxActive) { finishPlayerSandboxShot(); return; }
  G.phase = 'over';
  G.winner = winner;
  G.overReason = reason || '';
  G.aiThinking = false;
  if (!SB && (!RECORDER || !RECORDER.currentShot)) finalizeReplay(winner);
  if (SB) { addLog(reason, true); return; }
  clearTimeout(aiTimer);
  aiToken++;
  addLog(reason, true);
  if (winner === 0) sfx('win'); else if (winner === 1) sfx('lose');
  if (G.net && G.net.role === 'guest' && G.net.localShot) lanGuestSendFinal();
  updateHUD();
  showOver();
  if (G.net && G.net.role === 'host') lanQueueStateSoon(100);
  if (G.net && G.net.role === 'guest') lanApplyPendingGuestState();
}

function winGame(shooter, reason) {
  endGame(shooter, `${G.players[shooter].name}：${reason}`);
}

function loseGame(shooter, reason) {
  const winner = 1 - shooter;
  endGame(winner, `${G.players[shooter].name} ${reason}，${G.players[winner].name} 获胜`);
}

function showOver() {
  if (SB) return;
  const el = $('#overModal');
  $('#toast').classList.remove('show');
  $('#banner').classList.remove('show');
  let title, sub, emblem, score = '';
  const local = G.net ? G.net.localPlayer : 0;
  const draw = G.winner === -1;
  const win = !draw && G.winner === local;

  if (G.mode === 'snooker') {
    const a = G.players[local].score, b = G.players[1 - local].score;
    title = draw ? '平局' : win ? '你赢了' : G.players[G.winner].name + ' 获胜';
    sub = (G.replayMode === 'snooker6' ? '6 红球斯诺克' : '斯诺克') + ' · 红球清台';
    score = `${a} : ${b}`;
    emblem = draw ? '🤝' : win ? '🏆' : '🎱';
  } else if (G.mode === 'rotation') {
    const a = G.players[local].score, b = G.players[1 - local].score;
    title = draw ? '平局' : win ? '你赢了' : G.players[G.winner].name + ' 获胜';
    sub = '轮转追分 · ROTATION';
    score = `${a} : ${b}`;
    emblem = draw ? '🤝' : win ? '🏆' : '🎱';
  } else if (G.mode === '9ball' || G.mode === '10ball' || G.mode === '3ball' || G.mode === '6ball') {
    title = win ? '你赢了' : G.players[G.winner].name + ' 获胜';
    sub = G.mode === '10ball' ? '十球 · 10 号球入袋' : G.mode === '6ball' ? '六球 · 6 号球入袋' : G.mode === '3ball' ? '三球 · 3 号球入袋' : '九球 · 9 号球入袋';
    score = win ? 'VICTORY' : 'DEFEAT';
    emblem = win ? '🏆' : '🎱';
  } else {
    title = win ? '你赢了' : G.players[G.winner].name + ' 获胜';
    sub = G.overReason ? G.overReason.replace(/^.*?：/, '') : (win ? '黑八入袋，一杆清台' : '这一局属于对手');
    score = win ? 'VICTORY' : 'DEFEAT';
    emblem = win ? '🏆' : '🎱';
  }
  $('#overTitle').textContent = title;
  $('#overSub').textContent = sub;
  $('#overEmblem').textContent = emblem;
  $('#overScore').textContent = score;
  el.classList.add('show');
}

/* ============================================================
   本地 AI / 大模型对手
   ============================================================ */
function legalTargets() {
  if (!G) return [];
  const balls = activeBalls().filter((b) => b.id !== 0);
  if (G.mode === '9ball' || G.mode === '10ball' || G.mode === '3ball' || G.mode === '6ball' || G.mode === 'rotation') {
    const low = lowestActiveBall();
    return low ? [low] : [];
  }
  if (G.mode === '8ball') {
    const p = G.players[G.current];
    if (G.openTable || !p.group) {
      const nonEight = balls.filter((b) => b.num !== 8);
      return nonEight.length ? nonEight : balls.filter((b) => b.num === 8);
    }
    const remain = balls.filter((b) => b.type === p.group);
    return remain.length ? remain : balls.filter((b) => b.num === 8);
  }
  const on = G.snooker.ballOn;
  if (on === 'red') return balls.filter((b) => b.type === 'red');
  if (on === 'color' || on === 'last-color') return balls.filter((b) => b.type === 'color');
  if (typeof on === 'number') return balls.filter((b) => b.type === 'color' && b.value === on);
  return [];
}

function pathClear(ax, ay, bx, by, ignoreA, ignoreB, threshold) {
  for (const b of G.balls) {
    if (!b.active || b === ignoreA || b === ignoreB) continue;
    if (segDist(ax, ay, bx, by, b.x, b.y) < threshold) return false;
  }
  return true;
}

function potCandidate(cue, target, pocket, cueOverride) {
  const R = G.R;
  const ox = cueOverride ? cueOverride.x : cue.x;
  const oy = cueOverride ? cueOverride.y : cue.y;
  const objDir = norm(pocket.x - target.x, pocket.y - target.y);
  const ghost = { x: target.x - objDir.x * 2 * R, y: target.y - objDir.y * 2 * R };
  const margin = R + 1.5;
  if (ghost.x < TABLE.x + margin || ghost.x > TABLE.x + TABLE.w - margin ||
      ghost.y < TABLE.y + margin || ghost.y > TABLE.y + TABLE.h - margin) return null;
  const cueDir = norm(ghost.x - ox, ghost.y - oy);
  const cueDist = Math.hypot(ghost.x - ox, ghost.y - oy);
  if (cueDist < 2 * R) return null;
  const cutCos = cueDir.x * objDir.x + cueDir.y * objDir.y;
  const cut = Math.acos(clamp(cutCos, -1, 1));
  if (cut > (80 * Math.PI) / 180) return null;
  if (!pathClear(ox, oy, ghost.x, ghost.y, cue, target, 2 * R - 0.5)) return null;
  if (!pathClear(target.x, target.y, pocket.x, pocket.y, target, cue, 2 * R - 0.5)) return null;
  const objDist = Math.hypot(pocket.x - target.x, pocket.y - target.y);
  const cutDeg = (cut * 180) / Math.PI;

  // approximate cue deflection after impact (tangent line)
  let tangent = { x: cueDir.x - objDir.x * cutCos, y: cueDir.y - objDir.y * cutCos };
  const tl = Math.hypot(tangent.x, tangent.y);
  if (tl > 0.05) { tangent.x /= tl; tangent.y /= tl; } else { tangent = { x: 0, y: 0 }; }
  const cueEnd = { x: ghost.x + tangent.x * (50 + 120 * (1 - cutCos)), y: ghost.y + tangent.y * (50 + 120 * (1 - cutCos)) };

  let score = 1100 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
  if (!pocket.corner) score -= 14;
  if (G.mode === 'snooker') score += (target.value || 1) * 11;
  if (G.mode === '8ball' && target.num === 8) score += 220;
  // position: stay out of pockets and off the cushion
  const np = nearestPocket(cueEnd.x, cueEnd.y);
  const pd = np ? Math.hypot(cueEnd.x - np.x, cueEnd.y - np.y) : 999;
  if (pd < pocketMouth(np) * 2.6) score -= 380;
  const edge = Math.min(cueEnd.x - TABLE.x, TABLE.x + TABLE.w - cueEnd.x,
    cueEnd.y - TABLE.y, TABLE.y + TABLE.h - cueEnd.y);
  if (edge < R * 1.8) score -= 35;
  const centerDist = Math.hypot(cueEnd.x - (TABLE.x + TABLE.w / 2), cueEnd.y - (TABLE.y + TABLE.h / 2));
  score += Math.max(0, 25 - centerDist * 0.025);
  const power = clamp(0.34 + (cueDist + objDist * 0.72) / 1950 + cutDeg / 320, 0.34, 0.9);
  return {
    type: 'pot', target, pocket, ghost, cueDir, objDir, cutDeg, cueDist, objDist,
    angle: Math.atan2(ghost.y - oy, ghost.x - ox), power, score, cueEnd,
    note: cutDeg < 8 ? '直线球' : cutDeg < 30 ? '小角度' : cutDeg < 55 ? '切球' : '大角度薄球',
  };
}

function safetyCandidates(cue) {
  const out = [];
  const targets = legalTargets();
  for (const t of targets) {
    const d = Math.hypot(t.x - cue.x, t.y - cue.y);
    if (d < 2 * G.R) continue;
    if (!pathClear(cue.x, cue.y, t.x, t.y, cue, t, 2 * G.R - 0.5)) continue;
    const a = Math.atan2(t.y - cue.y, t.x - cue.x);
    const p = clamp(0.26 + d / 2400, 0.26, 0.55);
    out.push({
      type: 'safe', target: t, pocket: null, angle: a, power: p,
      score: 330 - d * 0.08 + (G.mode === 'snooker' ? (t.value || 1) * 3 : 0),
      cutDeg: 0, cueDist: d, objDist: 0, note: '防守球',
    });
  }
  if (!out.length) {
    const kick = findKickShot(cue, targets);
    if (kick) out.push(kick);
  }
  return out;
}

function findKickShot(cue, targets) {
  const legal = new Set(targets.map((t) => t.id));
  let best = null;
  for (let i = 0; i < 180; i++) {
    const a = (i / 180) * Math.PI * 2;
    const hit = traceFirstHit(cue.x, cue.y, a, 1);
    if (hit && legal.has(hit.id)) {
      const score = 260 - Math.abs(Math.sin(a)) * 20;
      if (!best || score > best.score) {
        best = { type: 'kick', target: hit, pocket: null, angle: a, power: 0.55, score, note: '库边解球' };
      }
    }
  }
  return best;
}

function traceFirstHit(x, y, angle, bounces = 1) {
  let ox = x, oy = y, dx = Math.cos(angle), dy = Math.sin(angle);
  const R = G.R;
  for (let bounce = 0; bounce <= bounces; bounce++) {
    let bestT = Infinity, hit = null;
    for (const b of G.balls) {
      if (!b.active || b.id === 0) continue;
      const t = rayCircle(ox, oy, dx, dy, b.x, b.y, 2 * R);
      if (t !== null && t > 0.01 && t < bestT) { bestT = t; hit = b; }
    }
    let tx = Infinity, ty = Infinity;
    const minX = TABLE.x + R, maxX = TABLE.x + TABLE.w - R;
    const minY = TABLE.y + R, maxY = TABLE.y + TABLE.h - R;
    if (dx > 0.0001) tx = (maxX - ox) / dx;
    else if (dx < -0.0001) tx = (minX - ox) / dx;
    if (dy > 0.0001) ty = (maxY - oy) / dy;
    else if (dy < -0.0001) ty = (minY - oy) / dy;
    const wt = Math.min(tx, ty);
    if (hit && bestT < wt) return hit;
    if (!isFinite(wt) || wt < 0 || bounce >= bounces) return null;
    ox += dx * wt;
    oy += dy * wt;
    if (tx <= ty) dx = -dx; else dy = -dy;
    ox += dx * 0.8;
    oy += dy * 0.8;
  }
  return null;
}

function breakCandidate(cue) {
  if (!G.breakShot) return null;
  let apex = G.balls.find((b) => b.id === G.balls.rackApexId && b.active);
  if (!apex && G.mode === 'snooker') {
    apex = G.balls.filter((b) => b.active && b.type === 'red').sort((a, b) => (b.x + b.y * 0.2) - (a.x + a.y * 0.2))[0];
  }
  if (!apex) return null;
  let angle = Math.atan2(apex.y - cue.y, apex.x - cue.x);
  if (G.mode === 'snooker') angle -= 0.01;
  return [{
    type: 'break', target: apex, pocket: null, angle,
    power: G.mode === 'snooker' ? 0.55 : 1,
    score: 9999, cutDeg: 0, cueDist: Math.hypot(apex.x - cue.x, apex.y - cue.y), objDist: 0, note: '开球',
  }];
}

function buildCandidates(opts = {}) {
  if (!G) return [];
  const cue = opts.cue || cueBall();
  if (!cue || !cue.active) return [];
  const br = breakCandidate(cue);
  if (br) return br;
  const targets = legalTargets();
  const cands = [];
  for (const t of targets) {
    if (!t.active) continue;
    for (const p of POCKETS) {
      if (Math.hypot(p.x - t.x, p.y - t.y) < 2 * G.R) continue;
      const c = potCandidate(cue, t, p);
      if (c) cands.push(c);
    }
  }
  const safe = safetyCandidates(cue);
  if (!cands.length) cands.push(...safe);
  else cands.push(...safe.slice(0, 2));
  cands.sort((a, b) => b.score - a.score);
  for (let i = 0; i < cands.length; i++) cands[i].id = 'A' + (i + 1);
  return cands;
}

function chooseLocalShot(cands) {
  if (!cands.length) return null;
  const diff = seatDifficulty(G.current);
  const poolSize = diff === 'easy' ? 8 : diff === 'normal' ? 4 : 2;
  const pool = cands.slice(0, Math.min(poolSize, cands.length));
  let pick;
  if (diff === 'easy') {
    pick = Math.random() < 0.5 ? pool[Math.floor(Math.random() * pool.length)] : cands[Math.floor(Math.random() * Math.min(8, cands.length))];
  } else if (diff === 'normal') {
    pick = Math.random() < 0.7 ? pool[0] : pool[Math.floor(Math.random() * pool.length)];
  } else {
    pick = cands[0];
  }
  pick = { ...pick };
  if (pick.type === 'break') return pick;
  const err = diff === 'easy' ? 0.032 : diff === 'normal' ? 0.013 : diff === 'middle' ? 0.008 : diff === 'master' ? 0.004 : 0.002;
  const perr = diff === 'easy' ? 0.14 : diff === 'normal' ? 0.06 : diff === 'middle' ? 0.038 : diff === 'master' ? 0.02 : 0.01;
  pick.angle += (Math.random() * 2 - 1) * err;
  pick.power = clamp(pick.power + (Math.random() * 2 - 1) * perr, 0.22, 1);
  return pick;
}

async function chooseAiCuePosition() {
  const cue = cueBall();
  if (!cue) return false;
  const diff = seatDifficulty(G.current);
  const original = () => { const p = ballInHandPlacements(1)[0]; return p ? { x: p.x, y: p.y } : null; };
  const middle = () => { const p = ballInHandPlacementsMiddle(1)[0]; return p ? { x: p.x, y: p.y } : null; };
  const gpt = () => { const p = ballInHandPlacementsGpt(1)[0]; return p ? { x: p.x, y: p.y } : null; };
  const steps = [];
  // 难度分派：休闲 1017，标准 1214，中档/专家 MiniMax，极限及以上 GPT-6.1。
  if (diff === 'normal') steps.push(['middle', middle]);
  if (diff === 'middle' || diff === 'master') {
    steps.push(['minimax', async () => {
      const cands = buildBallInHandCandidates();
      if (!cands.length) throw new Error('没有自由球候选');
      const pos = await runFreeballTool('minimax31', cands, [], null);
      return { x: pos.x, y: pos.y };
    }]);
    steps.push(['middle', middle]);
  }
  if (diff === 'extreme' || diff === 'break' || diff === 'ultimate') {
    steps.push(['gpt', gpt]);
    steps.push(['middle', middle]);
  }
  steps.push(['original', original]);
  steps.push(['gpt-retry', gpt]);
  steps.push(['random-center', () => randomCenterCuePosition(cue)]);

  let best = null, via = '';
  for (const [name, fn] of steps) {
    let pos = null;
    try { pos = await fn(); } catch (e) { pos = null; }
    if (pos && Number.isFinite(pos.x) && Number.isFinite(pos.y) && validCuePosition(pos.x, pos.y, cue)) {
      best = pos; via = name; break;
    }
  }
  if (!best) {
    const fallback = G.mode === 'snooker'
      ? { x: TABLE.x + TABLE.w * 0.22, y: TABLE.y + TABLE.h * 0.58 }
      : { x: TABLE.x + TABLE.w * 0.3, y: TABLE.y + TABLE.h * 0.5 };
    const pos = findFreeSpot(fallback.x, fallback.y, G.R, cue);
    if (pos && validCuePosition(pos.x, pos.y, cue)) { best = pos; via = 'fallback'; }
  }
  if (!best) throw new Error('自由球找不到合法摆放位置');
  cue.x = best.x; cue.y = best.y; cue.vx = 0; cue.vy = 0;
  cue.active = true; cue.pocketed = false;
  G.lastValidCue = { x: cue.x, y: cue.y };
  G.ballInHand = false;
  G.freeBallDrag = false;
  G.phase = 'aim';
  const tag = via === 'gpt' || via === 'gpt-retry' ? '（GPT-6.1）'
    : via === 'minimax' ? '（MiniMax M3.1 C++）'
    : via === 'middle' ? '（DeepSeek 1214）'
    : via === 'original' ? '（DeepSeek 1017）' : '（中央/兜底）';
  addLog('AI 选择自由球位置' + tag);
  return true;
}

function ballInHandPlacements(limit = 5) {
  const cue = cueBall();
  if (!cue) return [];
  const targets = legalTargets();
  const found = [];
  for (const t of targets) {
    for (const p of POCKETS) {
      if (Math.hypot(p.x - t.x, p.y - t.y) < 2 * G.R) continue;
      const objDir = norm(p.x - t.x, p.y - t.y);
      const ghost = { x: t.x - objDir.x * 2 * G.R, y: t.y - objDir.y * 2 * G.R };
      for (const back of [70, 110, 155, 205, 260]) {
        const x = ghost.x - objDir.x * back;
        const y = ghost.y - objDir.y * back;
        if (!validCuePosition(x, y, cue)) continue;
        const c = potCandidate(cue, t, p, { x, y });
        if (c) found.push({ x, y, score: c.score });
      }
    }
  }
  found.sort((a, b) => b.score - a.score);
  const picked = [];
  for (const p of found) {
    if (picked.every((q) => Math.hypot(q.x - p.x, q.y - p.y) > G.R * 1.8)) picked.push(p);
    if (picked.length >= limit) break;
  }
  return picked;
}


function pickDiversePlacements(found, limit) {
  const picked = [];
  for (const p of found) {
    if (picked.every((q) => Math.hypot(q.x - p.x, q.y - p.y) > G.R * 1.8)) picked.push(p);
    if (picked.length >= limit) break;
  }
  return picked;
}

function randomCenterCuePosition(cue) {
  const inset = TABLE.w / 6;
  const minX = TABLE.x + inset, maxX = TABLE.x + TABLE.w - inset;
  const minY = TABLE.y + inset, maxY = TABLE.y + TABLE.h - inset;
  for (let i = 0; i < 80; i++) {
    const x = minX + Math.random() * Math.max(0, maxX - minX);
    const y = minY + Math.random() * Math.max(0, maxY - minY);
    if (validCuePosition(x, y, cue)) return { x, y };
  }
  for (let y = minY; y <= maxY; y += G.R) {
    for (let x = minX; x <= maxX; x += G.R) {
      if (validCuePosition(x, y, cue)) return { x, y };
    }
  }
  return null;
}

function ballInHandPlacementsGpt(limit = 5) {
  const cue = cueBall();
  if (!cue) return [];
  const targets = legalTargets();
  const found = [];
  for (const t of targets) {
    for (const p of POCKETS) {
      if (Math.hypot(p.x - t.x, p.y - t.y) < 2 * G.R) continue;
      const objDir = norm(p.x - t.x, p.y - t.y);
      const ghost = { x: t.x - objDir.x * 2 * G.R, y: t.y - objDir.y * 2 * G.R };
      for (const back of [70, 110, 155, 205, 260]) {
        for (const angle of [0, -15, 15, -30, 30, -45, 45]) {
          const a = angle * Math.PI / 180;
          const dx = objDir.x * Math.cos(a) - objDir.y * Math.sin(a);
          const dy = objDir.x * Math.sin(a) + objDir.y * Math.cos(a);
          const x = ghost.x - dx * back;
          const y = ghost.y - dy * back;
          if (!validCuePosition(x, y, cue)) continue;
          const c = potCandidate(cue, t, p, { x, y });
          if (c) found.push({ x, y, score: c.score });
        }
      }
    }
  }
  found.sort((a, b) => b.score - a.score);
  return pickDiversePlacements(found, limit);
}

function ballInHandPlacementsMiddle(limit = 5) {
  const cue = cueBall();
  if (!cue) return [];
  const targets = legalTargets();
  if (!targets.length) return [];
  const R = G.R;
  const minX = TABLE.x + R + 2, maxX = TABLE.x + TABLE.w - R - 2;
  const minY = TABLE.y + R + 2, maxY = TABLE.y + TABLE.h - R - 2;
  const step = Math.max(24, R * 2.6);
  const found = [];
  const evalPos = (x, y) => {
    let best = -Infinity;
    for (const t of targets) {
      for (const p of POCKETS) {
        if (Math.hypot(p.x - t.x, p.y - t.y) < 2 * R) continue;
        const c = potCandidate(cue, t, p, { x, y });
        if (c && c.score > best) best = c.score;
      }
    }
    return best;
  };
  for (let y = minY; y <= maxY; y += step) {
    for (let x = minX; x <= maxX; x += step) {
      if (!validCuePosition(x, y, cue)) continue;
      const score = evalPos(x, y);
      if (score > -Infinity) found.push({ x, y, score });
    }
  }
  const seeds = found.slice().sort((a, b) => b.score - a.score).slice(0, 3);
  for (const seed of seeds) {
    for (let dy = -step; dy <= step; dy += R) {
      for (let dx = -step; dx <= step; dx += R) {
        const x = seed.x + dx, y = seed.y + dy;
        if (x < minX || x > maxX || y < minY || y > maxY) continue;
        if (!validCuePosition(x, y, cue)) continue;
        const score = evalPos(x, y);
        if (score > -Infinity) found.push({ x, y, score });
      }
    }
  }
  if (found.length) {
    found.sort((a, b) => b.score - a.score);
    return pickDiversePlacements(found, limit);
  }
  const safe = [];
  for (let y = minY; y <= maxY; y += step) {
    for (let x = minX; x <= maxX; x += step) {
      if (!validCuePosition(x, y, cue)) continue;
      for (const t of targets) {
        const d = Math.hypot(t.x - x, t.y - y);
        if (d < 2 * R + 2) continue;
        if (pathClear(x, y, t.x, t.y, cue, t, 2 * R - 0.5)) {
          safe.push({ x, y, score: 320 - d * 0.08 });
          break;
        }
      }
    }
  }
  safe.sort((a, b) => b.score - a.score);
  return pickDiversePlacements(safe, limit);
}

function buildBallInHandCandidates() {
  const cue = cueBall();
  if (!cue) return [];
  const original = { x: cue.x, y: cue.y };
  const placements = ballInHandPlacements();
  if (!placements.length) {
    const list = buildCandidates({ cue });
    for (const c of list) c.cue = { x: original.x, y: original.y };
    list.forEach((c, i) => { if (!c.id) c.id = 'A' + (i + 1); });
    return list;
  }
  const all = [];
  for (const pl of placements) {
    cue.x = pl.x; cue.y = pl.y; cue.vx = 0; cue.vy = 0;
    const list = buildCandidates({ cue }).slice(0, 4);
    for (const c of list) {
      c.cue = { x: pl.x, y: pl.y };
      c.placementScore = pl.score;
      all.push(c);
    }
  }
  cue.x = original.x; cue.y = original.y; cue.vx = 0; cue.vy = 0;
  all.sort((a, b) => b.score - a.score);
  const picked = [];
  for (const c of all) {
    const dup = picked.some((p) => p.target && c.target && p.target.id === c.target.id && p.pocket && c.pocket && p.pocket.name === c.pocket.name && Math.abs(p.angle - c.angle) < 0.02);
    if (!dup) picked.push(c);
    if (picked.length >= 10) break;
  }
  picked.forEach((c, i) => { c.id = 'A' + (i + 1); });
  return picked;
}

function applyCandidateCue(c) {
  if (!c || !c.cue) return;
  const cue = cueBall();
  if (!cue) return;
  if (!validCuePosition(c.cue.x, c.cue.y, cue)) return;
  cue.x = c.cue.x; cue.y = c.cue.y; cue.vx = 0; cue.vy = 0;
  cue.active = true; cue.pocketed = false;
  G.freeBallPlaced = true;
  G.ballInHand = false;
  G.freeBallDrag = false;
  G.phase = 'aim';
}

function validCuePosition(x, y, ignore) {
  const R = G.R;
  if (x < TABLE.x + R + 2 || x > TABLE.x + TABLE.w - R - 2 ||
      y < TABLE.y + R + 2 || y > TABLE.y + TABLE.h - R - 2) return false;
  for (const b of G.balls) {
    if (!b.active || b === ignore) continue;
    if (Math.hypot(b.x - x, b.y - y) < 2 * R + 2) return false;
  }
  for (const p of POCKETS) {
    if (Math.hypot(x - p.x, y - p.y) < pocketMouth(p) + R + 2) return false;
  }
  return true;
}

function maybeAi() {
  if (SB || REPLAY_ACTIVE || !G || G.phase === 'over' || paused) return;
  const canAuto = G.net ? lanClientMayAuto(G.current) : isAI(G.current);
  if (!canAuto) return;
  if (G.phase !== 'aim' && G.phase !== 'ballInHand') return;
  clearTimeout(aiTimer);
  const token = ++aiToken;
  aiTimer = setTimeout(() => {
    if (!G || token !== aiToken || paused) return;
    const canAutoNow = G.net ? lanClientMayAuto(G.current) : isAI(G.current);
    if (!canAutoNow || G.phase === 'over' || G.phase === 'shooting') return;
    aiTakeShot(token);
  }, 620);
}

function modelAngleCandidate(res) {
  if (!G || !res || !Number.isFinite(res.angle)) return null;
  const cue = cueBall();
  if (!cue || !cue.active) return null;
  let rad = res.angle * Math.PI / 180;
  rad = ((rad + Math.PI) % (Math.PI * 2) + Math.PI * 2) % (Math.PI * 2) - Math.PI;
  const hit = traceFirstHit(cue.x, cue.y, rad, 2);
  const legal = legalTargets();
  if (!hit || !legal.some((t) => t.id === hit.id)) return null;
  let power = Number.isFinite(res.power) ? res.power : 0.55;
  if (power > 1) power /= 100;
  power = clamp(power, 0.18, 1);
  return {
    type: 'model', target: hit, angle: rad, power,
    score: 9999, cutDeg: 0, cueDist: Math.hypot(hit.x - cue.x, hit.y - cue.y),
    objDist: 0, note: '模型角度',
  };
}

function simulateShotInSandbox(angle, power) {
  if (!G) return { error: '没有对局' };
  const realG = G;
  const oldSB = SB;
  let clone;
  try {
    clone = JSON.parse(JSON.stringify(G));
  } catch (e) {
    return { error: '状态复制失败' };
  }
  clone.net = null;
  clone.aiAdvancedMarks = [[], []];
  clone.aiAdvancedUsed = [0, 0];
  clone.opponent = 'human';
  clone.phase = 'shooting';
  clone.ballInHand = false;
  clone.resolvePending = true;
  clone.firstContact = null;
  clone.pottedThisShot = [];
  clone.pocketAnims = [];
  clone.lastFoul = null;
  clone.targetsHit = 0;
  clone.aiThinking = false;
  clone.aiPlan = null;
  clone.winner = null;
  clone.overReason = '';
  SB = true;
  G = clone;
  const legalBefore = legalTargets().filter((b) => b.active && b.id !== 0);
  const targetBefore = legalBefore[0] || null;
  try {
    clampBallsToTable();
    const cue = cueBall();
    if (!cue || !cue.active) return { error: '白球不在台面' };
    cue.vx = Math.cos(angle) * (230 + clamp(power, 0.1, 1) * 1270);
    cue.vy = Math.sin(angle) * (230 + clamp(power, 0.1, 1) * 1270);
    const dt = PHYS_STEP;
    let steps = 0;
    const frames = [{ t: 0, balls: activeBalls().map((b) => [b.id, Math.round(b.x * 10) / 10, Math.round(b.y * 10) / 10]) }];
    let settled = false;
    const cap = 10000;
    while (steps < cap) {
      G = clone;
      const moving = activeBalls().some((b) => Math.hypot(b.vx, b.vy) > 1.2);
      if (!moving) { settled = true; break; }
      simulateStep(dt);
      steps++;
      if (steps % 2 === 0 || steps === cap) {
        frames.push({ t: Math.round(steps * 1000 / 240), balls: activeBalls().map((b) => [b.id, Math.round(b.x * 10) / 10, Math.round(b.y * 10) / 10]) });
      }
    }
    if (!settled) {
      for (const b of activeBalls()) { b.vx = 0; b.vy = 0; }
    }
    frames.push({ t: Math.round(steps * 1000 / 240), balls: activeBalls().map((b) => [b.id, Math.round(b.x * 10) / 10, Math.round(b.y * 10) / 10]) });
    const first = clone.firstContact
      ? { num: clone.firstContact.num, type: clone.firstContact.type, id: clone.firstContact.id, colorName: clone.firstContact.colorName }
      : null;
    const potted = clone.pottedThisShot.map((b) => ({
      id: b.id, num: b.num, type: b.type, colorName: b.colorName,
    }));
    const cuePotted = potted.some((b) => b.id === 0);
    clone.phase = 'shooting';
    clone.resolvePending = false;
    resolveShot();
    const foul = clone.lastFoul || '';
    const targetPotted = !!(targetBefore && potted.some((b) => b.id === targetBefore.id));
    const otherLegalPotted = potted.filter((b) => b.id !== 0 && (!targetBefore || b.id !== targetBefore.id) && legalBefore.some((t) => t.id === b.id));
    const targetText = targetBefore ? `${targetBefore.num || targetBefore.type || '目标球'} 号目标球` : '目标球';
    const advice = `${targetText}${targetPotted ? '已落袋' : '未落袋'}；其他合法球${otherLegalPotted.length ? '落袋 ' + otherLegalPotted.map((b) => b.num || b.type).join('、') : '未落袋'}；${foul ? '犯规：' + foul + '，请改正' : '未犯规'}。`;
    return {
      shot: { angleDeg: Math.round(angle * 1800 / Math.PI) / 10, power: Math.round(clamp(power, 0.1, 1) * 100) },
      first,
      potted,
      cuePotted,
      foul: !!foul,
      foulReason: foul,
      targetBefore: targetBefore ? { id: targetBefore.id, num: targetBefore.num, type: targetBefore.type } : null,
      targetPotted,
      otherLegalPotted: otherLegalPotted.map((b) => ({ id: b.id, num: b.num, type: b.type })),
      advice,
      state: clone,
      winner: clone.winner,
      phase: clone.phase,
      nextPlayer: clone.current,
      ballInHand: !!clone.ballInHand,
      scores: clone.players.map((p) => p.score),
      balls: clone.balls.map((b) => ({
        id: b.id, num: b.num, type: b.type, active: !!b.active,
        pocketed: !!b.pocketed, x: Math.round(b.x), y: Math.round(b.y),
      })),
      log: clone.log.slice(-8).map((l) => l.text),
      frames,
      settled,
      steps,
    };
  } catch (e) {
    return { error: String(e && e.message || e) };
  } finally {
    G = realG;
    SB = oldSB;
  }
}

function simulateSandboxProposal(proposal) {
  const cue = cueBall();
  if (!cue || !proposal) return simulateShotInSandbox(proposal.angle, proposal.power);
  const old = { x: cue.x, y: cue.y };
  if (proposal.cue && validCuePosition(proposal.cue.x, proposal.cue.y, cue)) {
    cue.x = proposal.cue.x; cue.y = proposal.cue.y; cue.vx = 0; cue.vy = 0;
  }
  try { return simulateShotInSandbox(proposal.angle, proposal.power); }
  finally { cue.x = old.x; cue.y = old.y; cue.vx = 0; cue.vy = 0; }
}

function cnNumber(n) {
  return ({ 1: '一', 2: '二', 3: '三', 4: '四', 5: '五', 6: '六', 7: '七', 8: '八', 9: '九', 10: '十' })[n] || String(n);
}

function replaySandboxItems(shot) {
  const out = [];
  for (const ev of ((shot && shot.sandbox) || [])) {
    if (ev && ev.advanced && Array.isArray(ev.steps) && ev.steps.length) {
      for (const step of ev.steps) out.push(step);
    } else {
      out.push(ev);
    }
  }
  return out;
}

function limitReplayFrames(frames) {
  if (!Array.isArray(frames) || frames.length <= 240) return frames;
  const step = Math.ceil(frames.length / 240);
  const out = [];
  for (let i = 0; i < frames.length; i += step) out.push(frames[i]);
  if (out[out.length - 1] !== frames[frames.length - 1]) out.push(frames[frames.length - 1]);
  return out;
}

function simulateAdvancedSandbox(proposal, fromStep = null) {
  const MAX_STEPS = 255;
  if (!G || !proposal) return null;
  const realG = G;
  const oldSB = SB;
  const shooter = G.current;
  let marks = Array.isArray(realG.aiAdvancedMarks && realG.aiAdvancedMarks[shooter]) ? [...realG.aiAdvancedMarks[shooter]] : [];
  let startState = null;
  if (fromStep && marks[fromStep - 1]) startState = marks[fromStep - 1];
  let current = startState || JSON.parse(JSON.stringify(realG));
  current.net = null;
  current.aiThinking = false;
  current.aiPlan = null;
  const steps = [];
  const replaySteps = [];
  try {
    for (let n = 0; n < MAX_STEPS; n++) {
      G = current;
      const cands = current.ballInHand ? buildBallInHandCandidates() : buildCandidates();
      const p = n === 0 ? proposal : (cands.length ? chooseLocalShot(cands) : null);
      if (!p) break;
      const beforeSnap = replayClone(gameSnapshot());
      const sim = simulateShotInSandbox(p.angle, p.power);
      if (sim.error) { steps.push({ step: marks.length + 1, error: sim.error }); break; }
      const next = sim.state || current;
      marks.push(next);
      const step = {
        step: marks.length,
        shot: sim.shot,
        first: sim.first,
        potted: sim.potted,
        cuePotted: sim.cuePotted,
        foul: sim.foul,
        foulReason: sim.foulReason,
        targetPotted: sim.targetPotted,
        otherLegalPotted: sim.otherLegalPotted,
        advice: sim.advice,
        winner: sim.winner,
        nextPlayer: sim.nextPlayer,
        phase: sim.phase,
      };
      steps.push(step);
      const { state: _simState, ...simReplay } = sim;
      replaySteps.push({ shot: sim.shot, before: beforeSnap, result: { ...simReplay, frames: limitReplayFrames(simReplay.frames) } });
      G = next;
      if (sim.foul || sim.winner !== null && sim.winner !== undefined || sim.phase === 'over' || sim.nextPlayer !== shooter) break;
      current = next;
    }
    const last = steps.length ? steps[steps.length - 1] : null;
    return { steps, replaySteps, resumedFrom: fromStep || null, advice: last ? last.advice : '', finalState: current };
  } catch (e) {
    return { steps, replaySteps, error: String(e && e.message || e) };
  } finally {
    realG.aiAdvancedMarks = Array.isArray(realG.aiAdvancedMarks) ? realG.aiAdvancedMarks : [[], []];
    realG.aiAdvancedMarks[shooter] = marks;
    G = realG;
    SB = oldSB;
  }
}

async function askModelWithSandbox(cands, profile = null, thinkLevel = null, apiFailureLog = []) {
  const limit = aiThinkRounds();
  const shotLimit = Math.max(0, Math.min(aiSandboxPerShot(), limit));
  const advancedLimit = aiAdvancedLimit();
  let advancedUsed = aiAdvancedUsedFor(G.current);
  let cppUsed = cppSandboxUsedFor(G.current);
  const feedback = [];
  let shotUsed = 0;
  let used = aiSandboxUsedFor(G.current);
  let pendingFreeball = null;
  let best = null;
  let reason = '';
  let warned = false;
  const maxCalls = limit + 6;
  for (let call = 0; call < maxCalls; call++) {
    const sandbox = { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used), advancedUsed, advancedLimit, advancedRemaining: Math.max(0, advancedLimit - advancedUsed), cppUsed, cppLimit: cppSandboxLimit(), cppRemaining: Math.max(0, cppSandboxLimit() - cppUsed) };
    let res;
    try {
      res = await askModel(cands, feedback, call, limit, sandbox, profile, thinkLevel, used, apiFailureLog);
    } catch (e) {
      const msg = String(e && e.message || e);
      replayRecordAi({ type: 'error', call: call + 1, error: msg });
      if (/JSON|json|解析/.test(msg) && call < maxCalls - 1) {
        feedback.push({ call: call + 1, error: msg, mustJson: true, sandbox });
        continue;
      }
      if (best) return { chosen: best, simulations: feedback, reason, sandboxUsed: used };
      throw e;
    }
    if (res.tool) {
      replayRecordAi({ type: 'tool', call: call + 1, tool: res.tool, algo: res.algo || '', reason: res.reason || '' });
      if (res.tool === 'freeball') {
        if (!(G.ballInHand || G.freeBallPlaced)) {
          feedback.push({ tool: 'freeball', algo: res.algo, error: '当前不是自由球', sandbox });
          continue;
        }
        try {
          const pos = await runFreeballTool(res.algo, cands, feedback, sandbox);
          pendingFreeball = pos;
          feedback.push({
            tool: 'freeball', algo: pos.algo, label: pos.label,
            cue: [Math.round(pos.x), Math.round(pos.y)], candidateId: pos.candidateId,
            message: '自由球处理完成。返回 {"tool":"freeball_apply","accept":true} 直接应用该坐标，或 accept:false 放弃。',
            sandbox,
          });
          addLog('LLM 调用自由球算法 ' + pos.label + '：(' + Math.round(pos.x) + ',' + Math.round(pos.y) + ')', true);
        } catch (e) {
          feedback.push({ tool: 'freeball', algo: res.algo, error: String(e && e.message || e), sandbox });
        }
        continue;
      }
      if (res.tool === 'freeball_apply') {
        if (!pendingFreeball) {
          feedback.push({ tool: 'freeball_apply', applied: false, error: '没有待应用的自由球结果', sandbox });
          continue;
        }
        if (res.accept) {
          const pos = pendingFreeball;
          const ok = applyFreeballToolPosition(pos);
          if (ok) {
            feedback.push({
              tool: 'freeball_apply', applied: true,
              cue: [Math.round(pos.x), Math.round(pos.y)], label: pos.label,
              message: '已应用 C++ 自由球坐标，请根据新的球场数据出杆。', sandbox,
            });
            try { const next = buildCandidates(); if (next.length) cands = next; } catch (e) {}
            addLog('LLM 应用自由球坐标 (' + Math.round(pos.x) + ',' + Math.round(pos.y) + ')', true);
          } else {
            feedback.push({ tool: 'freeball_apply', applied: false, error: 'C++ 返回的坐标不合法', sandbox });
          }
        } else {
          feedback.push({ tool: 'freeball_apply', applied: false, message: '已放弃该自由球坐标，请重新决定', sandbox });
        }
        pendingFreeball = null;
        continue;
      }
      if (res.tool === 'cpp_shot') {
        try {
          const tool = await runCppShotTool(res.algo, cands, feedback, sandbox);
          const proposal = tool.proposal;
          const shotInfo = {
            angleDeg: Math.round(proposal.angle * 1800 / Math.PI) / 10,
            power: Math.round(proposal.power * 100),
            candidate: proposal.type === 'model' ? null : (proposal.note || ''),
          };
          const wantSandbox = res.requestSandbox !== false;
          const cppLimit = cppSandboxLimit();
          let sim = null, noSandboxReason = '';
          if (!wantSandbox) noSandboxReason = 'LLM 要求不用沙箱';
          else if (!(used < limit && shotUsed < shotLimit)) noSandboxReason = '普通沙箱次数不足';
          else if (!(cppUsed < cppLimit)) noSandboxReason = '本局 C++ 沙箱额度已用完';
          if (!noSandboxReason) {
            sim = simulateSandboxProposal(proposal);
            used++; shotUsed++; cppUsed++;
            setAiSandboxUsedFor(used, G.current);
            setCppSandboxUsedFor(cppUsed, G.current);
            replayRecordSandbox({ call: call + 1, used, limit, shotUsed, shotLimit, shot: shotInfo, result: sim });
            addLog(`LLM 调用 C++ 沙箱 ${used}/${limit}（本局 C++ ${cppUsed}/${cppLimit}）：首碰 ${sim.first ? (sim.first.num || sim.first.type) : '未碰球'}`, true);
          }
          const fbSandbox = { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used), advancedUsed, advancedLimit, advancedRemaining: Math.max(0, advancedLimit - advancedUsed), cppUsed, cppLimit, cppRemaining: Math.max(0, cppLimit - cppUsed) };
          feedback.push({
            tool: 'cpp_shot', algo: res.algo || 'gpt63', shot: shotInfo,
            result: sim || undefined, sandboxUsed: !!sim,
            cppSandboxUsed: cppUsed, cppSandboxLimit: cppLimit,
            message: sim ? 'C++ 出杆已推演，请根据结果决定最终击球。' : (noSandboxReason || '只返回参数，未使用沙箱。'),
            sandbox: fbSandbox,
          });
        } catch (e) {
          feedback.push({ tool: 'cpp_shot', algo: res.algo || 'gpt63', error: String(e && e.message || e), raw: e && e.raw !== undefined ? e.raw : undefined, sandbox });
        }
        continue;
      }
      feedback.push({ tool: res.tool, error: '未知工具', sandbox });
      continue;
    }
    reason = res.reason || reason;
    replayRecordAi({
      type: 'decision', call: call + 1,
      sandbox: { used, limit, remaining: Math.max(0, limit - used) },
      angle: res.angle, power: res.power, id: res.id, try: res.trySandbox, reason: res.reason || '',
    });
    const proposal = resolveModelProposal(res, cands);
    if (!proposal) {
      replayRecordAi({ type: 'invalid', call: call + 1, error: '角度/候选不合法' });
      feedback.push({
        call: call + 1,
        error: '返回的角度/候选不合法，第一颗碰到的不是规则目标球，或 id 不存在',
        model: { angle: res.angle, id: res.id, power: res.power, try: res.trySandbox },
        sandbox,
      });
      if (call >= maxCalls - 1) break;
      continue;
    }
    best = proposal;

    if (res.advanced) {
      if (advancedUsed < advancedLimit && used < limit) {
        const adv = simulateAdvancedSandbox(proposal, res.fromStep);
        // 一次高级沙箱调用只扣 1 次普通额度；内部模拟多少杆都不再扣。
        used += 1; advancedUsed += 1;
        setAiSandboxUsedFor(used, G.current);
        setAiAdvancedUsedFor(advancedUsed, G.current);
        if (adv && Array.isArray(adv.replaySteps)) adv.replaySteps.forEach((st) => { st.call = call + 1; });
        replayRecordSandbox({ call: call + 1, used, limit, advanced: true, fromStep: res.fromStep || null, advancedUsed, advancedLimit, steps: adv ? adv.replaySteps : [] });
        feedback.push({ call: call + 1, advanced: true, fromStep: res.fromStep || null, steps: adv ? adv.steps : [], advice: adv ? adv.advice : '', sandbox: { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used), advancedUsed, advancedLimit, advancedRemaining: Math.max(0, advancedLimit - advancedUsed) } });
        const firstStep = adv && adv.steps && adv.steps.length ? adv.steps[0].step : 1;
        addLog(`高级沙箱（第${cnNumber(firstStep)}杆 ${used}/${limit}）：模拟 ${adv && adv.steps ? adv.steps.length : 0} 杆 · ${adv && adv.advice ? adv.advice : '无结果'}`, true);
        continue;
      }
      feedback.push({ call: call + 1, limitReached: true, message: `高级沙箱不可用（本回合高级 ${advancedUsed}/${advancedLimit}，普通沙箱 ${used}/${limit}）。请改用普通沙箱或直接给最终击球。`, sandbox: { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used), advancedUsed, advancedLimit, advancedRemaining: Math.max(0, advancedLimit - advancedUsed) } });
      continue;
    }

    if (!res.trySandbox) {
      return { chosen: proposal, simulations: feedback, reason, sandboxUsed: used };
    }

    if (used < limit && shotUsed < shotLimit) {
      const sim = simulateSandboxProposal(proposal);
      used++;
      shotUsed++;
      setAiSandboxUsedFor(used, G.current);
      replayRecordSandbox({
        call: call + 1, used, limit,
        shot: { angleDeg: Math.round(proposal.angle * 1800 / Math.PI) / 10, power: Math.round(proposal.power * 100) },
        result: sim,
      });
      feedback.push({
        call: call + 1,
        shot: {
          angleDeg: Math.round(proposal.angle * 1800 / Math.PI) / 10,
          power: Math.round(proposal.power * 100),
          candidate: proposal.type === 'model' ? null : (proposal.note || ''),
        },
        simulation: sim,
        advice: sim.advice || '',
        sandbox: { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used) },
      });
      const hit = sim.first ? (sim.first.num || sim.first.type) : '未碰球';
      addLog(`大模型沙箱推演 ${used}/${limit}：首碰 ${hit}${sim.cuePotted ? ' · 白球落袋' : ''}${sim.advice ? ' · ' + sim.advice : ''}`, true);
      continue;
    }

    if (!warned) {
      warned = true;
      feedback.push({
        call: call + 1,
        limitReached: true,
        message: `沙箱次数已到上限：本回合 ${used}/${limit}，本杆 ${shotUsed}/${shotLimit}。请直接给最终击球，try=false。`,
        sandbox: { used, limit, shotUsed, shotLimit, remaining: 0 },
      });
      replayRecordAi({ type: 'limit', call: call + 1, limit, used, message: `沙箱次数已到上限 ${limit}，不能再跑` });
      addLog(`大模型请求沙箱，但次数已到上限 ${limit}`, true);
      continue;
    }

    addLog('大模型仍请求沙箱，已达上限，直接采用当前杆', true);
    return { chosen: proposal, simulations: feedback, reason, sandboxUsed: used, limitHit: true };
  }
  if (!best) throw new Error('模型没有给出合法击球');
  return { chosen: best, simulations: feedback, reason, sandboxUsed: used, limitHit: warned };
}

function parseBotResult(raw) {
  let text = String(raw == null ? '' : raw).trim();
  text = text.replace(/^```(?:json)?/i, '').replace(/```$/i, '').trim();
  try { return JSON.parse(text); } catch (e) {}
  const m = text.match(/\{[\s\S]*\}/);
  if (!m) throw new Error('不是 JSON');
  return JSON.parse(m[0]);
}

function botKindFromType(type) {
  const t = String(type || '');
  return t.startsWith('bot-') ? t.slice(4) : '';
}

async function loadWasmBot(kind) {
  if (BOT_MODULES[kind]) return BOT_MODULES[kind];
  const cfg = WASM_BOTS[kind];
  if (!cfg) throw new Error('未知 C++ 算法：' + kind);
  const factory = window[cfg.factory];
  if (typeof factory !== 'function') throw new Error((cfg.name || kind) + ' 未加载');
  BOT_MODULES[kind] = await factory();
  return BOT_MODULES[kind];
}

async function callWasmBot(kind, state, maxMs = 886) {
  const m = await loadWasmBot(kind);
  const t0 = performance.now();
  const raw = m.ccall('yigan_decide', 'string', ['string'], [JSON.stringify(state)]);
  const elapsed = performance.now() - t0;
  if (maxMs && elapsed > maxMs) throw new Error((WASM_BOTS[kind] || {}).name + ' 思考超过 ' + Math.round(maxMs) + 'ms');
  return raw;
}

// ---------------------------------------------------------------- 本地 C++ 自由球分档
// 模型能力梯度仅作初排；同一档随机使用，失败逐档下降。
const NATIVE_CPP_FREEFALL = {
  gemini4: { kind: 'gemini4', label: 'Gemini 4 Hydrogen' },
  qwen4: { kind: 'qwen4', label: 'Qwen4 Max' },
  kimi: { kind: 'kimi', label: 'Kimi K3.2 Flash' },
  'gpt6-luna': { kind: 'gpt6-luna', label: 'GPT6 Luna' },
  'doubao-2.2': { kind: 'doubao-2.2', label: 'Doubao 2.2 Turbo' },
  // 新增原生自由球处理器；按 --vs high 胜率自动分档：
  // T1 >=75%，T2 55–75%，T3 20–55%，T4 <20%；Workbuddy AutoMax 手动 T2。
  // MiniMax M3.1 是比 M2.7 更新、综合能力更强的一代，M3.1 放 T1，M2.7 下调到 T2。
  gpt62sol: { kind: 'gpt62sol', label: 'GPT6.2 Sol' },
  minimax27: { kind: 'minimax27', label: 'MiniMax M2.7' },
  hy41: { kind: 'hy41', label: 'HY4.1' },
  ernie55: { kind: 'ernie55', label: 'Baidu Ernie 5.5' },
  qwen38: { kind: 'qwen38', label: 'Qwen3.8 Flash' },
  grok47: { kind: 'grok47', label: 'Grok 4.7' },
  qwen37: { kind: 'qwen37', label: 'Qwen3.7 Flash' },
  'workbuddy-max': { kind: 'workbuddy-max', label: 'WorkbuddyGlobal AutoMax' },
  'seedcode': { kind: 'seedcode', label: 'seedcode' },
  'doubao-code-new': { kind: 'doubao-code-new', label: 'seedcode' },
  'deepseek-v4pro': { kind: 'deepseek-v4pro', label: 'DeepSeek V4 Pro' },
  'kimi-k2.5': { kind: 'kimi-k2.5', label: 'Kimi K2.5' },
  'qwen-long': { kind: 'qwen-long', label: 'Qwen Long' },
  qwen35flash: { kind: 'qwen35flash', label: 'Qwen3.5 Flash' },
  'qwen35-397b': { kind: 'qwen35-397b', label: 'Qwen3.5 397B-a17b' },
  'deepseek-v4.1-flash-1017-xhigh': { kind: 'deepseek-v4.1-flash-1017-xhigh', label: 'DeepSeek V4.1 Flash 1017 xhigh' },
  'kimi-k2.7-code': { kind: 'kimi-k2.7-code', label: 'Kimi K2.7 Code' },
  'mimo-v2.6-pro-high': { kind: 'mimo-v2.6-pro-high', label: 'MiMo V2.6 Pro high' },
  minimax31flash: { kind: 'minimax31flash', label: 'MiniMax M3.1 Flash' },
};
const CPP_FREEFALL_TIERS = [
  ['gpt6-luna', 'gpt61', 'qwen4', 'gpt62sol', 'minimax31', 'hy41', 'deepseek-v4.1-flash-1017-xhigh'],
  ['gemini4', 'kimi', 'ernie55', 'workbuddy-max', 'minimax27', 'minimax31flash'],
  ['1214', 'qwen38', 'seedcode', 'kimi-k2.7-code', 'mimo-v2.6-pro-high'],
  ['doubao-2.2', '1017', 'grok47', 'qwen37'],
];
const CPP_FREEFALL_FINAL = ['gpt61', 'gpt6-luna'];
const CPP_FREEFALL_TIER_BY_DIFFICULTY = {
  easy: 3,
  normal: 2,
  middle: 2,
  master: 1,
  extreme: 1,
  break: 0,
  ultimate: 0,
};
const NATIVE_CPP_FREEFALL_BY_SEAT = {
  gemini4: 'gemini4',
  qwen4: 'qwen4',
  kimi: 'kimi',
  'gpt6-luna': 'gpt6-luna',
  'doubao-2.2': 'doubao-2.2',
  gpt62sol: 'gpt62sol',
  minimax27: 'minimax27',
  hy41: 'hy41',
  ernie55: 'ernie55',
  qwen38: 'qwen38',
  grok47: 'grok47',
  qwen37: 'qwen37',
  'workbuddy-max': 'workbuddy-max',
  'seedcode': 'seedcode',
  'doubao-code-new': 'doubao-code-new',
  'deepseek-v4pro': 'deepseek-v4pro',
  'kimi-k2.5': 'kimi-k2.5',
  'qwen-long': 'qwen-long',
  qwen35flash: 'qwen35flash',
  'qwen35-397b': 'qwen35-397b',
  'deepseek-v4.1-flash-1017-xhigh': 'deepseek-v4.1-flash-1017-xhigh',
  'kimi-k2.7-code': 'kimi-k2.7-code',
  'mimo-v2.6-pro-high': 'mimo-v2.6-pro-high',
  minimax31flash: 'minimax31flash',
};

function cppNativeFreefallState(cands, feedback, sandbox) {
  const state = cppStateForModel(cands, feedback, sandbox || null, []);
  state.inHand = true;
  state.cue = null;
  state.freeBallPlaced = false;
  state.phase = 'ballInHand';
  state.balls = state.balls.filter((b) => b[0] !== 0);
  state.cands = cands.map((c) => [
    c.id,
    c.target ? c.target.num : 0,
    c.pocket ? c.pocket.name : '-',
    Math.round(c.cutDeg || 0),
    Math.round((c.power || 0.5) * 100),
    c.cue ? Math.round(c.cue.x) : null,
    c.cue ? Math.round(c.cue.y) : null,
  ]);
  state.candidates = state.cands;
  delete state.freeBall;
  return state;
}

function parseNativeFreefallResult(res, cands) {
  if (!res || typeof res !== 'object') return null;
  if (Array.isArray(res.cue) && res.cue.length >= 2) {
    const x = Number(res.cue[0]), y = Number(res.cue[1]);
    if (Number.isFinite(x) && Number.isFinite(y)) return { x, y };
  }
  if (Number.isFinite(Number(res.cueX)) && Number.isFinite(Number(res.cueY))) {
    return { x: Number(res.cueX), y: Number(res.cueY) };
  }
  if (res.id) {
    const c = cands.find((x) => x.id === String(res.id));
    if (c && c.cue) return { x: c.cue.x, y: c.cue.y, candidateId: c.id };
  }
  return null;
}

async function runCppFreefallHandler(handler, cands, feedback, sandbox, maxMs = 886) {
  if (handler === 'minimax31' || handler === '1214' || handler === '1017' || handler === 'gpt61') {
    return await runFreeballTool(handler, cands, feedback, sandbox, maxMs);
  }
  const cfg = NATIVE_CPP_FREEFALL[handler];
  if (!cfg) throw new Error('未知自由球处理器：' + handler);
  const state = cppNativeFreefallState(cands, feedback, sandbox);
  const raw = await callWasmBot(cfg.kind, state, maxMs);
  let res;
  try { res = parseBotResult(raw); } catch (e) { throw new Error(cfg.label + ' 自由球返回格式不支持'); }
  if (!res || res.error) throw new Error(cfg.label + ' 自由球错误：' + ((res && res.error) || '未知'));
  const pos = parseNativeFreefallResult(res, cands);
  if (!pos) throw new Error(cfg.label + ' 没有返回自由球摆位');
  return { ...pos, label: cfg.label, handler };
}

async function chooseCppFreefallPosition() {
  const cands = buildBallInHandCandidates();
  if (!cands.length) throw new Error('没有自由球候选');
  const seatType = currentSeat() ? currentSeat().type : '';
  const kind = botKindFromType(seatType);
  const own = NATIVE_CPP_FREEFALL_BY_SEAT[kind] || '';
  const tried = new Set();
  const diff = seatDifficulty(G.current);
  let startTier = CPP_FREEFALL_TIER_BY_DIFFICULTY[diff];
  if (!Number.isInteger(startTier)) startTier = 3;
  if (own) {
    tried.add(own);
    try {
      const pos = await runCppFreefallHandler(own, cands, [], null, 886);
      if (applyFreeballToolPosition(pos)) {
        addLog('本地 C++ 座位自由球：' + pos.label + '（原生）', true);
        return true;
      }
    } catch (e) { addLog('自由球处理器 ' + own + ' 失败，准备降级：' + String(e.message || e), true); }
  }
  for (let ti = startTier; ti < CPP_FREEFALL_TIERS.length; ti++) {
    const order = shuffle(CPP_FREEFALL_TIERS[ti].filter((h) => !tried.has(h)));
    for (const handler of order) {
      tried.add(handler);
      try {
        const pos = await runCppFreefallHandler(handler, cands, [], null, 256);
        if (applyFreeballToolPosition(pos)) {
          addLog('本地 C++ 座位自由球：' + pos.label + '（' + (ti + 1) + '档兜底）', true);
          return true;
        }
      } catch (e) {
        addLog('自由球处理器 ' + handler + ' 失败，继续兜底：' + String(e.message || e), true);
      }
    }
  }
  // 最低档也失败：兜底 I GPT6.1，兜底 II GPT6 Luna。
  for (const handler of CPP_FREEFALL_FINAL) {
    try {
      const pos = await runCppFreefallHandler(handler, cands, [], null, 886);
      if (applyFreeballToolPosition(pos)) {
        addLog('本地 C++ 座位自由球：' + pos.label + '（' + (handler === 'gpt61' ? '兜底 I' : '兜底 II') + '）', true);
        return true;
      }
    } catch (e) {
      addLog('最终自由球处理器 ' + handler + ' 失败：' + String(e.message || e), true);
    }
  }
  return false;
}

// ---------------------------------------------------------------- LLM 工具
// 自由球摆位算法：直接选一套执行；LLM 调用时不走难度降级链。
const FREEBALL_TOOL_ALGOS = {
  '1017': { label: 'DeepSeek 1017 原版', run: () => { const p = ballInHandPlacements(1)[0]; return p ? { x: p.x, y: p.y } : null; } },
  '1214': { label: 'DeepSeek 1214 中档', run: () => { const p = ballInHandPlacementsMiddle(1)[0]; return p ? { x: p.x, y: p.y } : null; } },
  'gpt61': { label: 'GPT-6.1', run: () => { const p = ballInHandPlacementsGpt(1)[0]; return p ? { x: p.x, y: p.y } : null; } },
  'minimax31': { label: 'MiniMax M3.1 C++', cpp: 'freeball-minimax' },
};

function normalizeFreeballAlgo(algo) {
  const a = String(algo || '').trim().toLowerCase().replace(/[\s_]+/g, '').replace(/-/g, '');
  if (a === '1017' || a === 'original') return '1017';
  if (a === '1214' || a === 'middle') return '1214';
  if (a === 'gpt61' || a === 'gpt6.1' || a === 'gpt6' || a === 'gpt') return 'gpt61';
  if (a === 'minimax31' || a === 'minimaxm3.1' || a === 'minimaxm31' || a === 'minimax') return 'minimax31';
  return '';
}

function freeballToolState(cands, feedback, sandbox) {
  const state = cppStateForModel(cands, feedback, sandbox, []);
  // 自由球模块按 inHand + 候选 cueX/cueY 工作；候选 target 用球 id。
  state.inHand = true;
  state.cue = null;
  state.freeBallPlaced = false;
  state.phase = 'ballInHand';
  state.balls = state.balls.filter((b) => b[0] !== 0);
  state.cands = cands.map((c) => [
    c.id,
    c.target ? c.target.id : 0,
    c.pocket ? c.pocket.name : '-',
    Math.round(c.cutDeg || 0),
    Math.round((c.power || 0.5) * 100),
    c.cue ? Math.round(c.cue.x) : null,
    c.cue ? Math.round(c.cue.y) : null,
  ]);
  state.candidates = state.cands;
  delete state.freeBall;
  return state;
}

async function runFreeballTool(algo, cands, feedback, sandbox, maxMs = 886) {
  const key = normalizeFreeballAlgo(algo);
  const cfg = FREEBALL_TOOL_ALGOS[key];
  if (!cfg) throw new Error('未知自由球算法：' + String(algo || ''));
  if (cfg.cpp) {
    if (!CPP_SUPPORTED_MODES.includes(G.mode)) throw new Error(cfg.label + ' 不兼容本模式');
    const state = freeballToolState(cands, feedback, sandbox);
    const raw = await callWasmBot(cfg.cpp, state, maxMs);
    let res;
    try { res = parseBotResult(raw); } catch (e) { throw new Error(cfg.label + ' 返回格式不支持'); }
    if (!res || res.error) throw new Error(cfg.label + ' 错误：' + ((res && res.error) || '未知'));
    const cand = res.id ? cands.find((c) => c.id === String(res.id)) : null;
    if (!cand || !cand.cue) throw new Error(cfg.label + ' 没有返回带摆球位置的候选');
    return { algo: key, label: cfg.label, x: cand.cue.x, y: cand.cue.y, candidateId: cand.id, cpp: true };
  }
  const t0 = performance.now();
  const pos = cfg.run();
  const elapsed = performance.now() - t0;
  if (maxMs && elapsed > maxMs) throw new Error(cfg.label + ' 思考超过 ' + Math.round(maxMs) + 'ms');
  if (!pos || !Number.isFinite(pos.x) || !Number.isFinite(pos.y)) throw new Error(cfg.label + ' 没有找到合法自由球位置');
  return { algo: key, label: cfg.label, x: pos.x, y: pos.y, candidateId: null, cpp: false };
}

function applyFreeballToolPosition(pos) {
  const cue = cueBall();
  if (!cue || !pos || !Number.isFinite(pos.x) || !Number.isFinite(pos.y)) return false;
  if (!validCuePosition(pos.x, pos.y, cue)) return false;
  cue.x = pos.x; cue.y = pos.y; cue.vx = 0; cue.vy = 0;
  cue.active = true; cue.pocketed = false;
  G.lastValidCue = { x: cue.x, y: cue.y };
  G.ballInHand = false;
  G.freeBallDrag = false;
  G.phase = 'aim';
  G.freeBallPlaced = true;
  return true;
}

async function runCppShotTool(algo, cands, feedback, sandbox) {
  const a = String(algo || 'gpt63').trim().toLowerCase().replace(/[\s_-]+/g, '');
  const kind = a === 'gpt63new' ? 'gpt-astra-new' : (a === 'gpt63' || a === 'gpt6.3' || a === 'gpt6.3astra' || a === 'gpt63astra') ? 'gpt-astra' : '';
  if (!kind) throw new Error('未知 C++ 出杆算法：' + String(algo || ''));
  if (!CPP_SUPPORTED_MODES.includes(G.mode)) throw new Error('GPT6.3-C++ 不兼容本模式');
  const cfg = WASM_BOTS[kind];
  const state = cppStateForModel(cands, feedback, sandbox, []);
  state.algorithm = { format: 'yigan-wasm-cpp-v1', name: cfg.name, difficulty: seatDifficulty(G.current) };
  let raw;
  try { raw = await callWasmBot(kind, state); }
  catch (e) {
    const err = new Error(cfg.name + ' 调用失败：' + e.message); err.raw = String(e && e.message || e); throw err;
  }
  let res;
  try { res = parseBotResult(raw); } catch (e) { const err = new Error(cfg.name + ' 返回格式不支持'); err.raw = String(raw).slice(0, 200); throw err; }
  if (!res || res.error) { const err = new Error(cfg.name + ' 错误：' + ((res && res.error) || '未知')); err.raw = res || raw; throw err; }
  res = normalizeDecision(res);
  const proposal = resolveModelProposal(res, cands);
  if (!proposal) { const err = new Error(cfg.name + ' 没有给出合法击球'); err.raw = res; throw err; }
  return { kind, proposal, res };
}

// GPT6.3 旧版为主，旧版报错/非法时抓新版兜底一次
const WASM_BOT_FALLBACK = { 'gpt-astra': 'gpt-astra-new', 'claude55': 'claude55-relay', 'seedcode': 'doubao-code', 'doubao-code-new': 'doubao-code' };
async function askWasmBotWithSandbox(cands, kind) {
  try {
    return await askWasmBotWithSandboxInner(cands, kind);
  } catch (e) {
    const fb = WASM_BOT_FALLBACK[kind];
    if (!fb) throw e;
    addLog('C++ 模型 ' + ((WASM_BOTS[kind] || {}).name || kind) + ' 出错，改用兜底 ' + (((WASM_BOTS[fb] || {}).name) || fb) + '：' + String(e && e.message || e).slice(0, 80), true);
    return await askWasmBotWithSandboxInner(cands, fb);
  }
}

async function askWasmBotWithSandboxInner(cands, kind) {
  const cfg = WASM_BOTS[kind] || { name: 'C++ 算法' };
  const limit = aiThinkRounds();
  const advancedLimit = aiAdvancedLimit();
  const shotLimit = Math.max(0, Math.min(aiSandboxPerShot(), limit));
  const feedback = [];
  let advancedUsed = aiAdvancedUsedFor(G.current);
  let used = aiSandboxUsedFor(G.current);
  let shotUsed = 0;
  let best = null, reason = '';
  const maxCalls = limit + 4;
  for (let call = 0; call < maxCalls; call++) {
    const sandbox = { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used), advancedUsed, advancedLimit, advancedRemaining: Math.max(0, advancedLimit - advancedUsed) };
    const state = cppStateForModel(cands, feedback, sandbox, []);
    state.algorithm = { format: 'yigan-wasm-cpp-v1', name: cfg.name, difficulty: seatDifficulty(G.current) };
    let raw;
    try { raw = await callWasmBot(kind, state); }
    catch (e) { throw new Error(cfg.name + ' 调用失败：' + e.message); }
    const m = BOT_MODULES[kind];
    if (m && m.HEAP8 && m.HEAP8.byteLength > 128 * 1024 * 1024) throw new Error(cfg.name + ' 内存超过 128MiB');
    let res;
    try { res = parseBotResult(raw); } catch (e) { throw new Error(cfg.name + ' 返回格式不支持'); }
    if (!res || res.error) throw new Error(cfg.name + ' 错误：' + ((res && res.error) || '未知'));
    res = normalizeDecision(res);
    reason = res.reason || reason;
    replayRecordAi({ type: 'decision', call: call + 1, sandbox: { used, limit, remaining: Math.max(0, limit - used) }, angle: res.angle, power: res.power, id: res.id, try: res.try, reason: res.reason || '' });
    let proposal = resolveModelProposal(res, cands);
    if (!proposal && WASM_BOT_FALLBACK[kind]) throw new Error(cfg.name + ' 没有给出合法击球');
    if (!proposal && cands.length) {
      proposal = { ...cands[0] };
      reason = (reason ? reason + ' · ' : '') + 'C++角度未命中合法目标，改用候选';
    }
    if (!proposal) throw new Error(cfg.name + ' 没有给出合法击球');
    best = proposal;
    const trySandbox = res.try ?? res.sandbox ?? res.simulate;
    if (!trySandbox) return { chosen: proposal, simulations: feedback, reason, sandboxUsed: used };
    if (used < limit && shotUsed < shotLimit) {
      const sim = simulateSandboxProposal(proposal);
      used++; shotUsed++; setAiSandboxUsedFor(used, G.current);
      replayRecordSandbox({ call: call + 1, used, limit, shotUsed, shotLimit, shot: { angleDeg: Math.round(proposal.angle * 1800 / Math.PI) / 10, power: Math.round(proposal.power * 100) }, result: sim });
      feedback.push({ call: call + 1, shot: { angleDeg: Math.round(proposal.angle * 1800 / Math.PI) / 10, power: Math.round(proposal.power * 100), candidate: proposal.note || '' }, simulation: sim, advice: sim.advice || '', sandbox: { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used) } });
      continue;
    }
    feedback.push({ call: call + 1, limitReached: true, message: `沙箱已到上限：本回合 ${used}/${limit}，本杆 ${shotUsed}/${shotLimit}，请直接给最终击球`, sandbox: { used, limit, shotUsed, shotLimit, remaining: 0 } });
  }
  if (!best) throw new Error(cfg.name + ' 没有给出合法击球');
  return { chosen: best, simulations: feedback, reason, sandboxUsed: used, limitHit: true };
}

async function askCustomAlgoWithSandbox(cands) {
  if (!window.Android || typeof window.Android.customAlgoChoose !== 'function') throw new Error('自定义算法接口不可用');
  const limit = aiThinkRounds();
  const advancedLimit = aiAdvancedLimit();
  const shotLimit = Math.max(0, Math.min(aiSandboxPerShot(), limit));
  const feedback = [];
  let advancedUsed = aiAdvancedUsedFor(G.current);
  let used = aiSandboxUsedFor(G.current);
  let shotUsed = 0;
  let best = null, reason = '';
  const maxCalls = limit + 4;
  for (let call = 0; call < maxCalls; call++) {
    const sandbox = { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used), advancedUsed, advancedLimit, advancedRemaining: Math.max(0, advancedLimit - advancedUsed) };
    const state = cppStateForModel(cands, feedback, sandbox, []);
    state.algorithm = { format: 'yigan-custom-so-v1', name: S.customAlgoName || 'C++ 算法', difficulty: seatDifficulty(G.current) };
    let raw;
    const callStarted = performance.now();
    try { raw = window.Android.customAlgoChoose(JSON.stringify(state)); }
    catch (e) { throw new Error('自定义算法调用失败：' + e.message); }
    if (performance.now() - callStarted > 886) throw new Error('自定义算法思考超过 886ms');
    let res;
    try { res = parseBotResult(raw); } catch (e) { throw new Error('自定义算法返回格式不支持'); }
    res = normalizeDecision(res);
    if (!res || res.error) throw new Error('自定义算法错误：' + ((res && res.error) || '未知'));
    reason = res.reason || reason;
    replayRecordAi({ type: 'decision', call: call + 1, sandbox: { used, limit, remaining: Math.max(0, limit - used) }, angle: res.angle, power: res.power, id: res.id, try: res.try, reason: res.reason || '' });
    let proposal = resolveModelProposal(res, cands);
    if (!proposal && cands.length) {
      proposal = { ...cands[0] };
      reason = (reason ? reason + ' · ' : '') + 'C++角度未命中合法目标，改用候选';
    }
    if (!proposal) throw new Error('自定义算法没有给出合法击球');
    best = proposal;
    const trySandbox = res.try ?? res.sandbox ?? res.simulate;
    if (!trySandbox) return { chosen: proposal, simulations: feedback, reason, sandboxUsed: used };
    if (used < limit && shotUsed < shotLimit) {
      const sim = simulateSandboxProposal(proposal);
      used++; shotUsed++; setAiSandboxUsedFor(used, G.current);
      replayRecordSandbox({ call: call + 1, used, limit, shotUsed, shotLimit, shot: { angleDeg: Math.round(proposal.angle * 1800 / Math.PI) / 10, power: Math.round(proposal.power * 100) }, result: sim });
      feedback.push({ call: call + 1, shot: { angleDeg: Math.round(proposal.angle * 1800 / Math.PI) / 10, power: Math.round(proposal.power * 100), candidate: proposal.note || '' }, simulation: sim, advice: sim.advice || '', sandbox: { used, limit, shotUsed, shotLimit, remaining: Math.max(0, limit - used) } });
      continue;
    }
    feedback.push({ call: call + 1, limitReached: true, message: `沙箱已到上限：本回合 ${used}/${limit}，本杆 ${shotUsed}/${shotLimit}，请直接给最终击球`, sandbox: { used, limit, shotUsed, shotLimit, remaining: 0 } });
  }
  if (!best) throw new Error('自定义算法没有给出合法击球');
  return { chosen: best, simulations: feedback, reason, sandboxUsed: used, limitHit: true };
}

async function aiTakeShot(token) {
  if (!G || token !== aiToken) return;
  G.aiThinking = true;
  G.aiPlan = null;
  updateHUD();
  try {
    const wasInHand = G.phase === 'ballInHand';
    const seatType = currentSeat() ? currentSeat().type : '';
    const customSeat = seatType === 'custom';
    const botKind = botKindFromType(seatType);
    // 所有 AI 都先确定一个合法白球位置，再让算法计算角度/候选；
    // 只返回角度的 C++ 算法如果沿用旧的摆球位置，会连续犯规或直接被判非法。
    if (wasInHand) {
      if (botKind || customSeat) {
        const ok = await chooseCppFreefallPosition();
        if (!ok) throw new Error('本地 C++ 自由球处理失败');
      } else {
        await chooseAiCuePosition();
      }
      G.freeBallPlaced = true;
    }
    let cands;
    if (wasInHand && seatType === 'local') {
      // 本地 AI 先用已选好的白球位置重建候选，避免再次使用带 cue 的摆球候选后卡在摆球阶段。
      cands = buildCandidates();
    } else {
      cands = wasInHand ? buildBallInHandCandidates() : buildCandidates();
    }
    if (!cands.length) cands = safetyCandidates(cueBall());
    if (!cands.length) {
      showToast('AI 没有找到合法球路，尝试解球', true);
      const t = legalTargets()[0];
      if (!t) { endGame(0, '对手无球可打'); return; }
      cands = [{
        type: 'safe', target: t, angle: Math.atan2(t.y - cueBall().y, t.x - cueBall().x),
        power: 0.5, score: 1, note: '解球',
      }];
    }

    let chosen = null;
    let reason = '';
    const profile = seatProfile(G.current);
    const useLocalFreeBall = wasInHand && S.freeBallLocal !== false;
    const canTryApi = profile && !useLocalFreeBall && apiConnCount(G.current) < 3 && apiRespCount(G.current) < 15;
    if (botKind) {
      try {
        const out = await askWasmBotWithSandbox(cands, botKind);
        chosen = out.chosen;
        reason = out.reason || '';
        addLog(`${(WASM_BOTS[botKind] || {}).name || 'C++ 算法'} 选择：角度 ${(chosen.angle * 180 / Math.PI).toFixed(1)}° · 力度 ${Math.round(chosen.power * 100)}%`, true);
        replayRecordFinal(chosen, 'wasm:' + botKind, reason);
      } catch (e) {
        const errMsg = String(e && e.message || e).slice(0, 160);
        addLog('C++ 模型失败：' + errMsg, true);
        showToast('C++ 模型失败，本地接管：' + errMsg, true);
        chosen = chooseLocalShot(cands);
        replayRecordFinal(chosen, 'local-fallback', 'C++ 模型失败，本地接管');
      }
    } else if (customSeat) {
      try {
        const out = await askCustomAlgoWithSandbox(cands);
        chosen = out.chosen;
        reason = out.reason || '';
        addLog(`外部 C++ 算法选择：角度 ${(chosen.angle * 180 / Math.PI).toFixed(1)}° · 力度 ${Math.round(chosen.power * 100)}%`, true);
        replayRecordFinal(chosen, 'custom:' + (S.customAlgoName || 'so'), reason);
      } catch (e) {
        const errMsg = String(e && e.message || e).slice(0, 160);
        addLog('外部 C++ 算法失败：' + errMsg, true);
        showToast('外部 C++ 算法失败，本地接管：' + errMsg, true);
        chosen = chooseLocalShot(cands);
        replayRecordFinal(chosen, 'local-fallback', '外部 C++ 算法失败，本地接管');
      }
    } else if (canTryApi) {
      const top = cands.slice(0, 8);
      let attempt = 0;
      while (apiConnCount(G.current) < 3 && apiRespCount(G.current) < 15 && attempt < 20) {
        attempt++;
        try {
          const out = await askModelWithSandbox(top, profile, seatThinkLevel(G.current), G.apiFailureLog[G.current] || []);
          chosen = out.chosen;
          reason = out.reason || '';
          if (chosen.type === 'model') {
            addLog(`大模型选择：角度 ${(chosen.angle * 180 / Math.PI).toFixed(1)}° · 力度 ${Math.round(chosen.power * 100)}%`, true);
          } else {
            addLog(`大模型选择：${chosen.note}${chosen.target ? ' · ' + targetName(chosen.target) : ''}`, true);
          }
          replayRecordFinal(chosen, 'api:' + (profile.name || profile.id), reason);
          break;
        } catch (e) {
          const errMsg = String(e && e.message || e).slice(0, 160);
          const state = recordApiFailure(e, G.current);
          replayRecordAi({
            type: 'api-failure', call: attempt, failureType: state.type,
            connection: state.connection, response: state.response, limit: state.limit, error: errMsg,
          });
          const label = state.type === 'connection'
            ? `连接失败 ${state.connection}/3`
            : `返回失败 ${state.response}/15`;
          addLog(`API ${label}：${errMsg}`, true);
          showToast(`API ${label}${state.limit ? '，本回合改用本地' : '，正在提醒 AI 重试'}`, true);
          if (state.limit) break;
          await sleep(450);
          if (token !== aiToken || !G) return;
        }
      }
      if (!chosen) {
        chosen = chooseLocalShot(cands);
        const why = `API 本回合连接失败 ${apiConnCount(G.current)}/3、返回失败 ${apiRespCount(G.current)}/15，本地接管`;
        replayRecordFinal(chosen, 'local-fallback', why);
        addLog(why, true);
      }
    } else {
      chosen = chooseLocalShot(cands);
      const limitHit = apiConnCount(G.current) >= 3 || apiRespCount(G.current) >= 15;
      const source = useLocalFreeBall ? 'local-freeball' : (limitHit ? 'local-fallback' : 'local');
      const why = useLocalFreeBall ? '自由球交由本地算法处理' : (limitHit ? `API 本回合连接失败 ${apiConnCount(G.current)}/3、返回失败 ${apiRespCount(G.current)}/15，改用本地` : '');
      replayRecordFinal(chosen, source, why);
      if (useLocalFreeBall) addLog('自由球：本地算法选位/选杆', true);
      else if (limitHit) addLog(why, true);
    }
    if (!chosen) { endGame(0, '对手认输'); return; }
    if (token !== aiToken || !G) return;
    applyCandidateCue(chosen);
    // C++/WASM 算法可能只返回角度而不返回带 cue 的候选；自由球时仍需结束摆球阶段，否则永远不击球。
    if (wasInHand && G.phase === 'ballInHand') {
      const cue = cueBall();
      if (cue) G.lastValidCue = { x: cue.x, y: cue.y };
      G.ballInHand = false;
      G.freeBallDrag = false;
      G.phase = 'aim';
    }
    G.freeBallPlaced = false;
    G.aimAngle = chosen.angle;
    G.fineDelta = 0;
    G.power = clamp(chosen.power, 0.1, 1);
    G.aiPlan = { ...chosen, until: performance.now() + 1500 };
    if (reason) {
      const clean = reason.replace(/\s+/g, ' ').slice(0, 46);
      addLog(`AI 思路：${clean}`);
    }
    updatePowerUI();
    updateHUD();
    await sleep(720);
    if (token !== aiToken || !G || G.phase === 'over') return;
    if (G.phase !== 'aim' || G.ballInHand) {
      G.aiThinking = false;
      updateHUD();
      return;
    }
    G.aiThinking = false;
    G.aiRetry = 0;
    shoot(true);
  } catch (e) {
    if (G && G.replayOneShot) {
      G.aiThinking = false;
      G.aiRetry = 0;
      G.phase = 'aim';
      G.current = 0;
      restoreReplayOneShotSeat();
      updateHUD();
      return;
    }
    replayRecordAi({ type: 'error', error: String(e && e.message || e) });
    console.error(e);
    if (G) {
      G.aiThinking = false;
      G.aiRetry = (G.aiRetry || 0) + 1;
      updateHUD();
      if (G.aiRetry <= 2) {
        showToast('AI 计算出错，正在重试', true);
        clearTimeout(aiTimer);
        aiTimer = setTimeout(() => maybeAi(), 700);
      } else {
        showToast('AI 连续出错，交还击球权', true);
        G.current = 0;
        G.phase = 'aim';
        G.aiRetry = 0;
        updateHUD();
      }
    }
  }
}

function targetName(b) {
  if (!b) return '';
  if (G.mode === 'snooker') {
    if (b.type === 'red') return '红球';
    return cnColor(b.colorName);
  }
  return b.num === 8 ? '黑八' : b.num + ' 号';
}

/* ---------------- API ---------------- */
const pendingHttp = new Map();
let httpSeq = 0;

function b64ToText(b64) {
  const bin = atob(b64);
  const bytes = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
  return new TextDecoder('utf-8').decode(bytes);
}

window.__nativeHttpResult = function (id, status, b64) {
  const p = pendingHttp.get(id);
  if (!p) return;
  pendingHttp.delete(id);
  clearTimeout(p.timer);
  let text = '';
  try { text = b64ToText(b64); } catch (e) { text = ''; }
  p.resolve({ status, text });
};

async function httpPost(url, headers, body) {
  const headerText = Object.entries(headers).map(([k, v]) => `${k}: ${v}`).join('\n');
  if (window.Android && typeof window.Android.httpPost === 'function') {
    const id = 'h' + (++httpSeq) + '_' + Math.random().toString(36).slice(2, 7);
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        pendingHttp.delete(id);
        reject(new Error('请求超时（30 秒）'));
      }, 30000);
      pendingHttp.set(id, { resolve, reject, timer });
      try {
        window.Android.httpPost(id, url, headerText, body);
      } catch (e) {
        clearTimeout(timer);
        pendingHttp.delete(id);
        reject(e);
      }
    });
  }
  // Browser fallback: most providers block CORS, but some allow it.
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), 30000);
  try {
    const res = await fetch(url, { method: 'POST', headers, body, signal: ctrl.signal });
    const text = await res.text();
    return { status: res.status, text };
  } catch (e) {
    throw new Error('浏览器直连失败（可能是 CORS）。请使用 APK 版本。');
  } finally {
    clearTimeout(timer);
  }
}

function apiConfig(profile = null) {
  const src = profile || apiOverride || S;
  const p = PROVIDERS[src.provider] || PROVIDERS.custom;
  let base = (src.baseUrl || p.base || '').trim().replace(/\/+$/, '');
  return {
    provider: src.provider || 'custom',
    providerName: p.name,
    protocol: src.protocol || p.protocol,
    base,
    model: (src.model || '').trim(),
    key: (src.apiKey || '').trim(),
  };
}

function endpointFor(cfg) {
  let base = cfg.base;
  if (!base) throw new Error('请填写 Base URL');
  if (cfg.protocol === 'anthropic') {
    if (/\/messages$/.test(base)) return base;
    if (/^https:\/\/api\.anthropic\.com\/?$/.test(base)) return base.replace(/\/$/, '') + '/v1/messages';
    return base + '/messages';
  }
  if (/\/chat\/completions$/.test(base)) return base;
  return base + '/chat/completions';
}

async function httpGet(url, headers = {}) {
  const headerText = Object.entries(headers).map(([k, v]) => `${k}: ${v}`).join('\n');
  if (window.Android && typeof window.Android.httpGet === 'function') {
    const id = 'g' + (++httpSeq) + '_' + Math.random().toString(36).slice(2, 7);
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        pendingHttp.delete(id);
        reject(new Error('请求超时（30 秒）'));
      }, 30000);
      pendingHttp.set(id, { resolve, reject, timer });
      try {
        window.Android.httpGet(id, url, headerText);
      } catch (e) {
        clearTimeout(timer);
        pendingHttp.delete(id);
        reject(e);
      }
    });
  }
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), 30000);
  try {
    const res = await fetch(url, { headers, signal: ctrl.signal });
    return { status: res.status, text: await res.text() };
  } catch (e) {
    throw new Error('浏览器直连失败（可能是 CORS）。请使用 APK 版本。');
  } finally { clearTimeout(timer); }
}

function extractReasoning(data, protocol) {
  if (!data || typeof data !== 'object') return '';
  const out = [];
  const push = (v) => {
    if (!v) return;
    const s = typeof v === 'string' ? v : (v.text || v.thinking || v.summary || v.content || '');
    if (s) out.push(String(s));
  };
  if (protocol === 'anthropic') {
    for (const b of (data.content || [])) {
      if (b.type === 'thinking') push(b.thinking || b.text);
      else if (b.type === 'redacted_thinking') out.push('[redacted thinking]');
    }
  }
  const msg = data.choices?.[0]?.message || {};
  push(msg.reasoning_content); push(msg.reasoning); push(msg.analysis);
  if (Array.isArray(msg.reasoning_details)) msg.reasoning_details.forEach(push);
  if (Array.isArray(msg.content)) {
    for (const c of msg.content) {
      if (c && (c.type === 'thinking' || c.type === 'reasoning' || c.type === 'summary')) push(c);
    }
  }
  for (const cand of (data.candidates || [])) {
    for (const part of (cand.content?.parts || [])) {
      if (part && (part.thought || part.type === 'thinking')) push(part);
    }
  }
  if (Array.isArray(data.output)) {
    for (const item of data.output) {
      if (item && (item.type === 'reasoning' || item.type === 'thinking')) {
        if (Array.isArray(item.summary)) item.summary.forEach(push);
        push(item);
      }
    }
  }
  return cleanModelText(out.join('\n\n')).trim().slice(0, 20000);
}

function countTokens(text) {
  const s = String(text == null ? '' : text);
  if (!s) return 0;
  let n = 0;
  const cjk = /[\u3040-\u30ff\u3400-\u4dbf\u4e00-\u9fff\uac00-\ud7af]/;
  const parts = s.match(/[\u3040-\u30ff\u3400-\u4dbf\u4e00-\u9fff\uac00-\ud7af]|[A-Za-z0-9_]+|\s+|[^\s]/gu) || [];
  for (const t of parts) {
    if (cjk.test(t)) n += [...t].length;
    else if (/^[A-Za-z0-9_]+$/.test(t)) n += Math.ceil(t.length / 4);
    else if (/^\s+$/.test(t)) n += Math.ceil(t.length / 4);
    else n += Math.max(1, [...t].length);
  }
  return n;
}

function estimateRequestTokens(bodyObj) {
  let n = 0;
  const add = (content, role = '') => {
    const t = typeof content === 'string' ? content : JSON.stringify(content || '');
    n += 3 + countTokens(role) + countTokens(t);
  };
  if (bodyObj && bodyObj.system) add(bodyObj.system, 'system');
  const msgs = bodyObj && Array.isArray(bodyObj.messages) ? bodyObj.messages : [];
  for (const m of msgs) add(m && m.content, (m && m.role) || '');
  if (!msgs.length && !(bodyObj && bodyObj.system)) n += countTokens(JSON.stringify(bodyObj || {}));
  return n;
}

function apiUsageTokens(cfg, bodyObj, data, text) {
  const u = (data && data.usage) || {};
  const num = (v) => {
    if (v === null || v === undefined || v === '') return null;
    const x = Number(v);
    return Number.isFinite(x) ? Math.max(0, Math.floor(x)) : null;
  };
  const protocol = cfg && cfg.protocol;
  let input = num(u.prompt_tokens ?? u.input_tokens);
  let output = num(u.completion_tokens ?? u.output_tokens);
  let cached = num(u.prompt_tokens_details?.cached_tokens ?? u.input_tokens_details?.cached_tokens ?? u.prompt_cache_hit_tokens ?? u.cache_read_input_tokens) || 0;
  let cacheWrite = num(u.cache_creation_input_tokens ?? u.prompt_tokens_details?.cache_creation_tokens) || 0;
  if (protocol === 'anthropic') {
    const core = num(u.input_tokens);
    const cr = num(u.cache_read_input_tokens) || 0;
    const cw = num(u.cache_creation_input_tokens) || 0;
    if (core !== null) { input = core + cr + cw; cached = cr; cacheWrite = cw; }
  }
  let estimated = false;
  if (input === null) { input = estimateRequestTokens(bodyObj); estimated = true; }
  if (output === null) { output = countTokens(text); estimated = true; }
  return { input, output, cached, cacheWrite, total: input + output, estimated };
}

function formatTokenPriceValue(v) {
  const n = Number(v);
  return Number.isFinite(n) ? n : 0;
}

function deepSeekPeakNow(ts = Date.now()) {
  const d = new Date(ts + 8 * 60 * 60 * 1000);
  const day = d.getUTCDay();
  if (day === 0 || day === 6) return false;
  const h = d.getUTCHours();
  return (h >= 9 && h < 12) || (h >= 14 && h < 18);
}

function findTokenPrice(provider, model) {
  const m = String(model || '').trim().toLowerCase();
  const rows = Array.isArray(S.priceTable) ? S.priceTable : [];
  const matches = rows.filter((r) => r && typeof r.match === 'string' && r.match.trim());
  const wildcardRow = (r) => {
    const pat = r.match.trim().toLowerCase();
    if (pat.includes('*')) {
      try {
        const re = new RegExp('^' + pat.split('*').map((x) => x.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')).join('.*') + '$', 'i');
        return re.test(m);
      } catch (e) { return false; }
    }
    return m === pat || m.includes(pat);
  };
  const row = matches.find((r) => r.match.trim().toLowerCase() === m) || matches.find(wildcardRow);
  if (row) {
    const input = formatTokenPriceValue(row.input);
    const output = formatTokenPriceValue(row.output);
    const cacheRead = row.cacheRead === '' || row.cacheRead === null || row.cacheRead === undefined ? input : formatTokenPriceValue(row.cacheRead);
    return { input, output, cacheRead, cacheWrite: input, currency: String(row.currency || 'CNY').trim().toUpperCase() || 'CNY', source: 'custom', model: row.match };
  }
  const table = OFFICIAL_PRICES[provider] || null;
  if (!table) return null;
  let entry = table[model] || table[String(model || '').toLowerCase()] || null;
  let source = 'official';
  if (!entry) {
    const keys = Object.keys(table);
    if (!keys.length) return null;
    entry = table[keys[0]];
    source = 'official-default';
  }
  const currency = S.priceCurrency === 'USD' ? 'USD' : 'CNY';
  let part = entry[currency] || entry[currency.toLowerCase()] || entry.cny || entry.usd;
  let period = '';
  if (part && (part.peak || part.offPeak)) {
    const peak = deepSeekPeakNow();
    part = peak ? part.peak : part.offPeak;
    period = peak ? 'peak' : 'offPeak';
    source = 'official-' + period;
  }
  if (!part) return null;
  const input = formatTokenPriceValue(part.input);
  const output = formatTokenPriceValue(part.output);
  return {
    input, output,
    cacheRead: part.cacheRead === undefined || part.cacheRead === null ? input : formatTokenPriceValue(part.cacheRead),
    cacheWrite: part.cacheWrite === undefined ? input : formatTokenPriceValue(part.cacheWrite),
    currency,
    source,
    period,
    model,
  };
}

function computeTokenCost(tokens, price) {
  if (!tokens || !price) return null;
  const unit = 1000000;
  const cached = Math.min(Math.max(0, tokens.cached || 0), Math.max(0, tokens.input || 0));
  const cacheWrite = Math.min(Math.max(0, tokens.cacheWrite || 0), Math.max(0, (tokens.input || 0) - cached));
  const normalInput = Math.max(0, (tokens.input || 0) - cached - cacheWrite);
  const inputCost = normalInput * price.input / unit;
  const cacheCost = cached * price.cacheRead / unit;
  const cacheWriteCost = cacheWrite * price.cacheWrite / unit;
  const outputCost = (tokens.output || 0) * price.output / unit;
  return {
    currency: price.currency,
    input: inputCost,
    cacheRead: cacheCost,
    cacheWrite: cacheWriteCost,
    output: outputCost,
    total: inputCost + cacheCost + cacheWriteCost + outputCost,
  };
}

function tokenInfoForCall(cfg, bodyObj, data, text) {
  const tokens = apiUsageTokens(cfg, bodyObj, data, text);
  const price = findTokenPrice(cfg.provider, cfg.model);
  return { tokens, price, cost: price ? computeTokenCost(tokens, price) : null };
}

function moneyText(currency, value) {
  const c = String(currency || 'CNY').trim().toUpperCase();
  const v = Number(value) || 0;
  const sym = c === 'CNY' ? '¥' : c === 'USD' ? '$' : '';
  return (sym || '') + v.toFixed(6) + (sym ? ' ' + c : ' ' + (c || 'CNY'));
}

function accountTokenUsage(info) {
  if (!info || !info.tokens) return;
  if (!S.tokenUsage || typeof S.tokenUsage !== 'object') S.tokenUsage = { calls: 0, input: 0, output: 0, cached: 0, cacheWrite: 0, estimated: 0, cost: {} };
  const u = S.tokenUsage;
  u.calls = (u.calls || 0) + 1;
  u.input = (u.input || 0) + (info.tokens.input || 0);
  u.output = (u.output || 0) + (info.tokens.output || 0);
  u.cached = (u.cached || 0) + (info.tokens.cached || 0);
  u.cacheWrite = (u.cacheWrite || 0) + (info.tokens.cacheWrite || 0);
  if (info.tokens.estimated) u.estimated = (u.estimated || 0) + 1;
  if (info.cost) {
    if (!u.cost || typeof u.cost !== 'object') u.cost = {};
    u.cost[info.cost.currency] = (u.cost[info.cost.currency] || 0) + info.cost.total;
  }
  saveSettings();
  updateTokenUsageUI();
  updateGameCostHUD();
}

function accountPlayerCost(player, info) {
  if (!G || !G.playerCosts || !info) return;
  const n = Number(player);
  if (!Number.isInteger(n) || n < 0 || n >= G.playerCosts.length) return;
  if (!G.playerCosts[n]) G.playerCosts[n] = { calls: 0, cost: {} };
  G.playerCosts[n].calls = (G.playerCosts[n].calls || 0) + 1;
  if (info.cost) {
    if (!G.playerCosts[n].cost) G.playerCosts[n].cost = {};
    const cur = String(info.cost.currency || 'CNY').toUpperCase();
    G.playerCosts[n].cost[cur] = (G.playerCosts[n].cost[cur] || 0) + (Number(info.cost.total) || 0);
  }
  updateGameCostHUD();
}

function costDisplayInfo(costs, preferred = 'CNY') {
  const active = Object.keys(costs).find((k) => costs[k] > 0);
  const cur = (costs[preferred] > 0 || !active) ? preferred : active;
  const v = Number(costs[cur] || 0);
  const norm = String(cur).toUpperCase();
  const digits = norm === 'CNY' ? 3 : 4;
  const minPrecision = norm === 'CNY' ? 0.001 : 0.0001;
  const tiny = v > 0 && v < minPrecision;
  const cny = norm === 'CNY' ? v : norm === 'USD' ? v * 7 : null;
  let cls = '';
  if (tiny) cls = 'cold';
  else if (cny !== null && v > 0) {
    if (cny > 0.1) cls = 'danger';
    else if (cny > 0.06) cls = 'warn';
  }
  const symbol = norm === 'CNY' ? '￥' : norm === 'USD' ? '$' : cur;
  return {
    currency: cur,
    value: v,
    cls,
    text: `本局${symbol}${tiny ? '<' : ''}${tiny ? minPrecision.toFixed(digits) : v.toFixed(digits)}`,
    title: Object.entries(costs).filter(([, x]) => x > 0).map(([c, x]) => moneyText(c, x)).join(' · '),
  };
}

function updateGameCostHUD() {
  const els = document.querySelectorAll('.pcost');
  if (!els.length) return;
  for (const el of els) {
    const i = Number(el.dataset.player);
    if (!G || REPLAY_ACTIVE || !G.playerCosts || !G.playerCosts[i] || !G.playerCosts[i].calls || !isAI(i)) {
      el.textContent = '';
      el.className = 'pcost';
      el.title = '';
      continue;
    }
    const info = costDisplayInfo(G.playerCosts[i].cost || {}, S.priceCurrency === 'USD' ? 'USD' : 'CNY');
    el.textContent = info.text;
    el.className = 'pcost' + (info.cls ? ' ' + info.cls : '');
    el.title = info.title;
  }
}

function updateReplayCosts(seg) {
  const el = document.getElementById('replayCosts');
  if (!el || !REPLAY_STATE) return;
  const replay = REPLAY_STATE.replay;
  const players = (replay && Array.isArray(replay.players)) ? replay.players : [];
  const preferred = (replay && replay.priceCurrency === 'USD') ? 'USD' : (replay && replay.priceCurrency === 'CNY') ? 'CNY' : (S.priceCurrency === 'USD' ? 'USD' : 'CNY');
  const current = seg
    ? Number(seg.shot && seg.shot.player != null ? seg.shot.player : 0)
    : (replay && replay.shots && replay.shots[0] && replay.shots[0].player != null ? Number(replay.shots[0].player) : 0);
  el.innerHTML = [0, 1].map((p) => {
    const calls = seg ? replaySegmentCalls(replay, seg, p) : [];
    const info = calls.length ? costDisplayInfo(replayCumulativeCost(replay, seg, p), preferred) : null;
    const seat = p === 0 ? 'A座' : 'B座';
    const arrow = p === current ? '>' : ' ';
    return `<div class="replay-cost-line${info && info.cls ? ' ' + info.cls : ''}"><span class="rc-arrow">${arrow}</span><span class="rc-seat">${seat}</span>${info ? `<span class="rc-cost">${esc(info.text)}</span>` : ''}</div>`;
  }).join('');
}

function updateTokenUsageUI() {
  const el = document.getElementById('tokenUsageSummary');
  if (!el) return;
  const u = S.tokenUsage || {};
  if (!u.calls) { el.textContent = '暂无'; return; }
  const costs = Object.entries(u.cost || {}).filter(([, v]) => Number(v) > 0).map(([k, v]) => moneyText(k, v));
  el.textContent = `调用 ${u.calls} 次 · 输入 ${u.input || 0} / 输出 ${u.output || 0} tokens` + (u.estimated ? ` · 估算 ${u.estimated} 次` : '') + (costs.length ? ' · ' + costs.join(' · ') : ' · 暂无匹配价目');
}

function priceRowHtml(row = {}) {
  const val = (v) => v === null || v === undefined ? '' : esc(String(v));
  return `<div class="price-row">
    <input class="p-match" placeholder="模型名/片段" value="${val(row.match)}">
    <input class="p-currency" placeholder="CNY" value="${val(row.currency || 'CNY')}">
    <input class="p-input" type="number" min="0" step="0.000001" placeholder="输入/百万" value="${val(row.input)}">
    <input class="p-output" type="number" min="0" step="0.000001" placeholder="输出/百万" value="${val(row.output)}">
    <input class="p-cache" type="number" min="0" step="0.000001" placeholder="缓存/百万" value="${val(row.cacheRead)}">
    <button type="button" class="removePriceRow">删</button>
  </div>`;
}

function readPriceRows() {
  const out = [];
  document.querySelectorAll('#priceRows .price-row').forEach((r) => {
    const get = (sel) => { const el = r.querySelector(sel); return el ? el.value.trim() : ''; };
    const match = get('.p-match');
    if (!match) return;
    const input = Number(get('.p-input'));
    const output = Number(get('.p-output'));
    if (!Number.isFinite(input) || !Number.isFinite(output)) return;
    const cacheRaw = get('.p-cache');
    out.push({
      match,
      currency: (get('.p-currency') || 'CNY').toUpperCase(),
      input,
      output,
      cacheRead: cacheRaw === '' ? undefined : Number(cacheRaw),
    });
  });
  return out;
}

function renderPriceRows() {
  const host = document.getElementById('priceRows');
  if (!host) return;
  host.innerHTML = (Array.isArray(S.priceTable) ? S.priceTable : []).map(priceRowHtml).join('');
}

function recordApiCall(meta, cfg, bodyObj, attempt, started, res, data, text, error) {
  let tokenInfo = null;
  if (!error) {
    tokenInfo = tokenInfoForCall(cfg, bodyObj, data, text);
    accountTokenUsage(tokenInfo);
    if (meta && tokenInfo) accountPlayerCost(Number(meta.player), tokenInfo);
  }
  if (!meta || !RECORDER || RECORDER.finalized) return;
  if (!Array.isArray(RECORDER.apiCalls)) RECORDER.apiCalls = [];
  let responseText = '';
  try { responseText = String(res && res.text || '').slice(0, 80000); } catch (e) {}
  let request = null;
  try { request = JSON.parse(JSON.stringify(bodyObj)); } catch (e) { request = { error: 'body not serializable' }; }
  const reasoning = data ? extractReasoning(data, cfg.protocol) : '';
  const call = {
    id: 'api' + (RECORDER.apiCalls.length + 1) + '-' + Date.now().toString(36),
    at: new Date().toISOString(),
    player: meta.player,
    seat: meta.seat,
    shotIndex: meta.shotIndex,
    round: meta.round,
    call: meta.call,
    attempt,
    provider: cfg.provider,
    profile: meta.profileName || null,
    model: cfg.model,
    protocol: cfg.protocol,
    thinkLevel: meta.thinkLevel || null,
    sandbox: !!meta.sandbox,
    sandboxOrdinal: meta.sandboxOrdinal === null || meta.sandboxOrdinal === undefined ? null : meta.sandboxOrdinal,
    durationMs: Date.now() - started,
    status: res ? res.status : -1,
    request,
    responseText,
    reasoning: cleanModelText(reasoning),
    output: cleanModelText(text).slice(0, 8000),
    usage: data && data.usage ? data.usage : null,
    tokens: tokenInfo ? tokenInfo.tokens : null,
    price: tokenInfo ? tokenInfo.price : null,
    cost: tokenInfo ? tokenInfo.cost : null,
    error: error ? String(error).slice(0, 2000) : '',
  };
  RECORDER.apiCalls.push(call);
}

async function callLLM(messages, maxTokens = 500, profile = null, thinkLevel = null, traceMeta = null) {
  const cfg = apiConfig(profile);
  if (!cfg.key) throw new Error('请先在设置中填写 API Key');
  if (!cfg.model) throw new Error('请填写模型名称');
  const url = endpointFor(cfg);
  let headers, bodyObj, body;
  if (cfg.protocol === 'anthropic') {
    headers = {
      'Content-Type': 'application/json',
      'x-api-key': cfg.key,
      'anthropic-version': '2023-06-01',
    };
    bodyObj = {
      model: cfg.model,
      max_tokens: maxTokens,
      temperature: 0.2,
      system: messages[0].content,
      messages: messages.slice(1),
    };
    if (thinkLevel) {
      if (thinkLevel === 'none') {
        bodyObj.thinking = { type: 'disabled' };
      } else {
        bodyObj.thinking = { type: 'adaptive' };
        bodyObj.output_config = { effort: thinkLevel };
        bodyObj.max_tokens = Math.max(maxTokens, 4096);
        delete bodyObj.temperature;
      }
    }
    body = JSON.stringify(bodyObj);
  } else {
    headers = {
      'Content-Type': 'application/json',
      'Authorization': 'Bearer ' + cfg.key,
    };
    const b = {
      model: cfg.model,
      messages,
      stream: false,
    };
    const m = cfg.model.toLowerCase();
    if (/^(o1|o3|o4|gpt-5)/.test(m)) {
      b.max_completion_tokens = maxTokens;
    } else {
      b.max_tokens = maxTokens;
      // DeepSeek reasoner / R1 reject temperature on some endpoints.
      if (!/reasoner|deepseek-r1|qwq/.test(m)) b.temperature = 0.2;
    }
    if (cfg.provider === 'deepseek' && thinkLevel === 'none') {
      b.thinking = { type: 'disabled' };
    } else {
      const effort = reasoningEffortFor(cfg, thinkLevel);
      if (effort) b.reasoning_effort = effort;
    }
    bodyObj = b;
    body = JSON.stringify(b);
  }
  let attempt = 1;
  let started = Date.now();
  let res;
  try {
    res = await httpPost(url, headers, body);
  } catch (e) {
    const msg = e && e.message ? e.message : String(e);
    recordApiCall(traceMeta, cfg, bodyObj, attempt, started, null, null, '', msg);
    throw apiFailureError(msg, 'connection');
  }
  if ((res.status === 400 || res.status === 422) && (bodyObj.reasoning_effort || bodyObj.thinking || bodyObj.output_config)) {
    // Some OpenAI-compatible endpoints reject reasoning fields; keep the shot usable.
    recordApiCall(traceMeta, cfg, bodyObj, attempt, started, res, null, '', 'HTTP ' + res.status + '：思考参数被拒绝，已重试');
    delete bodyObj.reasoning_effort;
    delete bodyObj.thinking;
    delete bodyObj.output_config;
    if (cfg.protocol === 'anthropic') {
      bodyObj.max_tokens = maxTokens;
      bodyObj.temperature = 0.2;
    }
    body = JSON.stringify(bodyObj);
    attempt = 2;
    started = Date.now();
    try {
      res = await httpPost(url, headers, body);
    } catch (e) {
      const msg = e && e.message ? e.message : String(e);
      recordApiCall(traceMeta, cfg, bodyObj, attempt, started, null, null, '', msg);
      throw apiFailureError(msg, 'connection');
    }
  }
  if (res.status < 200 || res.status >= 300) {
    let msg = res.text || '';
    try {
      const j = JSON.parse(res.text);
      msg = j.error?.message || j.message || msg;
    } catch (e) { /* ignore */ }
    const err = `HTTP ${res.status}：${String(msg).slice(0, 160)}`;
    recordApiCall(traceMeta, cfg, bodyObj, attempt, started, res, null, '', err);
    throw apiFailureError(err, 'response');
  }
  let data;
  try { data = JSON.parse(res.text.replace(/^\uFEFF/, '')); }
  catch (e) {
    recordApiCall(traceMeta, cfg, bodyObj, attempt, started, res, null, '', '模型返回的不是 JSON');
    throw apiFailureError('模型返回的不是 JSON', 'response');
  }
  let text = '';
  if (cfg.protocol === 'anthropic') {
    text = (data.content || []).map((c) => c.text || '').join('');
  } else {
    const msg = data.choices?.[0]?.message || {};
    if (typeof msg.content === 'string') text = msg.content;
    else if (Array.isArray(msg.content)) text = msg.content.map((c) => c.text || '').join('');
    if (!text && msg.reasoning_content) text = msg.reasoning_content;
    if (!text && data.choices?.[0]?.text) text = data.choices[0].text;
  }
  if (!text) {
    recordApiCall(traceMeta, cfg, bodyObj, attempt, started, res, data, '', '模型没有返回内容');
    throw apiFailureError('模型没有返回内容', 'response');
  }
  recordApiCall(traceMeta, cfg, bodyObj, attempt, started, res, data, text, '');
  return text;
}

function cleanModelText(text) {
  return String(text == null ? '' : text)
    .replace(/[\u0000-\u0008\u000B\u000C\u000E-\u001F\u007F\u200B-\u200D\uFEFF]/g, '');
}

function escapeJsonControls(text) {
  let out = '';
  let inStr = false, esc = false;
  for (const ch of String(text)) {
    const code = ch.charCodeAt(0);
    if (esc) { out += ch; esc = false; continue; }
    if (ch === '\\') { out += ch; esc = true; continue; }
    if (ch === '"') { inStr = !inStr; out += ch; continue; }
    if (inStr && ch === '\n') { out += '\\n'; continue; }
    if (inStr && ch === '\r') { out += '\\r'; continue; }
    if (inStr && ch === '\t') { out += '\\t'; continue; }
    if (inStr && code < 0x20) { out += '\\u' + code.toString(16).padStart(4, '0'); continue; }
    out += ch;
  }
  return out;
}

function parseModelChoice(text) {
  let t = cleanModelText(text).replace(/```[a-zA-Z]*/g, '').replace(/```/g, '').trim();
  const normalize = (obj) => {
    const id = obj.id || obj.shotId || obj.candidate || obj.choice;
    let angle = Number(obj.angle ?? obj.angleDeg ?? obj.angle_deg);
    if (!Number.isFinite(angle) && Number.isFinite(Number(obj.angleRad ?? obj.angle_rad))) {
      angle = Number(obj.angleRad ?? obj.angle_rad) * 180 / Math.PI;
    }
    let power = Number(obj.power ?? obj.strength);
    if (!Number.isFinite(power) && Number.isFinite(Number(obj.powerPct ?? obj.strengthPct))) {
      power = Number(obj.powerPct ?? obj.strengthPct) / 100;
    }
    const reason = String(obj.reason || obj.why || obj.note || '').slice(0, 120);
    const tool = String(obj.tool || obj.action || '').trim().toLowerCase();
    if (tool) {
      const rawA = String(obj.algo || obj.algorithm || '').trim();
      let accept = obj.accept ?? obj.apply;
      if (typeof accept === 'string') accept = accept.toLowerCase() === 'true' || accept === '1';
      accept = accept === true || accept === 1;
      let requestSandbox = true;
      if (obj.sandbox !== undefined || obj.try !== undefined || obj.simulate !== undefined) {
        const v = obj.sandbox ?? obj.try ?? obj.simulate;
        requestSandbox = v === true || v === 1 || String(v).toLowerCase() === 'true' || String(v) === '1';
      }
      return { tool, algo: rawA, accept, requestSandbox, reason };
    }
    const hasAngle = Number.isFinite(angle);
    if (!id && !hasAngle) throw new Error('模型返回的内容里没有 angle/id');
    const tryRaw = obj.try ?? obj.sandbox ?? obj.simulate;
    const trySandbox = tryRaw === true || tryRaw === 1 || String(tryRaw).toLowerCase() === 'true' || String(tryRaw) === '1';
    const advRaw = obj.advanced ?? obj.advancedSandbox ?? obj.fullTurn;
    const advanced = advRaw === true || advRaw === 1 || String(advRaw).toLowerCase() === 'true' || String(advRaw) === '1';
    const fromRaw = Number(obj.fromStep ?? obj.from ?? obj.resumeStep ?? obj.resume);
    const fromStep = Number.isFinite(fromRaw) && fromRaw > 0 ? Math.floor(fromRaw) : null;
    return { id: id ? String(id).trim() : null, angle: hasAngle ? angle : null, power: Number.isFinite(power) ? power : null, trySandbox, advanced, fromStep, reason };
  };

  const tryObject = (str) => {
    const cleaned = cleanModelText(str);
    try { return JSON.parse(cleaned); } catch (e) { /* retry repair */ }
    try { return JSON.parse(cleaned.replace(/,\s*([}\]])/g, '$1')); } catch (e) { /* retry control chars */ }
    try { return JSON.parse(escapeJsonControls(cleaned.replace(/,\s*([}\]])/g, '$1'))); } catch (e) { return null; }
  };

  const start = t.indexOf('{');
  const end = t.lastIndexOf('}');
  if (start >= 0 && end > start) {
    const obj = tryObject(t.slice(start, end + 1));
    if (obj) return normalize(obj);
  }

  // Some models answer "angle: 30, power: 0.6" without braces.
  const angleM = t.match(/angle(?:Deg|_deg)?\s*[:=]\s*(-?\d+(?:\.\d+)?)/i);
  const powerM = t.match(/(?:power|strength)(?:Pct)?\s*[:=]\s*(-?\d+(?:\.\d+)?)/i);
  const idM = t.match(/(?:id|shotId|candidate|choice)\s*[:=]\s*["']?([A-Za-z0-9_-]+)/i);
  const tryM = t.match(/try\s*[:=]\s*(true|false|1|0)/i);
  if (angleM || idM) {
    return normalize({
      angle: angleM ? Number(angleM[1]) : undefined,
      power: powerM ? Number(powerM[1]) : undefined,
      id: idM ? idM[1] : undefined,
      try: tryM ? tryM[1] : undefined,
      reason: '',
    });
  }
  throw new Error(`模型没有返回 JSON（开头：${t.slice(0, 36).replace(/\s+/g, ' ')}）`);
}

const SYSTEM_PROMPT = `你是职业台球选手，正在手机台球游戏中替 AI 方选杆。
本地引擎已经枚举了合法候选，你可以从候选里选一杆，也可以直接给出自己的角度和力度。
考虑：进球概率、切球角度、距离、走位、白球落袋风险、下一杆是否好打。
只输出一个 JSON 对象，不要 Markdown，不要解释，不要输出思考过程。整个回复第一个字符必须是 {，最后一个字符必须是 }。两种格式任选：
{"id":"A1","power":0.55,"reason":"不超过20字"}
{"angle":32.5,"power":0.62,"try":true,"reason":"不超过20字"}
angle 是击球角度（单位：度），0=向右，90=向下，-90=向上，范围 -180~180。
try 是布尔值：try=false 直接执行；try=true 请求引擎在沙箱里推演这一杆，消耗一次沙箱次数。
沙箱次数用完后，引擎会返回 limitReached 提示；此时必须给最终杆 try=false。
power 是力度，范围 0.18~1；也可以返回 powerPct（18~100）。
如果返回 angle，必须保证第一颗碰到的是规则允许的目标球；引擎会校验。
你会收到本杆全部沙箱推演历史（sandboxHistory），每条包含第一碰、进球、白球落袋、犯规、下一回合、分数和球位；必须综合全部历史修正下一杆，而不是只看最近一次。
如果候选里有开球或解球，按它的建议力度执行。
自由球（freeBall=true）时，候选里的 cueX/cueY 是该杆对应的白球位置；返回候选 id 时引擎会把白球放到该位置。优先返回 id，不要返回坐标，也不要要求再次移动白球；如果直接给 angle，则按当前 cue 位置执行。

你可以调用引擎的 C++ 工具；工具只执行指定算法，不会自动降级到其他算法。
- 自由球摆位：返回 {"tool":"freeball","algo":"1017(DeepSeek原版)|1214(DeepSeek中档)|gpt61|minimax31","reason":"..."}。系统会执行指定算法并返回 cue 坐标；随后必须返回 {"tool":"freeball_apply","accept":true|false}，accept=true 应用该坐标，系统会给回更新后的球场数据，再继续出杆。
- C++ 出杆沙箱：返回 {"tool":"cpp_shot","algo":"gpt63","sandbox":true|false,"reason":"..."}。sandbox=true 且沙箱/每局 C++ 额度可用时，系统直接推演一杆并扣一次普通沙箱，把参数和结果返回；额度不足、sandbox=false 或 C++ 返回不合法时只返回 C++ 的参数/错误，不扣次数。
工具调用时一次只发一个 tool；工具返回会在 sandboxHistory/tool 里。`;

function isLanGame() {
  return !!(G && (G.opponent === 'lan' || G.net));
}

const AI_SANDBOX_BY_DIFFICULTY = { easy: 0, normal: 1, middle: 3, master: 5, extreme: 8, break: 12, ultimate: 20 };
const AI_ADVANCED_BY_DIFFICULTY = { extreme: 1, break: 2, ultimate: 5 };
const CPP_SANDBOX_BY_DIFFICULTY = { extreme: 1, break: 2, ultimate: 5 };
function aiThinkRounds() {
  if (!G) return 0;
  if (G.aiThinkLimit !== null && Number.isFinite(G.aiThinkLimit)) {
    return clamp(Math.floor(G.aiThinkLimit), 0, 20);
  }
  if (isLanGame()) {
    return LAN.sandboxEnabled === false ? 0 : clamp(LAN.sandboxPerTurn, 0, 20);
  }
  if (S.sandboxEnabled === false) return 0;
  return AI_SANDBOX_BY_DIFFICULTY[seatDifficulty()] ?? 5;
}
function aiAdvancedLimit() {
  if (!G) return 0;
  if (G.aiAdvancedLimit !== null && Number.isFinite(G.aiAdvancedLimit)) return clamp(Math.floor(G.aiAdvancedLimit), 0, 20);
  if (isLanGame()) return 0;
  return AI_ADVANCED_BY_DIFFICULTY[seatDifficulty()] || 0;
}
function cppSandboxLimit() {
  if (!G || isLanGame()) return 0;
  return CPP_SANDBOX_BY_DIFFICULTY[seatDifficulty()] || 0;
}
function cppSandboxUsedFor(player = G.current) {
  return G && Array.isArray(G.cppSandboxUsed) ? (G.cppSandboxUsed[player] || 0) : 0;
}
function setCppSandboxUsedFor(n, player = G.current) {
  if (!G) return;
  if (!Array.isArray(G.cppSandboxUsed)) G.cppSandboxUsed = [0, 0];
  G.cppSandboxUsed[player] = n;
}
function aiAdvancedUsedFor(player = G.current) {
  return G && Array.isArray(G.aiAdvancedUsed) ? (G.aiAdvancedUsed[player] || 0) : 0;
}
function setAiAdvancedUsedFor(n, player = G.current) {
  if (!G) return;
  if (!Array.isArray(G.aiAdvancedUsed)) G.aiAdvancedUsed = [0, 0];
  G.aiAdvancedUsed[player] = n;
}

function aiSandboxPerShot() {
  if (!G) return 0;
  if (G.aiShotThinkLimit !== null && Number.isFinite(G.aiShotThinkLimit)) {
    return clamp(Math.floor(G.aiShotThinkLimit), 0, 10);
  }
  if (isLanGame()) {
    if (LAN.sandboxEnabled === false) return 0;
    return clamp(LAN.sandboxPerShot, 1, Math.max(1, LAN.sandboxPerTurn));
  }
  return 3;
}

function reasoningEffortFor(cfg, level) {
  if (!level) return null;
  const provider = cfg.provider || 'custom';
  if (provider === 'deepseek') return ['none', 'low', 'high', 'max'].includes(level) ? level : null;
  if (provider === 'openai') return level;
  if (provider === 'gemini') return level === 'none' ? 'minimal' : level === 'max' ? 'high' : level;
  return level === 'max' ? 'high' : level;
}

function decisionNumber(v) {
  if (typeof v === 'number') return Number.isFinite(v) ? v : null;
  if (typeof v !== 'string') return null;
  const m = v.trim().match(/^[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?/);
  if (!m) return null;
  const n = Number(m[0]);
  return Number.isFinite(n) ? n : null;
}

function normalizeDecision(res) {
  if (!res || typeof res !== 'object') return res;
  const out = { ...res };
  const a = decisionNumber(out.angle ?? out.angleDeg ?? out.a);
  if (a !== null) out.angle = a;
  const p = decisionNumber(out.power ?? out.p ?? out.powerPct);
  if (p !== null) out.power = p;
  if (out.id !== undefined && out.id !== null && typeof out.id !== 'string') out.id = String(out.id);
  if (typeof out.try === 'string') out.try = out.try === 'true' || out.try === '1';
  return out;
}

function resolveModelProposal(input, cands) {
  const res = normalizeDecision(input);
  if (!G || !res) return null;
  if (res.angle !== null && Number.isFinite(res.angle)) {
    const c = modelAngleCandidate(res);
    if (c) return c;
  }
  if (res.id) {
    const cand = cands.find((x) => x.id === res.id);
    if (!cand) return null;
    const shot = { ...cand };
    let power = Number.isFinite(res.power) ? res.power : shot.power;
    if (power > 1) power /= 100;
    shot.power = clamp(power, 0.18, 1);
    return shot;
  }
  return null;
}

function shortBallType(type) {
  return ({ solid: 'S', stripe: 'T', eight: 'E', cue: 'Q', red: 'R', color: 'C' })[type] || '?';
}

function compactFeedback(entry) {
  if (!entry) return null;
  if (entry.tool) {
    const out = { tool: entry.tool };
    for (const k of ['algo', 'label', 'accept', 'applied', 'cue', 'candidateId', 'error', 'raw', 'shot', 'sandboxUsed', 'cppSandboxUsed', 'cppSandboxLimit', 'message']) {
      if (entry[k] !== undefined) out[k] = entry[k];
    }
    if (entry.sandbox) out.sandbox = entry.sandbox;
    if (entry.result) out.result = entry.result;
    if (entry.simulation) out.simulation = entry.simulation;
    return out;
  }
  if (entry.limitReached) return { limitReached: true, message: entry.message, sandbox: entry.sandbox || null };
  if (entry.error) return { error: entry.error, mustJson: !!entry.mustJson, sandbox: entry.sandbox || null };
  if (entry.advanced) {
    return {
      advanced: true,
      fromStep: entry.fromStep || null,
      steps: entry.steps || [],
      advice: entry.advice || '',
      sandbox: entry.sandbox || null,
    };
  }
  const sim = entry.simulation;
  if (!sim) return null;
  return {
    shot: sim.shot ? [sim.shot.angleDeg, sim.shot.power] : undefined,
    first: sim.first ? [sim.first.num, shortBallType(sim.first.type)] : null,
    potted: (sim.potted || []).map((b) => b.num),
    cuePotted: !!sim.cuePotted,
    foul: !!sim.foul,
    foulReason: sim.foulReason || '',
    targetPotted: !!sim.targetPotted,
    otherLegalPotted: sim.otherLegalPotted || [],
    advice: sim.advice || '',
    winner: sim.winner,
    next: sim.nextPlayer,
    inHand: !!sim.ballInHand,
    scores: sim.scores,
    balls: (sim.balls || []).filter((b) => b.active && b.id !== 0).map((b) => [b.id, b.num, b.x, b.y]),
    log: (sim.log || []).slice(-3),
    sandbox: entry.sandbox || null,
  };
}

function cppStateForModel(cands, feedback = [], sandbox = null, apiFailureLog = []) {
  const state = stateForModel(cands, feedback, sandbox, apiFailureLog);
  // C++ 引擎的斯诺克目标需要 red / color / last-color / 数字；LLM 仍看中文标签。
  if (G && G.snooker && (G.mode === 'snooker' || G.mode === 'snooker6')) {
    state.target = String(G.snooker.ballOn);
  }
  return state;
}

function stateForModel(cands, feedback = [], sandbox = null, apiFailureLog = []) {
  const p = G.players[G.current];
  const last = feedback.length ? feedback[feedback.length - 1] : null;
  const active = G.balls.filter((b) => b.active);
  return {
    game: modeName(),
    ballFmt: '[id,num,type,x,y]',
    playerFmt: '[name,score,group,ai,level]',
    candFmt: '[id,target,pocket,cutDeg,powerPct,cueX,cueY]',
    you: p.name,
    target: ballOnLabel(),
    score: (G.mode === 'snooker' || G.mode === 'rotation') ? [G.players[0].score, G.players[1].score] : undefined,
    group: G.mode === '8ball' ? shortGroup(p.group) : undefined,
    redsLeft: G.mode === 'snooker' ? activeReds() : undefined,
    table: [TABLE.x, TABLE.y, TABLE.w, TABLE.h],
    cue: cueBall() ? [Math.round(cueBall().x), Math.round(cueBall().y)] : null,
    balls: active.map((b) => [b.id, b.num, shortBallType(b.type), Math.round(b.x), Math.round(b.y)]),
    potted: G.balls.filter((b) => !b.active && b.id !== 0).map((b) => b.num),
    players: G.players.map((pl, i) => [pl.name, pl.score, pl.group || '-', isAI(i) ? 1 : 0, G.aiLevel ? G.aiLevel[i] : G.difficulty]),
    pockets: POCKETS.map((pk) => [pk.name, pk.x, pk.y]),
    current: G.current,
    phase: G.phase,
    break: !!G.breakShot,
    open: !!G.openTable,
    inHand: !!G.ballInHand,
    freeBallPlaced: !!G.freeBallPlaced,
    apiConnFailures: apiConnCount(G.current),
    apiRespFailures: apiRespCount(G.current),
    apiFailureLog: Array.isArray(apiFailureLog) ? apiFailureLog.slice(-5) : [],
    freeBall: (G.freeBallPlaced || G.ballInHand) ? {
      active: true, cuePlaced: !!G.freeBallPlaced,
      cue: cueBall() ? [Math.round(cueBall().x), Math.round(cueBall().y)] : null,
      note: '自由球：候选的 cueX/cueY 是该杆对应的白球位置；返回候选 id 时引擎会把白球放到该位置。不要返回坐标，也不要要求再次摆球。',
      placements: [...new Set(cands.filter((c) => c.cue).map((c) => `${Math.round(c.cue.x)},${Math.round(c.cue.y)}`))].slice(0, 8),
    } : undefined,
    R: G.R,
    physics: { friction: PHYS.friction, cushion: PHYS.cushion, ballE: PHYS.ballE, capture: PHYS.capture, contain: PHYS.contain },
    dev: {
      thinkLimit: G.aiThinkLimit,
      sandboxMax: aiThinkRounds(),
      sandboxUsed: aiSandboxUsedFor(G.current),
      sandboxLeft: Math.max(0, aiThinkRounds() - aiSandboxUsedFor(G.current)),
      advancedUsed: aiAdvancedUsedFor(G.current),
      advancedLimit: aiAdvancedLimit(),
      cppSandboxUsed: cppSandboxUsedFor(G.current),
      cppSandboxLimit: cppSandboxLimit(),
      cppSandboxLeft: Math.max(0, cppSandboxLimit() - cppSandboxUsedFor(G.current)),
      advancedLeft: Math.max(0, aiAdvancedLimit() - aiAdvancedUsedFor(G.current)),
      shellAI: G.shellAI,
      levels: G.aiLevel,
      developerMode: devEnabled(),
      rootUnlocked: rootActive(),
    },
    snooker: G.snooker ? [G.snooker.ballOn, G.snooker.redsLeft, G.snooker.colorsPhase, G.snooker.breakScore] : undefined,
    legal: legalTargets().map((t) => t.num),
    cands: cands.slice(0, 6).map((c) => [
      c.id,
      c.target ? (c.target.num || c.target.type) : 'break',
      c.pocket ? c.pocket.name : '-',
      Math.round(c.cutDeg || 0),
      Math.round((c.power || 0.5) * 100),
      c.cue ? Math.round(c.cue.x) : null,
      c.cue ? Math.round(c.cue.y) : null,
    ]),
    candidates: cands.slice(0, 6).map((c) => [
      c.id,
      c.target ? (c.target.num || c.target.type) : 'break',
      c.pocket ? c.pocket.name : '-',
      Math.round(c.cutDeg || 0),
      Math.round((c.power || 0.5) * 100),
      c.cue ? Math.round(c.cue.x) : null,
      c.cue ? Math.round(c.cue.y) : null,
    ]),
    sandbox,
    sandboxHistory: feedback.map(compactFeedback).filter(Boolean),
    lastFeedback: compactFeedback(last),
  };
}

async function askModel(cands, simulations = [], round = 0, limit = 0, sandbox = null, profile = null, thinkLevel = null, sandboxOrdinal = null, apiFailureLog = []) {
  const state = stateForModel(cands, simulations, sandbox, apiFailureLog);
  let user = `当前局面：\n${JSON.stringify(state)}\n\n`;
  if (simulations.length) {
    user += `本杆已有 ${simulations.length} 次反馈，全部按时间顺序放在 sandboxHistory（沙箱结果、错误或 limitReached）；必须综合全部历史修正，不能只看最近一次。lastFeedback 只是最后一条的快捷引用。\n`;
  }
  const lastFb = simulations.length ? simulations[simulations.length - 1] : null;
  if (lastFb && lastFb.mustJson) user += '上一次回复不是合法 JSON。这次必须只输出一个 JSON 对象，第一个字符必须是 {，最后一个字符是 }，不要解释。\n';
  user += `这是第 ${round + 1} 次判断。本回合普通沙箱 ${sandbox ? sandbox.used : 0}/${limit}，本杆 ${sandbox ? sandbox.shotUsed : 0}/${sandbox ? sandbox.shotLimit : 0}，普通剩余 ${sandbox ? sandbox.remaining : limit} 次；高级沙箱 ${sandbox ? sandbox.advancedUsed : 0}/${sandbox ? sandbox.advancedLimit : 0}。\n`;
  user += '沙箱用法：try=true 请求普通单杆沙箱，每杆消耗 1 次普通额度；advanced=true 请求高级沙箱——模拟一整回合连续出杆直到犯规或换人，无论模拟多少杆（即使打完整个斯诺克），一次高级调用只消耗 1 次高级额度和 1 次普通额度；fromStep=N 可在本回合第二次及以后从之前的第 N 步继续。高级沙箱仅 AI 可用。\n';
  user += `工具：自由球可返回 {"tool":"freeball","algo":"1017(DeepSeek原版)|1214(DeepSeek中档)|gpt61|minimax31"}，C++ 出杆可返回 {"tool":"cpp_shot","algo":"gpt63","sandbox":true|false}。工具不自动降级。本局 C++ 沙箱额度 ${cppSandboxLimit()} 次，已用 ${cppSandboxUsedFor(G.current)} 次。
`;
  if (apiFailureLog && apiFailureLog.length) user += `本回合 API 连接失败 ${apiConnCount(G.current)}/3 次、返回失败 ${apiRespCount(G.current)}/15 次：${apiFailureLog.map((x) => (x.type === 'connection' ? '连接：' : '返回：') + x.error).join('；')}。这是重试，请根据失败原因修正，不要重复同样的错误。\n`;
  if (G.freeBallPlaced || G.ballInHand) user += '这是自由球：白球位置由候选 cueX/cueY 给出；请优先返回候选 id，不要返回坐标，也不要要求再次移动白球。\n';
  user += `请返回 {"angle":角度,"power":力度,"try":true|false} 或 {"id":"候选号","power":力度,"try":true|false}。try=false 直接执行，try=true 请求普通沙箱推演；高级沙箱加 "advanced":true，需要续跑时加 "fromStep":N。只输出 JSON。`;
  const traceMeta = {
    player: G ? G.current : null,
    seat: G ? seatDisplayName(G.current) : null,
    shotIndex: RECORDER && !RECORDER.finalized ? RECORDER.shots.length : null,
    round,
    call: round + 1,
    thinkLevel,
    sandboxOrdinal,
    profileName: profile ? (profile.name || profile.id) : (activeAiProfile() ? activeAiProfile().name : null),
    sandbox: !!sandbox,
  };
  const raw = await callLLM([
    { role: 'system', content: SYSTEM_PROMPT },
    { role: 'user', content: user },
  ], 1200, profile, thinkLevel, traceMeta);
  try { return parseModelChoice(raw); }
  catch (e) { e.rawText = raw; throw e; }
}

async function testApiConnection() {
  const status = $('#apiStatus');
  status.className = '';
  status.textContent = '连接中…';
  try {
    const text = await callLLM([
      { role: 'system', content: '你是 API 连通性测试助手。' },
      { role: 'user', content: '只回复 OK 两个字母。' },
    ], 120);
    status.className = 'ok';
    status.textContent = '连接成功 · ' + text.replace(/\s+/g, ' ').slice(0, 30);
  } catch (e) {
    status.className = 'bad';
    status.textContent = e.message.slice(0, 90);
  }
}

/* ============================================================
   渲染
   ============================================================ */
function roundRectPath(c, x, y, w, h, r) {
  const rr = Math.min(r, w / 2, h / 2);
  c.beginPath();
  c.moveTo(x + rr, y);
  c.arcTo(x + w, y, x + w, y + h, rr);
  c.arcTo(x + w, y + h, x, y + h, rr);
  c.arcTo(x, y + h, x, y, rr);
  c.arcTo(x, y, x + w, y, rr);
  c.closePath();
}

function mixHex(a, b, t) {
  const pa = a.replace('#', ''), pb = b.replace('#', '');
  const ar = parseInt(pa.slice(0, 2), 16), ag = parseInt(pa.slice(2, 4), 16), ab = parseInt(pa.slice(4, 6), 16);
  const br = parseInt(pb.slice(0, 2), 16), bg = parseInt(pb.slice(2, 4), 16), bb = parseInt(pb.slice(4, 6), 16);
  const to = (v) => Math.round(clamp(v, 0, 255)).toString(16).padStart(2, '0');
  return '#' + to(lerp(ar, br, t)) + to(lerp(ag, bg, t)) + to(lerp(ab, bb, t));
}

function resizeCanvas() {
  const rect = canvas.parentElement.getBoundingClientRect();
  const w = Math.max(1, rect.width), h = Math.max(1, rect.height);
  dpr = Math.min(window.devicePixelRatio || 1, 1.75);
  const pw = Math.round(w * dpr), ph = Math.round(h * dpr);
  if (canvas.width !== pw || canvas.height !== ph) {
    canvas.width = pw;
    canvas.height = ph;
    bgCache = null;
    vignetteCache = null;
  }
  const top = 42, bottom = 12;
  const availH = Math.max(40, h - top - bottom);
  const dockW = 54;
  const thinkPad = REPLAY_ACTIVE ? (REPLAY_THINK_RESERVE || 0) : 0;
  const availW = Math.max(120, w - dockW - 24 - thinkPad);
  const scale = Math.min(availW / WORLD.w, availH / WORLD.h);
  view = {
    scale: Math.max(0.2, scale),
    ox: thinkPad + (availW - WORLD.w * scale) / 2 + 6,
    oy: top + (availH - WORLD.h * scale) / 2,
    dpr, w, h,
  };
}

function drawBackground() {
  const { w, h } = view;
  const g = ctx.createRadialGradient(w * 0.4, h * 0.42, 10, w * 0.4, h * 0.42, Math.max(w, h) * 0.8);
  g.addColorStop(0, '#0d2018');
  g.addColorStop(0.55, '#07130e');
  g.addColorStop(1, '#030806');
  ctx.fillStyle = g;
  ctx.fillRect(0, 0, w, h);
  // subtle light cones
  ctx.save();
  ctx.globalCompositeOperation = 'lighter';
  const lg = ctx.createLinearGradient(0, 0, 0, h);
  lg.addColorStop(0, 'rgba(82,150,117,.08)');
  lg.addColorStop(0.5, 'rgba(82,150,117,0)');
  ctx.fillStyle = lg;
  ctx.beginPath();
  ctx.moveTo(w * 0.2, 0); ctx.lineTo(w * 0.72, 0); ctx.lineTo(w * 0.58, h); ctx.lineTo(w * 0.08, h);
  ctx.closePath(); ctx.fill();
  ctx.restore();
}

function feltTexture() {
  if (noisePattern) return noisePattern;
  const n = document.createElement('canvas');
  n.width = n.height = 96;
  const nc = n.getContext('2d');
  const img = nc.createImageData(96, 96);
  for (let i = 0; i < img.data.length; i += 4) {
    const v = Math.random() * 255;
    img.data[i] = v; img.data[i + 1] = v; img.data[i + 2] = v;
    img.data[i + 3] = 18;
  }
  nc.putImageData(img, 0, 0);
  noisePattern = ctx.createPattern(n, 'repeat');
  return noisePattern;
}

function drawTable() {
  const outer = { x: 16, y: 16, w: 968, h: 518 };
  ctx.save();
  // shadow
  ctx.shadowColor = 'rgba(0,0,0,.7)';
  ctx.shadowBlur = 26;
  ctx.shadowOffsetY = 12;
  roundRectPath(ctx, outer.x, outer.y, outer.w, outer.h, 28);
  ctx.fillStyle = '#160e09';
  ctx.fill();
  ctx.shadowColor = 'transparent';

  // wood rail
  const wg = ctx.createLinearGradient(outer.x, outer.y, outer.x + outer.w, outer.y + outer.h);
  wg.addColorStop(0, '#6b432b');
  wg.addColorStop(0.2, '#4a2c1b');
  wg.addColorStop(0.5, '#382013');
  wg.addColorStop(0.8, '#4f2f1d');
  wg.addColorStop(1, '#2a170d');
  roundRectPath(ctx, outer.x, outer.y, outer.w, outer.h, 28);
  ctx.fillStyle = wg;
  ctx.fill();

  // wood grain
  ctx.save();
  roundRectPath(ctx, outer.x, outer.y, outer.w, outer.h, 28);
  ctx.clip();
  ctx.globalAlpha = 0.09;
  ctx.strokeStyle = '#f2d8a8';
  for (let i = 0; i < 16; i++) {
    const y = outer.y + 8 + i * 32;
    ctx.lineWidth = 0.8 + (i % 3) * 0.4;
    ctx.beginPath();
    ctx.moveTo(outer.x + 4, y);
    ctx.bezierCurveTo(outer.x + 260, y + (i % 2 ? 7 : -5), outer.x + 650, y + (i % 3 ? -4 : 6), outer.x + outer.w - 4, y + 2);
    ctx.stroke();
  }
  ctx.restore();

  // gold inlay
  roundRectPath(ctx, outer.x + 7, outer.y + 7, outer.w - 14, outer.h - 14, 23);
  ctx.strokeStyle = 'rgba(227,193,115,.32)';
  ctx.lineWidth = 2;
  ctx.stroke();
  roundRectPath(ctx, outer.x + 13, outer.y + 13, outer.w - 26, outer.h - 26, 20);
  ctx.strokeStyle = 'rgba(0,0,0,.45)';
  ctx.lineWidth = 3;
  ctx.stroke();

  // felt base
  roundRectPath(ctx, 30, 30, 940, 490, 18);
  const fg = ctx.createRadialGradient(470, 250, 30, 500, 275, 560);
  fg.addColorStop(0, '#116b4f');
  fg.addColorStop(0.55, '#0c5a42');
  fg.addColorStop(1, '#063a2a');
  ctx.fillStyle = fg;
  ctx.fill();

  // texture
  ctx.save();
  roundRectPath(ctx, 30, 30, 940, 490, 18);
  ctx.clip();
  const pat = feltTexture();
  if (pat) { ctx.globalAlpha = 0.5; ctx.fillStyle = pat; ctx.fillRect(30, 30, 940, 490); }
  ctx.restore();

  // cushions
  const cush = '#0a4a36';
  const cushTop = '#0f5a41';
  ctx.save();
  ctx.fillStyle = cush;
  // top/bottom
  ctx.fillRect(34, 34, 932, 17);
  ctx.fillRect(34, 499, 932, 17);
  // left/right
  ctx.fillRect(34, 34, 17, 482);
  ctx.fillRect(949, 34, 17, 482);
  // bevel noses
  ctx.strokeStyle = 'rgba(77,196,151,.28)';
  ctx.lineWidth = 2;
  ctx.beginPath(); ctx.moveTo(55, 51); ctx.lineTo(945, 51); ctx.stroke();
  ctx.beginPath(); ctx.moveTo(55, 499); ctx.lineTo(945, 499); ctx.stroke();
  ctx.beginPath(); ctx.moveTo(51, 55); ctx.lineTo(51, 495); ctx.stroke();
  ctx.beginPath(); ctx.moveTo(949, 55); ctx.lineTo(949, 495); ctx.stroke();
  // inner shadow on cushion
  const sg = ctx.createLinearGradient(0, 34, 0, 55);
  sg.addColorStop(0, 'rgba(0,0,0,.35)');
  sg.addColorStop(0.7, 'rgba(0,0,0,0)');
  ctx.fillStyle = sg;
  ctx.fillRect(34, 34, 932, 21);
  ctx.restore();

  // rail sights
  drawSights();

  // markings
  ctx.save();
  ctx.strokeStyle = 'rgba(220,240,225,.14)';
  ctx.lineWidth = 1.2;
  if (G && G.mode === 'snooker') {
    const bx = TABLE.x + TABLE.w * 0.206;
    ctx.beginPath(); ctx.moveTo(bx, TABLE.y); ctx.lineTo(bx, TABLE.y + TABLE.h); ctx.stroke();
    ctx.beginPath(); ctx.arc(bx, TABLE.y + TABLE.h / 2, 74, Math.PI / 2, Math.PI * 1.5); ctx.stroke();
    ctx.fillStyle = 'rgba(220,240,225,.22)';
    for (const b of G.balls) {
      if (b.type === 'color') {
        ctx.beginPath(); ctx.arc(b.spotX, b.spotY, 2.4, 0, Math.PI * 2); ctx.fill();
      }
    }
  } else {
    const hx = TABLE.x + TABLE.w * 0.25;
    ctx.beginPath(); ctx.moveTo(hx, TABLE.y + 4); ctx.lineTo(hx, TABLE.y + TABLE.h - 4); ctx.stroke();
    ctx.fillStyle = 'rgba(220,240,225,.2)';
    ctx.beginPath(); ctx.arc(TABLE.x + TABLE.w * 0.75, TABLE.y + TABLE.h / 2, 2.6, 0, Math.PI * 2); ctx.fill();
  }
  ctx.restore();

  // center mark
  ctx.save();
  ctx.globalAlpha = 0.055;
  ctx.fillStyle = '#eaf6ee';
  ctx.font = '600 34px "Noto Sans SC",sans-serif';
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';
  ctx.fillText('一杆清台', TABLE.x + TABLE.w / 2, TABLE.y + TABLE.h / 2 + 2);
  ctx.font = '500 11px sans-serif';
  ctx.fillText('Y I G A N   Q I N G T A I', TABLE.x + TABLE.w / 2, TABLE.y + TABLE.h / 2 + 30);
  ctx.restore();

  // pockets
  for (const p of POCKETS) drawPocket(p);

  // table edge light
  ctx.strokeStyle = 'rgba(227,193,115,.18)';
  ctx.lineWidth = 1.5;
  roundRectPath(ctx, 49, 49, 902, 452, 8);
  ctx.stroke();
  ctx.restore();
}

function drawSights() {
  ctx.save();
  ctx.fillStyle = 'rgba(238,224,188,.72)';
  ctx.shadowColor = 'rgba(0,0,0,.5)';
  ctx.shadowBlur = 2;
  const longY = [25, 525];
  for (const y of longY) {
    for (let i = 1; i <= 7; i++) {
      if (i === 4) continue;
      const x = TABLE.x + (TABLE.w / 8) * i;
      diamond(x, y, 4.2, 2.8);
    }
  }
  const sideX = [25, 975];
  for (const x of sideX) {
    for (const i of [1, 2, 3]) {
      const y = TABLE.y + (TABLE.h / 4) * i;
      diamond(x, y, 2.8, 4.2);
    }
  }
  ctx.restore();
}

function diamond(x, y, rx, ry) {
  ctx.beginPath();
  ctx.moveTo(x, y - ry); ctx.lineTo(x + rx, y); ctx.lineTo(x, y + ry); ctx.lineTo(x - rx, y);
  ctx.closePath(); ctx.fill();
}

function drawPocket(p) {
  const corner = p.corner;
  const rr = corner ? 30 : 27;
  ctx.save();
  const rim = ctx.createRadialGradient(p.x - 4, p.y - 4, 3, p.x, p.y, rr);
  rim.addColorStop(0, '#20120a');
  rim.addColorStop(0.65, '#6f4a2a');
  rim.addColorStop(0.86, '#c19a58');
  rim.addColorStop(1, '#24140c');
  ctx.fillStyle = rim;
  ctx.beginPath(); ctx.arc(p.x, p.y, rr, 0, Math.PI * 2); ctx.fill();
  const hole = ctx.createRadialGradient(p.x, p.y, 1, p.x, p.y, rr * 0.74);
  hole.addColorStop(0, '#000');
  hole.addColorStop(0.65, '#020403');
  hole.addColorStop(1, '#07100b');
  ctx.fillStyle = hole;
  ctx.beginPath(); ctx.arc(p.x, p.y, rr * 0.74, 0, Math.PI * 2); ctx.fill();
  ctx.strokeStyle = 'rgba(255,224,166,.15)';
  ctx.lineWidth = 1;
  ctx.beginPath(); ctx.arc(p.x, p.y, rr * 0.75, Math.PI * 1.05, Math.PI * 1.85); ctx.stroke();
  ctx.restore();
}

const ballSprites = new Map();

function paintBallBody(b, cx, cy, R, mode) {
  const col = colorForBall(b);
  // shadow (baked into sprite)
  ctx.fillStyle = 'rgba(0,0,0,.32)';
  ctx.beginPath();
  ctx.ellipse(cx + 2.2, cy + 3.4, R * 1.02, R * 0.82, 0, 0, Math.PI * 2);
  ctx.fill();

  ctx.save();
  ctx.beginPath();
  ctx.arc(cx, cy, R, 0, Math.PI * 2);
  ctx.clip();

  if (b.type === 'cue') {
    const g = ctx.createRadialGradient(cx - R * 0.35, cy - R * 0.4, R * 0.1, cx, cy, R * 1.05);
    g.addColorStop(0, '#fffdf4');
    g.addColorStop(0.45, '#f2eee0');
    g.addColorStop(0.85, '#d8d2c1');
    g.addColorStop(1, '#b4ae9f');
    ctx.fillStyle = g;
    ctx.fillRect(cx - R, cy - R, 2 * R, 2 * R);
  } else if (b.type === 'stripe') {
    const g = ctx.createRadialGradient(cx - R * 0.35, cy - R * 0.4, R * 0.1, cx, cy, R * 1.05);
    g.addColorStop(0, '#fffdf7');
    g.addColorStop(0.55, '#f5f1e4');
    g.addColorStop(1, '#c9c4b6');
    ctx.fillStyle = g;
    ctx.fillRect(cx - R, cy - R, 2 * R, 2 * R);
    const band = ctx.createLinearGradient(cx, cy - R * 0.52, cx, cy + R * 0.52);
    band.addColorStop(0, mixHex(col, '#ffffff', 0.25));
    band.addColorStop(0.45, col);
    band.addColorStop(0.8, mixHex(col, '#000000', 0.3));
    band.addColorStop(1, mixHex(col, '#000000', 0.45));
    ctx.fillStyle = band;
    ctx.fillRect(cx - R, cy - R * 0.46, 2 * R, R * 0.92);
  } else {
    const light = mixHex(col, '#ffffff', 0.46);
    const dark = mixHex(col, '#000000', 0.52);
    const g = ctx.createRadialGradient(cx - R * 0.38, cy - R * 0.43, R * 0.08, cx, cy, R * 1.08);
    g.addColorStop(0, light);
    g.addColorStop(0.38, col);
    g.addColorStop(0.82, dark);
    g.addColorStop(1, mixHex(col, '#000000', 0.7));
    ctx.fillStyle = g;
    ctx.fillRect(cx - R, cy - R, 2 * R, 2 * R);
  }

  const sh = ctx.createRadialGradient(cx - R * 0.2, cy - R * 0.25, R * 0.05, cx, cy, R * 1.15);
  sh.addColorStop(0, 'rgba(255,255,255,.10)');
  sh.addColorStop(0.55, 'rgba(0,0,0,0)');
  sh.addColorStop(1, 'rgba(0,0,0,.35)');
  ctx.fillStyle = sh;
  ctx.fillRect(cx - R, cy - R, 2 * R, 2 * R);

  if (mode === '8ball' && (b.type === 'solid' || b.type === 'stripe' || b.type === 'eight')) {
    const nr = R * 0.56;
    ctx.fillStyle = '#f7f2e4';
    ctx.beginPath(); ctx.arc(cx, cy, nr, 0, Math.PI * 2); ctx.fill();
    ctx.strokeStyle = 'rgba(0,0,0,.34)';
    ctx.lineWidth = 0.9;
    ctx.stroke();
    ctx.fillStyle = '#16211a';
    ctx.font = `900 ${R * 0.78}px "Noto Sans SC","Noto Sans CJK SC","Source Han Sans SC","PingFang SC",sans-serif`;
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';
    ctx.fillText(String(b.num), cx, cy + R * 0.035);
  }
  ctx.restore();

  ctx.strokeStyle = 'rgba(0,0,0,.36)';
  ctx.lineWidth = 1.1;
  ctx.beginPath(); ctx.arc(cx, cy, R - 0.4, 0, Math.PI * 2); ctx.stroke();
  ctx.fillStyle = 'rgba(255,255,255,.75)';
  ctx.beginPath();
  ctx.ellipse(cx - R * 0.38, cy - R * 0.42, R * 0.24, R * 0.15, -0.65, 0, Math.PI * 2);
  ctx.fill();
}

function getBallSprite(b) {
  const R = G.R;
  const mode = G.mode;
  const key = [mode, b.type, b.num, b.colorName || '', R].join('|');
  let sprite = ballSprites.get(key);
  if (sprite) return sprite;
  const S = 4;
  const pad = R * 0.58;
  const world = 2 * R + 2 * pad;
  const c = document.createElement('canvas');
  c.width = Math.ceil(world * S);
  c.height = Math.ceil(world * S);
  const octx = c.getContext('2d');
  octx.setTransform(S, 0, 0, S, 0, 0);
  const main = ctx;
  ctx = octx;
  try {
    paintBallBody(b, pad + R, pad + R, R, mode);
  } finally {
    ctx = main;
  }
  sprite = { canvas: c, pad, world };
  ballSprites.set(key, sprite);
  return sprite;
}

function drawBall(b, alpha = 1) {
  const sprite = getBallSprite(b);
  ctx.save();
  ctx.globalAlpha = alpha;
  ctx.drawImage(sprite.canvas, b.x - sprite.pad - G.R, b.y - sprite.pad - G.R, sprite.world, sprite.world);
  ctx.restore();
}

function wallDistance(x, y, dx, dy) {
  const R = G.R;
  const minX = TABLE.x + R, maxX = TABLE.x + TABLE.w - R;
  const minY = TABLE.y + R, maxY = TABLE.y + TABLE.h - R;
  let tx = Infinity, ty = Infinity;
  if (dx > 0.00001) tx = (maxX - x) / dx;
  else if (dx < -0.00001) tx = (minX - x) / dx;
  if (dy > 0.00001) ty = (maxY - y) / dy;
  else if (dy < -0.00001) ty = (minY - y) / dy;
  return { t: Math.min(tx, ty), axis: tx <= ty ? 'x' : 'y' };
}

function aimPreviewStandard(angle) {
  const cue = cueBall();
  if (!cue || !cue.active) return null;
  const dx = Math.cos(angle), dy = Math.sin(angle);
  const R = G.R;
  let bestT = Infinity, hit = null;
  for (const b of G.balls) {
    if (!b.active || b.id === 0) continue;
    const t = rayCircle(cue.x, cue.y, dx, dy, b.x, b.y, 2 * R);
    if (t !== null && t > 0.01 && t < bestT) { bestT = t; hit = b; }
  }
  let pocket = null, pocketT = Infinity;
  const aimSpeed = 230 + G.power * 1270;
  for (const p of POCKETS) {
    const r = pocketCapture(p);
    const t = rayCircle(cue.x, cue.y, dx, dy, p.x, p.y, r);
    if (t === null || t <= 0.01) continue;
    const rx = cue.x - p.x, ry = cue.y - p.y;
    const proj = rx * dx + ry * dy;
    const perp2 = Math.max(0, rx * rx + ry * ry - proj * proj);
    const closest = Math.sqrt(perp2);
    const half = Math.sqrt(Math.max(0, r * r - perp2));
    if (!pocketSuctionDir(p, dx, dy) && closest > r * 0.35 && (2 * half) / aimSpeed <= POCKET_PASS_TIME) continue;
    if (t < pocketT) { pocketT = t; pocket = p; }
  }
  const wall = wallDistance(cue.x, cue.y, dx, dy);
  if (pocket && pocketT < bestT && pocketT < wall.t) {
    return { cue, dx, dy, ghost: null, hit: null, pocket, end: { x: pocket.x, y: pocket.y }, bounce: null };
  }
  if (hit && bestT < wall.t) {
    const gx = cue.x + dx * bestT, gy = cue.y + dy * bestT;
    const objDir = norm(hit.x - gx, hit.y - gy);
    const dot = dx * objDir.x + dy * objDir.y;
    const tx = dx - objDir.x * dot, ty = dy - objDir.y * dot;
    const tl = Math.hypot(tx, ty);
    const cueDeflect = tl > 0.045 ? { x: tx / tl, y: ty / tl } : null;
    return { cue, dx, dy, ghost: { x: gx, y: gy }, hit, objDir, cueDeflect, end: { x: gx, y: gy }, bounce: null };
  }
  const ex = cue.x + dx * wall.t, ey = cue.y + dy * wall.t;
  let rdx = dx, rdy = dy;
  if (wall.axis === 'x') rdx = -rdx; else rdy = -rdy;
  const end2 = { x: ex + rdx * 140, y: ey + rdy * 140 };
  return { cue, dx, dy, ghost: null, hit: null, end: { x: ex, y: ey }, bounce: { dx: rdx, dy: rdy, end: end2 } };
}

function aimPreview(angle, mode) {
  const m = mode || S.aimMode || 'normal';
  if (m === 'short') return aimPreviewShort(angle);
  if (m === 'long') return aimPreviewLong(angle);
  return aimPreviewStandard(angle);
}

function aimPreviewLong(angle) {
  const cue = cueBall();
  if (!cue || !cue.active) return null;
  const R = G.R;
  const aimSpeed = 230 + G.power * 1270;
  let x = cue.x, y = cue.y, dx = Math.cos(angle), dy = Math.sin(angle);
  const segments = [];
  let preBounces = 0;
  while (true) {
    let bestT = Infinity, hit = null;
    for (const b of G.balls) {
      if (!b.active || b.id === 0) continue;
      const t = rayCircle(x, y, dx, dy, b.x, b.y, 2 * R);
      if (t !== null && t > 0.01 && t < bestT) { bestT = t; hit = b; }
    }
    let pocket = null, pocketT = Infinity;
    for (const p of POCKETS) {
      const r = pocketCapture(p);
      const t = rayCircle(x, y, dx, dy, p.x, p.y, r);
      if (t === null || t <= 0.01) continue;
      const rx = x - p.x, ry = y - p.y;
      const proj = rx * dx + ry * dy;
      const perp2 = Math.max(0, rx * rx + ry * ry - proj * proj);
      const closest = Math.sqrt(perp2);
      const half = Math.sqrt(Math.max(0, r * r - perp2));
      if (!pocketSuctionDir(p, dx, dy) && closest > r * 0.35 && (2 * half) / aimSpeed <= POCKET_PASS_TIME) continue;
      if (t < pocketT) { pocketT = t; pocket = p; }
    }
    const wall = wallDistance(x, y, dx, dy);
    if (pocket && pocketT < bestT && pocketT < wall.t) {
      const ex = x + dx * pocketT, ey = y + dy * pocketT;
      segments.push({ x1: x, y1: y, x2: ex, y2: ey });
      return { cue, dx, dy, segments, ghost: null, hit: null, pocket, end: { x: ex, y: ey }, bounce: null, preBounces };
    }
    if (hit && bestT < wall.t) {
      const gx = x + dx * bestT, gy = y + dy * bestT;
      const objDir = norm(hit.x - gx, hit.y - gy);
      const dot = dx * objDir.x + dy * objDir.y;
      const tx = dx - objDir.x * dot, ty = dy - objDir.y * dot;
      const tl = Math.hypot(tx, ty);
      const cueDeflect = tl > 0.045 ? { x: tx / tl, y: ty / tl } : null;
      segments.push({ x1: x, y1: y, x2: gx, y2: gy });
      return { cue, dx, dy, segments, ghost: { x: gx, y: gy }, hit, objDir, cueDeflect, end: { x: gx, y: gy }, bounce: null, preBounces };
    }
    const ex = x + dx * wall.t, ey = y + dy * wall.t;
    segments.push({ x1: x, y1: y, x2: ex, y2: ey });
    preBounces++;
    const ndx = wall.axis === 'x' ? -dx : dx;
    const ndy = wall.axis === 'y' ? -dy : dy;
    if (preBounces >= 2) {
      // Second bounce with no object ball: add the 1/8 table-width extension.
      const tail = TABLE.w / 8;
      segments.push({ x1: ex, y1: ey, x2: ex + ndx * tail, y2: ey + ndy * tail, preTailFlag: true });
      return { cue, dx, dy, segments, ghost: null, hit: null, pocket: null, end: { x: ex, y: ey }, bounce: null, preBounces };
    }
    dx = ndx; dy = ndy;
    x = ex; y = ey;
  }
}
function aimPreviewShort(angle) {
  const pv = aimPreviewStandard(angle);
  if (!pv) return null;
  const limit = TABLE.w / 8;
  const dist = Math.hypot(pv.end.x - pv.cue.x, pv.end.y - pv.cue.y);
  if (dist <= limit + 0.001) return pv;
  return {
    cue: pv.cue, dx: pv.dx, dy: pv.dy, ghost: null, hit: null, pocket: null, bounce: null,
    end: { x: pv.cue.x + pv.dx * limit, y: pv.cue.y + pv.dy * limit },
  };
}

function traceCueRoute(start, dir, maxBounces, skipId) {
  if (!start || !dir) return null;
  const R = G.R;
  const aimSpeed = 230 + G.power * 1270;
  let x = start.x, y = start.y, dx = dir.x, dy = dir.y;
  const segments = [];
  const hits = [];
  let totalHits = 0;
  const tail = TABLE.w / 8;
  // Ball hits and rail hits share one bounce budget.
  while (totalHits < maxBounces) {
    let bestT = Infinity, hit = null;
    for (const b of G.balls) {
      if (!b.active || b.id === 0 || b.id === skipId) continue;
      const t = rayCircle(x, y, dx, dy, b.x, b.y, 2 * R);
      if (t !== null && t > 0.01 && t < bestT) { bestT = t; hit = b; }
    }
    let pocket = null, pocketT = Infinity;
    for (const p of POCKETS) {
      const r = pocketCapture(p);
      const t = rayCircle(x, y, dx, dy, p.x, p.y, r);
      if (t === null || t <= 0.01) continue;
      const rx = x - p.x, ry = y - p.y;
      const proj = rx * dx + ry * dy;
      const perp2 = Math.max(0, rx * rx + ry * ry - proj * proj);
      const closest = Math.sqrt(perp2);
      const half = Math.sqrt(Math.max(0, r * r - perp2));
      if (!pocketSuctionDir(p, dx, dy) && closest > r * 0.35 && (2 * half) / aimSpeed <= POCKET_PASS_TIME) continue;
      if (t < pocketT) { pocketT = t; pocket = p; }
    }
    const wall = wallDistance(x, y, dx, dy);
    if (pocket && pocketT < bestT && pocketT < wall.t) {
      const ex = x + dx * pocketT, ey = y + dy * pocketT;
      segments.push({ x1: x, y1: y, x2: ex, y2: ey });
      return { segments, hits, pocket };
    }
    if (hit && bestT < wall.t) {
      const ex = x + dx * bestT, ey = y + dy * bestT;
      segments.push({ x1: x, y1: y, x2: ex, y2: ey });
      const objDir = norm(hit.x - ex, hit.y - ey);
      hits.push({ hit, hitPoint: { x: ex, y: ey } });
      totalHits++;
      const dot = dx * objDir.x + dy * objDir.y;
      let tx = dx - objDir.x * dot, ty = dy - objDir.y * dot;
      const tl = Math.hypot(tx, ty);
      const ndx = tl > 0.045 ? tx / tl : dx;
      const ndy = tl > 0.045 ? ty / tl : dy;
      if (totalHits >= maxBounces) {
        segments.push({ x1: ex, y1: ey, x2: ex + ndx * tail, y2: ey + ndy * tail, tailFlag: true });
        return { segments, hits };
      }
      x = ex; y = ey; dx = ndx; dy = ndy;
      continue;
    }
    const ex = x + dx * wall.t, ey = y + dy * wall.t;
    segments.push({ x1: x, y1: y, x2: ex, y2: ey });
    totalHits++;
    const ndx = wall.axis === 'x' ? -dx : dx;
    const ndy = wall.axis === 'y' ? -dy : dy;
    if (totalHits >= maxBounces) {
      segments.push({ x1: ex, y1: ey, x2: ex + ndx * tail, y2: ey + ndy * tail, tailFlag: true });
      return { segments, hits };
    }
    x = ex; y = ey; dx = ndx; dy = ndy;
  }
  return { segments, hits };
}
function angleAbsDiff(a, b) {
  const d = Math.atan2(Math.sin(a - b), Math.cos(a - b));
  return Math.abs(d);
}

function pocketAimPoint(p) {
  if (!p) return null;
  const off = pocketMouth(p) / 2;
  const cx = TABLE.x + TABLE.w / 2;
  const cy = TABLE.y + TABLE.h / 2;
  if (p.corner) {
    const sx = Math.sign(cx - p.x) || 1;
    const sy = Math.sign(cy - p.y) || 1;
    const d = off / Math.SQRT2;
    return { x: p.x + sx * d, y: p.y + sy * d };
  }
  return { x: p.x, y: p.y + (Math.sign(cy - p.y) || 0) * off };
}

function targetPocketGuide(pv) {
  if (!pv || !pv.hit) return null;
  const target = pv.hit;
  const objAng = Math.atan2(pv.objDir.y, pv.objDir.x);
  let best = null;
  for (const p of POCKETS) {
    const aim = pocketAimPoint(p);
    const ang = Math.atan2(aim.y - target.y, aim.x - target.x);
    const diff = angleAbsDiff(ang, objAng);
    if (!best || diff < best.diff) best = { pocket: p, aim, diff, ang };
  }
  if (!best) return null;
  const ghost = { x: target.x - Math.cos(best.ang) * 2 * G.R, y: target.y - Math.sin(best.ang) * 2 * G.R };
  best.ghost = ghost;
  best.ideal = Math.atan2(ghost.y - pv.cue.y, ghost.x - pv.cue.x);
  return best;
}

function snapAimPocket() {
  if (!G || !S.aim || S.aimMode !== 'pocket' || !isHumanTurn()) return false;
  const pv = aimPreviewStandard(G.aimAngle);
  const guide = targetPocketGuide(pv);
  if (!guide || angleAbsDiff(G.aimAngle, guide.ideal) > 1.0 * Math.PI / 180) return false;
  if (angleAbsDiff(G.aimAngle, guide.ideal) < 1e-10) return false;
  G.aimAngle = guide.ideal;
  return true;
}

function drawAim(now) {
  if (!G) return;
  const aiPlan = G.aiPlan && now < G.aiPlan.until;
  const humanAim = G.phase === 'aim' && isHumanTurn() && !G.ballInHand && !G.aiThinking;
  if (!humanAim && !aiPlan) return;
  if (!S.aim && !aiPlan) return;
  const cue = cueBall();
  if (!cue || !cue.active) return;
  const angle = aiPlan ? G.aimAngle : G.aimAngle;
  const mode = S.aimMode || 'normal';
  const pv = aimPreview(angle, mode);
  if (!pv) return;
  const gold = aiPlan ? 'rgba(227,193,115,' : 'rgba(235,248,240,';
  const yellowCue = 'rgba(227,193,115,';
  const orangeCue = 'rgba(255,146,48,';
  const redCue = 'rgba(255,78,78,';
  ctx.save();
  ctx.lineCap = 'round';

  // cue path
  ctx.setLineDash([9, 9]);
  ctx.lineDashOffset = -(now / 55) % 18;
  ctx.strokeStyle = (mode === 'long' ? yellowCue : gold) + (mode === 'long' ? '0.88)' : '0.78)');
  ctx.lineWidth = 2.1;
  ctx.beginPath();
  if (pv.segments) {
    for (const seg of pv.segments) {
      ctx.moveTo(seg.x1, seg.y1);
      ctx.lineTo(seg.x2, seg.y2);
    }
  } else {
    const sx = cue.x + pv.dx * (G.R + 1), sy = cue.y + pv.dy * (G.R + 1);
    ctx.moveTo(sx, sy);
    if (pv.hit) ctx.lineTo(pv.ghost.x, pv.ghost.y);
    else {
      ctx.lineTo(pv.end.x, pv.end.y);
      if (pv.bounce) {
        ctx.moveTo(pv.end.x, pv.end.y);
        ctx.lineTo(pv.bounce.end.x, pv.bounce.end.y);
      }
    }
  }
  ctx.stroke();

  if (pv.hit) {
    // ghost cue ball
    ctx.setLineDash([4, 4]);
    ctx.lineWidth = 1.6;
    ctx.strokeStyle = gold + '0.8)';
    ctx.beginPath(); ctx.arc(pv.ghost.x, pv.ghost.y, G.R, 0, Math.PI * 2); ctx.stroke();
    ctx.fillStyle = 'rgba(255,255,255,.035)';
    ctx.fill();
    // Normal / pocket mode object ball direction (kept under balls).
    if (mode !== 'long') {
      const lenArrow = 88;
      const ax = pv.hit.x + pv.objDir.x * lenArrow, ay = pv.hit.y + pv.objDir.y * lenArrow;
      ctx.setLineDash([]);
      ctx.strokeStyle = 'rgba(227,193,115,0.55)';
      ctx.lineWidth = 1.4;
      ctx.beginPath(); ctx.moveTo(pv.hit.x, pv.hit.y); ctx.lineTo(ax, ay); ctx.stroke();
      drawArrow(ax, ay, Math.atan2(pv.objDir.y, pv.objDir.x), 7, 'rgba(227,193,115,0.7)');
    }
    // contact line
    ctx.setLineDash(mode === 'long' ? [3, 4] : []);
    ctx.strokeStyle = 'rgba(255,255,255,.20)';
    ctx.beginPath(); ctx.moveTo(pv.ghost.x, pv.ghost.y); ctx.lineTo(pv.hit.x, pv.hit.y); ctx.stroke();

    if (mode === 'pocket') {
      const guide = targetPocketGuide(pv);
      if (guide) {
        ctx.setLineDash([7, 5]);
        ctx.strokeStyle = 'rgba(255,196,92,.91)';
        ctx.lineWidth = 1.8;
        ctx.beginPath(); ctx.moveTo(pv.hit.x, pv.hit.y); ctx.lineTo(guide.aim.x, guide.aim.y); ctx.stroke();
        ctx.setLineDash([]);
        ctx.strokeStyle = 'rgba(255,214,128,.95)';
        ctx.lineWidth = 1.7;
        ctx.beginPath(); ctx.arc(guide.aim.x, guide.aim.y, 8, 0, Math.PI * 2); ctx.stroke();
      }
    }

    // cue-ball deflection: first 3 cm highlighted, faint tail shows direction
    if (pv.cueDeflect) {
      const guide = Math.max((3 / 254) * TABLE.w, 20); // 3 cm on a 254 cm table (min for visibility)
      const tail = 92;
      const gx = pv.ghost.x + pv.cueDeflect.x * guide;
      const gy = pv.ghost.y + pv.cueDeflect.y * guide;
      if (mode === 'long') {
        // First object hit counts as collision 1; pre-hit rails also consume the shared budget of 2.
        const remaining = Math.max(0, 1 - (pv.preBounces || 0));
        const route = remaining > 0 ? traceCueRoute(pv.ghost, pv.cueDeflect, remaining, pv.hit.id) : null;
        if (remaining === 0) {
          const tail = TABLE.w / 8;
          ctx.setLineDash([3, 5]);
          ctx.strokeStyle = redCue + '0.9)';
          ctx.lineWidth = 1.8;
          ctx.beginPath();
          ctx.moveTo(pv.ghost.x, pv.ghost.y);
          ctx.lineTo(pv.ghost.x + pv.cueDeflect.x * tail, pv.ghost.y + pv.cueDeflect.y * tail);
          ctx.stroke();
        } else if (route && route.segments.length) {
          ctx.setLineDash([3, 5]);
          ctx.lineWidth = mode === 'long' ? 1.8 : 1.3;
          for (const seg of route.segments) {
            ctx.strokeStyle = (seg.tailFlag ? redCue : orangeCue) + (mode === 'long' ? '0.9)' : '0.55)');
            ctx.beginPath(); ctx.moveTo(seg.x1, seg.y1); ctx.lineTo(seg.x2, seg.y2); ctx.stroke();
          }
        } else {
          ctx.setLineDash([3, 5]);
          ctx.strokeStyle = (mode === 'long' ? orangeCue : 'rgba(126,224,236,') + (mode === 'long' ? '0.8)' : '0.45)');
          ctx.lineWidth = mode === 'long' ? 1.8 : 1.3;
          ctx.beginPath();
          ctx.moveTo(gx, gy);
          ctx.lineTo(pv.ghost.x + pv.cueDeflect.x * tail, pv.ghost.y + pv.cueDeflect.y * tail);
          ctx.stroke();
        }
      } else {
        ctx.setLineDash([3, 5]);
        ctx.strokeStyle = 'rgba(126,224,236,.45)';
        ctx.lineWidth = 1.3;
        ctx.beginPath();
        ctx.moveTo(gx, gy);
        ctx.lineTo(pv.ghost.x + pv.cueDeflect.x * tail, pv.ghost.y + pv.cueDeflect.y * tail);
        ctx.stroke();
      }
      ctx.setLineDash(mode === 'long' ? [5, 4] : []);
      ctx.strokeStyle = mode === 'long' ? orangeCue + '.98)' : 'rgba(126,224,236,.98)';
      ctx.lineWidth = mode === 'long' ? 2.0 : 2.4;
      ctx.shadowColor = mode === 'long' ? 'rgba(255,146,48,.35)' : 'rgba(104,210,226,.65)';
      ctx.shadowBlur = mode === 'long' ? 2 : 7;
      ctx.beginPath();
      ctx.moveTo(pv.ghost.x, pv.ghost.y);
      ctx.lineTo(gx, gy);
      ctx.stroke();
      ctx.shadowBlur = 0;
      ctx.fillStyle = mode === 'long' ? orangeCue + '.98)' : 'rgba(196,248,252,.98)';
      ctx.beginPath(); ctx.arc(gx, gy, 2.2, 0, Math.PI * 2); ctx.fill();
    }
  }

  ctx.restore();
}

function drawAimOverlay(now) {
  if (!G) return;
  const aiPlan = G.aiPlan && now < G.aiPlan.until;
  const humanAim = G.phase === 'aim' && isHumanTurn() && !G.ballInHand && !G.aiThinking;
  if (!humanAim && !aiPlan) return;
  if (!S.aim && !aiPlan) return;
  const mode = S.aimMode || 'normal';
  if (mode !== 'long') return;
  const cue = cueBall();
  if (!cue || !cue.active) return;
  const pv = aimPreview(G.aimAngle, mode);
  if (!pv || !pv.hit) return;
  const blue = 'rgba(86,160,255,';
  const green = 'rgba(132,236,160,';
  const lenArrow = 88;
  ctx.save();
  ctx.lineCap = 'round';
  // First object ball (e.g. ball 1) direction: blue, drawn above all balls.
  const ax = pv.hit.x + pv.objDir.x * lenArrow, ay = pv.hit.y + pv.objDir.y * lenArrow;
  ctx.setLineDash([]);
  ctx.strokeStyle = blue + '0.55)';
  ctx.lineWidth = 1.4;
  ctx.beginPath(); ctx.moveTo(pv.hit.x, pv.hit.y); ctx.lineTo(ax, ay); ctx.stroke();
  drawArrow(ax, ay, Math.atan2(pv.objDir.y, pv.objDir.x), 7, blue + '0.7)');
  // Subsequent object balls: green, drawn above all balls.
  if (pv.cueDeflect) {
    const route = traceCueRoute(pv.ghost, pv.cueDeflect, 1, pv.hit.id);
    for (const rh of (route && route.hits) || []) {
      if (!rh || !rh.hit || !rh.hitPoint) continue;
      const sx = rh.hit.x - rh.hitPoint.x, sy = rh.hit.y - rh.hitPoint.y;
      const sl = Math.hypot(sx, sy) || 1;
      const ox = sx / sl, oy = sy / sl;
      const ex = rh.hit.x + ox * lenArrow, ey = rh.hit.y + oy * lenArrow;
      ctx.setLineDash([]);
      ctx.strokeStyle = green + '0.55)';
      ctx.lineWidth = 1.4;
      ctx.beginPath(); ctx.moveTo(rh.hit.x, rh.hit.y); ctx.lineTo(ex, ey); ctx.stroke();
      drawArrow(ex, ey, Math.atan2(oy, ox), 7, green + '0.7)');
    }
  }
  ctx.restore();
}

function drawArrow(x, y, angle, size, color) {
  ctx.save();
  ctx.translate(x, y); ctx.rotate(angle);
  ctx.fillStyle = color;
  ctx.beginPath();
  ctx.moveTo(0, 0); ctx.lineTo(-size, size * 0.55); ctx.lineTo(-size, -size * 0.55);
  ctx.closePath(); ctx.fill();
  ctx.restore();
}

function drawCueStick() {
  if (REPLAY_ACTIVE || !G || G.ballInHand || G.phase === 'over' || G.phase === 'shooting') return;
  if (!isHumanTurn() && !G.aiThinking) return;
  const cue = cueBall();
  if (!cue || !cue.active) return;
  const d = { x: Math.cos(G.aimAngle), y: Math.sin(G.aimAngle) };
  const pull = 4 + G.power * 62;
  const gap = G.R + 12 + pull;
  const tip = { x: cue.x - d.x * gap, y: cue.y - d.y * gap };
  const butt = { x: tip.x - d.x * 236, y: tip.y - d.y * 236 };
  const nx = -d.y, ny = d.x;
  ctx.save();
  // shadow
  ctx.lineCap = 'round';
  ctx.strokeStyle = 'rgba(0,0,0,.35)';
  ctx.lineWidth = 9;
  ctx.beginPath(); ctx.moveTo(tip.x + 3, tip.y + 4); ctx.lineTo(butt.x + 3, butt.y + 4); ctx.stroke();
  // shaft polygon
  const g = ctx.createLinearGradient(tip.x, tip.y, butt.x, butt.y);
  g.addColorStop(0, '#e7d3a8');
  g.addColorStop(0.45, '#c49a5d');
  g.addColorStop(0.7, '#8a5a31');
  g.addColorStop(0.86, '#3a2417');
  g.addColorStop(1, '#1c110a');
  ctx.fillStyle = g;
  ctx.beginPath();
  ctx.moveTo(tip.x + nx * 2.1, tip.y + ny * 2.1);
  ctx.lineTo(butt.x + nx * 5.3, butt.y + ny * 5.3);
  ctx.lineTo(butt.x - nx * 5.3, butt.y - ny * 5.3);
  ctx.lineTo(tip.x - nx * 2.1, tip.y - ny * 2.1);
  ctx.closePath(); ctx.fill();
  // highlight
  ctx.strokeStyle = 'rgba(255,240,205,.35)';
  ctx.lineWidth = 1.1;
  ctx.beginPath(); ctx.moveTo(tip.x + nx * 0.9, tip.y + ny * 0.9); ctx.lineTo(butt.x + nx * 2.6, butt.y + ny * 2.6); ctx.stroke();
  // tip
  ctx.strokeStyle = '#276b82';
  ctx.lineWidth = 4.2;
  ctx.beginPath();
  ctx.moveTo(tip.x - d.x * 1, tip.y - d.y * 1);
  ctx.lineTo(tip.x + d.x * 4, tip.y + d.y * 4);
  ctx.stroke();
  // butt cap
  ctx.strokeStyle = '#c8a05c';
  ctx.lineWidth = 3;
  ctx.beginPath();
  ctx.moveTo(butt.x + d.x * 2, butt.y + d.y * 2);
  ctx.lineTo(butt.x + d.x * 8, butt.y + d.y * 8);
  ctx.stroke();
  ctx.restore();
}

function drawBallInHand(now) {
  if (!G || (!G.ballInHand && !G.freeBallDrag)) return;
  const cue = cueBall();
  if (!cue) return;
  const pulse = 0.5 + 0.5 * Math.sin(now / 220);
  ctx.save();
  ctx.setLineDash([5, 5]);
  ctx.lineWidth = 1.4;
  ctx.strokeStyle = `rgba(227,193,115,${0.35 + pulse * 0.35})`;
  ctx.beginPath(); ctx.arc(cue.x, cue.y, G.R + 7 + pulse * 3, 0, Math.PI * 2); ctx.stroke();
  ctx.setLineDash([]);
  if (G.draggingCue) {
    const ok = G.handValid;
    ctx.strokeStyle = ok ? 'rgba(84,214,162,.9)' : 'rgba(224,106,98,.9)';
    ctx.lineWidth = 2;
    ctx.beginPath(); ctx.arc(cue.x, cue.y, G.R + 2, 0, Math.PI * 2); ctx.stroke();
    ctx.fillStyle = ok ? 'rgba(84,214,162,.10)' : 'rgba(224,106,98,.12)';
    ctx.fill();
  }
  ctx.restore();
}


function drawTargetMarkers(now) {
  if (!G || G.phase === 'over' || G.phase === 'shooting') return;
  if (G.mode !== 'snooker' && G.mode !== '9ball' && G.mode !== '10ball' && G.mode !== '3ball' && G.mode !== '6ball' && G.mode !== 'rotation') return;
  const targets = legalTargets();
  if (!targets.length) return;
  const pulse = 0.5 + 0.5 * Math.sin(now / 300);
  const single = targets.length === 1;
  ctx.save();
  for (const b of targets) {
    const r = G.R + 4.5 + pulse * 1.4;
    if (single) {
      ctx.setLineDash([]);
      ctx.strokeStyle = `rgba(227,193,115,${0.55 + pulse * 0.4})`;
      ctx.lineWidth = 2;
      ctx.shadowColor = 'rgba(227,193,115,.5)';
      ctx.shadowBlur = 6;
      ctx.beginPath(); ctx.arc(b.x, b.y, r, 0, Math.PI * 2); ctx.stroke();
      ctx.shadowBlur = 0;
      ctx.fillStyle = `rgba(227,193,115,${0.6 + pulse * 0.3})`;
      ctx.font = '600 8px "Noto Sans SC",sans-serif';
      ctx.textAlign = 'center';
      ctx.textBaseline = 'bottom';
      ctx.fillText('目标', b.x, b.y - r - 2);
    } else {
      ctx.setLineDash([]);
      ctx.strokeStyle = `rgba(227,193,115,${0.34 + pulse * 0.28})`;
      ctx.lineWidth = 1.35;
      ctx.beginPath(); ctx.arc(b.x, b.y, G.R + 3.6, 0, Math.PI * 2); ctx.stroke();
      ctx.fillStyle = `rgba(246,219,152,${0.65 + pulse * 0.3})`;
      ctx.beginPath(); ctx.arc(b.x, b.y - G.R - 5.4, 2.1, 0, Math.PI * 2); ctx.fill();
    }
  }
  ctx.restore();
}

function drawPocketAnims(now) {
  if (!G) return;
  for (let i = G.pocketAnims.length - 1; i >= 0; i--) {
    const a = G.pocketAnims[i];
    const t = (now - a.start) / 420;
    if (t >= 1) { G.pocketAnims.splice(i, 1); continue; }
    const e = 1 - Math.pow(1 - t, 2);
    const x = lerp(a.ball.x, a.pocket.x, e);
    const y = lerp(a.ball.y, a.pocket.y, e);
    const tmp = { ...a.ball, x, y };
    const scale = 1 - e * 0.75;
    ctx.save();
    ctx.translate(x, y); ctx.scale(scale, scale); ctx.translate(-x, -y);
    ctx.globalAlpha = 1 - e * 0.35;
    drawBall(tmp, 1 - e * 0.35);
    ctx.restore();
  }
}



function drawVignette() {
  const { w, h } = view;
  const vg = ctx.createRadialGradient(w * 0.45, h * 0.5, Math.min(w, h) * 0.25, w * 0.45, h * 0.5, Math.max(w, h) * 0.72);
  vg.addColorStop(0, 'rgba(0,0,0,0)');
  vg.addColorStop(1, 'rgba(0,0,0,.42)');
  ctx.fillStyle = vg;
  ctx.fillRect(0, 0, w, h);
}

function buildScreenCaches() {
  const key = `${view.w}x${view.h}@${dpr}`;
  if (bgCache && vignetteCache && screenCacheKey === key) return;
  const bg = document.createElement('canvas');
  bg.width = canvas.width; bg.height = canvas.height;
  const bctx = bg.getContext('2d');
  bctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  const main = ctx;
  ctx = bctx;
  try { drawBackground(); } finally { ctx = main; }

  const vg = document.createElement('canvas');
  vg.width = canvas.width; vg.height = canvas.height;
  const vctx = vg.getContext('2d');
  vctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx = vctx;
  try { drawVignette(); } finally { ctx = main; }
  bgCache = bg;
  vignetteCache = vg;
  screenCacheKey = key;
}

function buildTableCache() {
  if (!G) return;
  const off = document.createElement('canvas');
  off.width = Math.ceil(WORLD.w * TABLE_CACHE_SCALE);
  off.height = Math.ceil(WORLD.h * TABLE_CACHE_SCALE);
  const octx = off.getContext('2d');
  octx.setTransform(TABLE_CACHE_SCALE, 0, 0, TABLE_CACHE_SCALE, 0, 0);
  const main = ctx;
  ctx = octx;
  noisePattern = null;
  try {
    drawTable();
  } finally {
    ctx = main;
  }
  tableCache = { canvas: off, mode: G.mode };
}

function render(now) {
  if (!ctx) return;
  const { w, h } = view;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  if (!bgCache || !vignetteCache) buildScreenCaches();
  if (bgCache) ctx.drawImage(bgCache, 0, 0, w, h);

  if (G) {
    ctx.save();
    ctx.translate(view.ox, view.oy);
    ctx.scale(view.scale, view.scale);
    let shakeX = 0, shakeY = 0;
    if (G.shakeUntil && now < G.shakeUntil) {
      const k = (G.shakeUntil - now) / 220;
      shakeX = (Math.random() * 2 - 1) * G.shake * k;
      shakeY = (Math.random() * 2 - 1) * G.shake * k;
    }
    ctx.translate(shakeX, shakeY);
    if (!tableCache || tableCache.mode !== G.mode) buildTableCache();
    if (tableCache) ctx.drawImage(tableCache.canvas, 0, 0, WORLD.w, WORLD.h);
    if ((REPLAY_ACTIVE && REPLAY_TINT) || (!REPLAY_ACTIVE && SANDBOX_TINT)) {
      const tintColor = SANDBOX_TINT || REPLAY_TINT;
      ctx.save();
      ctx.globalAlpha = 0.30;
      ctx.fillStyle = tintColor;
      ctx.fillRect(TABLE.x, TABLE.y, TABLE.w, TABLE.h);
      ctx.globalAlpha = 0.95;
      ctx.strokeStyle = tintColor;
      ctx.lineWidth = 3;
      ctx.strokeRect(TABLE.x - 2, TABLE.y - 2, TABLE.w + 4, TABLE.h + 4);
      ctx.restore();
    }
    if (REPLAY_ACTIVE) drawReplayGuide(now);
    drawAim(now);
    drawCueStick();
    for (const b of G.balls) {
      if (b.active) drawBall(b, 1);
    }
    drawTargetMarkers(now);
    drawPocketAnims(now);
    drawBallInHand(now);
    drawAimOverlay(now);
    ctx.restore();
  }

  // vignette
  if (vignetteCache) ctx.drawImage(vignetteCache, 0, 0, w, h);
}


/* ============================================================
   局域网联机
   房主用原生 HTTP 中继开服；客机轮询 /sync。
   ============================================================ */
const LAN = {
  role: null,
  hostRunning: false,
  port: 8765,
  ips: [],
  hostUrl: '',
  hostTimer: null,
  guestTimer: null,
  pollBusy: false,
  version: 0,
  events: [],
  connected: false,
  failures: 0,
  guestName: '远程玩家',
  connecting: false,
  lastShotV: 0,
  web: false,
  code: '',
  started: false,
  mode: '8ball',
  strategy: 'rotation',
  clients: new Map(),
  controllers: { 0: [], 1: [] },
  turnNo: { 0: -1, 1: -1 },
  grabLocked: { 0: false, 1: false },
  hostSeat: 0,
  clientId: 'host',
  room: null,
  seatRule: 2,
  pending: [],
  shownPending: '',
  sandboxEnabled: true,
  sandboxPerTurn: 5,
  sandboxPerShot: 3,
};

const WEB_LAN = { peer: null, conn: null, conns: new Map(), connSeq: 0, requests: [], pending: new Map(), code: '', joined: false };
function webLanSupported() { return typeof window.Peer === 'function'; }
function webLanEnabled() { const cb = $('#lanWebMode'); return !!(cb && cb.checked); }

function webLanReset() {
  try { if (WEB_LAN.conn) WEB_LAN.conn.close(); } catch (e) {}
  for (const c of WEB_LAN.conns.values()) { try { c.close(); } catch (e) {} }
  try { if (WEB_LAN.peer) WEB_LAN.peer.destroy(); } catch (e) {}
  WEB_LAN.peer = null; WEB_LAN.conn = null; WEB_LAN.conns.clear(); WEB_LAN.connSeq = 0; WEB_LAN.requests = []; WEB_LAN.pending.clear(); WEB_LAN.code = ''; WEB_LAN.joined = false;
}

function webRoomCode() {
  const chars = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
  let c = '';
  for (let i = 0; i < 6; i++) c += chars[Math.floor(Math.random() * chars.length)];
  return c;
}

function webHostStart() {
  if (!webLanSupported()) return Promise.reject(new Error('PeerJS 未加载'));
  webLanReset();
  const code = webRoomCode();
  WEB_LAN.code = code;
  LAN.code = code;
  return new Promise((resolve, reject) => {
    const peer = new Peer('yigan-' + code, { debug: 0 });
    WEB_LAN.peer = peer;
    let opened = false;
    peer.on('open', () => {
      opened = true;
      resolve(code);
    });
    peer.on('error', (err) => {
      if (!opened) reject(new Error(err.type || err.message || 'PeerJS error'));
      else showToast('跨端联机错误：' + (err.type || err.message || ''), true);
    });
    peer.on('connection', (conn) => {
      const cid = 'web-' + (++WEB_LAN.connSeq);
      WEB_LAN.conns.set(cid, conn);
      conn.on('open', () => { LAN.connected = WEB_LAN.conns.size > 0; updateLanUI(); });
      conn.on('data', (data) => {
        if (!data || data.t !== 'req') return;
        WEB_LAN.requests.push({ id: String(data.id), body: String(data.body || '{}'), conn });
      });
      conn.on('close', () => {
        WEB_LAN.conns.delete(cid);
        LAN.connected = WEB_LAN.conns.size > 0;
        updateLanUI();
        showToast('跨端连接已断开', true);
      });
    });
  });
}

async function webGuestConnect(code) {
  if (!webLanSupported()) throw new Error('PeerJS 未加载');
  webLanReset();
  const room = String(code || '').trim().toUpperCase().replace(/[^A-Z0-9]/g, '');
  if (room.length < 4) throw new Error('配对码格式不对');
  WEB_LAN.code = room;
  LAN.code = room;
  return new Promise((resolve, reject) => {
    const peer = new Peer({ debug: 0 });
    WEB_LAN.peer = peer;
    let settled = false;
    const fail = (msg) => { if (!settled) { settled = true; reject(new Error(msg)); } };
    peer.on('open', () => {
      const conn = peer.connect('yigan-' + room, { reliable: true });
      WEB_LAN.conn = conn;
      conn.on('open', () => { settled = true; resolve(conn); });
      conn.on('data', (data) => {
        if (!data || data.t !== 'res') return;
        const p = WEB_LAN.pending.get(String(data.id));
        if (!p) return;
        WEB_LAN.pending.delete(String(data.id));
        clearTimeout(p.timer);
        p.resolve(String(data.body || '{}'));
      });
      conn.on('close', () => { LAN.connected = false; updateLanUI(); showToast('跨端连接已断开', true); });
    });
    peer.on('error', (err) => fail(err.type || err.message || 'PeerJS error'));
    setTimeout(() => fail('连接超时'), 12000);
  });
}

function webRequest(body) {
  return new Promise((resolve, reject) => {
    if (!WEB_LAN.conn) { reject(new Error('跨端连接未建立')); return; }
    const id = 'w' + Date.now().toString(36) + Math.random().toString(36).slice(2, 6);
    const timer = setTimeout(() => { WEB_LAN.pending.delete(id); reject(new Error('主机响应超时')); }, 7000);
    WEB_LAN.pending.set(id, { resolve, reject, timer });
    try {
      WEB_LAN.conn.send({ t: 'req', id, body: JSON.stringify(body) });
    } catch (e) {
      clearTimeout(timer); WEB_LAN.pending.delete(id); reject(e);
    }
  }).then((text) => {
    let data;
    try { data = JSON.parse(text); } catch (e) { throw new Error('主机返回格式错误'); }
    if (!data.ok && data.error) throw new Error(data.error);
    return data;
  });
}


window.__nativeHotspotResult = function (ok, ssid, pass, error) {
  const el = $('#localHotspotInfo');
  if (!el) return;
  el.hidden = false;
  if (ok) {
    el.textContent = `仅局域网热点已开启\nSSID：${ssid}\n密码：${pass}\n连接后回到“开服”，把主机 IP 给另一台`;
    showToast('本地热点已开启');
  } else {
    el.textContent = '热点：' + (error || '启动失败');
    showToast('本地热点失败：' + (error || ''), true);
  }
};

window.__nativeDiscoveryResult = function (ok, ip, port, error) {
  clearInterval(LAN.discoverTimer);
  const st = $('#lanDiscoverStatus');
  if (ok) {
    if (st) st.textContent = `发现主机 ${ip}:${port}`;
    $('#lanJoinAddr').value = `${ip}:${port}`;
    showToast(`发现主机 ${ip}:${port}，正在加入`);
    lanJoin();
  } else {
    if (st) st.textContent = error || '未发现主机';
    showToast(error || '未发现主机', true);
  }
};


const ADB_LAN = { autoJoined: false, active: false };
window.__nativeAdbStatus = function (json) {
  let st = {};
  try { st = JSON.parse(json || '{}'); } catch (e) {}
  const el = $('#adbStatus');
  if (el) el.textContent = `状态：${st.state || 'idle'}\n${st.message || ''}\n${(st.log || '').slice(-1200)}`;
  const btn = $('#adbConnectBtn'); if (btn) btn.disabled = false;
  ADB_LAN.active = true;
  if (st.ok) {
    showToast('ADB 已连接：自动加入 127.0.0.1:8765');
    if (!ADB_LAN.autoJoined) {
      ADB_LAN.autoJoined = true;
      setTimeout(() => { try { adbJoin(); } catch (e) {} }, 600);
    }
  } else { ADB_LAN.autoJoined = false; }
};

function adbBridge() {
  return !!(window.Android && typeof window.Android.usbTransportInit === 'function');
}

function adbStatusText() {
  let st = {};
  try {
    st = JSON.parse((window.Android.usbTransportStatus && window.Android.usbTransportStatus()) || '{}');
  } catch (e) { /* ignore */ }
  const head = st.adbFound ? '已找到 adb' : '未找到 adb.exe';
  const devices = (st.devices || 0) + ' 台设备';
  const mode = st.mode ? ('模式 ' + st.mode) : '';
  const msg = st.message || st.hint || '';
  const tail = (st.log || '').trim().split('\n').slice(-4).join('\n');
  return [head, devices, mode, msg].filter(Boolean).join(' · ') + (tail ? '\n' + tail : '');
}

function refreshAdbStatus() {
  const el = $('#adbStatus');
  if (!el) return;
  if (!adbBridge()) { el.textContent = 'ADB 隧道仅在 EXE 内可用'; return; }
  el.textContent = adbStatusText();
}

function openAdbModal() {
  if (!adbBridge()) { showToast('ADB 隧道需要 EXE', true); return; }
  openModal('adbModal');
  refreshAdbStatus();
}

/* 「本机作为 ADB Host」按钮在 EXE 下改为：开服并建立 adb reverse 隧道（手机连进来）。 */
function adbStart() {
  if (!adbBridge()) { showToast('ADB 隧道需要 EXE', true); return; }
  // 上游 1.4.49 的防连点：2.5 秒内不接受重复点击，避免重复建隧道
  const btn = $('#adbConnectBtn');
  if (btn && btn.disabled) return;
  if (btn) { btn.disabled = true; setTimeout(() => { if (btn) btn.disabled = false; }, 2500); }
  LAN.web = false;
  LAN.proto = 'adb';
  const cb = $('#lanWebMode');
  if (cb) { cb.checked = false; cb.disabled = false; }
  const el = $('#adbStatus');
  try {
    if (!LAN.hostRunning) lanStartHost();
    if (!LAN.hostRunning) { if (el) el.textContent = 'ADB：开服失败，无法建立反向隧道'; return; }
    const r = JSON.parse(window.Android.usbTransportInit('host') || '{}');
    refreshAdbStatus();
    if (!r.ok) {
      const why = r.message || r.error || 'adb reverse 失败';
      if (el) el.textContent = 'ADB：' + why;
      showToast(why, true);
      return;
    }
    if (el) el.textContent = 'ADB：反向隧道已建立，手机连 127.0.0.1:' + LAN.port;
    showToast('隧道已建立，手机连 127.0.0.1:' + LAN.port);
  } catch (e) {
    showToast('ADB 开服失败：' + (e && e.message ? e.message : e), true);
  }
}

/* 「ADB 通了，加入 127.0.0.1:8765」：EXE 侧先 forward 到手机，再按上游逻辑加入。 */
async function adbJoin() {
  if (!adbBridge()) { showToast('ADB 隧道需要 EXE', true); return; }
  LAN.web = false;
  LAN.proto = 'adb';
  const cb = $('#lanWebMode');
  if (cb) { cb.checked = false; cb.disabled = false; }
  const el = $('#adbStatus');
  try {
    const r = JSON.parse(window.Android.usbTransportInit('guest') || '{}');
    refreshAdbStatus();
    if (!r.ok) {
      const why = r.message || r.error || 'adb forward 失败';
      if (el) el.textContent = 'ADB：' + why;
      showToast(why, true);
      return;
    }
    try { closeModal('adbModal'); } catch (e) { /* ignore */ }
    $('#lanJoinAddr').value = '127.0.0.1:8765';
    await lanJoin();
  } catch (e) {
    showToast('ADB 加入失败：' + (e && e.message ? e.message : e), true);
  }
}
function openAdbModal() {
  if (!window.Android || typeof window.Android.adbUsbStart !== 'function') { showToast('ADB Host 仅在 APK 内可用', true); return; }
  openModal('adbModal');
  try {
    const st = JSON.parse(window.Android.adbUsbStatus());
    const el = $('#adbStatus'); if (el) el.textContent = `状态：${st.state || 'idle'}\n${st.message || ''}\n${(st.log || '').slice(-2000)}`;
  } catch (e) {}
}

function adbStart() {
  if (!window.Android || typeof window.Android.adbUsbStart !== 'function') return;
  ADB_LAN.active = true;
  const btn = $('#adbConnectBtn');
  if (btn) { btn.disabled = true; setTimeout(() => { if (btn) btn.disabled = false; }, 2500); }
  try {
    const r = JSON.parse(window.Android.adbUsbStart());
    const el = $('#adbStatus'); if (el) el.textContent = `状态：${r.state || (r.error ? 'error' : 'starting')}\n${r.message || r.error || ''}\n${(r.log || '').slice(-1200)}`;
  } catch (e) { showToast('ADB 启动失败：' + e.message, true); }
}

async function adbJoin() {
  try { closeModal('adbModal'); } catch (e) {}
  const cb = $('#lanWebMode'); if (cb) { cb.checked = false; cb.disabled = false; }
  LAN.web = false;
  $('#lanJoinAddr').value = '127.0.0.1:8765';
  await lanJoin();
}

window.__nativeHotspotResult = function (ok, ssid, pass, error) {
  const el = $('#localHotspotInfo');
  if (!el) return;
  el.hidden = false;
  if (ok) {
    el.textContent = `仅局域网热点已开启\nSSID：${ssid}\n密码：${pass}\n连接后回到“开服”，把主机 IP 给另一台`;
    showToast('本地热点已开启');
  } else {
    el.textContent = '热点：' + (error || '启动失败');
    showToast('本地热点失败：' + (error || ''), true);
  }
};

window.__nativeDiscoveryResult = function (ok, ip, port, error) {
  clearInterval(LAN.discoverTimer);
  const st = $('#lanDiscoverStatus');
  if (ok) {
    if (st) st.textContent = `发现主机 ${ip}:${port}`;
    $('#lanJoinAddr').value = `${ip}:${port}`;
    showToast(`发现主机 ${ip}:${port}，正在加入`);
    lanJoin();
  } else {
    if (st) st.textContent = error || '未发现主机';
    showToast(error || '未发现主机', true);
  }
};

const BT_LAN = {
  role: null, connected: false, requests: [],
  pending: new Map(),
};

window.__nativeBtResult = function (id, body) {
  const p = BT_LAN.pending.get(String(id));
  if (!p) return;
  BT_LAN.pending.delete(String(id));
  clearTimeout(p.timer);
  p.resolve(String(body || '{}'));
};

window.__nativeBtStatus = function (connected, error) {
  BT_LAN.connected = !!connected;
  if (connected) {
    if (typeof btOnConnected === 'function') btOnConnected();
  } else if (error) {
    showToast('蓝牙：' + error, true);
  }
};

function btBridge() { return !!(window.Android && typeof window.Android.btHostStart === 'function'); }

function btRequest(body) {
  return new Promise((resolve, reject) => {
    if (!BT_LAN.connected) { reject(new Error('蓝牙未连接')); return; }
    const id = 'bt' + Date.now().toString(36) + Math.random().toString(36).slice(2, 5);
    const timer = setTimeout(() => { BT_LAN.pending.delete(id); reject(new Error('蓝牙响应超时')); }, 15000);
    BT_LAN.pending.set(id, { resolve, reject, timer });
    try { window.Android.btRequest(id, JSON.stringify(body)); }
    catch (e) { clearTimeout(timer); BT_LAN.pending.delete(id); reject(e); }
  }).then((text) => {
    try { return JSON.parse(text); } catch (e) { throw new Error('蓝牙返回格式错误'); }
  });
}

function btPoll() {
  if (!window.Android || typeof window.Android.btPoll !== 'function') return [];
  try {
    const arr = JSON.parse(window.Android.btPoll() || '[]');
    return arr.map((x) => typeof x === 'string' ? JSON.parse(x) : x).filter(Boolean);
  } catch (e) { return []; }
}

function btReply(id, body) {
  try { window.Android.btReply(id, JSON.stringify(body)); } catch (e) {}
}

function btStop() {
  try { window.Android.btStop(); } catch (e) {}
  BT_LAN.role = null; BT_LAN.connected = false; BT_LAN.requests = []; BT_LAN.pending.clear();
}

/* ---------------- 平台能力检测（APK / EXE / 浏览器） ---------------- */
/* ---------------- 平台能力检测（APK / EXE / 浏览器） ---------------- */
const EXE_NATIVE = (() => {
  try {
    if (window.YiganNative && window.YiganNative.isExe) return window.YiganNative;
  } catch (e) { /* ignore */ }
  return null;
})();

const PLATFORM = (() => {
  if (EXE_NATIVE) return 'exe';
  if (window.Android && typeof window.Android.lanStart === 'function') return 'apk';
  return 'web';
})();

const CAPS = (() => {
  const native = !!(window.Android && typeof window.Android.lanStart === 'function');
  const exe = !!EXE_NATIVE;
  const btNative = !!(window.Android && typeof window.Android.btHostStart === 'function');
  const discoverNative = !!(window.Android && typeof window.Android.discoverHost === 'function');
  // ADB 隧道：EXE 用 adb forward/reverse 把 127.0.0.1:8765 接到手机，走 USB 线不经过 Wi-Fi
  let adbFound = false, adbDevices = 0;
  if (exe) {
    try {
      const st = window.YiganNative.adb ? window.YiganNative.adb() : {};
      adbFound = !!st.adbFound;
      adbDevices = st.devices || 0;
    } catch (e) { adbFound = false; }
  }
  // 1.4.36 起上游已移除 USB 裸数据接口，这里同步移除，不再对外宣称可用
  return {
    platform: PLATFORM,
    exe,
    lan: native,
    cross: typeof window.Peer === 'function',
    discover: discoverNative,
    bt: btNative,
    adb: !!(exe && adbFound),
    adbDevices,
  };
})();

/* 1.4.37 上游误删了这个定义（多处仍在调用），这里补回来，否则 updateLanUI/lanJoin 全部抛错。 */
function webLanEnabled() { const cb = document.getElementById('lanWebMode'); return !!(cb && cb.checked); }

function exeVersion() {
  try {
    if (EXE_NATIVE && EXE_NATIVE.version) return EXE_NATIVE.version;
  } catch (e) { /* ignore */ }
  return '';
}

function platformTag() {
  if (CAPS.exe) return 'EXE ' + (exeVersion() || APP_VERSION);
  if (CAPS.platform === 'apk') return 'APK ' + APP_VERSION;
  return 'WEB ' + APP_VERSION;
}

/* 1.4.36 起 USB 裸数据接口已移除；「局域网 / USB 网络共享 / 热点」统一走
   主机 IP 直连的 HTTP 通道，不再有独立协议项。 */
const PROTOCOLS = {
  cross: { label: '跨端联机', web: true, kind: 'peer' },
  lan: { label: '局域网 / USB 网络共享 / 热点', web: false, kind: 'http' },
  bt: { label: '蓝牙', web: false, kind: 'bt' },
  adb: { label: 'USB-C ADB 隧道', web: false, kind: 'adb' },
};

/* 网卡类型提示：USB 网络共享在 Windows 上表现为一张 usb 类网卡。 */
const ADAPTER_HINTS = {
  usbnet: { adapter: 'usb', miss: '未检测到 USB 网络共享网卡：请先在手机开启「USB 网络共享」，插好数据线。' },
};

function protocolSupported(p) {
  switch (p) {
    case 'cross': return CAPS.cross;
    case 'lan': return CAPS.lan;
    case 'bt': return CAPS.bt;
    case 'adb': return CAPS.adb;
    default: return false;
  }
}

function protocolReason(p) {
  switch (p) {
    case 'bt':
      if (CAPS.bt) return '';
      return CAPS.exe ? '蓝牙需要 Windows 蓝牙适配器与已配对设备' : '蓝牙需要 APK 或 EXE 原生通道';
    case 'adb':
      if (CAPS.adb) return '';
      if (!CAPS.exe) return 'ADB 隧道需要 EXE';
      return '未找到 adb.exe 或手机：请安装 Android Platform Tools 并开启 USB 调试';
    case 'cross': return CAPS.cross ? '' : 'PeerJS 未加载，无法跨端联机';
    case 'lan':
      if (CAPS.lan) return '';
      return '浏览器版只能用跨端联机';
    default: return '未知联机方式';
  }
}

function adapterHint(proto) {
  const d = ADAPTER_HINTS[proto];
  if (!d || !EXE_NATIVE) return '';
  let info;
  try { info = EXE_NATIVE.adapters(proto); } catch (e) { return ''; }
  const list = (info && info.adapters) || [];
  const hit = list.filter((a) => a.kind === d.adapter);
  if (!hit.length) return d.miss;
  return '使用网卡：' + hit.map((a) => a.label + ' ' + a.ip).join('、');
}

function exeAdapters() {
  if (!EXE_NATIVE) return [];
  try {
    const info = EXE_NATIVE.adapters('');
    return (info && info.adapters) || [];
  } catch (e) { return []; }
}

/* 蓝牙：APK 用 RFCOMM，EXE 用 Windows 蓝牙 RFCOMM，同一帧格式
   （4 字节大端长度 + UTF-8 JSON），因此两边可以直接互通。 */
function btSupported() { return !!(window.Android && typeof window.Android.btHostStart === 'function'); }
function lanClientName(id) {
  const c = LAN.clients.get(id);
  return c ? c.name : (id === 'host' ? '房主' : '玩家');
}

function lanSeatName(seat) {
  const list = LAN.controllers[seat] || [];
  return list.map(lanClientName).join(' / ') || (seat === 0 ? 'P1' : 'P2');
}

function lanInitRoom() {
  LAN.clients = new Map();
  LAN.clients.set('host', { id: 'host', name: '房主', isHost: true });
  LAN.controllers = { 0: ['host'], 1: [] };
  LAN.turnNo = { 0: -1, 1: -1 };
  LAN.grabLocked = { 0: false, 1: false };
  LAN.hostSeat = 0;
  LAN.clientId = 'host';
  LAN.started = false;
  LAN.mode = S.mode;
  LAN.strategy = 'rotation';
  LAN.pending = [];
  LAN.room = null;
  LAN.shownPending = '';
  LAN.seatRule = 2;
}

function lanAddClient(id, name, isHost = false) {
  if (!id) id = 'guest-' + Math.random().toString(36).slice(2, 8);
  LAN.clients.set(id, { id, name: String(name || '玩家').slice(0, 12), isHost });
  if (!LAN.started) {
    if (!LAN.controllers[1].length) LAN.controllers[1] = [id];
    else if (!LAN.controllers[0].length) LAN.controllers[0] = [id];
  }
  return id;
}

function lanSeatOfClient(id) {
  if (!id) return -1;
  const ctrls = LAN.role === 'guest' && LAN.room ? LAN.room.controllers : LAN.controllers;
  for (let s = 0; s < 2; s++) if ((ctrls[s] || []).includes(id)) return s;
  return -1;
}

function lanControllerOfSeat(seat) {
  const ctrls = LAN.role === 'guest' && LAN.room ? LAN.room.controllers : LAN.controllers;
  return (ctrls[seat] || [])[0] || null;
}

function lanAssignClient(id, seat) {
  if (!LAN.clients.has(id)) return false;
  const prev = lanSeatOfClient(id);
  const target = lanControllerOfSeat(seat);
  if (seat !== 0 && seat !== 1) {
    LAN.controllers[0] = LAN.controllers[0].filter((x) => x !== id);
    LAN.controllers[1] = LAN.controllers[1].filter((x) => x !== id);
  } else {
    // A seated player changing seat swaps with the target occupant.
    if (prev >= 0 && prev !== seat && target && target !== id) {
      LAN.controllers[prev] = [target];
    } else if (prev >= 0 && prev !== seat) {
      LAN.controllers[prev] = [];
    }
    LAN.controllers[0] = LAN.controllers[0].filter((x) => x !== id);
    LAN.controllers[1] = LAN.controllers[1].filter((x) => x !== id);
    LAN.controllers[seat] = [id];
  }
  if (id === 'host') LAN.hostSeat = seat === 0 || seat === 1 ? seat : null;
  return true;
}

function lanSpectators() {
  const seated = new Set([...(LAN.controllers[0] || []), ...(LAN.controllers[1] || [])]);
  return [...LAN.clients.keys()].filter((id) => !seated.has(id));
}

function lanRefreshSeatNames() {
  if (!G) return;
  for (let s = 0; s < 2; s++) {
    const t = trusteeAt(s);
    const cid = lanControllerOfSeat(s);
    const nm = t && t.active
      ? (t.label || trusteeChoiceLabel(t.choice))
      : (cid && LAN.clients.get(cid) ? LAN.clients.get(cid).name : '空座');
    if (G.players[s]) G.players[s].name = nm;
    if (G.players[s]) G.players[s].isAI = isAI(s);
    if (G.seatNames && G.seatNames[s]) G.seatNames[s] = nm;
  }
  G.opponent = seatsOpponent(G.seats);
}

function lanClientMayAuto(seat) {
  const t = trusteeAt(seat);
  return !!(t && t.active && t.owner === localNetId());
}

function localNetId() {
  if (!G || !G.net) return 'local';
  return G.net.role === 'host' ? 'host' : (G.net.clientId || 'guest');
}

function lanRequestRoomAction(action) {
  if (!G || !G.net) return Promise.resolve({ ok: false, error: '未连接房间' });
  if (G.net.role === 'host') {
    const res = lanHandleRoomAction('host', action);
    if (!res.ok) showToast(res.error || '房间操作失败', true);
    updateRoomUI();
    maybePromptPending();
    return Promise.resolve(res);
  }
  return lanPost({ action }).then((res) => {
    handleLanGuestResponse(res);
    if (!res.ok) showToast(res.error || '房间操作失败', true);
    updateRoomUI();
    maybePromptPending();
    return res;
  }).catch((e) => {
    showToast('房间操作失败：' + (e && e.message ? e.message : e), true);
    return { ok: false, error: String(e) };
  });
}


function lanActiveClient(seat) {
  const list = LAN.controllers[seat] || [];
  if (!list.length) return null;
  if (LAN.strategy === 'grab') return LAN.grabLocked[seat] ? null : '*';
  const n = Math.max(0, LAN.turnNo[seat] || 0);
  return list[n % list.length];
}

function lanCanAct(id, seat) {
  if (!id || !(LAN.controllers[seat] || []).includes(id)) return false;
  if (LAN.strategy === 'grab') return !LAN.grabLocked[seat];
  return lanActiveClient(seat) === id;
}

function lanBeginTurn(seat) {
  LAN.turnNo[seat] = (LAN.turnNo[seat] ?? -1) + 1;
  LAN.grabLocked[seat] = false;
}

function lanRoomInfo() {
  if (!LAN.role) return null;
  return {
    mode: LAN.mode,
    strategy: LAN.strategy,
    started: LAN.started,
    hostSeat: LAN.hostSeat,
    controllers: { 0: [...LAN.controllers[0]], 1: [...LAN.controllers[1]] },
    clients: [...LAN.clients.values()].map((c) => ({ id: c.id, name: c.name, isHost: !!c.isHost })),
    active: { 0: lanActiveClient(0), 1: lanActiveClient(1) },
    grabLocked: { ...LAN.grabLocked },
    seatRule: LAN.seatRule,
    spectators: lanSpectators(),
    pending: (LAN.pending || []).map((x) => ({ ...x })),
    sandbox: { enabled: LAN.sandboxEnabled !== false, perTurn: LAN.sandboxPerTurn, perShot: LAN.sandboxPerShot },
  };
}

function lanBridge() {
  return !!(window.Android && typeof window.Android.lanStart === 'function');
}

function lanSwitchTab(name) {
  $$('#lanTabs button').forEach((b) => b.classList.toggle('active', b.dataset.lanTab === name));
  $$('.lan-scroll [data-lan-pane]').forEach((sec) => { sec.hidden = sec.dataset.lanPane !== name; });
}

function lanStatus(el, text, tone = '') {
  const node = $(el);
  if (!node) return;
  node.textContent = text;
  node.className = 'lan-status ' + tone;
}

function syncLanSandbox() {
  const en = $('#lanSandboxEnabled'); if (!en) return;
  const turn = $('#lanSandboxTurn'); const shot = $('#lanSandboxShot');
  if (!turn || !shot) return;
  const prevShot = parseInt(shot.value, 10) || LAN.sandboxPerShot || 3;
  LAN.sandboxEnabled = en.value !== '0';
  LAN.sandboxPerTurn = clamp(parseInt(turn.value, 10) || 0, 0, 5);
  const maxShot = Math.max(1, LAN.sandboxPerTurn);
  shot.innerHTML = Array.from({ length: maxShot }, (_, i) => `<option>${i + 1}</option>`).join('');
  LAN.sandboxPerShot = clamp(prevShot || Math.min(3, maxShot), 1, maxShot);
  shot.value = String(LAN.sandboxPerShot);
  const note = $('#lanSandboxNote');
  if (note) note.textContent = LAN.sandboxEnabled
    ? `房主配置：每回合 ${LAN.sandboxPerTurn} 次 / 每杆最多 ${LAN.sandboxPerShot} 次`
    : '房主已关闭沙箱';
}

function renderLanSandbox() {
  const en = $('#lanSandboxEnabled'); if (!en) return;
  en.value = LAN.sandboxEnabled === false ? '0' : '1';
  $('#lanSandboxTurn').value = String(LAN.sandboxPerTurn);
  const maxShot = Math.max(1, LAN.sandboxPerTurn);
  $('#lanSandboxShot').innerHTML = Array.from({ length: maxShot }, (_, i) => `<option>${i + 1}</option>`).join('');
  $('#lanSandboxShot').value = String(clamp(LAN.sandboxPerShot, 1, maxShot));
  en.disabled = !!LAN.role || !!LAN.hostRunning;
  $('#lanSandboxTurn').disabled = !!LAN.role || !!LAN.hostRunning;
  $('#lanSandboxShot').disabled = !!LAN.role || !!LAN.hostRunning;
  syncLanSandbox();
}

function updateLanUI() {
  const hostBtn = $('#lanHostBtn');
  const webHostBtn = $('#lanWebHostBtn');
  const addr = $('#lanAddress');
  const hostNew = $('#lanHostNew');
  const leave = $('#lanLeave');
  if (!hostBtn) return;
  const native = lanBridge();
  const webMode = webLanEnabled() || !native;
  const toggle = $('#lanWebMode');
  if (toggle) {
    if (!native) { toggle.checked = true; toggle.disabled = true; toggle.closest('.lan-web-toggle').classList.add('disabled'); }
    else toggle.disabled = !!LAN.hostRunning || !!LAN.role;
  }
  const portRow = $('#lanPortRow');
  const webRow = $('#lanWebHostRow');
  if (portRow) portRow.hidden = webMode;
  if (webRow) webRow.hidden = !webMode;
  if (hostBtn) { hostBtn.disabled = !!LAN.hostRunning; hostBtn.textContent = LAN.hostRunning ? '运行中' : '开启服务器'; }
  if (webHostBtn) { webHostBtn.disabled = !!LAN.hostRunning; webHostBtn.textContent = LAN.hostRunning ? '配对码已生成' : '生成配对码'; }
  if (hostNew) hostNew.hidden = !(G && G.net && G.net.role === 'host');
  if (leave) leave.hidden = !(LAN.role || LAN.hostRunning);

  const title = $('#lanTitle');
  if (title) title.textContent = LAN.bt ? '蓝牙联机' : (webMode ? '跨端联机' : '局域网联机');
  const protoName = $('#lanProtoName');
  if (protoName) protoName.textContent = LAN.bt ? '蓝牙 RFCOMM' : (webMode ? 'PeerJS 配对码' : '主机 IP 直连');

  if (LAN.hostRunning) {
    if (LAN.bt) {
      lanStatus('#lanHostStatus', LAN.connected ? `已连接：${LAN.guestName}` : '等待蓝牙连接…', LAN.connected ? 'ok' : '');
    } else if (LAN.connected) lanStatus('#lanHostStatus', `已连接：${LAN.guestName}`, 'ok');
    else lanStatus('#lanHostStatus', webMode ? '等待另一台设备输入配对码…' : '等待玩家加入…', '');
    if (LAN.bt) {
      addr.textContent = '蓝牙 RFCOMM 通道\n已配对设备可直接加入';
    } else if (LAN.web) {
      addr.textContent = LAN.code ? `配对码：${LAN.code}
在另一台设备选“跨端联机”并输入此码` : '正在生成配对码…';
    } else {
      const lines = LAN.ips.length ? LAN.ips.map((ip) => `${ip}:${LAN.port}`).join('\n') : '未检测到局域网 IP\n请确认 Wi-Fi 已连接';
      addr.textContent = lines + `\n房主模式：${modeName(S.mode)}`;
    }
    addr.style.whiteSpace = 'pre-line';
  } else {
    lanStatus('#lanHostStatus', webMode ? '未开启 · 跨端联机' : '未开启', '');
    addr.textContent = '—';
    addr.style.whiteSpace = '';
  }
  const joinLabel = $('#lanJoinLabel');
  const joinAddr = $('#lanJoinAddr');
  if (joinLabel) joinLabel.textContent = webMode ? '配对码' : '主机地址';
  if (joinAddr) joinAddr.placeholder = webMode ? 'ABC123' : '192.168.1.10:8765';
  const joinBtn = $('#lanJoinBtn');
  if (joinBtn) {
    joinBtn.disabled = LAN.connecting || (G && G.net && G.net.role === 'guest');
    joinBtn.textContent = LAN.connecting ? '连接中…' : (webMode ? '加入配对码' : '连接服务器');
  }
  if (G && G.net && G.net.role === 'guest' && LAN.connected) {
    lanStatus('#lanJoinStatus', LAN.bt ? '已连接 · 蓝牙' : (LAN.web ? `已连接 · 配对码 ${LAN.code}` : `已连接 ${LAN.hostUrl.replace('http://', '')}`), 'ok');
  }
  const badge = $('#roomBadge');
  if (badge) {
    if (LAN.hostRunning) {
      badge.hidden = false;
      badge.textContent = LAN.bt ? `蓝牙房 · ${modeName(S.mode)}` : (LAN.web ? `房间 ${LAN.code} · ${modeName(S.mode)}` : `${(LAN.ips[0] || '本机')}:${LAN.port} · ${modeName(S.mode)}`);
    } else if (G && G.net && G.net.role === 'guest') {
      badge.hidden = false;
      badge.textContent = LAN.bt ? '蓝牙已加入' : (LAN.web ? `已加入 ${LAN.code}` : `已加入 ${LAN.hostUrl.replace('http://', '')}`);
    } else badge.hidden = true;
  }
}function openBtModal() {
  if (!btBridge()) { showToast('蓝牙联机仅在 APK 内可用', true); return; }
  const st = $('#btStatus');
  if (st) st.textContent = '未连接';
  openModal('btModal');
  refreshBtDevices();
}

function refreshBtDevices() {
  const sel = $('#btDevices');
  if (!sel) return;
  let list = [];
  try { list = JSON.parse(window.Android.btBonded ? window.Android.btBonded() : '[]'); } catch (e) {}
  sel.innerHTML = list.map((d) => `<option value="${esc(d.address)}">${esc(d.name)} · ${esc(d.address)}</option>`).join('');
  if (!list.length) sel.innerHTML = '<option value="">没有已配对手机，请先在系统蓝牙里配对另一台手机（不是手表）</option>';
}

async function btHostStart() {
  if (!btBridge()) return;
  let r = {};
  try { r = JSON.parse(window.Android.btHostStart()); } catch (e) { r = { ok: false, error: String(e) }; }
  if (!r.ok) { $('#btStatus').textContent = '开房失败：' + (r.error || '未知'); showToast('蓝牙开房失败', true); return; }
  BT_LAN.role = 'host';
  LAN.bt = true;
  LAN.role = 'host';
  LAN.hostRunning = true;
  LAN.connected = false;
  LAN.web = false;
  LAN.version = 0;
  LAN.events = [];
  LAN.lastShotV = 0;
  LAN.hostUrl = 'bt://';
  LAN.port = 0;
  lanInitRoom();
  $('#btStatus').textContent = '等待蓝牙连接…';
  clearInterval(LAN.hostTimer);
  LAN.hostTimer = setInterval(lanPollHost, 80);
}

async function btOnConnected() {
  if (BT_LAN.role === 'host') {
    LAN.connected = true;
    const st = $('#btStatus');
    if (st) st.textContent = '已连接，等待客户端加入';
  } else if (BT_LAN.role === 'guest' && !LAN.connected && !BT_LAN.joining) {
    await btFinishJoin();
  }
}

async function btFinishJoin() {
  if (!BT_LAN.connected || BT_LAN.joining) return;
  BT_LAN.joining = true;
  try {
    const name = ($('#lanJoinName').value || '蓝牙玩家').trim().slice(0, 12) || '蓝牙玩家';
    const clientId = 'c-' + Math.random().toString(36).slice(2, 10);
    const res = await lanPost({ join: true, name, clientId, appVersion: APP_VERSION, netVersion: LAN_NET_VERSION });
    if (!res.state) throw new Error('房主没有返回对局：' + JSON.stringify(res).slice(0, 220));
    hideWelcome();
    closeAllModals();
    paused = false;
    newGame({ mode: res.state.mode || S.mode, opponent: 'lan', silent: true });
    G.net = {
      role: 'guest', localPlayer: Number.isFinite(Number(res.player)) ? Number(res.player) : 1,
      clientId: res.clientId || ('c-' + Math.random().toString(36).slice(2, 10)), spectator: res.player === -1,
      connected: true, pendingShot: false, hostUrl: 'bt://', stateTimer: 0,
    };
    LAN.room = res.room || null;
    if (res.room) { LAN.seatRule = res.room.seatRule ?? LAN.seatRule; LAN.pending = Array.isArray(res.room.pending) ? res.room.pending : []; }
    LAN.role = 'guest';
    LAN.connected = true;
    LAN.version = res.version || 0;
    LAN.events = [];
    LAN.lastShotV = 0;
    LAN.failures = 0;
    applyLanState(res.state);
    updateHUD();
    clearTimeout(LAN.guestTimer);
    LAN.guestTimer = setTimeout(lanGuestPoll, 250);
    showToast('已通过蓝牙加入');
    if (res.versionMismatch) showVersionWarning({ hostVersion: res.hostVersion, clientVersion: res.clientVersion || APP_VERSION, hostNetVersion: res.hostNetVersion, clientNetVersion: res.clientNetVersion });
  } catch (e) {
    showToast('蓝牙连接失败：确认对方已点“作为房主”，并选的是另一台手机；' + (e && e.message ? e.message : e), true);
  } finally {
    BT_LAN.joining = false;
  }
}

async function btJoin() {
  if (!btBridge()) return;
  const address = $('#btDevices').value;
  if (!address) { showToast('先选择已配对的另一台手机，不是手表/耳机', true); return; }
  BT_LAN.role = 'guest';
  LAN.bt = true;
  LAN.hostUrl = 'bt://';
  LAN.role = 'guest';
  const r = window.Android.btConnect(address);
  let obj = {};
  try { obj = JSON.parse(r); } catch (e) {}
  if (!obj.ok) { showToast(obj.error || '蓝牙连接失败', true); return; }
  $('#btStatus').textContent = '正在连接蓝牙…';
}

function openProtocolModal() {
  if (!G) return;
  if (G.net) { openLanModal(G.net.role === 'host' ? 'host' : 'join'); return; }
  $$('#protocolModal [data-proto]').forEach((b) => {
    const p = b.dataset.proto;
    const ok = protocolSupported(p);
    b.classList.toggle('disabled', !ok);
    b.disabled = !ok;
    b.classList.toggle('ok', ok);
    let tag = b.querySelector('.tag');
    if (!ok) {
      const reason = protocolReason(p);
      if (!tag) {
        tag = document.createElement('span');
        tag.className = 'tag';
        b.appendChild(tag);
      }
      tag.textContent = reason;
      b.title = reason;
    } else if (tag) {
      tag.remove();
      b.title = '';
    }
  });
  const note = $('#protocolNote');
  if (note) {
    const tips = [];
    if (CAPS.exe) {
      tips.push('EXE 版内置全部通道；局域网 / USB 网络共享 / 热点可与 APK 互通。');
    } else if (CAPS.platform === 'apk') {
      tips.push('APK 版支持局域网、USB 网络共享、热点与蓝牙。');
    } else {
      tips.push('HTML 版只能用跨端联机；局域网 / USB / 热点 / 蓝牙需要 APK 或 EXE。');
    }
    if (CAPS.exe && !CAPS.bt) tips.push('未检测到可用蓝牙适配器，蓝牙联机不可用。');
    note.textContent = tips.join(' ');
  }
  openModal('protocolModal');
}function chooseProtocol(p) {
  if (!protocolSupported(p)) {
    showToast(protocolReason(p) || '该通道不可用', true);
    return;
  }
  if (p === 'bt') { closeModal('protocolModal'); openBtModal(); return; }
  if (p === 'adb') { closeModal('protocolModal'); openAdbModal(); return; }
  const cb = $('#lanWebMode');
  if (cb) { cb.checked = p === 'cross'; cb.disabled = false; }
  LAN.web = p === 'cross';
  LAN.proto = p;
  closeModal('protocolModal');
  openLanModal('host');
  updateLanUI();
}function openLanModal(tab) {
  if (!G) return;
  if (G.net) tab = G.net.role === 'host' ? 'host' : 'join';
  lanSwitchTab(tab || 'host');
  openModal('lanModal');
  updateLanUI();
}

async function lanStartHost() {
  if (LAN.hostRunning) return;
  const useWeb = webLanEnabled() || !lanBridge();
  if (useWeb) {
    if (!webLanSupported()) { lanStatus('#lanHostStatus', 'PeerJS 未加载，无法跨端开服', 'bad'); return; }
    lanStatus('#lanHostStatus', '正在生成配对码…', '');
    try {
      const code = await webHostStart();
      LAN.role = 'host';
      LAN.hostRunning = true;
      LAN.web = true;
      LAN.port = 0;
      LAN.ips = [];
      LAN.connected = false;
      LAN.version = 0;
      LAN.events = [];
      LAN.lastShotV = 0;
      LAN.guestName = '远程玩家';
      LAN.code = code;
      lanInitRoom();
      clearInterval(LAN.hostTimer);
      LAN.hostTimer = setInterval(lanPollHost, 80);
      updateLanUI();
      showToast('配对码：' + code);
    } catch (e) {
      lanStatus('#lanHostStatus', '开服失败：' + (e && e.message ? e.message : e), 'bad');
    }
    return;
  }
  if (!lanBridge()) { showToast('当前环境不支持开服', true); return; }
  const input = $('#lanPort');
  const port = clamp(parseInt(input && input.value ? input.value : '8765', 10) || 8765, 1024, 65535);
  let result;
  try { result = JSON.parse(window.Android.lanStart(port)); }
  catch (e) { result = { ok: false, error: String(e) }; }
  if (!result || !result.ok) {
    lanStatus('#lanHostStatus', '开服失败：' + ((result && result.error) || '端口被占用'), 'bad');
    return;
  }
  LAN.role = 'host';
  LAN.hostRunning = true;
  LAN.web = false;
  LAN.port = result.port || port;
  LAN.ips = Array.isArray(result.ips) ? result.ips : [];
  LAN.connected = false;
  LAN.version = 0;
  LAN.events = [];
  LAN.lastShotV = 0;
  LAN.guestName = '远程玩家';
  lanInitRoom();
  clearInterval(LAN.hostTimer);
  LAN.hostTimer = setInterval(lanPollHost, 80);
  updateLanUI();
}

function lanPollHost() {
  if (!LAN.hostRunning) return;
  let requests;
  if (LAN.bt) {
    requests = btPoll();
  } else if (LAN.web) {
    requests = WEB_LAN.requests.splice(0);
  } else {
    if (!lanBridge()) return;
    let raw = '[]';
    try { raw = window.Android.lanPoll() || '[]'; } catch (e) { return; }
    try { requests = JSON.parse(raw); } catch (e) { return; }
  }
  if (!Array.isArray(requests)) return;
  for (const req of requests) {
    let body = {};
    if (req && typeof req.body === 'string') {
      try { body = JSON.parse(req.body || '{}'); } catch (e) { body = {}; }
    } else if (req && req.body && typeof req.body === 'object') {
      body = req.body;
    }
    let response;
    try { response = lanHandleHostRequest(body); }
    catch (e) { response = { ok: false, error: e && e.message ? e.message : 'host error' }; }
    if (body && body.clientId && LAN.clients && LAN.clients.has(body.clientId)) {
      response = { ...response, room: lanRoomInfo(), player: lanSeatOfClient(body.clientId) };
    }
    if (LAN.pending && LAN.pending.length) maybePromptPending();
    updateRoomUI();
    try {
      if (LAN.bt) {
        btReply(req.id, response);
      } else if (LAN.web) {
        const c = (req && req.conn) || WEB_LAN.conn;
        if (c) c.send({ t: 'res', id: String(req.id), body: JSON.stringify(response) });
      } else {
        window.Android.lanReply(req.id, JSON.stringify(response));
      }
    } catch (e) { /* ignore */ }
  }
}

function showVersionWarning(info) {
  const el = $('#versionWarnText');
  if (!el) return;
  const hostV = info.hostVersion || '未知';
  const clientV = info.clientVersion || '未上报';
  el.textContent = `房主版本：${hostV}\n客户端版本：${clientV}\n\n版本不一致，可能出现兼容性问题；建议双方更新到同一版本。可以继续联机。`;
  openModal('versionWarnModal');
}

function lanClientMayAct(clientId, seat) {
  if (!clientId || !G) return false;
  const t = trusteeAt(seat);
  if (t && t.active) return t.owner === clientId;
  return lanControllerOfSeat(seat) === clientId;
}

function lanMayTrustee(clientId) {
  if (clientId === 'host') return true;
  return (LAN.seatRule || 0) >= 1 && lanSeatOfClient(clientId) >= 0;
}

function lanMayArrange(clientId) {
  if (clientId === 'host') return true;
  return (LAN.seatRule || 0) >= 2 && lanSeatOfClient(clientId) >= 0;
}

function lanMayCancelTrustee(clientId, seat) {
  if (clientId === 'host') return true;
  const t = trusteeAt(seat);
  if (t && t.active && t.owner === clientId) return true;
  return lanControllerOfSeat(seat) === clientId;
}

function lanTrusteeSeatConfig(choice, base, owner) {
  if (choice.startsWith('llm:')) {
    const id = choice.slice(4);
    if (owner === 'host' && !(S.aiProfiles || []).some((p) => p.id === id)) return null;
    return { ...base, type: 'ai', aiId: id, thinkLevel: 'low' };
  }
  return trusteeSeatForChoice(choice, base);
}

function lanSetTrusteeHost(seat, choice, owner, label) {
  if (!G || (seat !== 0 && seat !== 1)) return false;
  const existing = trusteeAt(seat);
  const base = existing && existing.active ? existing.originalSeat : G.seats[seat];
  if (!base) return false;
  const cfg = lanTrusteeSeatConfig(choice, base, owner);
  if (!cfg) return false;
  clearTimeout(aiTimer);
  aiToken++;
  G.aiThinking = false;
  G.aiPlan = null;
  G.aiRetry = 0;
  G.trustees[seat] = { active: true, choice, owner, seatIndex: seat, originalSeat: { ...base }, label: label || trusteeChoiceLabel(choice) };
  G.seats[seat] = cfg;
  G.seatNames = computeSeatNames(G.seats);
  if (!label) G.trustees[seat].label = trusteeChoiceLabel(choice);
  lanRefreshSeatNames();
  G.players[seat].isAI = true;
  G.lastShownTurn = null;
  updateHUD();
  lanQueueEvent({ type: 'state', state: gameSnapshot() });
  updateLanUI();
  if (owner === 'host' && !paused) maybeAi();
  return true;
}

function lanClearTrusteeHost(seat) {
  const t = trusteeAt(seat);
  if (!G || !t || !t.active) return false;
  clearTimeout(aiTimer);
  aiToken++;
  G.aiThinking = false;
  G.aiPlan = null;
  G.aiRetry = 0;
  G.trustees[seat] = null;
  G.seats[seat] = { ...t.originalSeat };
  G.seatNames = computeSeatNames(G.seats);
  lanRefreshSeatNames();
  G.players[seat].isAI = isAI(seat);
  G.lastShownTurn = null;
  updateHUD();
  lanQueueEvent({ type: 'state', state: gameSnapshot() });
  updateLanUI();
  if (!paused) maybeAi();
  return true;
}

function lanSetSeatHost(seat, clientId, empty = false) {
  if (!G || (seat !== 0 && seat !== 1)) return false;
  const prev = lanSeatOfClient(clientId);
  const targetClient = lanControllerOfSeat(seat);
  if (empty) {
    if (trusteeAt(seat)) lanClearTrusteeHost(seat);
    const old = lanControllerOfSeat(seat);
    if (old) LAN.controllers[seat] = [];
    if (old === 'host') G.net.localPlayer = lanSeatOfClient('host');
    G.net.spectator = G.net.localPlayer < 0;
    lanRefreshSeatNames();
    G.lastShownTurn = null;
    updateHUD();
    lanQueueEvent({ type: 'state', state: gameSnapshot() });
    return true;
  }
  if (!LAN.clients.has(clientId)) return false;
  if (prev >= 0 && prev !== seat && targetClient && targetClient !== clientId) {
    // Swapping two seated people keeps each player's score/group with them.
    const a = G.players[prev], b = G.players[seat];
    G.players[prev] = b; G.players[seat] = a;
  }
  if (trusteeAt(seat)) lanClearTrusteeHost(seat);
  if (prev >= 0 && prev !== seat && trusteeAt(prev)) lanClearTrusteeHost(prev);
  lanAssignClient(clientId, seat);
  for (let s = 0; s < 2; s++) {
    if (!(trusteeAt(s) && trusteeAt(s).active)) G.seats[s] = { ...(G.seats[s] || {}), type: 'human', thinkLevel: 'none' };
  }
  G.net.localPlayer = lanSeatOfClient('host');
  G.net.spectator = G.net.localPlayer < 0;
  lanRefreshSeatNames();
  G.lastShownTurn = null;
  updateHUD();
  lanQueueEvent({ type: 'state', state: gameSnapshot() });
  updateLanUI();
  if (!paused) maybeAi();
  return true;
}

function lanRequiredApprovals(seat, applicant) {
  const target = lanControllerOfSeat(seat) || 'host';
  if ((LAN.seatRule || 0) === 3) return [...new Set(['host', target])].filter((id) => id !== applicant);
  if ((LAN.seatRule || 0) === 4) return [target].filter((id) => id !== applicant);
  return [];
}

function lanSettlePending() {
  for (let i = (LAN.pending || []).length - 1; i >= 0; i--) {
    const p = LAN.pending[i];
    if (p.required.every((id) => (p.approvals || []).includes(id))) {
      LAN.pending.splice(i, 1);
      if (LAN.clients.has(p.clientId)) lanSetSeatHost(p.seat, p.clientId);
    }
  }
}

function lanHandleRoomAction(clientId, action) {
  if (!G || !LAN.clients.has(clientId)) return { ok: false, error: '房间成员不存在' };
  const type = action.type;
  if (type === 'trustee') {
    if (!lanMayTrustee(clientId)) return { ok: false, error: '当前规则不允许你托管' };
    const seat = Number(action.seat);
    if (seat !== 0 && seat !== 1) return { ok: false, error: '座位无效' };
    const choice = String(action.choice || '');
    const label = String(action.label || trusteeChoiceLabel(choice)).slice(0, 60);
    if (!lanSetTrusteeHost(seat, choice, clientId, label)) return { ok: false, error: '这个模型不能用于当前模式' };
    updateRoomUI();
    return { ok: true };
  }
  if (type === 'trustee-cancel') {
    const seat = Number(action.seat);
    if (seat !== 0 && seat !== 1) return { ok: false, error: '座位无效' };
    if (!lanMayCancelTrustee(clientId, seat)) return { ok: false, error: '你不能取消这个托管' };
    lanClearTrusteeHost(seat);
    updateRoomUI();
    return { ok: true };
  }
  if (type === 'seat' || type === 'empty-seat') {
    if (LAN.bt) return { ok: false, error: '蓝牙联机不能换人入座' };
    const seat = Number(action.seat);
    if (seat !== 0 && seat !== 1) return { ok: false, error: '座位无效' };
    if (type === 'empty-seat') {
      if (clientId !== 'host') return { ok: false, error: '只有房主可以清空座位' };
      lanSetSeatHost(seat, null, true);
      updateRoomUI();
      return { ok: true };
    }
    if (!lanMayArrange(clientId)) return { ok: false, error: '当前规则不允许你换座或邀请' };
    const targetId = action.targetId ? String(action.targetId) : clientId;
    if (!LAN.clients.has(targetId)) return { ok: false, error: '目标成员已离开' };
    if (!lanSetSeatHost(seat, targetId)) return { ok: false, error: '无法安排该成员' };
    updateRoomUI();
    return { ok: true };
  }
  if (type === 'sit-request') {
    if ((LAN.seatRule || 0) < 3) return { ok: false, error: '当前规则不能申请入座' };
    if (lanSeatOfClient(clientId) >= 0) return { ok: false, error: '你已经入座' };
    const seat = Number(action.seat);
    if (seat !== 0 && seat !== 1) return { ok: false, error: '座位无效' };
    if ((LAN.pending || []).some((p) => p.clientId === clientId && p.seat === seat)) return { ok: true };
    const p = {
      id: 'p' + Date.now().toString(36) + Math.random().toString(36).slice(2, 5),
      clientId, seat,
      required: lanRequiredApprovals(seat, clientId),
      approvals: [],
    };
    if (!p.required.length) {
      lanSetSeatHost(seat, clientId);
    } else {
      if (!Array.isArray(LAN.pending)) LAN.pending = [];
      LAN.pending.push(p);
    }
    updateRoomUI();
    return { ok: true, pending: p.required.length > 0 };
  }
  if (type === 'pending') {
    const p = (LAN.pending || []).find((x) => x.id === action.id);
    if (!p) return { ok: false, error: '申请已失效' };
    const required = p.required || [];
    if (clientId !== 'host' && !required.includes(clientId)) return { ok: false, error: '你不能处理这个申请' };
    if (action.approve) p.approvals = [...new Set([...(p.approvals || []), clientId])];
    else {
      LAN.pending = LAN.pending.filter((x) => x.id !== p.id);
      lanQueueEvent({ type: 'state', state: gameSnapshot() });
      updateRoomUI();
      return { ok: true, approved: false };
    }
    lanSettlePending();
    lanQueueEvent({ type: 'state', state: gameSnapshot() });
    updateRoomUI();
    return { ok: true, approved: true };
  }
  if (type === 'seat-rule') {
    if (LAN.bt) return { ok: false, error: '蓝牙联机不能修改入座规则' };
    if (clientId !== 'host') return { ok: false, error: '只有房主可以修改入座规则' };
    LAN.seatRule = clamp(parseInt(action.value, 10) || 0, 0, 4);
    lanQueueEvent({ type: 'state', state: gameSnapshot() });
    updateRoomUI();
    return { ok: true };
  }
  return { ok: false, error: '未知房间操作' };
}

function lanHandleHostRequest(body) {
  if (body.join) {
    const clientVersion = String(body.appVersion || '').trim();
    const clientNetVersion = String(body.netVersion || '').trim();
    if (clientNetVersion && clientNetVersion !== LAN_NET_VERSION) {
      return {
        ok: false,
        error: `联机协议不兼容：房主 ${LAN_NET_VERSION}，客户端 ${clientNetVersion}。请双方更新到同一版本。`,
        versionMismatch: true,
        hostNetVersion: LAN_NET_VERSION,
        clientNetVersion,
      };
    }
    const baseVersion = (v) => { const m = String(v || '').match(/^\d+\.\d+/); return m ? m[0] : ''; };
    const appBaseMismatch = !clientVersion || (baseVersion(clientVersion) !== baseVersion(APP_VERSION));
    const versionMismatch = appBaseMismatch;
    const name = String(body.name || '远程玩家').replace(/[<>]/g, '').slice(0, 12) || '远程玩家';
    const requestedId = String(body.clientId || '').trim().slice(0, 40);
    const clientId = requestedId && requestedId !== 'host' ? requestedId : ('c-' + Math.random().toString(36).slice(2, 10));
    LAN.guestName = name;
    LAN.connected = true;
    const existed = LAN.clients.has(clientId);
    if (!existed) lanAddClient(clientId, name, false);
    else if (LAN.clients.get(clientId)) LAN.clients.get(clientId).name = name;
    const firstJoin = !LAN.started;
    if (firstJoin) {
      if (!LAN.clients.has('host')) lanAddClient('host', '房主', true);
      if (!(LAN.controllers[0] || []).includes('host') && !lanSeatOfClient('host')) LAN.controllers[0] = ['host'];
      if (lanSeatOfClient(clientId) < 0 && !(LAN.controllers[1] || []).length) LAN.controllers[1] = [clientId];
      if (!G || !G.net || G.net.role !== 'host') lanHostStartMatch();
    } else {
      hideWelcome();
      closeAllModals();
      paused = false;
      lanRefreshSeatNames();
      updateHUD();
    }
    const snap = gameSnapshot();
    updateLanUI();
    showToast(`${name} 已加入房间`);
    if (versionMismatch) showVersionWarning({ hostVersion: APP_VERSION, clientVersion, hostNetVersion: LAN_NET_VERSION, clientNetVersion });
    return {
      ok: true, player: lanSeatOfClient(clientId), clientId, version: LAN.version, state: snap, events: [],
      room: lanRoomInfo(),
      versionMismatch, hostVersion: APP_VERSION, clientVersion,
      hostNetVersion: LAN_NET_VERSION, clientNetVersion,
    };
  }

  if (!G || !G.net || G.net.role !== 'host') return { ok: false, error: '房主尚未开始对局' };
  if (body.action && ['trustee','trustee-cancel','seat','empty-seat','sit-request','pending','seat-rule'].includes(body.action.type)) return lanHandleRoomAction(body.clientId, body.action);
  if (body.action && body.action.type === 'shot-start') {
    if (!lanClientMayAct(body.clientId, G.current)) return { ok: false, error: '还没轮到你' };
    if (G.phase === 'shooting') return { ok: false, error: '上一杆还没结束' };
    if (G.phase !== 'aim' && G.phase !== 'ballInHand') return { ok: false, error: '当前不能击球' };
    if (body.action.shotId && G.net.lastFinalShotId === body.action.shotId) return { ok: true, ignored: true };
    const a = body.action;
    if (G.ballInHand) {
      const cue = cueBall();
      const cx = Number(a.cue && a.cue.x);
      const cy = Number(a.cue && a.cue.y);
      if (cue && Number.isFinite(cx) && Number.isFinite(cy) && validCuePosition(cx, cy, cue)) {
        cue.active = true; cue.pocketed = false; cue.x = cx; cue.y = cy; cue.vx = 0; cue.vy = 0;
        G.ballInHand = false; G.phase = 'aim';
      }
    }
    if (G.phase !== 'aim') return { ok: false, error: '当前不能击球' };
    G.aimAngle = Number(a.angle) || 0;
    G.power = clamp(Number(a.power) || 0.5, 0.1, 1);
    G.fineDelta = 0;
    G.net.provisional = true;
    G.net.provisionalShotId = a.shotId || null;
    G.net.provisionalClient = body.clientId || 'guest';
    showSimNotice('演算中 · 最终以回合方结果为准');
    shoot(true);
    return { ok: true, provisional: true, version: LAN.version, events: lanEventsSince(body.since) };
  }
  if (body.action && body.action.type === 'shot-final') {
    const provisionalMatch = G.net.provisional && G.net.provisionalClient === body.clientId && (!body.action.shotId || !G.net.provisionalShotId || body.action.shotId === G.net.provisionalShotId);
    if (!lanClientMayAct(body.clientId, G.current) && !provisionalMatch) return { ok: false, error: '还没轮到你' };
    const snap = body.action.state;
    if (!snap || !Array.isArray(snap.balls)) return { ok: false, error: '最终状态无效' };
    const names = G.players.map((p) => p.name);
    G.net.provisional = false;
    G.net.provisionalShotId = null;
    G.net.provisionalClient = null;
    G.net.lastFinalShotId = body.action.shotId || G.net.lastFinalShotId;
    G.phase = 'aim';
    G.shotActive = false;
    hideSimNotice();
    applyLanState(snap);
    for (let i = 0; i < 2; i++) if (G.players[i] && names[i]) G.players[i].name = names[i];
    updateHUD();
    if (G.phase === 'over') showOver();
    lanQueueEvent({ type: 'state', state: gameSnapshot() });
    if (!paused) maybeAi();
    return { ok: true, version: LAN.version, events: lanEventsSince(body.since) };
  }
  if (body.action && body.action.type === 'shot') {
    if (!lanClientMayAct(body.clientId, G.current)) return { ok: false, error: '还没轮到你' };
    if (G.phase === 'shooting') return { ok: false, error: '上一杆还没结束' };
    if (G.phase !== 'aim' && G.phase !== 'ballInHand') return { ok: false, error: '当前不能击球' };
    const a = body.action;
    if (G.ballInHand) {
      const cue = cueBall();
      const cx = Number(a.cue && a.cue.x);
      const cy = Number(a.cue && a.cue.y);
      if (!cue || !Number.isFinite(cx) || !Number.isFinite(cy) || !validCuePosition(cx, cy, cue)) {
        return { ok: false, error: '自由球位置无效' };
      }
      cue.active = true; cue.pocketed = false;
      cue.x = cx; cue.y = cy; cue.vx = 0; cue.vy = 0;
      G.ballInHand = false;
      G.phase = 'aim';
    }
    G.aimAngle = Number(a.angle) || 0;
    G.power = clamp(Number(a.power) || 0.5, 0.1, 1);
    G.fineDelta = 0;
    shoot(true);
    return { ok: true, version: LAN.version, events: lanEventsSince(body.since) };
  }

  return { ok: true, version: LAN.version, events: lanEventsSince(body.since), state: body.wantState ? gameSnapshot() : undefined };
}

function lanEventsSince(since) {
  const s = Number(since) || 0;
  return LAN.events.filter((e) => e.v > s);
}

function lanQueueEvent(ev) {
  if (!LAN.role || LAN.role !== 'host') return;
  LAN.version++;
  ev.v = LAN.version;
  LAN.events.push(ev);
  if (LAN.events.length > 160) LAN.events.shift();
}

function gameSnapshot() {
  const phase = G.phase === 'shooting' ? 'aim' : G.phase;
  return {
    mode: G.mode,
    R: G.R,
    balls: G.balls.map((b) => ({
      id: b.id, num: b.num, type: b.type, x: b.x, y: b.y, vx: 0, vy: 0,
      active: b.active, pocketed: b.pocketed, colorName: b.colorName,
      value: b.value, spotX: b.spotX, spotY: b.spotY,
    })),
    seats: G.seats ? G.seats.map((s) => ({ ...s })) : undefined,
    trustees: Array.isArray(G.trustees) ? G.trustees.map((t) => t ? { ...t, originalSeat: t.originalSeat ? { ...t.originalSeat } : null } : null) : [null, null],
    players: G.players.map((p) => ({ name: p.name, isAI: false, group: p.group, score: p.score })),
    current: G.current,
    phase,
    winner: G.winner,
    overReason: G.overReason,
    breakShot: G.breakShot,
    openTable: G.openTable,
    ballInHand: G.ballInHand,
    snooker: G.snooker ? { ...G.snooker } : null,
    physics: { ...PHYS },
    sandbox: isLanGame()
      ? { enabled: LAN.sandboxEnabled !== false, perTurn: LAN.sandboxPerTurn, perShot: LAN.sandboxPerShot }
      : { enabled: S.sandboxEnabled !== false, perTurn: 5, perShot: 3 },
    log: G.log.slice(-10),
  };
}

function lanHostStartMatch() {
  hideWelcome();
  closeAllModals();
  paused = false;
  LAN.started = true;
  newGame({ mode: S.mode, opponent: 'lan', silent: true });
  G.seats = [{ type: 'human', difficulty: S.difficulty || 'normal', thinkLevel: 'none' }, { type: 'human', difficulty: S.difficulty || 'normal', thinkLevel: 'none' }];
  G.net = {
    role: 'host', localPlayer: lanSeatOfClient('host'),
    clientId: 'host', connected: LAN.clients.size > 1, pendingShot: false, stateTimer: 0,
  };
  LAN.role = 'host';
  LAN.connected = LAN.clients.size > 1;
  G.net.spectator = G.net.localPlayer < 0;
  lanRefreshSeatNames();
  lanQueueEvent({ type: 'state', state: gameSnapshot() });
  updateHUD();
  updateLanUI();
  const guestName = lanClientName((LAN.controllers[1] || [])[0] || '');
  showToast(guestName && guestName !== '玩家' ? `${guestName} 已加入，开始对局` : '对局已开始');
}


function lanHostRestart() {
  if (!LAN.hostRunning || !LAN.connected) {
    showToast('还没有玩家加入', true);
    return;
  }
  lanHostStartMatch();
}

function lanQueueStateSoon(delay = 420) {
  if (!G || !G.net || G.net.role !== 'host' || !G.net.connected || G.net.provisional) return;
  clearTimeout(G.net.stateTimer);
  G.net.stateTimer = setTimeout(() => {
    if (!G || !G.net || G.net.role !== 'host' || G.phase === 'shooting') return;
    lanQueueEvent({ type: 'state', state: gameSnapshot() });
  }, delay);
}

function lanAfterResolution() {
  if (G && G.net && G.net.role === 'host') lanQueueStateSoon();
}

function lanApplyPendingGuestState() {
  if (G && G.net && G.net.role === 'guest' && G.net.pendingState) {
    const snap = G.net.pendingState;
    G.net.pendingState = null;
    setTimeout(() => applyLanState(snap), 90);
  }
}

function applyLanState(snap) {
  if (!G || !G.net || !snap) return;
  if (G.phase === 'shooting' && snap.phase !== 'shooting') {
    G.net.pendingState = snap;
    return;
  }
  const net = G.net;
  const keepGuestAim = net.role === 'guest' && net.localPlayer >= 0 && G.current === net.localPlayer && G.phase === 'aim'
    && snap.current === net.localPlayer && (snap.phase || 'aim') === 'aim' && !snap.ballInHand;
  const guestAuto = net.role === 'guest';
  const oldAim = G.aimAngle, oldPower = G.power, oldFine = G.fineDelta;
  const oldMode = G.mode, oldR = G.R;
  G.mode = snap.mode || G.mode;
  G.R = snap.R || G.R;
  G.opponent = 'lan';
  G.seats = snap.seats ? snap.seats.map((s) => ({ ...s })) : [{ type: 'human', difficulty: 'normal', thinkLevel: 'none' }, { type: 'human', difficulty: 'normal', thinkLevel: 'none' }];
  G.trustees = Array.isArray(snap.trustees) ? snap.trustees.map((t) => t ? { ...t, originalSeat: t.originalSeat ? { ...t.originalSeat } : null } : null) : [null, null];
  G.balls = (snap.balls || []).map((b) => ({ ...b, vx: 0, vy: 0 }));
  G.balls.rackApexId = G.balls[0] ? G.balls[0].id : undefined;
  G.players = (snap.players || []).map((p) => ({ ...p, isAI: false }));
  G.current = snap.current === 1 ? 1 : 0;
  G.phase = snap.phase === 'shooting' ? 'aim' : (snap.phase || 'aim');
  G.winner = snap.winner === undefined ? null : snap.winner;
  G.overReason = snap.overReason || '';
  G.breakShot = !!snap.breakShot;
  G.openTable = !!snap.openTable;
  G.ballInHand = !!snap.ballInHand;
  G.freeBallDrag = false;
  G.snooker = snap.snooker ? { ...snap.snooker } : null;
  if (snap.physics) Object.assign(PHYS, snap.physics);
  if (snap.sandbox && net.role === 'guest') {
    LAN.sandboxEnabled = snap.sandbox.enabled !== false;
    LAN.sandboxPerTurn = clamp(Number(snap.sandbox.perTurn) || 5, 0, 5);
    LAN.sandboxPerShot = clamp(Number(snap.sandbox.perShot) || 3, 1, Math.max(1, LAN.sandboxPerTurn));
  }
  G.log = Array.isArray(snap.log) ? snap.log.slice(-10) : [];
  G.power = 0.1;
  G.fineDelta = 0;
  G.aiThinking = false;
  G.aiPlan = null;
  G.aimHint = null;
  G.pocketAnims = [];
  G.draggingCue = false;
  G.firstContact = null;
  G.pottedThisShot = [];
  G.resolvePending = false;
  net.connected = true;
  net.pendingShot = false;
  net.pendingState = null;
  net.applyingRemote = false;
  clearTimeout(net.pendingTimer);
  G.net = net;
  LAN.connected = true;
  LAN.failures = 0;
  if (G.mode !== oldMode || G.R !== oldR) tableCache = null;
  const cue = cueBall();
  if (cue) G.lastValidCue = { x: cue.x, y: cue.y };
  const targets = legalTargets();
  if (cue && cue.active && targets.length) {
    G.aimAngle = Math.atan2(targets[0].y - cue.y, targets[0].x - cue.x);
  }
  if (keepGuestAim) { G.aimAngle = oldAim; G.power = oldPower; G.fineDelta = oldFine; }
  updateHUD();
  updateLanUI();
  if (G.phase === 'over') showOver();
  else $('#overModal').classList.remove('show');
  if (guestAuto && !paused) maybeAi();
}

async function lanPost(body) {
  if (G && G.net && G.net.clientId) body = { ...body, clientId: G.net.clientId };
  if (G && G.net && G.net.role === 'guest') body.player = G.net.localPlayer;
  if (LAN.bt) return btRequest(body);
  if (LAN.web) return webRequest(body);
  if (!LAN.hostUrl) throw new Error('尚未连接');
  const res = await httpPost(LAN.hostUrl + '/sync', { 'Content-Type': 'application/json' }, JSON.stringify(body));
  if (res.status === 504) return { ok: true, timeout: true, version: LAN.version, events: [] };
  if (res.status < 200 || res.status >= 300) throw new Error('HTTP ' + res.status);
  let data;
  try { data = JSON.parse(res.text); } catch (e) { throw new Error('主机返回格式错误'); }
  if (!data.ok && data.error) throw new Error(data.error);
  return data;
}

function discoverLanHost() {
  if (!window.Android || typeof window.Android.discoverHost !== 'function') { showToast('自动发现仅在 APK 内可用', true); return; }
  const st = $('#lanDiscoverStatus');
  let dots = 0;
  if (st) st.textContent = '检测中';
  clearInterval(LAN.discoverTimer);
  LAN.discoverTimer = setInterval(() => {
    dots = (dots + 1) % 4;
    if (st) st.textContent = '检测中' + '.'.repeat(dots);
  }, 1000);
  try {
    const r = JSON.parse(window.Android.discoverHost());
    if (!r.ok) { clearInterval(LAN.discoverTimer); if (st) st.textContent = r.error || '检测失败'; }
  } catch (e) {
    clearInterval(LAN.discoverTimer);
    if (st) st.textContent = '检测失败：' + e.message;
  }
}

async function lanJoin() {
  if (LAN.connecting) return;
  const raw = ($('#lanJoinAddr').value || '').trim().replace(/^https?:\/\//, '').replace(/\/+$/, '');
  if (!raw) { lanStatus('#lanJoinStatus', '请填写' + (webLanEnabled() || !lanBridge() ? '配对码' : '主机地址'), 'bad'); return; }
  const name = ($('#lanJoinName').value || '远程玩家').trim().slice(0, 12) || '远程玩家';
  const clientId = 'c-' + Math.random().toString(36).slice(2, 10);
  const useWeb = webLanEnabled() || !lanBridge();
  LAN.connecting = true;
  lanStatus('#lanJoinStatus', '连接中…', '');
  updateLanUI();
  try {
    if (useWeb) {
      await webGuestConnect(raw);
      LAN.web = true;
      LAN.code = raw.toUpperCase();
      LAN.hostUrl = 'peer:' + LAN.code;
      LAN.port = 0;
    } else {
      let address = raw;
      if (!/:\d+$/.test(address)) address += ':8765';
      LAN.web = false;
      LAN.hostUrl = 'http://' + address;
      LAN.port = parseInt(address.split(':').pop(), 10) || 8765;
    }
    const res = await lanPost({ join: true, name, appVersion: APP_VERSION, netVersion: LAN_NET_VERSION });
    if (!res.state) throw new Error('房主没有返回对局：' + JSON.stringify(res).slice(0, 220));
    hideWelcome();
    closeAllModals();
    paused = false;
    newGame({ mode: res.state.mode || S.mode, opponent: 'lan', silent: true });
    G.net = {
      role: 'guest', localPlayer: Number.isFinite(Number(res.player)) ? Number(res.player) : 1,
      clientId: res.clientId || clientId, spectator: res.player === -1,
      connected: true, pendingShot: false, hostUrl: LAN.hostUrl, stateTimer: 0,
    };
    LAN.room = res.room || null;
    if (res.room) { LAN.seatRule = res.room.seatRule ?? LAN.seatRule; LAN.pending = Array.isArray(res.room.pending) ? res.room.pending : []; }
    LAN.role = 'guest';
    LAN.connected = true;
    LAN.version = res.version || 0;
    LAN.events = [];
    LAN.lastShotV = 0;
    LAN.failures = 0;
    applyLanState(res.state);
    updateHUD();
    updateLanUI();
    showToast('已加入房间');
    if (res.versionMismatch) showVersionWarning({ hostVersion: res.hostVersion, clientVersion: res.clientVersion || APP_VERSION, hostNetVersion: res.hostNetVersion, clientNetVersion: res.clientNetVersion });
    clearTimeout(LAN.guestTimer);
    LAN.guestTimer = setTimeout(lanGuestPoll, 250);
  } catch (e) {
    LAN.connected = false;
    lanStatus('#lanJoinStatus', '连接失败：' + (e && e.message ? e.message : '网络错误'), 'bad');
    showToast('连接失败，请检查' + (useWeb ? '配对码' : '地址'), true);
    webLanReset();
  } finally {
    LAN.connecting = false;
    updateLanUI();
  }
}

function handleLanGuestResponse(res) {
  if (!G || !G.net || G.net.role !== 'guest') return;
  const wasConnected = G.net.connected;
  if (res.player !== undefined) {
    G.net.localPlayer = Number(res.player);
    G.net.spectator = G.net.localPlayer < 0;
  }
  if (res.room) {
    LAN.room = res.room;
    if (res.room.seatRule !== undefined) LAN.seatRule = res.room.seatRule;
    LAN.pending = Array.isArray(res.room.pending) ? res.room.pending : [];
    updateRoomUI();
    maybePromptPending();
  }
  if (typeof res.version === 'number') LAN.version = Math.max(LAN.version, res.version);
  if (res.state) applyLanState(res.state);
  for (const ev of (res.events || [])) {
    if (typeof ev.v === 'number') LAN.version = Math.max(LAN.version, ev.v);
    if (ev.type === 'shot') lanApplyShot(ev);
    else if (ev.type === 'state') applyLanState(ev.state);
  }
  if (res.ok === false && res.error) showToast(res.error, true);
  G.net.connected = true;
  LAN.connected = true;
  LAN.failures = 0;
  updateRoomUI();
  if (!wasConnected) {
    updateHUD();
    updateLanUI();
  }
}

function lanApplyShot(ev) {
  if (!G || !G.net || G.net.role !== 'guest') return;
  if (ev.v && ev.v <= LAN.lastShotV) return;
  if (ev.v) LAN.lastShotV = ev.v;
  if (G.phase === 'shooting') return;
  const cue = cueBall();
  if (!cue) return;
  if (ev.cue) {
    cue.active = true; cue.pocketed = false;
    cue.x = Number(ev.cue.x) || cue.x;
    cue.y = Number(ev.cue.y) || cue.y;
    cue.vx = 0; cue.vy = 0;
  }
  G.ballInHand = false;
  G.phase = 'aim';
  G.aimAngle = Number(ev.angle) || 0;
  G.power = clamp(Number(ev.power) || 0.5, 0.1, 1);
  G.fineDelta = 0;
  G.net.pendingShot = false;
  clearTimeout(G.net.pendingTimer);
  G.net.applyingRemote = true;
  try { shoot(true); } finally { G.net.applyingRemote = false; }
  updateHUD();
}

async function lanGuestPoll() {
  if (!G || !G.net || G.net.role !== 'guest') return;
  if (LAN.pollBusy) return;
  LAN.pollBusy = true;
  let delay = 260;
  try {
    const res = await lanPost({ player: 1, since: LAN.version });
    handleLanGuestResponse(res);
  } catch (e) {
    LAN.failures++;
    if (LAN.failures === 3) {
      LAN.connected = false;
      if (G.net) G.net.connected = false;
      showToast('与主机的连接断开，正在重连…', true);
      lanStatus('#lanJoinStatus', '连接断开，正在重试…', 'bad');
      updateHUD();
      updateLanUI();
      delay = 1200;
    } else {
      delay = 900;
    }
  } finally {
    LAN.pollBusy = false;
    if (G && G.net && G.net.role === 'guest') {
      clearTimeout(LAN.guestTimer);
      LAN.guestTimer = setTimeout(lanGuestPoll, delay);
    }
  }
}

async function lanGuestSendFinal() {
  if (!G || !G.net || G.net.role !== 'guest' || !G.net.localShot) return;
  const state = gameSnapshot();
  G.net.localShot = false;
  G.net.pendingShot = true;
  try {
    const res = await lanPost({
      clientId: G.net.clientId || 'guest',
      action: { type: 'shot-final', state, shotId: G.net.shotId },
      since: LAN.version,
    });
    handleLanGuestResponse(res);
  } catch (e) {
    showToast('最终状态发送失败：' + (e && e.message ? e.message : e), true);
  } finally {
    if (G && G.net) G.net.pendingShot = false;
    updateHUD();
  }
}

function lanGuestShoot() {
  if (!G || !G.net || G.net.role !== 'guest' || G.net.pendingShot) return false;
  const cue = cueBall();
  if (!cue) return false;
  const action = {
    type: 'shot', angle: G.aimAngle, power: G.power,
    cue: { x: cue.x, y: cue.y },
  };
  G.net.pendingShot = true;
  clearTimeout(G.net.pendingTimer);
  G.net.pendingTimer = setTimeout(() => {
    if (G && G.net && G.net.pendingShot) {
      G.net.pendingShot = false;
      updateHUD();
      showToast('主机没有响应，可重新击球', true);
    }
  }, 6000);
  updateHUD();
  (async () => {
    try {
      const res = await lanPost({ player: 1, since: LAN.version, action });
      handleLanGuestResponse(res);
    } catch (e) {
      if (G && G.net) {
        G.net.pendingShot = false;
        clearTimeout(G.net.pendingTimer);
        updateHUD();
      }
      showToast('击球发送失败：' + (e && e.message ? e.message : '网络错误'), true);
    }
  })();
  return true;
}

function lanLeave() {
  clearInterval(LAN.hostTimer);
  clearTimeout(LAN.guestTimer);
  LAN.hostTimer = null;
  LAN.guestTimer = null;
  LAN.pollBusy = false;
  if (LAN.hostRunning && lanBridge() && !LAN.web) {
    try { window.Android.lanStop(); } catch (e) { /* ignore */ }
  }
  if (LAN.web) webLanReset();
  if (LAN.bt) btStop();
  LAN.bt = false;
  try { if (window.Android && window.Android.stopLocalOnlyHotspot) window.Android.stopLocalOnlyHotspot(); } catch (e) {}
  LAN.hostRunning = false;
  LAN.connected = false;
  LAN.role = null;
  LAN.hostUrl = '';
  LAN.failures = 0;
  LAN.lastShotV = 0;
  LAN.web = false;
  LAN.code = '';
  if (G && G.net) {
    clearTimeout(G.net.stateTimer);
    clearTimeout(G.net.pendingTimer);
    G.net = null;
    showWelcome();
    updateHUD();
  }
  closeModal('lanModal');
  updateLanUI();
}


/* ============================================================
   回放录制
   ============================================================ */
function replayClone(v) {
  try { return JSON.parse(JSON.stringify(v)); } catch (e) { return null; }
}

function startReplayRecording(mode, opponent, kind = 'match') {
  if (!G || REPLAY_ACTIVE) return;
  RECORDER = {
    format: 'yigan-replay',
    kind,
    version: APP_VERSION,
    createdAt: new Date().toISOString(),
    mode,
    opponent,
    difficulty: G.difficulty,
    R: G.R,
    physics: { ...PHYS },
    shellAI: { ...G.shellAI },
    aiLevel: { ...G.aiLevel },
    priceCurrency: S.priceCurrency === 'USD' ? 'USD' : 'CNY',
    aiThinkLimit: G.aiThinkLimit,
    aiSandboxUsed: G.aiSandboxUsed ? (Array.isArray(G.aiSandboxUsed) ? [...G.aiSandboxUsed] : G.aiSandboxUsed) : null,
    developerMode: devEnabled(),
    rootUnlocked: rootActive(),
    seats: G.seats ? G.seats.map((s) => ({ ...s })) : undefined,
    players: G.players.map((p) => ({ name: p.name, group: p.group, score: p.score })),
    initial: replayClone(gameSnapshot()),
    shots: [],
    pendingAi: [],
    pendingSandbox: [],
    apiCalls: [],
    currentShot: null,
    completed: false,
    winner: null,
    endedAt: null,
    finalState: null,
    finalized: false,
  };
  updateReplayUI();
}

function replayRecordAi(ev) {
  if (!RECORDER || SB) return;
  try {
    if (!Array.isArray(RECORDER.pendingAi)) RECORDER.pendingAi = [];
    RECORDER.pendingAi.push({ ...replayClone(ev), at: new Date().toISOString(), shot: RECORDER.shots.length });
  } catch (e) {
    console.warn('replay ai record failed', e);
  }
}

function replayRecordSandbox(ev) {
  if (!RECORDER || SB) return;
  try {
    if (!Array.isArray(RECORDER.pendingSandbox)) RECORDER.pendingSandbox = [];
    RECORDER.pendingSandbox.push({ ...replayClone(ev), at: new Date().toISOString(), shotIndex: RECORDER.shots.length });
  } catch (e) {
    console.warn('replay sandbox record failed', e);
  }
}

function replayRecordFinal(shot, source, reason = '') {
  if (!shot) return;
  try {
  replayRecordAi({
    type: 'final', source,
    angle: shot.angle, power: shot.power, id: shot.id || null,
    target: shot.target ? (shot.target.num || shot.target.type) : null,
    note: shot.note || '', reason,
  });
  } catch (e) { console.warn('replay final record failed', e); }
}

function replayRecordFrame() {
  if (!RECORDER || !RECORDER.currentShot || SB || REPLAY_ACTIVE) return;
  const shot = RECORDER.currentShot;
  if (shot.frames.length >= 240) return;
  const t = Date.now() - shot.at;
  const balls = G.balls.filter((b) => b.active).map((b) => [b.id, Math.round(b.x * 10) / 10, Math.round(b.y * 10) / 10]);
  const last = shot.frames[shot.frames.length - 1];
  if (last && last.t === t) return;
  shot.frames.push({ t, balls });
}

function startReplayShot() {
  if (!RECORDER || RECORDER.finalized || REPLAY_ACTIVE || RECORDER.currentShot) return;
  const cue = cueBall();
  const shot = {
    index: RECORDER.shots.length,
    at: Date.now(),
    player: G.current,
    playerName: G.players[G.current] ? G.players[G.current].name : '',
    angle: G.aimAngle,
    power: G.power,
    cue: cue ? [cue.x, cue.y] : null,
    before: replayClone(gameSnapshot()),
    frames: [],
    ai: RECORDER.pendingAi.splice(0),
    sandbox: RECORDER.pendingSandbox.splice(0),
    after: null,
    first: null,
    potted: [],
    cuePotted: false,
    foul: '',
    winner: null,
    current: G.current,
    phase: G.phase,
    scores: G.players.map((p) => p.score),
    log: [],
  };
  RECORDER.shots.push(shot);
  RECORDER.currentShot = shot;
  replayRecordFrame();
  updateReplayUI();
}

function finishReplayShot(meta = {}) {
  if (!RECORDER || !RECORDER.currentShot) return;
  const shot = RECORDER.currentShot;
  const after = replayClone(gameSnapshot());
  replayRecordFrame();
  const first = meta.first || G.firstContact;
  const potted = meta.potted || G.pottedThisShot;
  shot.after = after;
  shot.first = first ? { id: first.id, num: first.num, type: first.type, colorName: first.colorName } : null;
  shot.potted = (potted || []).filter((b) => b.id !== 0).map((b) => ({ id: b.id, num: b.num, type: b.type, colorName: b.colorName }));
  shot.pottedNums = shot.potted.map((b) => b.num);
  shot.cuePotted = (potted || []).some((b) => b.id === 0);
  shot.foul = G.lastFoul || '';
  shot.winner = G.winner;
  shot.current = G.current;
  shot.phase = G.phase;
  shot.scores = G.players.map((p) => p.score);
  shot.log = G.log.slice(-8).map((l) => l.text);
  shot.endedAt = new Date().toISOString();
  RECORDER.currentShot = null;
}

function finalizeReplay(winner = null) {
  if (!RECORDER || RECORDER.finalized) return;
  if (RECORDER.currentShot) finishReplayShot();
  const won = winner !== null && winner !== undefined ? winner : (G ? G.winner : null);
  RECORDER.completed = !!(G && G.phase === 'over');
  RECORDER.winner = won;
  RECORDER.endedAt = new Date().toISOString();
  RECORDER.finalState = G ? replayClone(gameSnapshot()) : null;
  RECORDER.finalized = true;
  if (RECORDER.shots.length && !REPLAYS.includes(RECORDER)) {
    REPLAYS.push(RECORDER);
    if (REPLAYS.length > 30) REPLAYS.shift();
    archiveReplay(RECORDER);
  }
  updateReplayUI();
}

let FILE_SEQ = 0;
const FILE_PENDING = new Map();

window.__nativeFileResult = function (payload) {
  try {
    const data = typeof payload === 'string' ? JSON.parse(payload) : payload;
    const p = FILE_PENDING.get(data.id);
    if (!p) return;
    FILE_PENDING.delete(data.id);
    clearTimeout(p.timer);
    p.resolve({
      ok: !!data.ok,
      name: data.name || '',
      text: data.b64 ? b64ToUtf8(data.b64) : '',
      b64: data.b64 || '',
      error: data.error || '',
    });
  } catch (e) { /* ignore */ }
};

function pickSaveFile(name, content, mime) {
  if (window.Android && typeof window.Android.pickSaveFile === 'function') {
    return new Promise((resolve) => {
      const id = 'f' + (++FILE_SEQ) + '_' + Date.now().toString(36);
      const timer = setTimeout(() => { FILE_PENDING.delete(id); resolve({ ok: false, error: '文件选择超时' }); }, 120000);
      FILE_PENDING.set(id, { resolve, timer });
      try { window.Android.pickSaveFile(id, name, mime || 'application/octet-stream', content); }
      catch (e) { clearTimeout(timer); FILE_PENDING.delete(id); resolve({ ok: false, error: String(e) }); }
    });
  }
  try {
    const blob = new Blob([content], { type: mime || 'application/octet-stream' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = name;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 3000);
    return Promise.resolve({ ok: true, name });
  } catch (e) { return Promise.resolve({ ok: false, error: String(e) }); }
}

function pickOpenFile(mime) {
  if (window.Android && typeof window.Android.pickOpenFile === 'function') {
    return new Promise((resolve) => {
      const id = 'f' + (++FILE_SEQ) + '_' + Date.now().toString(36);
      const timer = setTimeout(() => { FILE_PENDING.delete(id); resolve({ ok: false, error: '文件选择超时' }); }, 120000);
      FILE_PENDING.set(id, { resolve, timer });
      try { window.Android.pickOpenFile(id, mime || '*/*'); }
      catch (e) { clearTimeout(timer); FILE_PENDING.delete(id); resolve({ ok: false, error: String(e) }); }
    });
  }
  return new Promise((resolve) => {
    const input = document.createElement('input');
    input.type = 'file';
    input.accept = mime && mime !== '*/*' ? mime : '.json,.yigan,application/json,application/octet-stream';
    input.onchange = () => {
      const f = input.files && input.files[0];
      if (!f) { resolve({ ok: false, error: 'canceled' }); return; }
      const reader = new FileReader();
      reader.onload = () => {
        const text = String(reader.result || '');
        let b64 = '';
        try { b64 = btoa(unescape(encodeURIComponent(text))); } catch (e) {}
        resolve({ ok: true, name: f.name, text, b64 });
      };
      reader.onerror = () => resolve({ ok: false, error: '读取失败' });
      reader.readAsBinaryString ? reader.readAsBinaryString(f) : reader.readAsText(f);
    };
    input.click();
  });
}

function bytesToB64(buf) {
  const bytes = new Uint8Array(buf);
  let s = '';
  for (let i = 0; i < bytes.length; i += 0x8000) {
    s += String.fromCharCode.apply(null, bytes.subarray(i, i + 0x8000));
  }
  return btoa(s);
}

function b64ToBytes(str) {
  const bin = atob(String(str || ''));
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function b64ToUtf8(str) {
  return new TextDecoder().decode(b64ToBytes(str));
}

async function deriveArchiveKey(password, salt) {
  if (!window.crypto || !crypto.subtle) throw new Error('当前环境不支持加密');
  const enc = new TextEncoder();
  const base = await crypto.subtle.importKey('raw', enc.encode(password), 'PBKDF2', false, ['deriveKey']);
  return crypto.subtle.deriveKey(
    { name: 'PBKDF2', salt, iterations: 100000, hash: 'SHA-256' },
    base, { name: 'AES-GCM', length: 256 }, false, ['encrypt', 'decrypt'],
  );
}

async function encryptReplayText(text, password) {
  const salt = crypto.getRandomValues(new Uint8Array(16));
  const iv = crypto.getRandomValues(new Uint8Array(12));
  const key = await deriveArchiveKey(password, salt);
  const cipher = await crypto.subtle.encrypt({ name: 'AES-GCM', iv }, key, new TextEncoder().encode(text));
  return JSON.stringify({
    format: 'yigan-replay-encrypted',
    version: 1,
    kdf: { name: 'PBKDF2', hash: 'SHA-256', iterations: 100000, salt: bytesToB64(salt) },
    cipher: { name: 'AES-GCM', iv: bytesToB64(iv) },
    payload: bytesToB64(cipher),
  }, null, 2);
}

async function decryptReplayText(text, password) {
  const env = JSON.parse(text);
  if (!env || env.format !== 'yigan-replay-encrypted') throw new Error('不是加密回放存档');
  const salt = b64ToBytes(env.kdf && env.kdf.salt);
  const iv = b64ToBytes(env.cipher && env.cipher.iv);
  const key = await deriveArchiveKey(password, salt);
  const plain = await crypto.subtle.decrypt({ name: 'AES-GCM', iv }, key, b64ToBytes(env.payload));
  return new TextDecoder().decode(plain);
}

let PASSWORD_RESOLVE = null;
function askPassword(title, desc) {
  const modal = $('#passwordModal');
  if (!modal) return Promise.resolve(null);
  $('#passwordTitle').textContent = title || '存档密码';
  $('#passwordDesc').textContent = desc || '设置一个密码。忘记密码将无法恢复存档。';
  $('#passwordInput').value = '';
  modal.classList.add('show');
  $('#passwordInput').focus();
  return new Promise((resolve) => { PASSWORD_RESOLVE = resolve; });
}

function finishPassword(value) {
  const modal = $('#passwordModal');
  if (modal) modal.classList.remove('show');
  const resolve = PASSWORD_RESOLVE;
  PASSWORD_RESOLVE = null;
  if (resolve) resolve(value);
}

function compactReplay(replay) {
  const out = JSON.parse(JSON.stringify(replay));
  out.compact = 'keyframes-v1';
  const cut = (frames) => {
    if (!Array.isArray(frames) || frames.length <= 2) return frames;
    const picked = [frames[0]];
    let lastT = frames[0].t || 0;
    for (const f of frames) {
      if ((f.t || 0) - lastT >= 100) { picked.push(f); lastT = f.t || 0; }
    }
    const last = frames[frames.length - 1];
    if (picked[picked.length - 1] !== last) picked.push(last);
    return picked;
  };
  for (const shot of (out.shots || [])) {
    shot.frames = cut(shot.frames);
    for (const sb of (shot.sandbox || [])) if (sb.result) sb.result.frames = cut(sb.result.frames);
  }
  return out;
}

function expandCompactReplay(replay) {
  if (!replay || replay.compact !== 'keyframes-v1') return replay;
  const expand = (frames) => {
    if (!Array.isArray(frames) || frames.length < 2) return frames || [];
    const out = [];
    for (let i = 0; i < frames.length - 1; i++) {
      const a = frames[i], b = frames[i + 1];
      const t0 = a.t || 0, t1 = b.t || t0 + 16;
      const mapA = new Map((a.balls || []).map((x) => [x[0], x]));
      const mapB = new Map((b.balls || []).map((x) => [x[0], x]));
      const ids = new Set([...mapA.keys(), ...mapB.keys()]);
      const steps = Math.max(1, Math.round((t1 - t0) / 16));
      for (let s = 0; s < steps; s++) {
        const k = s / steps;
        const balls = [];
        for (const id of ids) {
          const x = mapA.get(id), y = mapB.get(id);
          if (!y) continue;
          balls.push([id, x ? x[1] + (y[1] - x[1]) * k : y[1], x ? x[2] + (y[2] - x[2]) * k : y[2]]);
        }
        out.push({ t: t0 + Math.round((t1 - t0) * k), balls });
      }
    }
    out.push(frames[frames.length - 1]);
    return out;
  };
  for (const shot of (replay.shots || [])) {
    shot.frames = expand(shot.frames);
    for (const sb of (shot.sandbox || [])) if (sb.result) sb.result.frames = expand(sb.result.frames);
  }
  replay.compact = false;
  return replay;
}

const REPLAY_RETENTION_DAYS = 30;
let REPLAY_ARCHIVE_DIR = '';

function replayArchiveStamp(replay) {
  const d = new Date(replay.createdAt || Date.now());
  return `${d.getFullYear()}${String(d.getMonth() + 1).padStart(2, '0')}${String(d.getDate()).padStart(2, '0')}-${String(d.getHours()).padStart(2, '0')}${String(d.getMinutes()).padStart(2, '0')}${String(d.getSeconds()).padStart(2, '0')}`;
}

function archiveReplay(replay) {
  if (!replay || ((!replay.shots || !replay.shots.length) && replay.kind !== 'endgame')) return;
  if (replay.archiveName) return;
  const name = `yigan-replay-${replayArchiveStamp(replay)}-${Math.random().toString(36).slice(2, 6)}.json`;
  replay.archiveName = name;
  replay.savedAt = new Date().toISOString();
  const json = JSON.stringify(replay);
  try {
    if (window.Android && typeof window.Android.saveReplayArchive === 'function') {
      const res = window.Android.saveReplayArchive(name, json);
      if (res && res.startsWith('ERR')) { replay.archiveName = ''; return; }
      REPLAY_ARCHIVE_DIR = res ? res.substring(0, res.lastIndexOf('/')) : '';
    } else {
      const key = 'yigan_replay_archives_v1';
      const list = JSON.parse(lsGet(key) || '[]');
      list.push({ name, createdAt: replay.createdAt, json });
      const cutoff = Date.now() - REPLAY_RETENTION_DAYS * 86400000;
      const fresh = list.filter((x) => new Date(x.createdAt).getTime() >= cutoff).slice(-30);
      lsSet(key, JSON.stringify(fresh));
    }
  } catch (e) { /* archive failure must not break the game */ }
}

function loadReplayArchives() {
  const loaded = [];
  try {
    if (window.Android && typeof window.Android.listReplayArchives === 'function') {
      const raw = window.Android.listReplayArchives();
      const arr = JSON.parse(raw || '[]');
      for (const item of arr) {
        try {
          const text = window.Android.readReplayArchive(item.name);
          if (!text || text.startsWith('ERR')) continue;
          const r = JSON.parse(text);
          r.archiveName = item.name;
          if ((r.shots && r.shots.length) || r.kind === 'endgame') loaded.push(r);
        } catch (e) { /* skip corrupt */ }
      }
      REPLAY_ARCHIVE_DIR = window.Android.replayArchiveDir ? window.Android.replayArchiveDir() : '';
    } else {
      const list = JSON.parse(lsGet('yigan_replay_archives_v1') || '[]');
      for (const item of list) {
        try {
          const r = JSON.parse(item.json);
          r.archiveName = item.name;
          if ((r.shots && r.shots.length) || r.kind === 'endgame') loaded.push(r);
        } catch (e) {}
      }
    }
  } catch (e) { /* ignore */ }
  const cutoff = Date.now() - REPLAY_RETENTION_DAYS * 86400000;
  const seen = new Set(REPLAYS.map((r) => r.archiveName || r.createdAt));
  for (const r of loaded) {
    if (new Date(r.createdAt).getTime() < cutoff) continue;
    const key = r.archiveName || r.createdAt;
    if (seen.has(key)) continue;
    seen.add(key);
    REPLAYS.push(r);
  }
  REPLAYS.sort((a, b) => new Date(a.createdAt) - new Date(b.createdAt));
  if (REPLAYS.length > 30) REPLAYS.splice(0, REPLAYS.length - 30);
  updateReplayUI();
}

function openClearReplayCacheConfirm() {
  if (!REPLAY_ACTIVE && !REPLAYS.length && !(RECORDER && RECORDER.shots.length)) {
    showToast('没有可清理的回放缓存');
    return;
  }
  openModal('clearReplayModal');
}

function clearReplayCache() {
  let ok = true;
  try {
    if (window.Android && typeof window.Android.clearReplayArchives === 'function') {
      const res = window.Android.clearReplayArchives();
      if (res && String(res).startsWith('ERR')) ok = false;
    } else if (window.Android && typeof window.Android.listReplayArchives === 'function') {
      const arr = JSON.parse(window.Android.listReplayArchives() || '[]');
      for (const item of arr) {
        if (item && item.name && typeof window.Android.deleteReplayArchive === 'function') {
          const res = window.Android.deleteReplayArchive(item.name);
          if (res && String(res).startsWith('ERR')) ok = false;
        }
      }
    }
  } catch (e) { ok = false; }
  try { localStorage.removeItem('yigan_replay_archives_v1'); } catch (e) { /* ignore */ }
  REPLAYS.length = 0;
  if (RECORDER && RECORDER.finalized) RECORDER = null;
  REPLAY_ARCHIVE_DIR = '';
  updateReplayUI();
  showToast(ok ? '回放缓存已清理' : '回放缓存已清理，部分文件删除失败', !ok);
}

function confirmClearReplayCache() {
  const wasReplay = REPLAY_ACTIVE;
  closeModal('clearReplayModal');
  clearReplayCache();
  if (wasReplay) closeReplay();
  else updateReplayUI();
}

function updateReplayUI() {
  const btn = $('#menuReplay');
  if (!btn) return;
  btn.hidden = !(REPLAYS.length || (RECORDER && RECORDER.shots.length));
}

/* ============================================================
   回放播放 / 导出
   ============================================================ */
function replayListAll() {
  const list = REPLAYS.slice();
  if (RECORDER && RECORDER.shots.length && !list.includes(RECORDER)) list.push(RECORDER);
  return list;
}

function replayKindLabel(replay) {
  const kind = replay && replay.kind;
  if (kind === 'endgame') return '残局';
  if (kind === 'endgame-replay') return '残局回放';
  return '';
}

function replayDateText(replay) {
  const d = new Date(replay.createdAt);
  return `${d.getMonth() + 1}/${d.getDate()} ${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
}

function replayFullDateText(replay) {
  const d = new Date(replay.createdAt);
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')} ${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
}

function replayOptionText(replay) {
  const label = replayKindLabel(replay);
  const count = replay.kind === 'endgame' ? '残局' : `${(replay.shots || []).length}杆`;
  return `${label ? label + ' · ' : ''}${replayDateText(replay)} · ${modeName(replay.mode)} · ${count}`;
}

function renderReplaySelect(selectedReplay) {
  if (!REPLAY_STATE) return;
  const sel = $('#replaySelect');
  if (!sel) return;
  const list = REPLAY_STATE.list || [];
  sel.innerHTML = list.map((r, i) => `<option value="${i}">${esc(replayOptionText(r))}</option>`).join('');
  let idx = selectedReplay ? list.indexOf(selectedReplay) : -1;
  if (idx < 0) idx = list.length - 1;
  sel.value = String(Math.max(0, idx));
  if (typeof window.refreshSelectLabels === 'function') window.refreshSelectLabels();
}

function seatValueFromReplayChoice(choice) {
  if (!choice || choice === 'human') return 'human';
  if (choice === 'local' || choice === 'custom') return choice;
  if (choice.startsWith('cpp:')) return 'bot-' + choice.slice(4);
  if (choice.startsWith('llm:')) return 'ai:' + choice.slice(4);
  return '';
}

function replayChoiceFromSeatValue(value) {
  if (value === 'human' || value === 'local' || value === 'custom') return value;
  if (String(value).startsWith('bot-')) return 'cpp:' + String(value).slice(4);
  if (String(value).startsWith('ai:')) return 'llm:' + String(value).slice(3);
  return '';
}

function replayChoiceLabel(choice) {
  if (!choice || choice === 'human') return '我操作当前回合';
  if (choice === 'local') return '内置算法';
  if (choice === 'custom') return '外部 C++';
  if (choice.startsWith('cpp:')) {
    const cfg = WASM_BOTS[choice.slice(4)];
    return 'C++ · ' + ((cfg && cfg.name) || choice.slice(4));
  }
  if (choice.startsWith('llm:')) {
    const id = choice.slice(4);
    const p = (S.aiProfiles || []).find((x) => x.id === id);
    return 'LLM · ' + ((p && (p.name || p.id)) || id);
  }
  return '我操作当前回合';
}

function refreshReplayContinueModelButton() {
  const btn = $('#replayContinueModelPick');
  if (!btn) return;
  const mode = REPLAY_STATE && REPLAY_STATE.replay ? (REPLAY_STATE.replay.mode || '8ball') : '8ball';
  let choice = REPLAY_CONTINUE_CHOICE || 'human';
  if (choice.startsWith('cpp:')) {
    const kind = choice.slice(4);
    const cfg = WASM_BOTS[kind];
    if (!cfg || (Array.isArray(cfg.modes) && !cfg.modes.includes(mode))) choice = 'human';
  } else if (choice.startsWith('llm:')) {
    const id = choice.slice(4);
    if (!(S.aiProfiles || []).some((p) => p.id === id)) choice = 'human';
  } else if (choice === 'custom' && !S.customAlgoLoaded) {
    choice = 'human';
  } else if (!['human', 'local', 'custom'].includes(choice)) {
    choice = 'human';
  }
  REPLAY_CONTINUE_CHOICE = choice;
  const seatValue = seatValueFromReplayChoice(choice);
  const seat = seatValue === 'human' ? { type: 'human' } : seatValue.startsWith('bot-') ? { type: seatValue } : seatValue === 'local' ? { type: 'local' } : seatValue === 'custom' ? { type: 'custom' } : { type: 'ai', aiId: seatValue.slice(3) };
  const img = avatarForSeat(seat);
  const av = img ? `<img class="rmp-avatar" src="${esc(img)}" alt="">` : `<span class="rmp-avatar text">${esc(avatarTextForSeat(seat))}</span>`;
  btn.innerHTML = av + `<span id="replayContinueModelLabel">${esc(replayChoiceLabel(choice))}</span><span class="rmp-caret">▾</span>`;
  updateReplayContinueButton();
}

function openReplayModelPicker() {
  if (!REPLAY_STATE) return;
  SEAT_PICKER_TRUSTEE = null;
  SEAT_PICKER_REPLAY = { choice: REPLAY_CONTINUE_CHOICE || 'human' };
  const title = $('#seatTypeTitle');
  if (title) title.textContent = '本杆由谁打';
  const cur = seatValueFromReplayChoice(SEAT_PICKER_REPLAY.choice);
  if (String(cur).startsWith('bot-')) {
    const vid = CPP_VENDOR_BY_BOT[String(cur).slice(4)];
    if (vid) SEAT_VENDOR_ACTIVE = vid;
  } else if (cur === 'local' || cur === 'custom') {
    SEAT_VENDOR_ACTIVE = 'builtin';
  }
  renderSeatTypeList(0);
  const tabsEl = $('#seatTypeList .vendor-tabs');
  const activeTab = tabsEl && tabsEl.querySelector('.vendor-tab.active');
  if (tabsEl && activeTab) {
    const tr = tabsEl.getBoundingClientRect(), ar = activeTab.getBoundingClientRect();
    if (ar.left < tr.left || ar.right > tr.right) {
      tabsEl.scrollLeft = Math.max(0, tabsEl.scrollLeft + ar.left - tr.left - 12);
      SEAT_VENDOR_SCROLL = tabsEl.scrollLeft;
    }
  }
  paused = true;
  const modal = $('#seatTypeModal');
  if (modal) modal.classList.add('show');
}


function buildReplaySegments(replay, mode) {
  const segs = [];
  for (let i = 0; i < replay.shots.length; i++) {
    const shot = replay.shots[i];
    if (mode === 'thinking') {
      const sbItems = replaySandboxItems(shot);
      sbItems.forEach((sb, j) => {
        segs.push({
          type: 'sandbox', shotIndex: i, shot, sandbox: sb, call: sb && sb.call != null ? sb.call : null,
          ordinal: j, color: SANDBOX_TINTS[j % SANDBOX_TINTS.length],
        });
      });
    }
    segs.push({ type: 'shot', shotIndex: i, shot });
  }
  return segs;
}

function replayAllApiCalls(replay) {
  const calls = [];
  if (Array.isArray(replay.apiCalls)) calls.push(...replay.apiCalls);
  for (const shot of (replay.shots || [])) {
    if (Array.isArray(shot.apiCalls)) calls.push(...shot.apiCalls);
  }
  return calls;
}

function replaySegmentCalls(replay, seg, player = null) {
  const out = [];
  if (!replay || !seg) return out;
  const shotIndex = Number(seg.shotIndex);
  const ord = Number(seg.ordinal);
  for (const c of replayAllApiCalls(replay)) {
    if (!c) continue;
    if (player !== null && Number(c.player) !== Number(player)) continue;
    const ci = Number(c.shotIndex);
    if (!Number.isFinite(ci) || ci > shotIndex) continue;
    if (seg.type === 'sandbox' && ci === shotIndex) {
      if (seg.call !== null && seg.call !== undefined) {
        const cc = Number(c.call);
        if (Number.isFinite(cc) && Number.isFinite(Number(seg.call)) && cc > Number(seg.call)) continue;
      } else {
        const co = Number(c.sandboxOrdinal);
        if (!Number.isFinite(co) || co > ord) continue;
      }
    }
    out.push(c);
  }
  return out;
}

function replayCumulativeCost(replay, seg, player = null) {
  const totals = {};
  for (const c of replaySegmentCalls(replay, seg, player)) {
    if (!c.cost) continue;
    const cur = String(c.cost.currency || 'CNY');
    totals[cur] = (totals[cur] || 0) + (Number(c.cost.total) || 0);
  }
  return totals;
}

function replayCostText(replay, seg) {
  const totals = replayCumulativeCost(replay, seg);
  const parts = Object.entries(totals).filter(([, v]) => Number(v) > 0).map(([k, v]) => moneyText(k, v));
  return parts.length ? parts.join(' · ') : '未计价';
}

function replayCallsForShot(replay, index) {
  return replayAllApiCalls(replay).filter((c) => Number(c.shotIndex) === Number(index) && c.reasoning);
}

function replaysForSegmentSafe(replay, seg) {
  try { return replayCallsForSegment(replay, seg); } catch (e) { return []; }
}

function replayCallsForSegment(replay, seg) {
  const calls = replayAllApiCalls(replay).filter((c) => Number(c.shotIndex) === Number(seg.shotIndex) && c.reasoning);
  if (!seg || seg.type !== 'sandbox') return calls;
  const ord = Number(seg.ordinal);
  return calls.filter((c) => Number.isFinite(Number(c.sandboxOrdinal)) && Number(c.sandboxOrdinal) <= ord);
}

function replayThinkingEnglish(replay) {
  const text = replayAllApiCalls(replay).map((c) => c.reasoning || '').join('\n');
  const han = (text.match(/[\u4e00-\u9fff]/g) || []).length;
  const latin = (text.match(/[A-Za-z]/g) || []).length;
  return latin > 80 && latin > han * 4;
}

function updateReplayThinkLayout() {
  const active = !!(REPLAY_ACTIVE && REPLAY_THINK_MODE && REPLAY_THINK_MODE !== 'hide');
  const w = window.innerWidth || 800;
  const reserve = active ? Math.min(380, Math.max(190, Math.min(330, w * 0.42) + 22)) : 0;
  if (reserve !== REPLAY_THINK_RESERVE) {
    REPLAY_THINK_RESERVE = reserve;
    resizeCanvas();
  }
}

function hideReplayThinkUI() {
  const p = $('#replayThinkPrompt'); if (p) p.hidden = true;
  const panel = $('#replayThinkPanel'); if (panel) panel.hidden = true;
  updateReplayThinkLayout();
}

function beginReplayThinking(replay) {
  REPLAY_THINK_MODE = null;
  REPLAY_THINK_BUSY = false;
  REPLAY_THINK_CACHE = new Map();
  const calls = replayAllApiCalls(replay).filter((c) => c.reasoning);
  if (!calls.length) { hideReplayThinkUI(); return; }
  updateReplayThinkLayout();
  const prompt = $('#replayThinkPrompt');
  const text = $('#replayThinkPromptText');
  if (!prompt) return;
  if (text) text.textContent = `本回放有 ${calls.length} 条模型思考片段，是否在空白处显示？`;
  const tr = $('#replayThinkTranslate');
  if (tr) tr.hidden = !replayThinkingEnglish(replay);
  prompt.hidden = false;
  const panel = $('#replayThinkPanel'); if (panel) panel.hidden = true;
  updateReplayThinkLayout();
}

function setReplayThinkMode(mode) {
  REPLAY_THINK_MODE = mode;
  const prompt = $('#replayThinkPrompt'); if (prompt) prompt.hidden = true;
  if (mode === 'hide') {
    const panel = $('#replayThinkPanel'); if (panel) panel.hidden = true;
    updateReplayThinkLayout();
    return;
  }
  renderReplayThinking();
}

async function translateReplayText(call) {
  if (REPLAY_THINK_CACHE.has(call.id)) return REPLAY_THINK_CACHE.get(call.id);
  const profile = getAiProfile(S.translateAiId) || activeAiProfile();
  if (!profile || !profile.apiKey) throw new Error('所选翻译模型未配置 API Key');
  const src = String(call.reasoning || '').slice(0, 6000);
  const raw = await callLLM([
    { role: 'system', content: '把下面的模型思考片段翻译成简体中文，保留代码、JSON、数字和专有名词，只输出译文。' },
    { role: 'user', content: src },
  ], 1600, profile, null, null);
  const out = String(raw || '').trim();
  REPLAY_THINK_CACHE.set(call.id, out);
  return out;
}

async function renderReplayThinking() {
  if (!REPLAY_STATE) return;
  const panel = $('#replayThinkPanel');
  if (!panel) return;
  if (!REPLAY_THINK_MODE || REPLAY_THINK_MODE === 'hide' || REPLAY_STATE.index < 0) { panel.hidden = true; updateReplayThinkLayout(); return; }
  const seg = (REPLAY_STATE.segments || [])[REPLAY_STATE.index];
  const calls = replaysForSegmentSafe(REPLAY_STATE.replay, seg);
  if (!calls.length) { panel.hidden = true; updateReplayThinkLayout(); return; }
  panel.hidden = false;
  updateReplayThinkLayout();
  $('#replayThinkTitle').textContent = seg && seg.type === 'sandbox' ? `模型思考 · 沙箱 ${seg.ordinal + 1}/${replaySandboxItems(seg.shot).length}` : `模型思考 · 第 ${REPLAY_STATE.index + 1} 杆`;
  $('#replayThinkMeta').textContent = `${calls.length} 条 · ${REPLAY_THINK_MODE === 'translate' ? '中文翻译' : '原始片段'}`;
  const body = $('#replayThinkBody');
  if (REPLAY_THINK_MODE === 'translate') {
    body.textContent = '翻译中…';
    if (REPLAY_THINK_BUSY) return;
    REPLAY_THINK_BUSY = true;
    try {
      for (const call of calls) await translateReplayText(call);
    } catch (e) {
      REPLAY_THINK_BUSY = false;
      body.textContent = '翻译失败：' + (e && e.message ? e.message : e);
      showToast('思考翻译失败，已保留原文', true);
      REPLAY_THINK_MODE = 'show';
      renderReplayThinking();
      return;
    }
    REPLAY_THINK_BUSY = false;
  }
  body.innerHTML = calls.map((call) => {
    const text = REPLAY_THINK_MODE === 'translate' ? (REPLAY_THINK_CACHE.get(call.id) || '（翻译为空）') : (call.reasoning || '');
    const meta = [call.model, call.thinkLevel, call.call ? '第' + call.call + '次调用' : ''].filter(Boolean).join(' · ');
    return `<div class="rtp-call"><b>${esc(meta || 'API 思考')}</b>${esc(text)}</div>`;
  }).join('');
}

function openReplay() {
  if (REPLAY_ACTIVE) return;
  const list = replayListAll();
  if (!list.length) { showToast('还没有可回放的对局', true); return; }
  clearTimeout(aiTimer);
  aiToken++;
  if (G && G.aiThinking) G.aiThinking = false;
  const welcomeWasOpen = $('#welcome').classList.contains('show');
  clearTimeout(toastTimer);
  const toastEl = $('#toast');
  if (toastEl) toastEl.classList.remove('show');
  REPLAY_LIVE = { G, paused, base: null, welcomeWasOpen };
  hideWelcome();
  REPLAY_STATE = {
    list,
    replay: list[list.length - 1],
    mode: 'match',
    segments: [],
    index: -1,
    playing: false,
    anim: 0,
    base: replayClone(G),
    timer: 0,
  };
  closeAllModals();
  paused = true;
  REPLAY_ACTIVE = true;
  document.body.classList.add('replay-mode');
  resizeCanvas();
  $('#replayModal').classList.add('show');
  $('#replaySound') && ($('#replaySound').textContent = '');
  renderReplaySelect(list[list.length - 1]);
  $$('.replay-modes button').forEach((b) => b.classList.toggle('active', b.dataset.rmode === 'match'));
  replayLoad(list[list.length - 1]);
}

function closeReplay() {
  if (!REPLAY_ACTIVE) return;
  if (BALL_EDIT.active) leaveBallEdit(false);
  replayStopAnim();
  REPLAY_STATE.playing = false;
  $('#replayModal').classList.remove('show');
  document.body.classList.remove('replay-mode');
  resizeCanvas();
  const live = REPLAY_LIVE;
  REPLAY_ACTIVE = false;
  G = live ? live.G : G;
  paused = false;
  const welcomeWasOpen = !!(live && live.welcomeWasOpen);
  REPLAY_LIVE = null;
  REPLAY_STATE = null;
  REPLAY_TINT = null;
  hideReplayThinkUI();
  REPLAY_THINK_MODE = null;
  REPLAY_THINK_RESERVE = 0;
  REPLAY_GUIDE = null;
  tableCache = null;
  if (welcomeWasOpen) showWelcome();
  updateHUD();
  updateCueDock();
  if (!welcomeWasOpen && G && G.phase === 'over') showOver();
  else if (!welcomeWasOpen && G && !anyModalOpen()) maybeAi();
}

function replayLoad(replay) {
  if (!REPLAY_STATE || !replay) return;
  if (BALL_EDIT.active) leaveBallEdit(true);
  REPLAY_CONTINUE_CHOICE = 'human';
  REPLAY_STATE.replay = replay;
  REPLAY_STATE.segments = buildReplaySegments(replay, REPLAY_STATE.mode);
  REPLAY_STATE.index = -1;
  REPLAY_STATE.playing = false;
  replayStopAnim();
  const label = replayKindLabel(replay);
  $('#replayTitle').textContent = `${label ? label + ' · ' : ''}${modeName(replay.mode)} · ${replayFullDateText(replay)}`;
  $('#replayRange').max = String(REPLAY_STATE.segments.length);
  $('#replayRange').value = '0';
  REPLAY_TINT = null;
  replayShowShot(-1, false);
  replayUpdateControls();
  beginReplayThinking(replay);
  refreshReplayContinueModelButton();
}

function replayGameFromSnapshot(snap) {
  if (!snap || !REPLAY_STATE) return null;
  const g = replayClone(REPLAY_STATE.base) || {};
  const replay = REPLAY_STATE.replay || {};
  g.mode = snap.mode || g.mode;
  g.R = snap.R || g.R;
  g.balls = (snap.balls || []).map((b) => ({ ...b, vx: 0, vy: 0 }));
  g.balls.rackApexId = g.balls[0] ? g.balls[0].id : undefined;
  g.players = (snap.players || []).map((p) => ({ ...p, isAI: false }));
  g.seats = (snap.seats || replay.seats || g.seats || []).map((s) => ({ ...s }));
  if (g.seats.length) {
    g.seatNames = computeSeatNames(g.seats);
    g.opponent = seatsOpponent(g.seats);
    g.players.forEach((p, i) => { p.isAI = !!g.seats[i] && (g.seats[i].type === 'local' || g.seats[i].type === 'ai' || g.seats[i].type === 'custom' || String(g.seats[i].type).startsWith('bot-')); });
  }
  g.trustees = [null, null];
  g.current = snap.current === 1 ? 1 : 0;
  g.winner = snap.winner === undefined ? null : snap.winner;
  g.overReason = snap.overReason || '';
  g.breakShot = !!snap.breakShot;
  g.openTable = !!snap.openTable;
  g.ballInHand = false;
  g.snooker = snap.snooker ? { ...snap.snooker } : null;
  g.log = Array.isArray(snap.log) ? snap.log.slice(-10) : [];
  g.phase = 'shooting';
  g.net = null;
  g.opponent = 'human';
  g.aiThinking = false;
  g.aiPlan = null;
  g.aimHint = null;
  g.pocketAnims = [];
  g.draggingCue = false;
  g.firstContact = null;
  g.pottedThisShot = [];
  g.resolvePending = false;
  g.shotActive = false;
  g.power = 0.1;
  g.fineDelta = 0;
  g.aimAngle = 0;
  g.shake = 0;
  g.shakeUntil = 0;
  g.lastFoul = '';
  g.cueStrike = 0;
  return g;
}

function replayShowSnapshot(snap) {
  const g = replayGameFromSnapshot(snap);
  if (!g) return;
  G = g;
  paused = true;
  // Keep the table cache across replay steps; only the balls/log change.
  updateReplayContinueButton();
}

function replayShowFrame(frame) {
  if (!G || !frame) return;
  const map = new Map((frame.balls || []).map((b) => [b[0], b]));
  for (const b of G.balls) {
    const f = map.get(b.id);
    if (!f) { if (b.active) b.pocketed = true; b.active = false; b.vx = 0; b.vy = 0; continue; }
    b.active = true; b.pocketed = false;
    b.x = f[1];
    b.y = f[2];
    b.vx = 0; b.vy = 0;
  }
}

function replayStopAnim() {
  if (!REPLAY_STATE) return;
  REPLAY_STATE.anim++;
  clearTimeout(REPLAY_STATE.timer);
  REPLAY_STATE.timer = 0;
}

function replaySandboxShot(sb) {
  const own = sb && sb.shot && typeof sb.shot === 'object' ? sb.shot : null;
  const sim = sb && sb.result && sb.result.shot ? sb.result.shot : null;
  const src = own || sim || {};
  const angle = Number(src.angleDeg ?? src.angle);
  const power = Number(src.power ?? src.powerPct);
  return {
    angleDeg: Number.isFinite(angle) ? angle : null,
    power: Number.isFinite(power) ? (power <= 1 ? Math.round(power * 100) : Math.round(power)) : null,
  };
}

function setReplayGuide(seg) {
  if (!seg || !REPLAY_STATE) { REPLAY_GUIDE = null; return; }
  const replay = REPLAY_STATE.replay;
  let angle = null, power = 0.5, before = null;
  if (seg.type === 'sandbox') {
    const sb = seg.sandbox || {};
    const sbShot = replaySandboxShot(sb);
    const deg = sbShot.angleDeg;
    if (Number.isFinite(deg)) angle = deg * Math.PI / 180;
    power = (sbShot.power || 50) / 100;
    before = sb.before || (seg.shot && seg.shot.before) || replay.initial;
  } else if (seg.shot) {
    angle = Number(seg.shot.angle);
    power = Number(seg.shot.power) || 0.5;
    before = seg.shot.before || replay.initial;
  }
  if (!Number.isFinite(angle) || !before) { REPLAY_GUIDE = null; return; }
  REPLAY_GUIDE = { angle, power: clamp(power, 0.05, 1), before, type: seg.type };
}

function clearReplayGuide() {
  REPLAY_GUIDE = null;
}

function drawReplayGuide(now) {
  if (!REPLAY_ACTIVE || !REPLAY_GUIDE_ENABLED || !REPLAY_GUIDE) return;
  const g = REPLAY_GUIDE;
  const snap = g.before;
  const cue = (snap.balls || []).find((b) => b.id === 0 && b.active);
  if (!cue) return;
  const R = snap.R || (G && G.R) || 11.2;
  const dx = Math.cos(g.angle), dy = Math.sin(g.angle);
  let bestT = Infinity, hit = null;
  for (const b of (snap.balls || [])) {
    if (!b.active || b.id === 0) continue;
    const t = rayCircle(cue.x, cue.y, dx, dy, b.x, b.y, 2 * R);
    if (t !== null && t > 0.01 && t < bestT) { bestT = t; hit = b; }
  }
  const minX = TABLE.x + R, maxX = TABLE.x + TABLE.w - R;
  const minY = TABLE.y + R, maxY = TABLE.y + TABLE.h - R;
  let tx = Infinity, ty = Infinity;
  if (dx > 0.00001) tx = (maxX - cue.x) / dx; else if (dx < -0.00001) tx = (minX - cue.x) / dx;
  if (dy > 0.00001) ty = (maxY - cue.y) / dy; else if (dy < -0.00001) ty = (minY - cue.y) / dy;
  const wallT = Math.min(tx, ty);
  const useHit = hit && bestT < wallT;
  const endT = useHit ? bestT : wallT;
  if (!Number.isFinite(endT)) return;
  const end = { x: cue.x + dx * endT, y: cue.y + dy * endT };
  const ghost = useHit ? { x: cue.x + dx * bestT, y: cue.y + dy * bestT } : null;
  ctx.save();
  ctx.lineCap = 'round';
  ctx.setLineDash([9, 9]);
  ctx.lineDashOffset = -(now / 55) % 18;
  ctx.strokeStyle = 'rgba(126,224,236,.72)';
  ctx.lineWidth = 2.1;
  ctx.beginPath();
  ctx.moveTo(cue.x + dx * (R + 1), cue.y + dy * (R + 1));
  ctx.lineTo(end.x, end.y);
  ctx.stroke();
  if (ghost) {
    ctx.setLineDash([4, 4]);
    ctx.lineWidth = 1.6;
    ctx.strokeStyle = 'rgba(126,224,236,.8)';
    ctx.beginPath(); ctx.arc(ghost.x, ghost.y, R, 0, Math.PI * 2); ctx.stroke();
    const ox = hit.x - ghost.x, oy = hit.y - ghost.y;
    const od = Math.hypot(ox, oy) || 1;
    const arrow = { x: hit.x + (ox / od) * 88, y: hit.y + (oy / od) * 88 };
    ctx.setLineDash([]);
    ctx.strokeStyle = 'rgba(227,193,115,.6)';
    ctx.lineWidth = 1.4;
    ctx.beginPath(); ctx.moveTo(hit.x, hit.y); ctx.lineTo(arrow.x, arrow.y); ctx.stroke();
    drawArrow(arrow.x, arrow.y, Math.atan2(oy, ox), 7, 'rgba(227,193,115,.75)');
    ctx.strokeStyle = 'rgba(255,255,255,.18)';
    ctx.beginPath(); ctx.moveTo(ghost.x, ghost.y); ctx.lineTo(hit.x, hit.y); ctx.stroke();
  } else {
    const nx = dx > 0 ? -1 : 1, ny = dy > 0 ? -1 : 1;
    ctx.strokeStyle = 'rgba(126,224,236,.32)';
    ctx.beginPath();
    if (Math.abs(dx) >= Math.abs(dy)) ctx.moveTo(end.x, end.y); else ctx.moveTo(end.x, end.y);
    ctx.lineTo(end.x + (Math.abs(dx) >= Math.abs(dy) ? nx * 120 : 0), end.y + (Math.abs(dx) >= Math.abs(dy) ? 0 : ny * 120));
    ctx.stroke();
  }
  ctx.restore();
}

function replaySandboxAfter(base, sb) {
  const snap = replayClone(base) || {};
  const r = sb.result || {};
  if (Array.isArray(r.balls) && Array.isArray(snap.balls)) {
    const map = new Map(r.balls.map((b) => [b.id, b]));
    snap.balls = snap.balls.map((b) => {
      const x = map.get(b.id);
      if (!x) return { ...b, active: false, pocketed: true };
      return { ...b, x: x.x, y: x.y, active: !!x.active, pocketed: !!x.pocketed };
    });
  }
  if (Array.isArray(r.scores)) snap.players = (snap.players || []).map((p, i) => ({ ...p, score: r.scores[i] ?? p.score }));
  if (r.nextPlayer !== undefined) snap.current = r.nextPlayer;
  if (r.winner !== undefined) snap.winner = r.winner;
  snap.ballInHand = !!r.ballInHand;
  if (Array.isArray(r.log)) snap.log = r.log.map((text) => ({ text, hl: false }));
  return snap;
}

function replayShowShot(i, animate, done) {
  if (!REPLAY_STATE) return;
  const replay = REPLAY_STATE.replay;
  const segs = REPLAY_STATE.segments || [];
  i = clamp(Math.round(i), -1, segs.length - 1);
  replayStopAnim();
  REPLAY_STATE.index = i;
  $('#replayRange').value = String(i + 1);
  $('#replayCounter').textContent = `${i < 0 ? 0 : i + 1} / ${segs.length}`;
  replayRenderInfo();
  replayRenderTrace();
  replayRenderCaption();
  renderReplayThinking();
  updateReplayCosts(i < 0 ? null : segs[i]);
  replayUpdateControls();
  if (i < 0) {
    REPLAY_TINT = null;
    clearReplayGuide();
    replayShowSnapshot(replay.initial);
    if (done) done();
    return;
  }
  const seg = segs[i];
  let before, after, frames, tint;
  if (seg.type === 'sandbox') {
    const sb = seg.sandbox || {};
    before = sb.before || seg.shot.before || replay.initial;
    after = replaySandboxAfter(before, sb);
    frames = (sb.result && sb.result.frames) || [];
    tint = seg.color ? seg.color.color : null;
  } else {
    const shot = seg.shot;
    before = shot.before || replay.initial;
    after = shot.after || before;
    frames = shot.frames || [];
    tint = null;
  }
  REPLAY_TINT = tint;
  replayShowSnapshot(before);
  setReplayGuide(seg);
  if (!animate) {
    replayShowSnapshot(after);
    if (done) done();
    return;
  }
  const id = ++REPLAY_STATE.anim;
  const needHold = animate && (seg.type === 'sandbox' || (seg.type === 'shot' && segs[i - 1] && segs[i - 1].type === 'sandbox'));
  const playFrames = () => {
    if (!REPLAY_ACTIVE || !REPLAY_STATE || REPLAY_STATE.anim !== id) return;
    if (frames.length < 2) {
      replayShowSnapshot(after);
      if (done) done();
      return;
    }
    const started = performance.now();
    const lastT = Math.max(1, frames[frames.length - 1].t || 1);
    const duration = clamp(lastT, 450, 3800);
    const step = (now) => {
      if (!REPLAY_ACTIVE || !REPLAY_STATE || REPLAY_STATE.anim !== id) return;
      const elapsed = now - started;
      // Each replay turn starts at half speed for its first 0.3s.
      const mapped = elapsed < 300 ? elapsed * 0.5 : elapsed - 150;
      let frame = frames[0];
      for (const f of frames) { if (f.t <= mapped + 30) frame = f; else break; }
      replayShowFrame(frame);
      if (mapped < duration) {
        requestAnimationFrame(step);
      } else {
        replayShowSnapshot(after);
        REPLAY_TINT = tint;
        if (done) done();
      }
    };
    requestAnimationFrame(step);
  };
  if (needHold) {
    REPLAY_STATE.timer = setTimeout(() => {
      if (!REPLAY_ACTIVE || !REPLAY_STATE || REPLAY_STATE.anim !== id) return;
      REPLAY_STATE.timer = 0;
      playFrames();
    }, 1000);
    return;
  }
  playFrames();
}

function updateReplayContinueButton() {
  const btn = $('#replayContinueGo');
  if (!btn) return;
  if (!REPLAY_STATE || !G) { btn.disabled = true; btn.textContent = '从这开打'; return; }
  const norm = normalizeReplayPosition(replayCurrentFrameSnapshot());
  const run = $('#replayContinueRun');
  const isAIChoice = !!(REPLAY_CONTINUE_CHOICE && REPLAY_CONTINUE_CHOICE !== 'human');
  if (norm.invalid) {
    btn.disabled = false;
    btn.textContent = '残局不合法';
    btn.title = '当前残局不合法，可先摆球或切到其他帧';
    if (run) { run.hidden = true; run.disabled = true; }
  } else if (!norm.ok) {
    btn.disabled = true;
    btn.textContent = '已结束';
    btn.title = norm.reason || '该位置对局已结束';
    if (run) { run.hidden = true; run.disabled = true; }
  } else {
    btn.disabled = false;
    btn.textContent = isAIChoice ? '让它打一杆' : '从这开打';
    btn.title = isAIChoice ? '让所选模型只打这一杆，然后交回给你' : '从当前回放帧直接开打';
    if (run) {
      run.hidden = !isAIChoice;
      run.disabled = !isAIChoice;
    }
  }
}

function replayUpdateControls() {
  if (!REPLAY_STATE) return;
  $('#replayPlay').textContent = REPLAY_STATE.playing ? 'Ⅱ' : '▶';
  $('#replayPrev').disabled = REPLAY_STATE.index < 0;
  $('#replayNext').disabled = REPLAY_STATE.index >= (REPLAY_STATE.segments || []).length - 1;
  updateReplayContinueButton();
}

function replayFreezeFrame() {
  if (!REPLAY_STATE) return;
  if (REPLAY_STATE.playing) {
    REPLAY_STATE.playing = false;
    replayStopAnim();
    replayUpdateControls();
  }
}

function callbackSeatIsAI(seat) {
  if (!seat) return false;
  return seat.type === 'local' || seat.type === 'ai' || seat.type === 'custom' || String(seat.type).startsWith('bot-');
}

function replayCurrentFrameSnapshot() {
  if (!REPLAY_STATE || !G) return null;
  try { return replayClone(gameSnapshot()); } catch (e) { return null; }
}

function liveGameFromReplaySnapshot(snap) {
  if (!snap || !REPLAY_STATE) return null;
  const replay = REPLAY_STATE.replay || {};
  const g = replayGameFromSnapshot(snap);
  if (!g) return null;
  g.replayMode = replay.mode || g.replayMode || g.mode;
  g.seats = (snap.seats || replay.seats || g.seats || []).slice(0, 2).map((x) => ({ ...x }));
  if (!g.seats[0]) g.seats[0] = { type: 'human', difficulty: g.difficulty || S.difficulty || 'normal', thinkLevel: 'none' };
  if (!g.seats[1]) g.seats[1] = { type: 'human', difficulty: g.difficulty || S.difficulty || 'normal', thinkLevel: 'none' };
  g.seatNames = computeSeatNames(g.seats);
  g.opponent = seatsOpponent(g.seats);
  g.players.forEach((p, i) => { p.isAI = callbackSeatIsAI(g.seats[i]); });
  g.phase = (snap.winner !== null && snap.winner !== undefined) || snap.phase === 'over'
    ? 'over'
    : (snap.ballInHand ? 'ballInHand' : 'aim');
  g.ballInHand = !!snap.ballInHand;
  g.winner = snap.winner === undefined ? null : snap.winner;
  g.overReason = snap.overReason || '';
  g.breakShot = !!snap.breakShot;
  g.openTable = !!snap.openTable;
  g.snooker = snap.snooker ? { ...snap.snooker } : null;
  g.log = Array.isArray(snap.log) ? snap.log.slice(-10) : [];
  g.net = null;
  g.aiThinking = false;
  g.aiPlan = null;
  g.aiRetry = 0;
  g.aiSandboxUsed = [0, 0];
  g.aiAdvancedUsed = [0, 0];
  g.aiAdvancedMarks = [[], []];
  g.playerSandboxUsed = [0, 0];
  g.playerSandboxShotUsed = [0, 0];
  g.apiConnFailures = [0, 0];
  g.apiRespFailures = [0, 0];
  g.apiFailureLog = [[], []];
  g.playerCosts = [{ calls: 0, cost: {} }, { calls: 0, cost: {} }];
  g.costStart = { ...(S.tokenUsage && S.tokenUsage.cost || {}) };
  g.startedAt = Date.now();
  g.current = snap.current === 1 ? 1 : 0;
  g.aimAngle = 0;
  g.fineDelta = 0;
  g.power = 0.1;
  g.lastFoul = '';
  g.replayOneShot = null;
  g.trustees = [null, null];
  g.pottedThisShot = [];
  g.firstContact = null;
  g.resolvePending = false;
  g.shotActive = false;
  g.breakShot = !!snap.breakShot;
  g.aiLevel = { 0: g.seats[0].difficulty || S.difficulty || 'normal', 1: g.seats[1].difficulty || S.difficulty || 'normal' };
  return g;
}

// Keep the replay start button in sync with the currently displayed frame.


function normalizeReplayTakeover(g, snap) {
  if (!g) return false;
  const wasOpponent = snap && snap.current === 1;
  if (wasOpponent) {
    const a = g.players[0], b = g.players[1];
    const ag = a.group, bg = b.group, as = a.score, bs = b.score;
    a.group = bg; b.group = ag;
    a.score = bs; b.score = as;
  }
  g.current = 0;
  g.seats[0] = { ...(g.seats[0] || {}), type: 'human', thinkLevel: 'none' };
  delete g.seats[0].aiId;
  g.seatNames = computeSeatNames(g.seats);
  g.opponent = seatsOpponent(g.seats);
  g.players[0].name = g.seatNames[0] || g.players[0].name;
  g.players[1].name = g.seatNames[1] || g.players[1].name;
  g.players[0].isAI = false;
  g.players[1].isAI = callbackSeatIsAI(g.seats[1]);
  return wasOpponent;
}

function applyReplayOneShot(g, choice) {
  if (!g || !choice || choice === 'human') return false;
  const original = { ...g.seats[0] };
  let seat = null;
  if (choice === 'local') {
    seat = { ...original, type: 'local', thinkLevel: 'none' };
  } else if (choice === 'custom') {
    if (!S.customAlgoLoaded) return false;
    seat = { ...original, type: 'custom', thinkLevel: 'none' };
  } else if (choice.startsWith('cpp:')) {
    const kind = choice.slice(4);
    const cfg = WASM_BOTS[kind];
    if (!cfg || (Array.isArray(cfg.modes) && !cfg.modes.includes(g.replayMode))) return false;
    seat = { ...original, type: 'bot-' + kind, thinkLevel: 'none' };
  } else if (choice.startsWith('llm:')) {
    const id = choice.slice(4);
    const profile = (S.aiProfiles || []).find((p) => p.id === id);
    if (!profile) return false;
    seat = { ...original, type: 'ai', aiId: id, thinkLevel: 'low' };
  }
  if (!seat) return false;
  g.seats[0] = seat;
  g.seatNames = computeSeatNames(g.seats);
  g.players[0].name = g.seatNames[0];
  g.players[0].isAI = true;
  g.replayOneShot = { seatIndex: 0, seat: original };
  g.aiThinking = false;
  g.aiRetry = 0;
  updateHUD();
  return true;
}

function restoreReplayOneShotSeat() {
  if (!G || !G.replayOneShot) return false;
  const os = G.replayOneShot;
  G.replayOneShot = null;
  if (G.seats && G.seats[os.seatIndex]) G.seats[os.seatIndex] = { ...os.seat };
  if (G.seats) {
    G.seatNames = computeSeatNames(G.seats);
    G.players.forEach((p, i) => { p.isAI = callbackSeatIsAI(G.seats[i]); if (G.seatNames[i]) p.name = G.seatNames[i]; });
  }
  updateHUD();
  showToast('本杆代打完成，继续由你操作');
  return true;
}

function normalizeReplayPosition(snap) {
  if (!snap) return { ok: false, terminal: false, invalid: true, reason: '残局不合法', snap: null };
  const out = replayClone(snap) || {};
  const balls = out.balls || (out.balls = []);
  for (const b of balls) {
    if (!b.active) b.pocketed = true;
    b.vx = 0; b.vy = 0;
    if (!b.active) continue;
    const p = POCKETS.find((pk) => Math.hypot(b.x - pk.x, b.y - pk.y) < pocketCapture(pk));
    if (p) { b.active = false; b.pocketed = true; }
  }
  const objectBalls = balls.filter((b) => b.id !== 0 && b.active);
  const cue = balls.find((b) => b.id === 0);
  const cueInactive = !cue || !cue.active;
  const mode = out.mode || '8ball';
  let terminal = false;
  let invalid = false;
  let reason = '';
  if (mode === 'snooker') {
    const sn = out.snooker || (out.snooker = { ballOn: 'red', redsLeft: 15, colorsPhase: false, lastColor: false, breakScore: 0, bestBreak: 0 });
    const reds = objectBalls.filter((b) => b.type === 'red').length;
    const colors = objectBalls.filter((b) => b.type === 'color');
    if (!reds && !colors.length) {
      invalid = true;
      reason = '残局不合法';
      sn.ballOn = null;
      sn.colorsPhase = true;
      sn.lastColor = false;
    } else {
      if (reds > 0) {
        if (!(sn.ballOn === 'red' || (sn.ballOn === 'color' && colors.length))) sn.ballOn = 'red';
        sn.colorsPhase = false;
        sn.lastColor = false;
      } else {
        const hasColor = (v) => colors.some((b) => b.value === v);
        if (sn.ballOn === null || sn.ballOn === undefined || sn.ballOn === 'red') {
          const low = colors.reduce((a, b) => (a.value <= b.value ? a : b));
          sn.ballOn = low.value;
          sn.colorsPhase = true;
          sn.lastColor = false;
        } else if (sn.ballOn === 'color') {
          sn.ballOn = 'last-color';
          sn.colorsPhase = false;
          sn.lastColor = true;
        } else if (sn.ballOn === 'last-color') {
          sn.colorsPhase = false;
          sn.lastColor = true;
        } else if (typeof sn.ballOn === 'number' && hasColor(sn.ballOn)) {
          sn.colorsPhase = true;
          sn.lastColor = false;
        } else {
          const low = colors.reduce((a, b) => (a.value <= b.value ? a : b));
          sn.ballOn = low.value;
          sn.colorsPhase = true;
          sn.lastColor = false;
        }
      }
      sn.redsLeft = reds;
      sn.breakScore = 0;
    }
  } else {
    if (!objectBalls.length) {
      invalid = true;
      reason = '残局不合法';
    } else if (mode === '8ball') {
      const eight = balls.find((b) => b.num === 8);
      if (!eight || !eight.active) {
        invalid = true;
        reason = '残局不合法';
      }
    } else if (mode === '9ball' || mode === '10ball' || mode === '3ball' || mode === '6ball') {
      const targetNum = mode === '10ball' ? 10 : mode === '6ball' ? 6 : mode === '3ball' ? 3 : 9;
      const key = balls.find((b) => b.num === targetNum);
      if (!key || !key.active) {
        invalid = true;
        reason = '残局不合法';
      }
    }
  }
  if (cueInactive || out.ballInHand) out.ballInHand = true;
  if (invalid) return { ok: false, terminal: false, invalid: true, reason: '残局不合法', snap: out };
  if (terminal) {
    out.phase = 'over';
    if (out.winner === null || out.winner === undefined) {
      if (mode === 'snooker' && Array.isArray(out.players) && out.players.length === 2) {
        const a = out.players[0].score || 0, b = out.players[1].score || 0;
        out.winner = a === b ? -1 : (a > b ? 0 : 1);
        out.overReason = out.winner === -1 ? '斯诺克平局' : '残局已结束';
      } else {
        out.overReason = reason;
      }
    }
    return { ok: false, terminal: true, invalid: false, reason, snap: out };
  }
  if (out.phase === 'over' || (out.winner !== null && out.winner !== undefined)) {
    return { ok: false, terminal: true, invalid: false, reason: '该帧对局已结束', snap: out };
  }
  out.phase = out.ballInHand ? 'ballInHand' : 'aim';
  return { ok: true, terminal: false, invalid: false, reason: '', snap: out };
}

function ballEditName(b) {
  if (!b) return '';
  if (b.id === 0) return '白球';
  if (b.type === 'red') return '红' + b.id;
  if (b.type === 'color') {
    return ({ yellow: '黄', green: '绿', brown: '棕', blue: '蓝', pink: '粉', black: '黑' })[b.colorName] || '彩';
  }
  return String(b.num || b.id);
}

function renderBallEditPalette() {
  if (!G) return;
  const host = $('#ballEditPalette');
  if (host) {
    host.innerHTML = G.balls.map((b) => `<button type="button" class="ball-edit-chip${b.active ? ' active' : ''}" data-ball-id="${b.id}" title="${b.active ? '点击移到袋里' : '点击放回台面'}">${esc(ballEditName(b))}</button>`).join('');
  }
  const count = $('#ballEditCount');
  if (count) count.textContent = `${G.balls.filter((b) => b.active).length}/${G.balls.length} 球在台`;
}

function enterBallEdit() {
  if (!REPLAY_STATE || !G || BALL_EDIT.active) return;
  replayFreezeFrame();
  BALL_EDIT.active = true;
  BALL_EDIT.dragId = null;
  BALL_EDIT.start = null;
  BALL_EDIT.backup = replayClone(gameSnapshot());
  paused = true;
  document.body.classList.add('ball-edit-mode');
  const bar = $('#ballEditBar');
  if (bar) bar.hidden = false;
  renderBallEditPalette();
  updateHUD();
}

function leaveBallEdit(restore) {
  if (!BALL_EDIT.active) return;
  const backup = BALL_EDIT.backup;
  BALL_EDIT.active = false;
  BALL_EDIT.dragId = null;
  BALL_EDIT.start = null;
  BALL_EDIT.backup = null;
  pointerActive = false;
  document.body.classList.remove('ball-edit-mode');
  const bar = $('#ballEditBar');
  if (bar) bar.hidden = true;
  if (restore && backup) replayShowSnapshot(backup);
  updateHUD();
}

function toggleBallEditBall(id) {
  if (!G || !BALL_EDIT.active) return;
  const b = G.balls.find((x) => x.id === id);
  if (!b) return;
  if (b.active) {
    b.active = false;
    b.pocketed = true;
    b.vx = 0; b.vy = 0;
  } else {
    b.active = true;
    b.pocketed = false;
    b.vx = 0; b.vy = 0;
    const px = b.spotX != null ? b.spotX : (b.id === 0 ? TABLE.x + TABLE.w * 0.2 : TABLE.x + TABLE.w * 0.5);
    const py = b.spotY != null ? b.spotY : TABLE.y + TABLE.h * 0.5;
    const pos = findFreeSpot(px, py, G.R, b);
    b.x = pos.x; b.y = pos.y;
  }
  renderBallEditPalette();
  updateHUD();
}

function saveReplayEndgame() {
  if (!REPLAY_STATE) return;
  replayFreezeFrame();
  const rawSnap = replayCurrentFrameSnapshot();
  if (!rawSnap) { showToast('当前没有可保存的残局', true); return; }
  const normalized = normalizeReplayPosition(rawSnap);
  if (normalized.invalid) { showToast('残局不合法', true); return; }
  const snap = normalized.snap || rawSnap;
  const replay = REPLAY_STATE.replay;
  const endgame = replayClone(replay) || {};
  Object.assign(endgame, {
    format: 'yigan-replay',
    version: APP_VERSION,
    createdAt: new Date().toISOString(),
    kind: 'endgame',
    mode: replay.mode,
    opponent: replay.opponent,
    difficulty: replay.difficulty,
    R: G.R,
    physics: { ...PHYS },
    shellAI: { ...G.shellAI },
    aiLevel: { ...G.aiLevel },
    priceCurrency: S.priceCurrency === 'USD' ? 'USD' : 'CNY',
    seats: (G.seats || replay.seats || []).map((x) => ({ ...x })),
    players: (G.players || []).map((p) => ({ name: p.name, group: p.group, score: p.score, isAI: false })),
    initial: snap,
    shots: [],
    pendingAi: [],
    pendingSandbox: [],
    apiCalls: [],
    currentShot: null,
    completed: false,
    winner: null,
    endedAt: null,
    finalState: null,
    finalized: true,
    archiveName: '',
    savedAt: '',
  });
  REPLAYS.push(endgame);
  REPLAYS.sort((a, b) => new Date(a.createdAt) - new Date(b.createdAt));
  if (REPLAYS.length > 30) REPLAYS.splice(0, REPLAYS.length - 30);
  archiveReplay(endgame);
  REPLAY_STATE.list = replayListAll();
  renderReplaySelect(REPLAY_STATE.replay);
  showToast(normalized.terminal ? '已保存为单独残局（终局帧）' : '已保存为单独残局');
}

function startReplayContinuation(action = 'one') {
  if (!REPLAY_STATE) return;
  const choice = REPLAY_CONTINUE_CHOICE || 'human';
  const replay = REPLAY_STATE.replay;
  const mode = replay.mode || (G && G.mode);
  if (choice.startsWith('cpp:')) {
    const kind = choice.slice(4);
    const cfg = WASM_BOTS[kind];
    if (!cfg || (Array.isArray(cfg.modes) && !cfg.modes.includes(mode))) { showToast('该 C++ 模型不支持当前模式', true); return; }
  } else if (choice.startsWith('llm:')) {
    const id = choice.slice(4);
    if (!(S.aiProfiles || []).some((p) => p.id === id)) { showToast('找不到该 LLM 配置', true); return; }
  } else if (choice === 'custom' && !S.customAlgoLoaded) {
    showToast('外部 C++ 未载入', true); return;
  }
  replayFreezeFrame();
  const rawSnap = replayCurrentFrameSnapshot();
  if (!rawSnap) { showToast('当前没有可继续的回放帧', true); return; }
  const normalized = normalizeReplayPosition(rawSnap);
  if (normalized.invalid) { showToast('残局不合法', true); return; }
  if (!normalized.ok) { showToast(normalized.reason || '这一帧不能继续开打', true); return; }
  const snap = normalized.snap;
  if (snap.winner !== null && snap.winner !== undefined) { showToast('该位置对局已结束，不能继续开打', true); return; }
  const g = liveGameFromReplaySnapshot(snap);
  if (!g) { showToast('无法从回放建立对局', true); return; }
  const swapped = normalizeReplayTakeover(g, snap);
  if (BALL_EDIT.active) leaveBallEdit(false);
  replayStopAnim();
  REPLAY_STATE.playing = false;
  $('#replayModal').classList.remove('show');
  document.body.classList.remove('replay-mode');
  REPLAY_ACTIVE = false;
  REPLAY_STATE = null;
  REPLAY_LIVE = null;
  REPLAY_TINT = null;
  hideReplayThinkUI();
  REPLAY_THINK_MODE = null;
  REPLAY_THINK_RESERVE = 0;
  REPLAY_GUIDE = null;
  paused = false;
  tableCache = null;
  clearTimeout(aiTimer);
  aiToken++;
  G = g;
  RECORDER = null;
  startReplayRecording(replay.mode, g.opponent, 'endgame-replay');
  if (g.phase === 'ballInHand') prepareCueForHand();
  if (g.phase === 'aim') {
    const cue = cueBall();
    const t = legalTargets()[0];
    if (cue && t) g.aimAngle = Math.atan2(t.y - cue.y, t.x - cue.x);
  }
  if (choice !== 'human') {
    if (action === 'continue') {
      const ok = setTrusteeChoice(choice);
      if (!ok) {
        showToast('无法为这一杆设置 C++/LLM', true);
        updateHUD();
        return;
      }
      showToast((swapped ? '已自动换座，' : '') + '从回放继续，已托管：' + trusteeChoiceLabel(choice));
    } else {
      if (!applyReplayOneShot(g, choice)) {
        showToast('无法为这一杆设置 C++/LLM', true);
        updateHUD();
        return;
      }
      showToast((swapped ? '已自动换座，' : '') + '本杆由模型代打，随后交回给你');
      setTimeout(() => { if (G && REPLAY_ACTIVE === false) maybeAi(); }, 320);
    }
  } else {
    showToast(swapped ? '已自动换座，从回放继续' : '已从回放继续');
  }
  resizeCanvas();
  updateHUD();
  updateCueDock();
  updatePowerUI();
}

function replayTogglePlay() {
  if (!REPLAY_STATE) return;
  if (REPLAY_STATE.playing) {
    REPLAY_STATE.playing = false;
    replayStopAnim();
    replayUpdateControls();
    return;
  }
  if (REPLAY_STATE.index >= (REPLAY_STATE.segments || []).length - 1) {
    REPLAY_STATE.index = -1;
  }
  REPLAY_STATE.playing = true;
  replayUpdateControls();
  replayPlayNext();
}

function replayPlayNext() {
  if (!REPLAY_STATE || !REPLAY_STATE.playing) return;
  const next = REPLAY_STATE.index + 1;
  if (next >= (REPLAY_STATE.segments || []).length) {
    REPLAY_STATE.playing = false;
    replayUpdateControls();
    return;
  }
  replayShowShot(next, true, () => {
    if (!REPLAY_STATE || !REPLAY_STATE.playing) return;
    REPLAY_STATE.timer = setTimeout(() => {
      if (REPLAY_STATE && REPLAY_STATE.playing) replayPlayNext();
    }, 620);
  });
}

function replayStep(delta) {
  if (!REPLAY_STATE) return;
  REPLAY_STATE.playing = false;
  replayStopAnim();
  replayShowShot(REPLAY_STATE.index + delta, false);
}

function setReplayMode(mode) {
  if (!REPLAY_STATE) return;
  REPLAY_STATE.mode = mode;
  $$('.replay-modes button').forEach((b) => b.classList.toggle('active', b.dataset.rmode === mode));
  REPLAY_STATE.playing = false;
  replayStopAnim();
  REPLAY_STATE.segments = buildReplaySegments(REPLAY_STATE.replay, mode);
  REPLAY_STATE.index = -1;
  $('#replayRange').max = String(REPLAY_STATE.segments.length);
  $('#replayRange').value = '0';
  REPLAY_TINT = null;
  replayShowShot(-1, false);
}

function replayBallLabel(b, mode) {
  if (!b) return '';
  if (mode === 'snooker') {
    if (b.type === 'red') return '红球';
    if (b.type === 'color') return cnColor(b.colorName || '');
  }
  if (b.num === 8) return '黑八';
  return b.num ? `${b.num} 号` : (b.type || '球');
}

function replayRenderCaption() {
  const el = $('#replayCaption');
  if (!el || !REPLAY_STATE) return;
  const i = REPLAY_STATE.index;
  if (i < 0) { el.textContent = '开球前 · 按播放看这局怎么打'; return; }
  const seg = (REPLAY_STATE.segments || [])[i];
  if (!seg) { el.textContent = ''; return; }
  if (seg.type === 'sandbox') {
    const total = replaySandboxItems(seg.shot).length;
    el.textContent = `沙箱试打 ${seg.ordinal + 1}/${total} · ${seg.color ? seg.color.name : ''}色 · 不是正式击球`;
  } else {
    const name = (REPLAY_STATE.replay.players && REPLAY_STATE.replay.players[seg.shot.player]) ? REPLAY_STATE.replay.players[seg.shot.player].name : seg.shot.playerName;
    el.textContent = `第 ${seg.shotIndex + 1} 杆 · ${name} 正式击球`;
  }
}

function replayRenderInfo() {
  if (!REPLAY_STATE) return;
  const el = $('#replayInfo');
  const replay = REPLAY_STATE.replay;
  const segs = REPLAY_STATE.segments || [];
  const i = REPLAY_STATE.index;
  const shots = replay.shots || [];
  if (i < 0) {
    el.innerHTML = `<div class="ri-shot">开球前 · ${shots.length} 杆对局</div>
      <div class="ri-row">${esc(modeName(replay.mode))} · ${esc(replay.opponent === 'api' ? '大模型' : replay.opponent === 'lan' ? '局域网' : replay.opponent === 'human' ? '双人' : '本地 AI')}</div>
      <div class="ri-row">点击 ▶ 开始播放；右上角切换“对局 / 对局+沙箱”。</div>`;
    return;
  }
  const seg = segs[i];
  if (!seg) return;
  if (seg.type === 'sandbox') {
    const sb = seg.sandbox || {};
    const r = sb.result || {};
    const shotNo = seg.shotIndex + 1;
    const total = replaySandboxItems(seg.shot).length;
    const potted = (r.potted || []).filter((b) => b.id !== 0).map((b) => replayBallLabel(b, replay.mode)).join('、') || '无';
    const first = r.first ? replayBallLabel(r.first, replay.mode) : '未碰球';
    const nextName = (replay.players && replay.players[r.nextPlayer]) ? replay.players[r.nextPlayer].name : '—';
    el.innerHTML = `<div class="ri-shot" style="color:${seg.color ? seg.color.color : 'var(--gold)'}">沙箱试打 ${seg.ordinal + 1} / ${total} · ${seg.color ? seg.color.name : ''}色 · 第 ${shotNo} 杆</div>
      <div class="ri-row"><b>这是 AI 在试打，不是正式击球。</b></div>
      <div class="ri-row">输入：角度 <b>${replaySandboxShot(sb).angleDeg ?? '—'}°</b> · 力度 <b>${replaySandboxShot(sb).power ?? '—'}%</b></div>
      <div class="ri-row">试打结果：首碰 <b>${esc(String(first))}</b> · 进球 <b>${esc(potted)}</b></div>
      <div class="ri-row">${r.cuePotted ? '白球落袋 · ' : ''}${r.foul ? '犯规：' + esc(r.foulReason || '') : '无犯规'} · 下一位 <b>${esc(String(nextName))}</b></div>
`;
    return;
  }
  const s = seg.shot;
  const p = (replay.players && replay.players[s.player]) ? replay.players[s.player].name : s.playerName;
  const potted = (s.potted || []).map((b) => replayBallLabel(b, replay.mode)).join('、') || '无';
  const nextName = (s.current != null && replay.players && replay.players[s.current]) ? replay.players[s.current].name : '—';
  const winnerName = s.winner != null ? ((replay.players[s.winner] || {}).name || ('P' + s.winner)) : '';
  el.innerHTML = `<div class="ri-shot">正式击球 · 第 ${seg.shotIndex + 1} / ${shots.length} 杆 · ${esc(p)}</div>
    <div class="ri-row">角度 <b>${s.angle == null ? '—' : (s.angle * 180 / Math.PI).toFixed(1) + '°'}</b> · 力度 <b>${Math.round((s.power || 0) * 100)}%</b></div>
    <div class="ri-row">首碰：<b>${s.first ? replayBallLabel(s.first, replay.mode) : '未碰球'}</b> · 入袋：<b>${esc(String(potted))}</b></div>
    <div class="ri-row">${s.cuePotted ? '白球落袋 · ' : ''}${s.foul ? '犯规：' + esc(s.foul) : '无犯规'}${winnerName ? ' · 胜者：' + esc(winnerName) : ' · 下一位：' + esc(String(nextName))}</div>
`;
}

function replayRenderTrace() {
  if (!REPLAY_STATE) return;
  const el = $('#replayTrace');
  const i = REPLAY_STATE.index;
  if (i < 0) {
    el.innerHTML = '<div class="replay-empty">点播放后，这里会说明每杆是谁打的、AI 怎么选、沙箱试打结果。</div>';
    return;
  }
  const replay = REPLAY_STATE.replay;
  const seg = (REPLAY_STATE.segments || [])[i];
  if (!seg) return;
  const s = seg.shot;
  const showSandbox = REPLAY_STATE.mode === 'thinking';
  const ai = s.ai || [];
  const sandbox = replaySandboxItems(s);
  const parts = [];
  for (const ev of ai) {
    if (!ev) continue;
    if (ev.type === 'decision') {
      const act = ev.try ? '要求沙箱试打' : '直接执行';
      parts.push(`<div class="rt-line rt-ai">第 ${ev.call || '?'} 次判断 · ${act} · 角度 ${Number.isFinite(ev.angle) ? ev.angle.toFixed(1) : '—'}° · 力度 ${Number.isFinite(ev.power) ? Math.round((ev.power > 1 ? ev.power / 100 : ev.power) * 100) : '—'}%${ev.reason ? ' · ' + esc(ev.reason) : ''}${ev.sandbox ? ` · 已用沙箱 ${ev.sandbox.used}/${ev.sandbox.limit}` : ''}</div>`);
    } else if (ev.type === 'final') {
      const src = String(ev.source || '').startsWith('api:') ? '大模型最终选择' : (ev.source === 'local-fallback' ? '大模型失败，本地接管' : '本地算法最终选择');
      parts.push(`<div class="rt-line rt-ai">${src} · 角度 ${Number.isFinite(ev.angle) ? (ev.angle * 180 / Math.PI).toFixed(1) + '°' : '—'} · 力度 ${Math.round((ev.power || 0) * 100)}%${ev.reason ? ' · ' + esc(ev.reason) : ''}</div>`);
    } else if (ev.type === 'api-failure') {
      parts.push(`<div class="rt-line rt-err">${ev.failureType === 'connection' ? 'API 连接失败 ' + (ev.connection || 0) + '/3' : 'API 返回失败 ' + (ev.response || 0) + '/15'}：${esc(ev.error || '')}</div>`);
    } else if (ev.type === 'error' || ev.type === 'invalid') {
      parts.push(`<div class="rt-line rt-err">${ev.type === 'invalid' ? '输出不合法' : '模型错误'}：${esc(ev.error || '')}</div>`);
    } else if (ev.type === 'limit') {
      parts.push(`<div class="rt-line rt-err">沙箱已到上限 ${ev.limit} 次，这一杆不能再试打。</div>`);
    }
  }
  if (showSandbox) {
    const legend = SANDBOX_TINTS.map((c, n) => `<span style="color:${c.color}">● ${c.name}</span>`).join(' ');
    parts.push(`<div class="rt-line rt-legend">沙箱颜色：${legend} · 每种颜色代表一次试打</div>`);
    for (let sj = 0; sj < sandbox.length; sj++) {
      const ev = sandbox[sj];
      const color = SANDBOX_TINTS[sj % SANDBOX_TINTS.length];
      const r = ev.result || {};
      const first = r.first ? replayBallLabel(r.first, replay.mode) : '未碰球';
      const potted = (r.potted || []).filter((b) => b.id !== 0).map((b) => replayBallLabel(b, replay.mode)).join('、') || '无';
      const nextName = (replay.players && replay.players[r.nextPlayer]) ? replay.players[r.nextPlayer].name : '—';
      parts.push(`<div class="rt-line rt-sb" style="color:${color.color}">${color.name}色沙箱 #${sj + 1} · ${replaySandboxShot(ev).angleDeg != null ? replaySandboxShot(ev).angleDeg + '° / ' + replaySandboxShot(ev).power + '%' : ''} → 首碰 ${esc(String(first))} · 进球 ${esc(potted)}${r.cuePotted ? ' · 白球落袋' : ''}${r.foul ? ' · 犯规 ' + esc(r.foulReason || '') : ''} · 下一位 ${esc(String(nextName))}</div>`);
    }
  }
  if (!parts.length) {
    const who = replay.players && replay.players[s.player] ? replay.players[s.player].name : s.playerName;
    el.innerHTML = `<div class="replay-empty">这杆由 ${esc(who || '本地 AI')} 计算，没有调用大模型${showSandbox ? '，也没有沙箱试打' : '；切到“对局+沙箱”可看沙箱记录'}。</div>`;
  } else {
    el.innerHTML = `<div class="rt-head">${showSandbox ? '这杆 AI 怎么选 · 含沙箱试打' : '这杆 AI 怎么选'}</div>` + parts.join('');
  }
}

function openExportModal() {
  if (!REPLAY_STATE) { showToast('没有可导出的回放', true); return; }
  openModal('exportModal');
}

function buildExportPayload(replay, opts) {
  const out = JSON.parse(JSON.stringify(replay));
  const shots = out.shots || [];
  if (!opts.sandbox) {
    for (const shot of shots) delete shot.sandbox;
    delete out.pendingSandbox;
  }
  if (!opts.frames) {
    for (const shot of shots) {
      delete shot.frames;
      for (const sb of (shot.sandbox || [])) {
        if (sb.result) delete sb.result.frames;
      }
    }
  }
  const calls = Array.isArray(out.apiCalls) ? out.apiCalls : [];
  if (!opts.api && !opts.thinking) {
    delete out.apiCalls;
  } else {
    for (const c of calls) {
      if (!opts.thinking) { delete c.reasoning; }
      if (!opts.api) {
        delete c.request;
        delete c.responseText;
        delete c.output;
        delete c.usage;
        delete c.status;
        delete c.attempt;
      }
    }
    out.apiCalls = calls;
  }
  out.exportOptions = {
    match: true,
    sandbox: !!opts.sandbox,
    thinking: !!opts.thinking,
    api: !!opts.api,
    frames: !!opts.frames,
    exportedAt: new Date().toISOString(),
  };
  return out;
}

async function exportReplay() {
  if (!REPLAY_STATE) return;
  const replay = REPLAY_STATE.replay;
  const opts = {
    sandbox: !!($('#exportSandbox') && $('#exportSandbox').checked),
    thinking: !!($('#exportThinking') && $('#exportThinking').checked),
    api: !!($('#exportApi') && $('#exportApi').checked),
    frames: !!($('#exportFrames') && $('#exportFrames').checked),
  };
  const json = JSON.stringify(buildExportPayload(replay, opts), null, 2);
  const d = new Date(replay.createdAt);
  const stamp = `${d.getFullYear()}${String(d.getMonth() + 1).padStart(2, '0')}${String(d.getDate()).padStart(2, '0')}-${String(d.getHours()).padStart(2, '0')}${String(d.getMinutes()).padStart(2, '0')}`;
  const name = `yigan-replay-${stamp}-export.json`;
  const res = await pickSaveFile(name, json, 'application/json');
  if (!res.ok) {
    if (res.error !== 'canceled') showToast('导出失败：' + (res.error || '未选择位置'), true);
    return;
  }
  showToast('已导出：' + (res.name || name));
}

async function saveEncryptedArchive() {
  if (!REPLAY_STATE) { showToast('没有可保存的回放', true); return; }
  const password = await askPassword('保存加密存档', '设置一个密码。完整沙箱、模型思考、API 调用都会保留。');
  if (!password) return;
  if (String(password).length < 4) { showToast('密码至少 4 位', true); return; }
  try {
    const compact = !!($('#archiveCompact') && $('#archiveCompact').checked);
    const replay = compact ? compactReplay(REPLAY_STATE.replay) : REPLAY_STATE.replay;
    const text = JSON.stringify(replay);
    const encrypted = await encryptReplayText(text, String(password));
    const d = new Date(replay.createdAt);
    const stamp = `${d.getFullYear()}${String(d.getMonth() + 1).padStart(2, '0')}${String(d.getDate()).padStart(2, '0')}-${String(d.getHours()).padStart(2, '0')}${String(d.getMinutes()).padStart(2, '0')}`;
    const res = await pickSaveFile(`yigan-replay-${stamp}${compact ? '-compact' : ''}.yigan`, encrypted, 'application/octet-stream');
    if (!res.ok) {
      if (res.error !== 'canceled') showToast('存档失败：' + (res.error || '未选择位置'), true);
      return;
    }
    showToast('加密存档已保存：' + (res.name || ''));
  } catch (e) {
    showToast('存档加密失败：' + (e && e.message ? e.message : e), true);
  }
}

async function importReplayArchive() {
  const file = await pickOpenFile(CAPS.exe ? '.dll' : '*/*');
  if (!file.ok) {
    if (file.error !== 'canceled') showToast('导入失败：' + (file.error || '无法读取'), true);
    return;
  }
  try {
    let text = file.text || '';
    let obj;
    try { obj = JSON.parse(text); } catch (e) { throw new Error('不是 JSON 存档'); }
    if (obj && obj.format === 'yigan-replay-encrypted') {
      const password = await askPassword('解密回放存档', '输入保存时设置的密码。');
      if (!password) return;
      text = await decryptReplayText(text, String(password));
      obj = JSON.parse(text);
    }
    if (!obj || obj.format !== 'yigan-replay' || !Array.isArray(obj.shots)) {
      throw new Error('不是有效的回放存档');
    }
    expandCompactReplay(obj);
    obj.archiveName = '';
    obj.importedAt = new Date().toISOString();
    REPLAYS.push(obj);
    REPLAYS.sort((a, b) => new Date(a.createdAt) - new Date(b.createdAt));
    if (REPLAYS.length > 30) REPLAYS.splice(0, REPLAYS.length - 30);
    archiveReplay(obj);
    updateReplayUI();
    closeModal('exportModal');
    if (REPLAY_ACTIVE && REPLAY_STATE) {
      REPLAY_STATE.list = replayListAll();
      renderReplaySelect(REPLAY_STATE.list[REPLAY_STATE.list.length - 1]);
      replayLoad(REPLAY_STATE.list[REPLAY_STATE.list.length - 1]);
    } else {
      openReplay();
    }
    showToast('存档已导入');
  } catch (e) {
    showToast('导入失败：' + (e && e.message ? e.message : e), true);
  }
}

function bindReplay() {
  $('#menuReplay').addEventListener('click', openReplay);
  $('#replayClose').addEventListener('click', closeReplay);
  $('#replayPlay').addEventListener('click', replayTogglePlay);
  $('#replayPrev').addEventListener('click', () => replayStep(-1));
  $('#replayNext').addEventListener('click', () => replayStep(1));
  $('#replayRange').addEventListener('input', (e) => {
    if (!REPLAY_STATE) return;
    REPLAY_STATE.playing = false;
    replayStopAnim();
    replayShowShot(Number(e.target.value) - 1, false);
  });
  $$('.replay-modes button').forEach((b) => b.addEventListener('click', () => setReplayMode(b.dataset.rmode)));
  $('#replaySelect').addEventListener('change', (e) => {
    if (!REPLAY_STATE) return;
    const idx = Number(e.target.value);
    const r = REPLAY_STATE.list[idx];
    if (r) { REPLAY_STATE.playing = false; replayStopAnim(); replayLoad(r); }
  });
  $('#replayContinueModelPick').addEventListener('click', openReplayModelPicker);
  $('#replayBallEdit').addEventListener('click', enterBallEdit);
  $('#ballEditCancel').addEventListener('click', () => leaveBallEdit(true));
  $('#ballEditDone').addEventListener('click', () => leaveBallEdit(false));
  $('#ballEditPalette').addEventListener('click', (e) => {
    const chip = e.target.closest('[data-ball-id]');
    if (chip) toggleBallEditBall(Number(chip.dataset.ballId));
  });
  $('#replayClearCache').addEventListener('click', openClearReplayCacheConfirm);
  $('#clearReplayConfirm').addEventListener('click', confirmClearReplayCache);
  $('#replayContinueGo').addEventListener('click', () => startReplayContinuation('one'));
  $('#replayContinueRun').addEventListener('click', () => startReplayContinuation('continue'));
  $('#replaySaveEndgame').addEventListener('click', saveReplayEndgame);
  $('#replayGuide').addEventListener('click', () => {
    REPLAY_GUIDE_ENABLED = !REPLAY_GUIDE_ENABLED;
    $('#replayGuide').classList.toggle('active', REPLAY_GUIDE_ENABLED);
    if (!REPLAY_GUIDE_ENABLED) clearReplayGuide();
    else if (REPLAY_STATE && REPLAY_STATE.index >= 0) setReplayGuide((REPLAY_STATE.segments || [])[REPLAY_STATE.index]);
    showToast(REPLAY_GUIDE_ENABLED ? '辅助线已开启' : '辅助线已关闭');
  });
  $('#replayExport').addEventListener('click', openExportModal);
  $('#exportGo').addEventListener('click', () => { exportReplay(); closeModal('exportModal'); });
  $('#archiveSave').addEventListener('click', saveEncryptedArchive);
  $('#archiveImport').addEventListener('click', importReplayArchive);
  $('#passwordOk').addEventListener('click', () => finishPassword($('#passwordInput').value));
  $('#passwordCancel').addEventListener('click', () => finishPassword(null));
  $('#passwordCancel2').addEventListener('click', () => finishPassword(null));
  $('#passwordInput').addEventListener('keydown', (e) => { if (e.key === 'Enter') finishPassword($('#passwordInput').value); });
  $('#replayThinkShow').addEventListener('click', () => setReplayThinkMode('show'));
  $('#replayThinkHide').addEventListener('click', () => setReplayThinkMode('hide'));
  $('#replayThinkTranslate').addEventListener('click', () => setReplayThinkMode('translate'));
  $('#replayThinkClose').addEventListener('click', () => setReplayThinkMode('hide'));
  $('#overReplay').addEventListener('click', () => {
    $('#overModal').classList.remove('show');
    openReplay();
  });
}

/* ============================================================
   开发者终端 $shell / #root
   仅游戏内控制台，不涉及 Android 系统权限。
   ============================================================ */
const APP_VERSION = '3.2.6';
const ROOT_TOTP_SECRET = 'W7C2KZRUDJR5WZ7ZAO6O57OUIAQWJYCS';
const ROOT_TOTP_PERIOD = 100; // seconds
const ROOT_UNLOCK_MS = 30 * 60 * 1000;
const PHYS_DEFAULTS = { friction: 470, cushion: 0.79, ballE: 0.945, capture: 0.82, contain: 0.9, pocketCorner: 1.5, pocketSide: 1.2 };
const DEV = {
  rootUntil: 0,
  pendingRoot: false,
  taps: 0,
  tapTimer: 0,
  history: [],
  historyIndex: 0,
  consoleSnapshot: null,
  consolePhys: null,
  consoleShellAI: null,
  consoleAiLevel: null,
  consoleThinkLimit: null,
  consoleThinkOverride: null,
  consoleShotLimit: null,
  consoleShotOverride: null,
  consoleSandboxUsed: null,
};

/* ---- RFC 6238 TOTP (player brings their own authenticator) ---- */
function rotl32(x, n) { return ((x << n) | (x >>> (32 - n))) >>> 0; }
function sha1Bytes(bytes) {
  const ml = bytes.length * 8;
  const total = (((bytes.length + 9) + 63) >> 6) << 6;
  const buf = new Uint8Array(total);
  buf.set(bytes);
  buf[bytes.length] = 0x80;
  const dv = new DataView(buf.buffer);
  dv.setUint32(total - 8, Math.floor(ml / 0x100000000) >>> 0, false);
  dv.setUint32(total - 4, ml >>> 0, false);
  let h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;
  const w = new Uint32Array(80);
  for (let off = 0; off < total; off += 64) {
    for (let i = 0; i < 16; i++) w[i] = dv.getUint32(off + i * 4, false);
    for (let i = 16; i < 80; i++) w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    let a = h0, b = h1, c = h2, d = h3, e = h4;
    for (let i = 0; i < 80; i++) {
      let f, k;
      if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999; }
      else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
      else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
      else { f = b ^ c ^ d; k = 0xCA62C1D6; }
      const tmp = (rotl32(a, 5) + f + e + k + w[i]) >>> 0;
      e = d; d = c; c = rotl32(b, 30); b = a; a = tmp;
    }
    h0 = (h0 + a) >>> 0; h1 = (h1 + b) >>> 0; h2 = (h2 + c) >>> 0;
    h3 = (h3 + d) >>> 0; h4 = (h4 + e) >>> 0;
  }
  const out = new Uint8Array(20);
  const odv = new DataView(out.buffer);
  odv.setUint32(0, h0, false); odv.setUint32(4, h1, false);
  odv.setUint32(8, h2, false); odv.setUint32(12, h3, false);
  odv.setUint32(16, h4, false);
  return out;
}
function hmacSha1(key, msg) {
  let k = key;
  if (k.length > 64) k = sha1Bytes(k);
  const ipad = new Uint8Array(64 + msg.length);
  const opad = new Uint8Array(64 + 20);
  for (let i = 0; i < 64; i++) ipad[i] = (k[i] || 0) ^ 0x36;
  ipad.set(msg, 64);
  const inner = sha1Bytes(ipad);
  for (let i = 0; i < 64; i++) opad[i] = (k[i] || 0) ^ 0x5c;
  opad.set(inner, 64);
  return sha1Bytes(opad);
}
function base32Decode(input) {
  const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';
  const clean = String(input).toUpperCase().replace(/=+$/g, '').replace(/[^A-Z2-7]/g, '');
  let bits = 0, value = 0;
  const out = [];
  for (const ch of clean) {
    const idx = alphabet.indexOf(ch);
    if (idx < 0) continue;
    value = (value << 5) | idx;
    bits += 5;
    if (bits >= 8) {
      bits -= 8;
      out.push((value >>> bits) & 0xff);
    }
  }
  return new Uint8Array(out);
}
function totpAt(secret, timeMs) {
  const key = base32Decode(secret);
  const counter = Math.floor(timeMs / 1000 / ROOT_TOTP_PERIOD);
  const msg = new Uint8Array(8);
  const dv = new DataView(msg.buffer);
  dv.setUint32(4, counter >>> 0, false);
  const h = hmacSha1(key, msg);
  const off = h[h.length - 1] & 0x0f;
  const bin = (((h[off] & 0x7f) << 24) | (h[off + 1] << 16) | (h[off + 2] << 8) | h[off + 3]) >>> 0;
  return String(bin % 1000000).padStart(6, '0');
}
function totpVerify(secret, code, timeMs = Date.now()) {
  const c = String(code || '').replace(/\s+/g, '');
  if (!/^\d{6}$/.test(c)) return false;
  for (const step of [-1, 0, 1]) {
    if (totpAt(secret, timeMs + step * ROOT_TOTP_PERIOD * 1000) === c) return true;
  }
  return false;
}

/* ---- terminal ---- */
function devEnabled() { return !!(S.developer); }
function rootActive() { return Date.now() < DEV.rootUntil; }
function lanOnline() { return !!(G && G.net); }
function shellAllowed() { return devEnabled() && !lanOnline(); }
function rootAllowed() { return rootActive() && (!lanOnline() || G.net.role === 'host'); }
function termLine(text, cls = '') {
  const log = $('#termLog');
  if (!log) return;
  const div = document.createElement('div');
  div.className = 'term-line ' + cls;
  const span = document.createElement('span');
  span.className = 'p';
  span.textContent = cls === 'cmd' ? (rootActive() ? '#' : '$') : '';
  div.appendChild(span);
  div.appendChild(document.createTextNode(String(text)));
  log.appendChild(div);
  while (log.children.length > 220) log.removeChild(log.firstChild);
  log.scrollTop = log.scrollHeight;
}
function termEcho(cmd) {
  const log = $('#termLog');
  if (!log) return;
  const div = document.createElement('div');
  div.className = 'term-line cmd';
  const p = document.createElement('span');
  p.className = 'p' + (rootAllowed() ? ' root' : '');
  p.textContent = DEV.pendingRoot ? 'code>' : (rootAllowed() ? '#' : '$');
  div.appendChild(p);
  div.appendChild(document.createTextNode(cmd));
  log.appendChild(div);
  while (log.children.length > 220) log.removeChild(log.firstChild);
  log.scrollTop = log.scrollHeight;
}
function termPromptUpdate() {
  const prompt = DEV.pendingRoot ? 'code>' : (rootAllowed() ? '#' : '$');
  const p = $('#termPrompt');
  if (p) { p.textContent = prompt; p.classList.toggle('root', rootAllowed()); }
  const title = $('#termTitle');
  if (title) title.textContent = rootAllowed() ? '#root' : '$shell';
  const hint = $('#termHint');
  if (hint) hint.textContent = DEV.pendingRoot ? '输入 6 位 TOTP 验证码 · 100 秒周期' : lanOnline() ? (G.net.role === 'host' ? '联机房主 · shell 不生效，root 可用' : '联机客机 · shell/root 不生效') : (rootAllowed() ? 'root 已解锁 · 输入 help' : '开发者模式 · 输入 #root 获取更高权限');
  const meta = document.querySelector('.term-meta');
  if (meta) meta.textContent = 'UTF-8 · 100s TOTP';
}
function termBanner() {
  if ($('#termLog').children.length) return;
  termLine(`一杆清台 ${APP_VERSION} · 游戏内控制台（非系统 shell/root）`, 'dim');
  termLine('输入 help 查看命令；输入 #root 进入 root 模式。', 'dim');
  if (lanOnline()) {
    termLine(G.net.role === 'host' ? '联机模式：$shell 全部不生效；#root 仅房主可用。' : '联机模式：$shell 不生效，root 仅房主可用。', 'err');
  }
}
function openTerminal() {
  if (!devEnabled()) { showToast('需要先在设置里开启开发者模式', true); return; }
  DEV.pendingRoot = false;
  DEV.consoleSnapshot = (G && !lanOnline() && G.phase !== 'shooting') ? gameSnapshot() : null;
  DEV.consolePhys = { ...PHYS };
  DEV.consoleShellAI = G ? { ...G.shellAI } : null;
  DEV.consoleAiLevel = G ? { ...G.aiLevel } : null;
  DEV.consoleThinkLimit = G ? G.aiThinkLimit : null;
  DEV.consoleThinkOverride = AI_THINK_OVERRIDE;
  DEV.consoleShotLimit = G ? G.aiShotThinkLimit : null;
  DEV.consoleShotOverride = AI_SHOT_LIMIT_OVERRIDE;
  DEV.consoleSandboxUsed = G ? (Array.isArray(G.aiSandboxUsed) ? [...G.aiSandboxUsed] : (G.aiSandboxUsed || 0)) : 0;
  openModal('terminalModal');
  termBanner();
  termPromptUpdate();
  setTimeout(() => { const i = $('#termInput'); if (i) i.focus(); }, 80);
}
function updateDevUI() {
  const dev = devEnabled();
  const menuTerm = $('#menuTerm');
  if (menuTerm) menuTerm.hidden = !dev;
  const openBtn = $('#devOpenTerm');
  if (openBtn) openBtn.hidden = !dev;
  const state = $('#devState');
  if (state) {
    state.textContent = dev ? '开发者模式已开启' : '开发者模式未开启';
    state.classList.toggle('on', dev);
  }
  const ver = $('#versionTap');
  if (ver) { ver.textContent = 'v' + (CAPS.exe ? (exeVersion() || APP_VERSION) : APP_VERSION); ver.title = platformTag() + ' · 连续点击 7 次开启开发者模式'; }
}
function handleVersionTap() {
  if (devEnabled()) { showToast('开发者模式已开启 · 菜单 → 开发者终端'); return; }
  DEV.taps++;
  clearTimeout(DEV.tapTimer);
  DEV.tapTimer = setTimeout(() => { DEV.taps = 0; }, 4000);
  if (DEV.taps >= 7) {
    DEV.taps = 0;
    S.developer = true;
    saveSettings();
    updateDevUI();
    showToast('开发者模式已开启：菜单 → 开发者终端');
    vibrate(20);
  } else {
    showToast(`再点 ${7 - DEV.taps} 次开启开发者模式`);
  }
}

function findConsoleBall(token) {
  if (!G) return null;
  const t = String(token || '').toLowerCase();
  if (t === 'cue') return cueBall();
  if (/^#\d+$/.test(t)) return G.balls.find((b) => b.id === Number(t.slice(1)));
  if (/^\d+$/.test(t)) {
    const n = Number(t);
    return G.balls.find((b) => b.active && b.num === n) || G.balls.find((b) => b.num === n);
  }
  return null;
}
const TERM_READONLY = new Set(['help', 'clear', 'exit', 'quit', 'status', 'balls', 'shell', '$shell']);
const TERM_ROOT_CMDS = new Set(['physics', 'set', 'shoot', 'speed', 'freeze', 'radius', 'resetphysics', 'dev']);

function termDeniedMessage() {
  if (!lanOnline()) return '需要开发者模式';
  if (G.net.role === 'guest') return '联机客机：shell 不生效，root 仅房主可用。';
  if (!rootAllowed()) return '联机房主：shell 不生效，输入 #root 解锁 root。';
  return '联机中 shell 不生效；这里只能使用 root 命令。';
}

function setShellAi(p, on, level) {
  if (!G || (p !== 0 && p !== 1)) return;
  G.shellAI[p] = !!on;
  if (level) { G.aiLevel[p] = level; if (G.seats && G.seats[p]) G.seats[p].difficulty = level; }
  if (!on && G.current === p) {
    clearTimeout(aiTimer);
    G.aiThinking = false;
    G.aiRetry = 0;
    if (G.phase !== 'shooting' && G.phase !== 'over') G.phase = 'aim';
  }
  updateHUD();
  if (isAI(G.current)) maybeAi();
}

function rootTouched() {
  if (G && G.net && G.net.role === 'host') lanQueueStateSoon(120);
}

function consoleHelp() {
  if (lanOnline()) {
    termLine(G.net.role === 'host' ? '联机模式：$shell 不生效；root 命令仅房主可用。' : '联机模式：shell/root 均不生效。', 'err');
  } else {
    termLine('shell 命令：', 'ok');
    termLine('  status / balls / aim <度> / power <10-100> / turn <0|1>');
    termLine('  score <0|1> <分> / ballinhand <0|1>');
    termLine('  player <0|1> name|score|group|ai|level ...');
    termLine('  command <0|1> <命令> / ai <0|1> <on|off|easy|normal|middle|master|extreme|break|ultimate>');
    termLine('  move <cue|号码|#id> <x> <y> / pocket <球> / respot <球>');
    termLine('  mode <8ball|9ball|10ball|3ball|6ball|rotation|snooker|snooker6> / reset / resetmods');
    termLine('  win <0|1> / clear / exit');
  }
  if (rootAllowed()) {
    termLine('root 命令：', 'ok');
    termLine('  physics / set <friction|cushion|ballE|capture|contain|pocketCorner|pocketSide|aiThink|aiShotThink> <值>');
    termLine('  shoot <度> <10-100> / speed <球> <vx> <vy> / freeze');
    termLine('  radius <6-18> / resetphysics');
  } else if (!lanOnline() || G.net.role === 'host') {
    termLine('  #root  （需要 100 秒周期 TOTP 验证码）', 'dim');
  }
}
function consoleStatus() {
  termLine(`${modeName()} | 回合 ${G.current} | 阶段 ${G.phase} | R ${G.R}`, 'ok');
  termLine(`比分 ${G.players[0].score}:${G.players[1].score} | 球权 ${G.ballInHand ? '自由球' : '正常'} | 开球 ${G.breakShot ? '是' : '否'}`);
  termLine(`AI P0=${isAI(0) ? 'ON' : 'off'}(${G.aiLevel[0]}) P1=${isAI(1) ? 'ON' : 'off'}(${G.aiLevel[1]}) · 思考轮数 ${aiThinkRounds()}${G.aiThinkLimit === null ? '' : ' (root覆盖)'}`, 'dim');
  termLine(`物理 friction=${PHYS.friction} cushion=${PHYS.cushion} ballE=${PHYS.ballE} capture=${PHYS.capture} contain=${PHYS.contain}`, 'dim');
}
function consoleBalls() {
  const list = G.balls.filter((b) => b.active).map((b) => `${b.id === 0 ? 'cue' : (b.num || b.type)}@${Math.round(b.x)},${Math.round(b.y)}`).join('  ');
  termLine(list || '无球', 'dim');
}

function restoreConsoleSnapshot() {
  if (!G || !DEV.consoleSnapshot) return false;
  if (G.net) return false;
  const snap = DEV.consoleSnapshot;
  G.mode = snap.mode || G.mode;
  G.R = snap.R || G.R;
  G.balls = (snap.balls || []).map((b) => ({ ...b, vx: 0, vy: 0 }));
  G.balls.rackApexId = G.balls[0] ? G.balls[0].id : undefined;
  if (snap.seats) G.seats = snap.seats.map((s) => ({ ...s }));
  G.players = (snap.players || []).map((p) => ({ ...p, isAI: false }));
  G.current = snap.current === 1 ? 1 : 0;
  G.phase = snap.phase === 'shooting' ? 'aim' : (snap.phase || 'aim');
  G.winner = snap.winner === undefined ? null : snap.winner;
  G.overReason = snap.overReason || '';
  G.breakShot = !!snap.breakShot;
  G.openTable = !!snap.openTable;
  G.ballInHand = !!snap.ballInHand;
  G.freeBallDrag = false;
  G.snooker = snap.snooker ? { ...snap.snooker } : null;
  if (snap.physics) Object.assign(PHYS, snap.physics);
  if (snap.sandbox && net.role === 'guest') {
    LAN.sandboxEnabled = snap.sandbox.enabled !== false;
    LAN.sandboxPerTurn = clamp(Number(snap.sandbox.perTurn) || 5, 0, 5);
    LAN.sandboxPerShot = clamp(Number(snap.sandbox.perShot) || 3, 1, Math.max(1, LAN.sandboxPerTurn));
  }
  G.log = Array.isArray(snap.log) ? snap.log.slice(-10) : [];
  G.power = 0.1;
  G.fineDelta = 0;
  G.aiThinking = false;
  G.aiPlan = null;
  G.aimHint = null;
  G.pocketAnims = [];
  G.draggingCue = false;
  G.firstContact = null;
  G.pottedThisShot = [];
  G.resolvePending = false;
  if (DEV.consoleShellAI) G.shellAI = { ...DEV.consoleShellAI };
  if (DEV.consoleAiLevel) G.aiLevel = { ...DEV.consoleAiLevel };
  G.aiThinkLimit = DEV.consoleThinkLimit;
  G.aiShotThinkLimit = DEV.consoleShotLimit;
  AI_THINK_OVERRIDE = DEV.consoleThinkOverride;
  G.aiSandboxUsed = DEV.consoleSandboxUsed === null ? [0, 0] : (Array.isArray(DEV.consoleSandboxUsed) ? [...DEV.consoleSandboxUsed] : DEV.consoleSandboxUsed);
  clearTimeout(aiTimer);
  G.aiThinking = false;
  G.aiRetry = 0;
  Object.assign(PHYS, DEV.consolePhys || PHYS_DEFAULTS);
  tableCache = null;
  const cue = cueBall();
  if (cue) G.lastValidCue = { x: cue.x, y: cue.y };
  const targets = legalTargets();
  if (cue && cue.active && targets.length) G.aimAngle = Math.atan2(targets[0].y - cue.y, targets[0].x - cue.x);
  updateHUD();
  if (G.phase === 'over') showOver(); else $('#overModal').classList.remove('show');
  if (isAI(G.current)) setTimeout(() => maybeAi(), 120);
  return true;
}

function runTerminalCommand(raw) {
  termPromptUpdate();
  if (!G) { termLine('当前没有对局', 'err'); return; }
  const cmd = raw.trim();
  if (!cmd) return;
  termEcho(cmd);
  DEV.history.push(cmd);
  DEV.historyIndex = DEV.history.length;

  if (DEV.pendingRoot) {
    if (totpVerify(ROOT_TOTP_SECRET, cmd)) {
      DEV.rootUntil = Date.now() + ROOT_UNLOCK_MS;
      DEV.pendingRoot = false;
      termLine('root 验证通过，已解锁 30 分钟。', 'ok');
    } else {
      DEV.pendingRoot = false;
      termLine('TOTP 验证失败。', 'err');
    }
    termPromptUpdate();
    return;
  }

  const m = cmd.match(/^(\S+)(?:\s+([\s\S]*))?$/);
  const name = (m ? m[1] : '').toLowerCase();
  const args = m && m[2] ? m[2].trim().split(/\s+/) : [];

  if (name === '#root' || (name === 'root' && !args.length)) {
    if (lanOnline() && G.net.role !== 'host') { termLine('root 仅房主可用。', 'err'); return; }
    if (rootActive()) { termLine('已经是 root。', 'dim'); return; }
    DEV.pendingRoot = true;
    termLine('输入 6 位 TOTP 验证码（100 秒周期）。', 'dim');
    termPromptUpdate();
    return;
  }
  if (name === 'root' && args.length) {
    if (lanOnline() && G.net.role !== 'host') { termLine('root 仅房主可用。', 'err'); return; }
    if (totpVerify(ROOT_TOTP_SECRET, args[0])) {
      DEV.rootUntil = Date.now() + ROOT_UNLOCK_MS;
      termLine('root 验证通过，已解锁 30 分钟。', 'ok');
    } else {
      termLine('TOTP 验证失败。', 'err');
    }
    termPromptUpdate();
    return;
  }
  if (lanOnline() && !TERM_READONLY.has(name)) {
    const allowedRoot = TERM_ROOT_CMDS.has(name) && rootAllowed();
    if (!allowedRoot) { termLine(termDeniedMessage(), 'err'); return; }
  }
  if (!lanOnline() && !shellAllowed()) { termLine('需要开发者模式', 'err'); return; }

  if (name === 'help') { consoleHelp(); return; }
  if (name === 'clear') { $('#termLog').innerHTML = ''; return; }
  if (name === 'exit' || name === 'quit') { closeModal('terminalModal'); return; }
  if (name === 'status') { consoleStatus(); return; }
  if (name === 'balls') { consoleBalls(); return; }
  if (name === 'shell' || name === '$shell') { termLine('当前已是 shell。输入 #root 提权。', 'dim'); return; }

  if (name === 'aim') {
    const deg = Number(args[0]);
    if (!Number.isFinite(deg)) { termLine('用法：aim <角度>', 'err'); return; }
    G.aimAngle = deg * Math.PI / 180;
    termLine(`瞄准角 ${deg}°`, 'ok');
    return;
  }
  if (name === 'power') {
    const p = Number(args[0]);
    if (!Number.isFinite(p)) { termLine('用法：power <10-100>', 'err'); return; }
    G.power = clamp(p / 100, 0.1, 1);
    updatePowerUI();
    termLine(`力度 ${Math.round(G.power * 100)}`, 'ok');
    return;
  }
  if (name === 'turn') {
    const p = Number(args[0]);
    if (p !== 0 && p !== 1) { termLine('用法：turn <0|1>', 'err'); return; }
    G.current = p;
    updateHUD();
    termLine(`轮到玩家 ${p}`, 'ok');
    return;
  }
  if (name === 'score') {
    const p = Number(args[0]), n = Number(args[1]);
    if ((p !== 0 && p !== 1) || !Number.isFinite(n)) { termLine('用法：score <0|1> <分>', 'err'); return; }
    G.players[p].score = n;
    updateHUD();
    termLine(`玩家 ${p} 分数 ${n}`, 'ok');
    return;
  }
  if (name === 'ballinhand') {
    const on = args[0] === undefined ? true : (args[0] === '1' || args[0] === 'on');
    G.ballInHand = on;
    G.phase = on ? 'ballInHand' : 'aim';
    if (on) prepareCueForHand();
    updateHUD();
    termLine(on ? '已开启自由球' : '已关闭自由球', 'ok');
    return;
  }
  if (name === 'move') {
    const b = findConsoleBall(args[0]);
    const x = Number(args[1]), y = Number(args[2]);
    if (!b || !Number.isFinite(x) || !Number.isFinite(y)) { termLine('用法：move <cue|号码|#id> <x> <y>', 'err'); return; }
    b.active = true; b.pocketed = false;
    b.x = clamp(x, TABLE.x + G.R, TABLE.x + TABLE.w - G.R);
    b.y = clamp(y, TABLE.y + G.R, TABLE.y + TABLE.h - G.R);
    b.vx = 0; b.vy = 0;
    updateHUD();
    termLine(`移动 ${b.id === 0 ? '白球' : b.num || b.type} 到 ${Math.round(b.x)},${Math.round(b.y)}`, 'ok');
    return;
  }
  if (name === 'pocket') {
    const b = findConsoleBall(args[0]);
    if (!b) { termLine('找不到球', 'err'); return; }
    b.active = false; b.pocketed = true; b.vx = 0; b.vy = 0;
    updateHUD();
    termLine(`已移除 ${b.id === 0 ? '白球' : b.num || b.type}`, 'ok');
    return;
  }
  if (name === 'respot') {
    const b = findConsoleBall(args[0]);
    if (!b) { termLine('找不到球', 'err'); return; }
    respotBall(b);
    updateHUD();
    termLine('已重摆', 'ok');
    return;
  }
  if (name === 'mode') {
    const mode = (args[0] || '').toLowerCase();
    if (!['8ball', '9ball', '10ball', '3ball', '6ball', 'rotation', 'snooker', 'snooker6'].includes(mode)) { termLine('用法：mode <8ball|9ball|10ball|3ball|6ball|rotation|snooker|snooker6>', 'err'); return; }
    if (G.net) { termLine('联机中不能切换模式', 'err'); return; }
    newGame({ mode, seats: G.seats });
    termLine(`新一局：${modeName()}`, 'ok');
    return;
  }
  if (name === 'reset') {
    if (G.net) { termLine('联机中不能重置', 'err'); return; }
    newGame({ mode: G.mode, seats: G.seats });
    termLine('已重新开局', 'ok');
    return;
  }
  if (name === 'player') {
    const p = Number(args[0]);
    if (p !== 0 && p !== 1) { termLine('用法：player <0|1> name|score|group|ai|level ...', 'err'); return; }
    const action = (args[1] || 'show').toLowerCase();
    const value = args.slice(2).join(' ');
    const pl = G.players[p];
    if (action === 'name') {
      if (!value) { termLine('用法：player <0|1> name <名字>', 'err'); return; }
      pl.name = value.slice(0, 20);
    } else if (action === 'score') {
      const n = Number(value);
      if (!Number.isFinite(n)) { termLine('用法：player <0|1> score <分>', 'err'); return; }
      pl.score = n;
    } else if (action === 'group') {
      if (G.mode !== '8ball') { termLine('只有八球有分组', 'err'); return; }
      const g = value.toLowerCase();
      if (!['solid', 'stripe', 'none'].includes(g)) { termLine('用法：player <0|1> group solid|stripe|none', 'err'); return; }
      pl.group = g === 'none' ? null : g;
      if (g !== 'none') G.players[1 - p].group = g === 'solid' ? 'stripe' : 'solid';
      G.openTable = !G.players[0].group && !G.players[1].group;
    } else if (action === 'ai') {
      const v = value.toLowerCase();
      if (!['on', 'off', '1', '0'].includes(v)) { termLine('用法：player <0|1> ai on|off', 'err'); return; }
      const on = v === 'on' || v === '1';
      setShellAi(p, on);
      termLine(`玩家 ${p} AI ${on ? '开启' : '关闭'}`, 'ok');
      return;
    } else if (action === 'level') {
      const lvl = value.toLowerCase();
      if (!['easy', 'normal', 'middle', 'master', 'extreme', 'break', 'ultimate'].includes(lvl)) { termLine('用法：player <0|1> level easy|normal|middle|master|extreme|break|ultimate', 'err'); return; }
      G.aiLevel[p] = lvl;
      if (G.seats && G.seats[p]) G.seats[p].difficulty = lvl;
      updateHUD();
      termLine(`玩家 ${p} AI 等级 ${lvl}`, 'ok');
      return;
    } else if (action === 'think') {
      const lvl = value.toLowerCase();
      if (THINK_LEVELS[lvl] === undefined) { termLine('用法：player <0|1> think none|low|high|max', 'err'); return; }
      if (G.seats && G.seats[p]) G.seats[p].thinkLevel = lvl;
      if (G.aiLevel) G.aiLevel[p] = seatDifficulty(p);
      updateHUD();
      termLine(`玩家 ${p} 思考等级 ${THINK_LABELS[lvl]}`, 'ok');
      return;
    } else if (action !== 'show') {
      termLine('用法：player <0|1> name|score|group|ai|level|show', 'err'); return;
    }
    updateHUD();
    termLine(`P${p} ${pl.name} · ${pl.score}分 · ${isAI(p) ? 'AI' : '玩家'} · ${G.aiLevel[p]}`, 'ok');
    return;
  }

  if (name === 'command') {
    const p = Number(args[0]);
    const rest = args.slice(1).join(' ');
    if ((p !== 0 && p !== 1) || !rest) { termLine('用法：command <0|1> <shell 命令>', 'err'); return; }
    if (rest.toLowerCase().startsWith('command ')) { termLine('不能嵌套 command', 'err'); return; }
    G.current = p;
    updateHUD();
    termLine(`以玩家 ${p} 身份执行`, 'dim');
    runTerminalCommand(rest);
    return;
  }

  if (name === 'ai') {
    if (args[0] === '0' || args[0] === '1') {
      const p = Number(args[0]);
      const action = (args[1] || 'show').toLowerCase();
      if (action === 'show') {
        termLine(`玩家 ${p} AI=${isAI(p) ? 'ON' : 'OFF'} · 等级 ${G.aiLevel[p]}`, 'ok');
        return;
      }
      if (action === 'on' || action === 'off') {
        setShellAi(p, action === 'on');
        termLine(`玩家 ${p} AI ${action === 'on' ? '开启' : '关闭'}`, 'ok');
        return;
      }
      if (['easy', 'normal', 'middle', 'master', 'extreme', 'break', 'ultimate'].includes(action)) {
        setShellAi(p, true, action);
        termLine(`玩家 ${p} AI 开启 · 等级 ${action}`, 'ok');
        return;
      }
      termLine('用法：ai <0|1> on|off|easy|normal|middle|master|extreme|break|ultimate', 'err');
      return;
    }
    const d = args[0];
    if (!['easy', 'normal', 'middle', 'master', 'extreme', 'break', 'ultimate'].includes(d)) { termLine('用法：ai <0|1> <on|off|easy|normal|middle|master|extreme|break|ultimate> 或 ai <easy|normal|middle|master|extreme|break|ultimate>', 'err'); return; }
    G.difficulty = d; S.difficulty = d; G.aiLevel[0] = d; G.aiLevel[1] = d; if (G.seats) G.seats.forEach((seat) => seat.difficulty = d); saveSettings();
    updateHUD();
    termLine(`AI 难度 ${d}`, 'ok');
    return;
  }
  if (name === 'win') {
    const p = Number(args[0]);
    if (p !== 0 && p !== 1) { termLine('用法：win <0|1>', 'err'); return; }
    endGame(p, `调试：玩家 ${p} 获胜`);
    termLine(`已判定玩家 ${p} 获胜`, 'ok');
    return;
  }

  if (name === 'resetmods' || name === 'undo') {
    if (G.net) { termLine('联机中不能重置本地修改', 'err'); return; }
    if (!DEV.consoleSnapshot) { termLine('没有可用快照（开终端时球在滚动），请用 reset 开新局。', 'err'); return; }
    if (restoreConsoleSnapshot()) termLine('已还原：打开终端前的球局与物理参数。', 'ok');
    else termLine('还原失败', 'err');
    return;
  }

  if (!rootAllowed()) {
    if (['physics', 'set', 'shoot', 'speed', 'freeze', 'radius', 'resetphysics', 'dev'].includes(name)) {
      termLine('需要 root：输入 #root 并通过 TOTP 验证。', 'err');
      return;
    }
    termLine(`未知命令：${name}。输入 help。`, 'err');
    return;
  }

  // root commands
  if (name === 'physics') { consoleStatus(); return; }
  if (name === 'resetphysics') {
    Object.assign(PHYS, PHYS_DEFAULTS);
    termLine('物理参数已恢复默认', 'ok');
    rootTouched();
    return;
  }
  if (name === 'set') {
    if (args[0] === 'pocket') {
      const c = Number(args[1]), side = Number(args[2]);
      if (!Number.isFinite(c) || !Number.isFinite(side)) { termLine('用法：set pocket <角袋倍率> <边袋倍率>', 'err'); return; }
      PHYS.pocketCorner = clamp(c, 0.6, 2.2);
      PHYS.pocketSide = clamp(side, 0.6, 2.2);
      termLine(`pocket corner=${PHYS.pocketCorner.toFixed(2)} side=${PHYS.pocketSide.toFixed(2)}`, 'ok');
      rootTouched();
      return;
    }
    const key = args[0], val = Number(args[1]);
    if (!key || !Number.isFinite(val)) { termLine('用法：set <friction|cushion|ballE|capture|contain|pocketCorner|pocketSide|aiThink|aiShotThink> <值>', 'err'); return; }
    if (key === 'aishotthink' || key === 'aishotThink' || key === 'aishot') {
      G.aiShotThinkLimit = clamp(Math.floor(val), 0, 10);
      AI_SHOT_LIMIT_OVERRIDE = G.aiShotThinkLimit;
      termLine(`AI 每杆沙箱上限 = ${G.aiShotThinkLimit}`, 'ok');
      return;
    }
    if (key === 'aiThink' || key === 'aithink') {
      G.aiThinkLimit = clamp(Math.floor(val), 0, 10);
      AI_THINK_OVERRIDE = G.aiThinkLimit;
      termLine(`AI 思考轮数上限 = ${G.aiThinkLimit}`, 'ok');
      return;
    }
    if (key === 'friction') PHYS.friction = clamp(val, 0, 5000);
    else if (key === 'cushion') PHYS.cushion = clamp(val, 0, 1.2);
    else if (key === 'ballE') PHYS.ballE = clamp(val, 0, 1.2);
    else if (key === 'capture') PHYS.capture = clamp(val, 0.1, 1.5);
    else if (key === 'pocketCorner') PHYS.pocketCorner = clamp(val, 0.6, 2.2);
    else if (key === 'pocketSide') PHYS.pocketSide = clamp(val, 0.6, 2.2);
    else if (key === 'contain') PHYS.contain = clamp(val, 0.1, 1.5);
    else { termLine('未知物理项', 'err'); return; }
    termLine(`${key} = ${Number(PHYS[key]).toFixed(3)}`, 'ok');
    rootTouched();
    return;
  }
  if (name === 'shoot') {
    const deg = Number(args[0]), p = Number(args[1]);
    if (!Number.isFinite(deg) || !Number.isFinite(p)) { termLine('用法：shoot <度> <10-100>', 'err'); return; }
    G.aimAngle = deg * Math.PI / 180;
    G.power = clamp(p / 100, 0.1, 1);
    G.ballInHand = false; G.phase = 'aim';
    const ok = shoot(true);
    termLine(ok ? '已强制击球' : '无法击球', ok ? 'ok' : 'err');
    return;
  }
  if (name === 'speed') {
    const b = findConsoleBall(args[0]);
    const vx = Number(args[1]), vy = Number(args[2]);
    if (!b || !Number.isFinite(vx) || !Number.isFinite(vy)) { termLine('用法：speed <球> <vx> <vy>', 'err'); return; }
    resetShotTracking();
    G.phase = 'shooting';
    G.shotActive = true;
    b.vx = vx; b.vy = vy;
    termLine('已施加速度', 'ok');
    rootTouched();
    return;
  }
  if (name === 'freeze') {
    for (const b of G.balls) { b.vx = 0; b.vy = 0; }
    G.phase = 'aim'; G.resolvePending = false;
    updateHUD();
    termLine('已冻结所有球', 'ok');
    rootTouched();
    return;
  }
  if (name === 'radius') {
    const r = Number(args[0]);
    if (!Number.isFinite(r) || r < 6 || r > 18) { termLine('用法：radius <6-18>', 'err'); return; }
    G.R = r;
    clampBallsToTable();
    tableCache = null;
    updateHUD();
    termLine(`球半径 = ${r}`, 'ok');
    rootTouched();
    return;
  }
  if (name === 'dev') {
    if (args[0] === 'off') {
      S.developer = false; saveSettings(); updateDevUI(); closeModal('terminalModal'); showToast('开发者模式已关闭');
    } else {
      termLine('用法：dev off', 'dim');
    }
    return;
  }
  termLine(`未知命令：${name}。输入 help。`, 'err');
}

function bindTerminal() {
  $('#versionTap').addEventListener('click', handleVersionTap);
  $('#devOpenTerm').addEventListener('click', openTerminal);
  $('#menuTerm').addEventListener('click', openTerminal);
  $('#termRun').addEventListener('click', () => {
    const input = $('#termInput');
    const value = input.value;
    if (!value.trim()) return;
    runTerminalCommand(value);
    input.value = '';
    input.focus();
  });
  $('#termToolbar').addEventListener('click', (e) => {
    const b = e.target.closest('[data-term-key]');
    if (!b) return;
    const input = $('#termInput');
    const key = b.dataset.termKey;
    if (!input) return;
    if (key === 'clear') {
      $('#termLog').innerHTML = '';
      termBanner();
    } else if (key === 'up' || key === 'down') {
      if (!DEV.history.length) return;
      DEV.historyIndex = key === 'up'
        ? Math.max(0, DEV.historyIndex - 1)
        : Math.min(DEV.history.length, DEV.historyIndex + 1);
      input.value = DEV.history[DEV.historyIndex] || '';
      input.setSelectionRange(input.value.length, input.value.length);
    } else if (key === 'left' || key === 'right') {
      const pos = input.selectionStart == null ? input.value.length : input.selectionStart;
      const next = clamp(pos + (key === 'left' ? -1 : 1), 0, input.value.length);
      input.setSelectionRange(next, next);
    } else if (key === 'tab') {
      const pos = input.selectionStart == null ? input.value.length : input.selectionStart;
      input.value = input.value.slice(0, pos) + '  ' + input.value.slice(input.selectionEnd == null ? pos : input.selectionEnd);
      input.setSelectionRange(pos + 2, pos + 2);
    }
    input.focus();
  });
  $('#termInput').addEventListener('keydown', (e) => {
    if (e.key === 'Enter') {
      e.preventDefault();
      const input = $('#termInput');
      const value = input.value;
      if (!value.trim()) return;
      runTerminalCommand(value);
      input.value = '';
    } else if (e.key === 'ArrowUp') {
      e.preventDefault();
      if (!DEV.history.length) return;
      DEV.historyIndex = Math.max(0, DEV.historyIndex - 1);
      $('#termInput').value = DEV.history[DEV.historyIndex] || '';
    } else if (e.key === 'ArrowDown') {
      e.preventDefault();
      DEV.historyIndex = Math.min(DEV.history.length, DEV.historyIndex + 1);
      $('#termInput').value = DEV.history[DEV.historyIndex] || '';
    }
  });
  updateDevUI();
}

/* ============================================================
   交互 / 界面
   ============================================================ */
let appSuspended = false;
let pointerActive = false;
let pointerId = null;

function canvasPoint(ev) {
  const rect = canvas.getBoundingClientRect();
  return {
    x: (ev.clientX - rect.left - view.ox) / view.scale,
    y: (ev.clientY - rect.top - view.oy) / view.scale,
  };
}

function setAimFromPoint(p) {
  const cue = cueBall();
  if (!cue) return;
  const dx = p.x - cue.x, dy = p.y - cue.y;
  if (Math.hypot(dx, dy) < 2) return;
  G.aimAngle = Math.atan2(dy, dx);
  G.fineDelta = 0;
  snapAimPocket();
  G._hintKey = null;
  G._hint = null;
  updateFineUI();
}

function onPointerDown(ev) {
  if (ev.button !== undefined && ev.button !== 0) return;
  if (BALL_EDIT.active) {
    if (!G) return;
    if ($('#welcome').classList.contains('show')) return;
    if ($$('.overlay.show').some((el) => el.id !== 'welcome' && el.id !== 'gameSelect')) return;
    ev.preventDefault();
    const p = canvasPoint(ev);
    let best = null, bestD = Infinity;
    for (const b of G.balls) {
      if (!b.active) continue;
      const d = Math.hypot(p.x - b.x, p.y - b.y);
      if (d < bestD) { bestD = d; best = b; }
    }
    if (!best || bestD > G.R * 2.6) return;
    pointerActive = true;
    pointerId = ev.pointerId;
    try { canvas.setPointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
    BALL_EDIT.dragId = best.id;
    BALL_EDIT.start = { x: best.x, y: best.y };
    return;
  }
  if (REPLAY_ACTIVE) return;
  if (!G || paused || appSuspended || G.phase === 'over' || G.phase === 'shooting' || G.aiThinking) return;
  if (!isHumanTurn()) return;
  if (anyModalOpen() || $('#welcome').classList.contains('show')) return;
  ev.preventDefault();
  ensureAudio();
  const p = canvasPoint(ev);
  const cueNow = cueBall();
  const nearCue = cueNow && Math.hypot(p.x - cueNow.x, p.y - cueNow.y) <= G.R * 2.6;
  if (G.ballInHand || (G.freeBallDrag && G.phase === 'aim' && nearCue)) {
    pointerActive = true;
    pointerId = ev.pointerId;
    try { canvas.setPointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
    G.draggingCue = true;
    G.lastValidCue = { x: cueBall().x, y: cueBall().y };
    moveCueTo(p);
    updateHUD();
    return;
  }
  if (G.phase !== 'aim') return;
  pointerActive = true;
  pointerId = ev.pointerId;
  try { canvas.setPointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
  setAimFromPoint(p);
}

function onPointerMove(ev) {
  if (!G) return;
  if (BALL_EDIT.active && BALL_EDIT.dragId != null) {
    const b = G.balls.find((x) => x.id === BALL_EDIT.dragId);
    if (!b) return;
    const p = canvasPoint(ev);
    const R = G.R;
    b.x = clamp(p.x, TABLE.x + R + 1, TABLE.x + TABLE.w - R - 1);
    b.y = clamp(p.y, TABLE.y + R + 1, TABLE.y + TABLE.h - R - 1);
    b.vx = 0; b.vy = 0;
    return;
  }
  if (!pointerActive) return;
  if (REPLAY_ACTIVE) return;
  if (G.draggingCue) {
    moveCueTo(canvasPoint(ev));
  } else if (G.phase === 'aim' && isHumanTurn() && !G.ballInHand) {
    setAimFromPoint(canvasPoint(ev));
  }
}

function onPointerUp(ev) {
  if (BALL_EDIT.active) {
    if (G && BALL_EDIT.dragId != null) {
      const b = G.balls.find((x) => x.id === BALL_EDIT.dragId);
      if (b && BALL_EDIT.start && !validCuePosition(b.x, b.y, b)) {
        b.x = BALL_EDIT.start.x; b.y = BALL_EDIT.start.y;
        showToast('这个位置会压球或贴袋，换个位置', true);
      }
    }
    BALL_EDIT.dragId = null;
    BALL_EDIT.start = null;
    pointerActive = false;
    try { canvas.releasePointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
    updateHUD();
    return;
  }
  if (!pointerActive || !G) return;
  if (REPLAY_ACTIVE) { pointerActive = false; return; }
  pointerActive = false;
  try { canvas.releasePointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
  if (G.draggingCue) {
    if (G.handValid) {
      G.ballInHand = false;
      G.draggingCue = false;
      G.phase = 'aim';
      G.freeBallDrag = true;
      G._hintKey = null;
      addLog('自由球已放置', true);
      showToast('自由球已放置，可继续拖动白球或直接瞄准');
    } else {
      const lv = G.lastValidCue;
      if (lv) { cueBall().x = lv.x; cueBall().y = lv.y; }
      G.draggingCue = false;
      showToast('这个位置会压球或贴袋，换个位置', true);
    }
    updateHUD();
    render(performance.now());
  }
}

function moveCueTo(p) {
  const cue = cueBall();
  if (!cue) return;
  const R = G.R;
  const x = clamp(p.x, TABLE.x + R + 1, TABLE.x + TABLE.w - R - 1);
  const y = clamp(p.y, TABLE.y + R + 1, TABLE.y + TABLE.h - R - 1);
  cue.x = x; cue.y = y;
  cue.vx = 0; cue.vy = 0;
  G.handValid = validCuePosition(x, y, cue);
  if (G.handValid) G.lastValidCue = { x, y };
}

const FINE_LIMIT = 10800 * Math.PI / 180;
function adjustAim(delta) {
  if (!G || G.phase !== 'aim' || !isHumanTurn() || G.aiThinking || G.ballInHand) return;
  const prev = G.fineDelta || 0;
  const next = clamp(prev + delta, -FINE_LIMIT, FINE_LIMIT);
  G.aimAngle += next - prev;
  G.fineDelta = next;
  const beforeSnap = G.aimAngle;
  if (snapAimPocket()) G.fineDelta += G.aimAngle - beforeSnap;
  G._hintKey = null;
  G._hint = null;
  updateFineUI();
  updateCueDock();
}


/* ---------------- right-side cue dock ---------------- */
function canUseCueDock() {
  if (REPLAY_ACTIVE || !G || paused || appSuspended) return false;
  if ($('#welcome').classList.contains('show')) { $('#welcome').classList.remove('show'); $('#gameSelect').classList.add('show'); closeAllModals(); return true; }
  if (anyModalOpen()) return false;
  return G.phase === 'aim' && !G.ballInHand && !G.aiThinking && isHumanTurn();
}

function fineDegrees() {
  return ((G && G.fineDelta) || 0) * 180 / Math.PI;
}

function updateFineUI() {
  const knob = $('#fineKnob');
  if (!knob || !G) return;
  const deg = fineDegrees();
  knob.style.transform = `rotate(${deg * 1.55}deg)`;
  knob.setAttribute('aria-valuenow', String(Math.round(deg)));
}

function updateCueDock() {
  const dock = $('#cueDock');
  if (!dock || !G) return;
  const ready = canUseCueDock();
  dock.classList.toggle('disabled', !ready);
  const p = Math.round(G.power * 100);
  const fill = $('#cueFill');
  if (fill) fill.style.height = clamp(p, 8, 100) + '%';
  const trackEl = $('#cueTrack');
  if (trackEl) {
    const edge = clamp(p, 3, 100);
    trackEl.style.background = `linear-gradient(0deg, rgba(227,193,115,.22) 0%, rgba(227,193,115,.14) ${edge}%, rgba(0,0,0,.36) ${edge}%, rgba(0,0,0,.36) 100%)`;
  }
  const track = $('#cueTrack');
  if (track) track.setAttribute('aria-valuenow', String(p));
  updateFineUI();
  let hint = '下滑击球';
  if (G.phase === 'over') hint = '对局结束';
  else if (G.net && !G.net.connected) hint = '联机断开';
  else if (G.net && G.net.pendingShot) hint = '等待主机';
  else if (G.net && G.current !== G.net.localPlayer) hint = '对方回合';
  else if (G.ballInHand) hint = isHumanTurn() ? '先摆白球' : 'AI 摆球';
  else if (G.phase === 'shooting') hint = '球在滚动';
  else if (G.aiThinking || isAI()) hint = 'AI 回合';
  else if (paused) hint = '已暂停';
  const h = $('#dockHint');
  if (h) h.textContent = hint;
}

let cueDrag = null;
let fineDrag = null;

function bindCueDock() {
  const dock = $('#cueDock');
  const track = $('#cueTrack');
  const knob = $('#fineKnob');
  const reset = $('#fineReset');
  if (!dock || !track || !knob) return;

  track.addEventListener('pointerdown', (e) => {
    if (!canUseCueDock()) return;
    if (e.button !== undefined && e.button !== 0) return;
    e.preventDefault();
    e.stopPropagation();
    ensureAudio();
    cueDrag = { id: e.pointerId, startY: e.clientY, moved: 0 };
    dock.classList.add('dragging');
    try { track.setPointerCapture(e.pointerId); } catch (err) { /* ignore */ }
  });
  track.addEventListener('pointermove', (e) => {
    if (!cueDrag || e.pointerId !== cueDrag.id) return;
    e.preventDefault();
    const dy = Math.max(0, e.clientY - cueDrag.startY);
    cueDrag.moved = dy;
    const raw = clamp(0.1 + (dy / 150) * 0.9, 0.1, 1);
    const step = clamp(Math.round(((raw - 0.1) / 0.9) * CUE_POWER_STEPS), 0, CUE_POWER_STEPS);
    G.power = 0.1 + (step / CUE_POWER_STEPS) * 0.9;
    dock.style.setProperty('--pull', Math.min(72, (step / CUE_POWER_STEPS) * 72) + 'px');
    updatePowerUI();
  });
  const endCueDrag = (e) => {
    if (!cueDrag || (e && e.pointerId !== cueDrag.id)) return;
    const moved = cueDrag.moved;
    cueDrag = null;
    dock.classList.remove('dragging');
    dock.style.removeProperty('--pull');
    if (moved >= 8 && canUseCueDock()) {
      dock.classList.add('striking');
      setTimeout(() => dock.classList.remove('striking'), 240);
      shoot();
    } else if (moved < 8) {
      G.power = 0.1;
      showToast('在球杆上向下滑动蓄力');
    }
    updateCueDock();
  };
  track.addEventListener('pointerup', endCueDrag);
  track.addEventListener('pointercancel', () => {
    cueDrag = null;
    dock.classList.remove('dragging');
    dock.style.removeProperty('--pull');
    if (G) G.power = 0.1;
    updateCueDock();
  });

  knob.addEventListener('pointerdown', (e) => {
    if (!canUseCueDock()) return;
    if (e.button !== undefined && e.button !== 0) return;
    e.preventDefault();
    e.stopPropagation();
    ensureAudio();
    fineDrag = {
      id: e.pointerId, startY: e.clientY,
      startAim: G.aimAngle, startFine: G.fineDelta || 0,
    };
    knob.classList.add('active');
    try { knob.setPointerCapture(e.pointerId); } catch (err) { /* ignore */ }
  });
  knob.addEventListener('pointermove', (e) => {
    if (!fineDrag || e.pointerId !== fineDrag.id) return;
    e.preventDefault();
    const next = clamp(fineDrag.startFine + (e.clientY - fineDrag.startY) * 0.0016, -FINE_LIMIT, FINE_LIMIT);
    G.aimAngle = fineDrag.startAim + (next - fineDrag.startFine);
    G.fineDelta = next;
    const beforeSnap = G.aimAngle;
    if (snapAimPocket()) G.fineDelta += G.aimAngle - beforeSnap;
    G._hintKey = null;
    G._hint = null;
    updateFineUI();
  });
  const endFineDrag = () => {
    if (!fineDrag) return;
    fineDrag = null;
    knob.classList.remove('active');
    updateFineUI();
  };
  knob.addEventListener('pointerup', endFineDrag);
  knob.addEventListener('pointercancel', endFineDrag);

  if (reset) {
    reset.addEventListener('click', (e) => {
      e.stopPropagation();
      if (!G || !canUseCueDock()) return;
      const delta = G.fineDelta || 0;
      G.aimAngle -= delta;
      G.fineDelta = 0;
      G._hintKey = null;
      G._hint = null;
      updateFineUI();
      updateCueDock();
      showToast('角度已归零');
    });
  }
}

function anyModalOpen() {
  return $$('.overlay.show').some((el) => el.id !== 'welcome');
}

function closeAllModals() {
  SEAT_PICKER_REPLAY = null;
  SEAT_PICKER_TRUSTEE = null;
  $$('.overlay.show').forEach((el) => { if (el.id !== 'welcome' && el.id !== 'gameSelect') el.classList.remove('show'); });
}

function openModal(id) {
  if (!G) return;
  clearTimeout(aiTimer);
  aiToken++;
  if (G.aiThinking) { G.aiThinking = false; }
  G.aiPlan = null;
  paused = true;
  closeAllModals();
  const el = $('#' + id);
  if (el) el.classList.add('show');
  updateHUD();
}

function closeModal(id) {
  if (id === 'seatTypeModal') { SEAT_PICKER_REPLAY = null; SEAT_PICKER_TRUSTEE = null; }
  const el = $('#' + id);
  if (el) el.classList.remove('show');
  const welcome = $('#welcome').classList.contains('show');
  if (!anyModalOpen() && !welcome) {
    if (REPLAY_ACTIVE) {
      paused = true;
      updateHUD();
      return;
    }
    paused = false;
    updateHUD();
    if (G && G.phase !== 'over') maybeAi();
  }
}

function hideWelcome() {
  $('#welcome').classList.remove('show');
}

function showWelcome() {
  $('#welcome').classList.add('show');
  clearTimeout(aiTimer);
  aiToken++;
  paused = true;
  if (G) { G.aiThinking = false; updateHUD(); }
  updateWelcome();
}

function seatTypeOptions(index) {
  const opts = [['human', '玩家'], ['local', '本地算法'], ...Object.entries(WASM_BOTS).filter(([, v]) => !v.hidden).map(([k, v]) => ['bot-' + k, v.name])];
  if (S.customAlgoLoaded) opts.push(['custom', '外部 C++ .so']);
  (S.aiProfiles || []).forEach((p) => opts.push(['ai:' + p.id, p.name || p.id]));
  return opts;
}

function seatToValue(seat) {
  if (!seat) return 'human';
  if (seat.type === 'ai') return 'ai:' + (seat.aiId || 'ai1');
  return seat.type;
}

function valueToSeat(value, old) {
  if (String(value).startsWith('ai:')) return { ...old, type: 'ai', aiId: String(value).slice(3) };
  return { ...old, type: value };
}

function seatThinkOptions() {
  return ['none', 'low', 'high', 'max'].map((v) => `<option value="${v}">${THINK_LABELS[v]}</option>`).join('');
}

let SEAT_TYPE_PICK_INDEX = 0;
let SEAT_VENDOR_ACTIVE = 'deepseek';
let SEAT_PICKER_REPLAY = null;
let SEAT_PICKER_TRUSTEE = null;
let REPLAY_CONTINUE_CHOICE = 'human';
let BALL_EDIT = { active: false, dragId: null, start: null, backup: null };
let SEAT_VENDOR_SCROLL = 0;

function updateSeatTypeButton(index) {
  const sel = $('#seat' + index + 'Type');
  const btn = $('#seat' + index + 'TypeBtn');
  if (!sel || !btn) return;
  const opt = sel.selectedOptions && sel.selectedOptions[0];
  btn.textContent = opt ? opt.textContent : '玩家';
}

function seatPickerUiMode() {
  if (G && (REPLAY_ACTIVE || SEAT_PICKER_TRUSTEE || SEAT_PICKER_REPLAY)) return G.replayMode || G.mode;
  return S.mode;
}

function botModeSupported(kind, mode) {
  const cfg = WASM_BOTS[kind];
  return !!cfg && (cfg.modes || CPP_SUPPORTED_MODES).includes(mode);
}

function seatPickerItemHtml(it, cur) {
  const av = avatarForValue(it.value);
  const blocked = !!(it.disabled || it.incompatible);
  const badges = (it.badges || []).map((b) => `<span class="model-badge">${esc(b)}</span>`).join('');
  const status = it.incompatible ? '<span class="model-badge bad">3/6 不支持</span>' : '';
  return `<button type="button" class="seat-type-item${it.value === cur ? ' active' : ''}${blocked ? ' disabled' : ''}${it.incompatible ? ' incompatible' : ''}" ${blocked ? 'disabled' : `data-seat-value="${esc(it.value)}"`}${it.incompatible ? ' title="三球/六球模式不支持"' : ''}>${av ? `<img class="seat-avatar" src="${av}" alt="">` : `<span class="seat-avatar text">${esc(avatarTextForSeat({ type: it.value.startsWith('ai:') ? 'ai' : it.value, aiId: it.value.startsWith('ai:') ? it.value.slice(3) : '' }))}</span>`}<span>${esc(it.name)}</span><small>${esc(it.sub || '')}${badges}${status}</small></button>`;
}

function seatPickerGroupHtml(group, cur) {
  return `<div class="seat-type-group">
    <div class="seat-type-head">${esc(group.title)}</div>
    ${group.items.map((it) => seatPickerItemHtml(it, cur)).join('')}
  </div>`;
}

function cppVendorSectionHtml(cur) {
  let vendor = CPP_VENDORS.find((v) => v.id === SEAT_VENDOR_ACTIVE) || CPP_VENDORS[0];
  const mode = seatPickerUiMode();
  const tabs = CPP_VENDORS.map((v) => `<button type="button" class="vendor-tab${v.id === vendor.id ? ' active' : ''}" data-vendor="${esc(v.id)}" role="tab" aria-selected="${v.id === vendor.id}"><img class="vendor-avatar" src="${esc(v.avatar)}" alt=""><span class="vendor-name">${esc(v.name)}</span><span class="vendor-sub">${esc(v.sub)}</span></button>`).join('');
  let items;
  if (vendor.id === 'builtin') {
    const builtinRow = seatPickerItemHtml({ value: 'local', name: '内置算法', sub: '' }, cur);
    const hint = `<div class="seat-import-hint"><span class="seat-avatar text">AI</span><span>算法不够？点击下方导入你自己的模型</span></div>`;
    const buttons = `<div class="seat-import-actions">
      <button type="button" class="seat-import-btn" data-import="cpp"><span class="import-plus">+</span>导入 cpp</button>
      <button type="button" class="seat-import-btn" data-import="wasm"><span class="import-plus">+</span>导入 wasm</button>
      <button type="button" class="seat-import-btn" data-import="so"><span class="import-plus">+</span>导入 .so</button>
    </div>`;
    items = builtinRow + hint + buttons;
  } else {
    items = vendor.bots
      .filter((k) => WASM_BOTS[k] && !WASM_BOTS[k].hidden)
      .map((k) => ({
        value: 'bot-' + k,
        name: WASM_BOTS[k].name,
        sub: '',
        badges: NATIVE_CPP_FREEFALL_BY_SEAT[k] ? ['原生自由球'] : [],
        incompatible: (mode === '3ball' || mode === '6ball') && !botModeSupported(k, mode),
      }))
      .map((it) => seatPickerItemHtml(it, cur)).join('');
  }
  return `<div class="seat-type-group cpp-vendor-group">
    <div class="seat-type-head">C++ 模型</div>
    <div class="vendor-tabs" role="tablist" aria-label="C++ 厂商">${tabs}</div>
    <div class="vendor-models">${items}</div>
  </div>`;
}

function seatPickerGroups(index) {
  const groups = [];
  const players = [['human', '本地玩家']];
  if (G && G.net) {
    const remote = G.players[G.net.localPlayer === 0 ? 1 : 0];
    if (remote && remote.name) players.push(['human', remote.name]);
  } else if (LAN.hostRunning && LAN.guestName) {
    players.push(['human', LAN.guestName]);
  } else if (LAN.role === 'guest') {
    players.push(['human', '房主']);
  }
  groups.push({ title: '玩家', items: players.map(([v, n]) => ({ value: v, name: n, sub: v === 'human' ? '人类玩家' : '' })) });

  const llms = (S.aiProfiles || []).map((p) => ({ value: 'ai:' + p.id, name: p.name || p.id, sub: 'LLM 模型' }));
  groups.push({ title: 'LLM 模型', items: llms });
  return groups;
}

function renderSeatTypeList(index) {
  const list = $('#seatTypeList');
  if (!list) return;
  const cur = SEAT_PICKER_REPLAY ? seatValueFromReplayChoice(SEAT_PICKER_REPLAY.choice) : SEAT_PICKER_TRUSTEE ? seatValueFromReplayChoice(SEAT_PICKER_TRUSTEE.choice) : $('#seat' + index + 'Type').value;
  const oldTabs = list.querySelector('.vendor-tabs');
  if (oldTabs) SEAT_VENDOR_SCROLL = oldTabs.scrollLeft;
  const groups = seatPickerGroups(index);
  if (SEAT_PICKER_TRUSTEE && groups[0] && groups[0].items && groups[0].items[0]) groups[0].items[0].name = trusteeAt(SEAT_PICKER_TRUSTEE.seatIndex) ? '自己打（取消托管）' : '本地玩家';
  list.innerHTML = seatPickerGroupHtml(groups[0], cur)
    + cppVendorSectionHtml(cur)
    + groups.slice(1).map((group) => seatPickerGroupHtml(group, cur)).join('');
  const tabsEl = list.querySelector('.vendor-tabs');
  if (tabsEl) {
    tabsEl.scrollLeft = SEAT_VENDOR_SCROLL;
    tabsEl.addEventListener('scroll', () => { SEAT_VENDOR_SCROLL = tabsEl.scrollLeft; }, { passive: true });
  }
  list.onclick = (ev) => {
    const tab = ev.target.closest('[data-vendor]');
    if (tab) {
      SEAT_VENDOR_ACTIVE = tab.dataset.vendor;
      renderSeatTypeList(index);
      return;
    }
    const imp = ev.target.closest('[data-import]');
    if (imp) {
      if (SEAT_PICKER_REPLAY || SEAT_PICKER_TRUSTEE) { showToast('这里不导入模型，请到座位设置里导入', true); return; }
      closeModal('seatTypeModal');
      importCustomAlgorithm(imp.dataset.import);
      return;
    }
    const b = ev.target.closest('[data-seat-value]');
    if (!b) return;
    const v = b.dataset.seatValue;
    if (SEAT_PICKER_REPLAY) {
      if (v === '__compile__' || v === '__more__') return;
      const choice = replayChoiceFromSeatValue(v);
      if (!choice) { showToast('该座位不能用于本杆代打', true); return; }
      SEAT_PICKER_REPLAY.choice = choice;
      REPLAY_CONTINUE_CHOICE = choice;
      refreshReplayContinueModelButton();
      closeModal('seatTypeModal');
      return;
    }
    if (SEAT_PICKER_TRUSTEE) {
      if (v === '__compile__' || v === '__more__') return;
      const choice = replayChoiceFromSeatValue(v);
      if (!choice) { showToast('该座位不能用于托管', true); return; }
      if (!setTrusteeChoice(choice, SEAT_PICKER_TRUSTEE.seatIndex)) return;
      SEAT_PICKER_TRUSTEE = null;
      closeModal('seatTypeModal');
      return;
    }
    if (v === '__compile__') { closeModal('seatTypeModal'); pickCustomAlgo(); return; }
    const idx = index;
    const prevSeats = readSeatsFromUI();
    const prevType = prevSeats[idx] ? prevSeats[idx].type : null;
    $('#seat' + idx + 'Type').value = v;
    S.seats = readSeatsFromUI();
    if (S.seats[idx] && S.seats[idx].type === 'ai' && prevType !== 'ai') {
      S.seats[idx].thinkLevel = 'low';
      const thinkEl = $('#seat' + idx + 'Think');
      if (thinkEl) thinkEl.value = 'low';
    } else if (S.seats[idx] && S.seats[idx].type !== 'ai') {
      S.seats[idx].thinkLevel = 'none';
      const thinkEl = $('#seat' + idx + 'Think');
      if (thinkEl) thinkEl.value = 'none';
    }
    S.opponent = seatsOpponent(S.seats);
    S.difficulty = S.seats[1].difficulty || S.difficulty;
    syncSeatControls();
    updateSeatTypeButton(idx);
    updateSeatNote();
    updateStartButtons();
    saveSettings();
    closeModal('seatTypeModal');
  };
}

function openSeatTypePicker(index) {
  SEAT_PICKER_REPLAY = null;
  SEAT_PICKER_TRUSTEE = null;
  SEAT_TYPE_PICK_INDEX = index;
  const title = $('#seatTypeTitle');
  if (title) title.textContent = index === 0 ? '选择 P1' : '选择 P2';
  const cur = $('#seat' + index + 'Type').value;
  if (String(cur).startsWith('bot-')) {
    const vid = CPP_VENDOR_BY_BOT[String(cur).slice(4)];
    if (vid) SEAT_VENDOR_ACTIVE = vid;
  } else if (cur === 'local' || cur === 'custom') {
    SEAT_VENDOR_ACTIVE = 'builtin';
  }
  renderSeatTypeList(index);
  const tabsEl = $('#seatTypeList .vendor-tabs');
  const activeTab = tabsEl && tabsEl.querySelector('.vendor-tab.active');
  if (tabsEl && activeTab) {
    const tr = tabsEl.getBoundingClientRect(), ar = activeTab.getBoundingClientRect();
    if (ar.left < tr.left || ar.right > tr.right) {
      tabsEl.scrollLeft = Math.max(0, tabsEl.scrollLeft + ar.left - tr.left - 12);
      SEAT_VENDOR_SCROLL = tabsEl.scrollLeft;
    }
  }
  openModal('seatTypeModal');
}

function renderSeatSelectors() {
  if (!S.seats) return;
  for (let i = 0; i < 2; i++) {
    const typeSel = $('#seat' + i + 'Type');
    const diffSel = $('#seat' + i + 'Difficulty');
    const thinkSel = $('#seat' + i + 'Think');
    if (!typeSel) continue;
    typeSel.innerHTML = seatTypeOptions(i).map(([v, label]) => `<option value="${esc(v)}">${esc(label)}</option>`).join('');
    typeSel.value = seatToValue(S.seats[i]);
    if (!typeSel.value) typeSel.value = 'human';
    updateSeatTypeButton(i);
    diffSel.value = S.seats[i].difficulty || 'normal';
    thinkSel.innerHTML = seatThinkOptions();
    thinkSel.value = THINK_LEVELS[S.seats[i].thinkLevel] !== undefined ? S.seats[i].thinkLevel : (S.seats[i].type === 'ai' ? 'low' : 'none');
  }
  syncSeatControls();
  if (window.refreshSelectLabels) window.refreshSelectLabels();
}

function syncSeatControls() {
  for (let i = 0; i < 2; i++) {
    const type = $('#seat' + i + 'Type');
    const diff = $('#seat' + i + 'Difficulty');
    const think = $('#seat' + i + 'Think');
    if (!type) continue;
    const v = type.value;
    const ai = String(v).startsWith('ai:');
    const local = v === 'local' || v === 'custom';
    if (diff) diff.disabled = !(ai || local);
    if (think) think.disabled = !ai;
  }
}

function readSeatsFromUI() {
  const out = [];
  for (let i = 0; i < 2; i++) {
    const typeEl = $('#seat' + i + 'Type');
    const diffEl = $('#seat' + i + 'Difficulty');
    const thinkEl = $('#seat' + i + 'Think');
    if (!typeEl) { out.push(S.seats[i]); continue; }
    const old = S.seats[i] || { type: 'human', difficulty: 'normal', thinkLevel: 'none' };
    let seat = valueToSeat(typeEl.value, old);
    seat.difficulty = diffEl ? diffEl.value : (seat.difficulty || 'normal');
    seat.thinkLevel = thinkEl ? thinkEl.value : (seat.type === 'ai' ? 'low' : 'none');
    out.push(seat);
  }
  if (out[1] && out[1].type === 'lan' && out[0].type !== 'human') {
    out[0] = { ...out[0], type: 'human' };
  }
  return out;
}

function updateSeatNote() {
  const note = $('#welcomeApiNote');
  if (!note) return;
  const seats = S.seats || [];
  const display = computeSeatNames(seats);
  const parts = seats.map((seat, i) => {
    const name = display[i] || (i === 0 ? 'P1' : 'P2');
    if (seat.type === 'human') return name;
    if (seat.type === 'lan') return name;
    if (seat.type === 'local') return `${name}·${difficultyName(seat.difficulty)}`;
    return `${name}·${difficultyName(seat.difficulty)}·思考${THINK_LABELS[seat.thinkLevel] || '低'}（API）`;
  });
  note.textContent = parts.join('  ｜  ');
}

function difficultyName(d) {
  return ({ easy: '休闲', normal: '标准', middle: '中档', master: '专家', extreme: '极限', break: '破限', ultimate: '究极' })[d] || '标准';
}

function syncCustomAlgoOptions() {
  const sel = $('#setOpponent');
  if (!sel) return;
  let opt = sel.querySelector('option[value="custom"]');
  if (S.customAlgoLoaded) {
    if (!opt) {
      opt = document.createElement('option');
      opt.value = 'custom'; opt.textContent = '自定义 C++';
      sel.appendChild(opt);
    }
    opt.hidden = false;
    opt.disabled = false;
  } else {
    if (opt) opt.remove();
    if (sel.value === 'custom') sel.value = 'local';
  }
  renderSeatSelectors();
}

function refreshCustomAlgoStatus() {
  try {
    if (window.Android && typeof window.Android.customAlgoStatus === 'function') {
      const st = JSON.parse(window.Android.customAlgoStatus() || '{}');
      S.customAlgoLoaded = !!(st && st.loaded);
      if (S.customAlgoLoaded) S.customAlgoName = st.name || S.customAlgoName;
      else S.customAlgoName = '';
    }
  } catch (e) {}
  syncCustomAlgoOptions();
}

function isCppSeat(seat) {
  if (!seat) return false;
  return seat.type === 'custom' || String(seat.type).startsWith('bot-');
}

function cppModeIncompatible(seat) {
  if (!isCppSeat(seat)) return false;
  if (seat.type === 'custom') return !CPP_SUPPORTED_MODES.includes(S.mode);
  const kind = String(seat.type).slice(4);
  const cfg = WASM_BOTS[kind];
  const modes = (cfg && cfg.modes) ? cfg.modes : CPP_SUPPORTED_MODES;
  return !modes.includes(S.mode);
}

function hasIncompatibleCpp() {
  return (S.seats || []).some((seat) => cppModeIncompatible(seat));
}

function updateStartButtons() {
  const conflict = hasIncompatibleCpp();
  ['#startGame', '#moreStart'].forEach((sel) => {
    const btn = $(sel);
    if (!btn) return;
    btn.classList.toggle('incompatible', conflict);
    btn.setAttribute('aria-disabled', conflict ? 'true' : 'false');
    btn.title = conflict ? 'C++不兼容本模式' : '';
  });
}

function updateWelcome() {
  $$('.mode-seg button').forEach((b) => b.classList.toggle('active', b.dataset.mode === S.mode));
  renderSeatSelectors();
  updateSeatNote();
  updateStartButtons();
}

function startGame() {
  const activeMode = document.querySelector('.mode-seg button.active');
  if (activeMode && activeMode.dataset.mode) S.mode = activeMode.dataset.mode;
  S.seats = readSeatsFromUI().map((seat) => seat.type === 'lan' ? { ...seat, type: 'human' } : seat);
  if (hasIncompatibleCpp()) { showToast('c++不兼容本模式', true); return; }
  if (S.seats.some((seat) => seat.type === 'custom') && !S.customAlgoLoaded) { showToast('请先在设置中载入 C++ 算法插件', true); return; }
  S.opponent = seatsOpponent(S.seats);
  S.difficulty = S.seats[1].difficulty || S.difficulty;
  if (LAN.hostRunning) lanLeave();
  for (const seat of S.seats) {
    if (seat.type !== 'ai') continue;
    const p = getAiProfile(seat.aiId);
    if (!p || !p.baseUrl || !p.model || !p.apiKey) {
      S.activeAiId = p ? p.id : (S.aiProfiles[0] || {}).id;
      showToast('先完整配置 ' + (p ? p.name : 'AI') + ' 的 API', true);
      openSettings();
      return;
    }
  }
  saveSettings();
  $('#gameSelect').classList.remove('show');
  hideWelcome();
  closeAllModals();
  paused = false;
  newGame({ mode: S.mode, seats: S.seats });
}

function populateProviders() {
  const sel = $('#setProvider');
  sel.innerHTML = Object.entries(PROVIDERS).map(([k, p]) => `<option value="${k}">${esc(p.name)}</option>`).join('');
}

function getModelList(key) {
  const cached = MODEL_CACHE[key];
  if (Array.isArray(cached) && cached.length) return cached;
  return ((PROVIDERS[key] || PROVIDERS.custom).models || []).slice();
}

function renderModelOptions(models) {
  const el = $('#modelOptions');
  if (!el) return;
  el.innerHTML = (models || []).map((m) => `<option value="${esc(m)}"></option>`).join('');
}

function renderModelChips(p, models = null) {
  const list = models || p.models || [];
  const el = $('#modelChips');
  if (el) el.innerHTML = list.map((m) => `<button type="button" data-model="${esc(m)}">${esc(m)}</button>`).join('');
  renderModelOptions(list);
}

function providerDefaults(key, setFields = true) {
  const p = PROVIDERS[key] || PROVIDERS.custom;
  if (!setFields) return p;
  $('#setProtocol').value = p.protocol;
  $('#setBase').value = p.base;
  const models = getModelList(key);
  $('#setModel').value = models[0] || '';
  renderModelChips(p, models);
  return p;
}

async function fetchAvailableModels() {
  const f = formConfig();
  if (!f.baseUrl || !f.apiKey) {
    showToast('先填 Base URL 和 API Key', true);
    return;
  }
  const p = PROVIDERS[f.provider] || PROVIDERS.custom;
  let base = f.baseUrl.replace(/\/+$/, '');
  let url = /\/models$/.test(base) ? base : base + '/models';
  if (f.protocol === 'anthropic') url += (url.includes('?') ? '&' : '?') + 'limit=100';
  const headers = { 'Accept': 'application/json' };
  if (f.protocol === 'anthropic') {
    headers['x-api-key'] = f.apiKey;
    headers['anthropic-version'] = '2023-06-01';
  } else {
    headers['Authorization'] = 'Bearer ' + f.apiKey;
  }
  const status = $('#apiStatus');
  status.className = '';
  status.textContent = '正在拉取模型…';
  try {
    let res = await httpGet(url, headers);
    if (res.status === 404 && f.protocol === 'openai' && /\/v1$/.test(base)) {
      res = await httpGet(base.slice(0, -3) + '/models', headers);
    }
    if ((res.status < 200 || res.status >= 300) && f.provider === 'gemini') {
      res = await httpGet('https://generativelanguage.googleapis.com/v1beta/models?key=' + encodeURIComponent(f.apiKey), { 'Accept': 'application/json' });
    }
    if (res.status < 200 || res.status >= 300) {
      throw new Error('HTTP ' + res.status + '：' + String(res.text || '').slice(0, 120));
    }
    let obj;
    try { obj = JSON.parse(res.text); } catch (e) { throw new Error('返回不是 JSON'); }
    const raw = Array.isArray(obj.data) ? obj.data : Array.isArray(obj.models) ? obj.models : Array.isArray(obj) ? obj : [];
    const seen = new Set();
    const list = [];
    for (const item of raw) {
      let id = typeof item === 'string' ? item : (item.id || item.name || item.model || '');
      if (!id) continue;
      id = String(id).replace(/^models\//, '');
      if (!id || seen.has(id)) continue;
      if (/embedding|embed-|tts|asr|whisper|rerank|moderation|dall-e|audio/i.test(id)) continue;
      seen.add(id);
      list.push(id);
      if (list.length >= 80) break;
    }
    if (!list.length) throw new Error('接口没有返回可用模型');
    MODEL_CACHE[f.provider] = list;
    S.modelCache = MODEL_CACHE;
    saveSettings();
    renderModelChips(p, list);
    $('#setModel').value = list.includes($('#setModel').value.trim()) ? $('#setModel').value.trim() : (list[0] || '');
    status.className = 'ok';
    status.textContent = `已获取 ${list.length} 个模型 · 点上方模型名或输入框选择`;
  } catch (e) {
    status.className = 'bad';
    status.textContent = '拉取失败：' + String(e.message || e).slice(0, 120);
  }
}

function switchSettingsTab(name) {
  $$('#settingsTabs button').forEach((b) => b.classList.toggle('active', b.dataset.tab === name));
  $$('.settings-scroll [data-pane]').forEach((sec) => sec.classList.toggle('pane-hidden', sec.dataset.pane !== name));
}

function activeAiProfile() {
  return getAiProfile(S.activeAiId) || (S.aiProfiles && S.aiProfiles[0]) || null;
}

function populateAiProfileSelect() {
  const sel = $('#aiProfileSelect');
  if (!sel) return;
  sel.innerHTML = (S.aiProfiles || []).map((p) => `<option value="${esc(p.id)}">${esc(p.name || p.id)}</option>`).join('');
  sel.value = S.activeAiId || (S.aiProfiles[0] || {}).id || '';
}

function populateTranslateSelect() {
  const tr = $('#setTranslateAi');
  if (!tr) return;
  tr.innerHTML = (S.aiProfiles || []).map((p) => `<option value="${esc(p.id)}">${esc(p.name || p.id)} · ${esc(p.model || p.provider || '')}</option>`).join('');
  tr.value = (S.aiProfiles || []).some((p) => p.id === S.translateAiId) ? S.translateAiId : (S.activeAiId || (S.aiProfiles[0] || {}).id || '');
}

function fillAiProfileForm(profile) {
  if (!profile) return;
  const p = PROVIDERS[profile.provider] || PROVIDERS.custom;
  $('#setAiName').value = profile.name || '';
  $('#setProvider').value = profile.provider || 'custom';
  $('#setProtocol').value = profile.protocol || p.protocol;
  $('#setBase').value = profile.baseUrl || '';
  $('#setModel').value = profile.model || '';
  $('#setKey').value = profile.apiKey || '';
  $('#setKey').type = 'password';
  $('#toggleKey').textContent = '显示';
  $('#setModel').placeholder = (p.models && p.models[0]) || 'model-id';
  renderModelChips(p, getModelList(profile.provider));
}

function collectAiProfileForm() {
  const f = formConfig();
  const existing = activeAiProfile();
  return {
    ...(existing || {}),
    name: ($('#setAiName').value.trim() || (existing && existing.name) || 'AI').slice(0, 24),
    ...f,
  };
}

function saveActiveAiProfile() {
  const profile = activeAiProfile();
  if (!profile) return;
  const data = collectAiProfileForm();
  Object.assign(profile, data);
  S.provider = profile.provider;
  S.protocol = profile.protocol;
  S.baseUrl = profile.baseUrl || (PROVIDERS[profile.provider] || PROVIDERS.custom).base;
  S.model = profile.model || ((PROVIDERS[profile.provider] || PROVIDERS.custom).models[0] || '');
  S.apiKey = profile.apiKey;
  saveSettings();
  populateAiProfileSelect();
  renderSeatSelectors();
  updateSeatNote();
}

function switchAiProfile(nextId) {
  if (!nextId || nextId === S.activeAiId) return;
  const cur = activeAiProfile();
  if (cur) {
    Object.assign(cur, collectAiProfileForm());
  }
  S.activeAiId = nextId;
  populateAiProfileSelect();
  fillAiProfileForm(activeAiProfile());
}

function addAiProfile() {
  const cur = activeAiProfile();
  if (cur) Object.assign(cur, collectAiProfileForm());
  let n = 1;
  const ids = new Set((S.aiProfiles || []).map((p) => p.id));
  while (ids.has('ai' + n)) n++;
  const p = {
    id: 'ai' + n, name: 'AI ' + n, provider: 'deepseek', protocol: 'openai',
    baseUrl: PROVIDERS.deepseek.base, model: PROVIDERS.deepseek.models[0], apiKey: '',
  };
  S.aiProfiles.push(p);
  S.activeAiId = p.id;
  populateAiProfileSelect();
  populateTranslateSelect();
  fillAiProfileForm(p);
  renderSeatSelectors();
  updateSeatNote();
  saveSettings();
}

function deleteAiProfile() {
  if (!S.aiProfiles || S.aiProfiles.length <= 1) { showToast('至少保留一个 AI 配置', true); return; }
  const id = S.activeAiId;
  S.aiProfiles = S.aiProfiles.filter((p) => p.id !== id);
  S.aiProfiles.forEach((p, i) => { if (!p.name) p.name = 'AI ' + (i + 1); });
  S.seats = (S.seats || []).map((seat) => seat.type === 'ai' && seat.aiId === id ? { ...seat, type: 'local' } : seat);
  S.activeAiId = S.aiProfiles[0].id;
  if (S.translateAiId === id) S.translateAiId = S.activeAiId;
  populateAiProfileSelect();
  populateTranslateSelect();
  fillAiProfileForm(activeAiProfile());
  renderSeatSelectors();
  updateSeatNote();
  saveSettings();
}

const CPP_COMPILER = {
  name: 'CppPlaygroundSelfHosted',
  compiler: 'Clang 23.1.1',
  standards: 'C++17 / C++23 / C++26',
  sizeNote: '预估大小 47MB',
  github: 'https://github.com/simfeo/CppPlaygroundSelfHosted/releases/download/v1.4.1/cpp-playground-v1.4.1.zip',
  mirror: 'https://ghproxy.homeboyc.cn/https://github.com/simfeo/CppPlaygroundSelfHosted/releases/download/v1.4.1/cpp-playground-v1.4.1.zip',
};

function openExternalLink(url) {
  try {
    if (window.Android && typeof window.Android.openExternal === 'function') {
      window.Android.openExternal(url);
      return;
    }
  } catch (e) { /* fall through */ }
  try { window.open(url, '_blank', 'noopener'); } catch (e) { /* ignore */ }
}

function showCppCompilerPrompt() {
  const info = $('#cppCompilerInfo');
  if (info) info.textContent = `${CPP_COMPILER.name} · ${CPP_COMPILER.compiler}（支持 ${CPP_COMPILER.standards}）`;
  openModal('cppCompilerModal');
}

function bindCppCompilerModal() {
  const gh = $('#cppDownloadGithub');
  const mirror = $('#cppDownloadMirror');
  if (gh) gh.addEventListener('click', () => startCompilerDownload(CPP_COMPILER.github));
  if (mirror) mirror.addEventListener('click', () => startCompilerDownload(CPP_COMPILER.mirror));
}

function startCompilerDownload(url) {
  if (window.Android && typeof window.Android.downloadCompiler === 'function') {
    showToast('开始下载编译器到 Android/data/.../files/compiler');
    window.Android.downloadCompiler(url);
    return;
  }
  openExternalLink(url);
}

window.__nativeCompilerResult = function (ok, path, extract, error) {
  if (!ok) { showToast('编译器下载失败：' + (error || '未知错误'), true); return; }
  S.compilerPath = path || '';
  S.compilerDir = extract || '';
  saveSettings();
  const info = $('#cppCompilerInfo');
  if (info) info.textContent = '编译器已下载：' + (path || 'Android/data');
  showToast('编译器已下载并解压到 Android/data');
};

async function importCustomAlgorithm(format) {
  if (!window.Android) { showToast('自定义算法仅在 APK 内可用', true); return; }
  if (format === 'so') { await pickCustomAlgo(); return; }
  if (format === 'cpp') { showCppCompilerPrompt(); return; }
  if (!window.Android || typeof window.Android.pickOpenFile !== 'function') {
    showToast('文件选择接口不可用', true); return;
  }
  const file = await pickOpenFile('*/*');
  if (!file.ok) { if (file.error !== 'canceled') showToast('读取失败：' + (file.error || ''), true); return; }
  showToast(format === 'cpp' ? '已选择 C++ 源文件；当前设备需要先编译为 .so/.wasm 才能运行' : '已选择 wasm 文件；当前版本尚需配套运行胶水，先记录文件', true);
}

async function pickCustomAlgo() {
  if (!window.Android || typeof window.Android.installCustomAlgo !== 'function') {
    showToast('自定义 C++ 算法不可用：当前环境缺少插件接口', true); return;
  }
  const file = await pickOpenFile('*/*');
  if (!file.ok) { if (file.error !== 'canceled') showToast('读取失败：' + (file.error || ''), true); return; }
  if (!file.b64) { showToast('文件为空或读取失败', true); return; }
  try {
    const r = JSON.parse(window.Android.installCustomAlgo(file.name || 'algorithm.so', file.b64));
    if (!r.ok) { showToast('载入失败：' + (r.error || '未知错误'), true); return; }
    S.customAlgoLoaded = true;
    S.customAlgoName = file.name || 'C++ 算法';
    saveSettings();
    const el = $('#customAlgoStatus'); if (el) el.value = `已载入：${S.customAlgoName}`;
    syncCustomAlgoOptions();
    showToast('C++ 算法已载入');
  } catch (e) { showToast('载入失败：' + e.message, true); }
}

function fillSettingsForm() {
  $('#setDifficulty').value = S.difficulty;
  $('#setAim').checked = !!S.aim;
  $('#setAimMode').value = ['short', 'normal', 'long', 'pocket'].includes(S.aimMode) ? S.aimMode : 'normal';
  $('#setSound').checked = !!S.sound;
  $('#setFreeBallLocal').checked = S.freeBallLocal !== false;
  $('#setSandboxEnabled').value = S.sandboxEnabled === false ? '0' : '1';
  $('#setPriceCurrency').value = S.priceCurrency === 'USD' ? 'USD' : 'CNY';
  renderPriceRows();
  updateTokenUsageUI();
  refreshCustomAlgoStatus();
  const ca = $('#customAlgoStatus'); if (ca) ca.value = S.customAlgoLoaded ? `已载入：${S.customAlgoName || 'C++ 算法'}` : '未载入';
  populateProviders();
  populateAiProfileSelect();
  fillAiProfileForm(activeAiProfile());
  populateTranslateSelect();
  $('#apiStatus').textContent = 'Key 仅保存在本机';
  $('#apiStatus').className = '';
  syncApiSection();
}

function syncApiSection() {
  const isApi = (S.seats || []).some((seat) => seat.type === 'ai');
  const sec = $('.api-section');
  if (sec) sec.style.opacity = isApi ? '1' : '.62';
}

function openSettings() {
  if (!G) return;
  fillSettingsForm();
  switchSettingsTab((S.seats || []).some((seat) => seat.type === 'ai') ? 'api' : 'match');
  openModal('settingsModal');
}

function formConfig() {
  const provider = $('#setProvider').value;
  const p = PROVIDERS[provider] || PROVIDERS.custom;
  return {
    provider,
    protocol: $('#setProtocol').value || p.protocol,
    baseUrl: $('#setBase').value.trim(),
    model: $('#setModel').value.trim(),
    apiKey: $('#setKey').value.trim(),
  };
}

let apiOverride = null;

async function withFormConfig(fn) {
  const old = apiOverride;
  apiOverride = formConfig();
  try { return await fn(); }
  finally { apiOverride = old; }
}

async function saveSettingsAndReturn() {
  saveActiveAiProfile();
  S.seats = readSeatsFromUI();
  S.difficulty = $('#setDifficulty').value;
  S.aim = $('#setAim').checked;
  S.aimMode = ['short', 'normal', 'long', 'pocket'].includes($('#setAimMode').value) ? $('#setAimMode').value : 'normal';
  S.sound = $('#setSound').checked;
  S.freeBallLocal = $('#setFreeBallLocal').checked;
  S.sandboxEnabled = $('#setSandboxEnabled').value !== '0';
  S.priceCurrency = $('#setPriceCurrency').value === 'USD' ? 'USD' : 'CNY';
  S.priceTable = readPriceRows();
  updateGameCostHUD();
  if ($('#setTranslateAi') && $('#setTranslateAi').value) S.translateAiId = $('#setTranslateAi').value;
  if (S.seats.some((seat) => seat.type === 'custom') && !S.customAlgoLoaded) {
    showToast('请先载入 C++ .so', true); return;
  }
  S.seats = S.seats.map((seat) => seat.type === 'lan' ? { ...seat, type: 'human' } : seat);
  S.opponent = seatsOpponent(S.seats);
  S.difficulty = S.seats[1].difficulty || S.difficulty;
  if (G && G.phase === 'aim') snapAimPocket();
  saveSettings();
  updateWelcome();
  closeModal('settingsModal');
  showToast('设置已保存');
}

function returnHome() {
  clearTimeout(aiTimer);
  aiToken++;
  if (G) { G.aiThinking = false; G.aiPlan = null; }
  if (LAN.hostRunning || (G && G.net)) lanLeave();
  closeAllModals();
  $('#overModal').classList.remove('show');
  $('#welcome').classList.remove('show');
  $('#gameSelect').classList.add('show');
  updateWelcome();
}

/* ---------------- event wiring ---------------- */
function bindEvents() {
  bindCueDock();
  bindTerminal();
  bindReplay();
  canvas.addEventListener('pointerdown', onPointerDown, { passive: false });
  canvas.addEventListener('pointermove', onPointerMove, { passive: false });
  canvas.addEventListener('pointerup', onPointerUp, { passive: false });
  canvas.addEventListener('pointercancel', (ev) => {
    if (G && BALL_EDIT.dragId != null && BALL_EDIT.start) {
      const b = G.balls.find((x) => x.id === BALL_EDIT.dragId);
      if (b) { b.x = BALL_EDIT.start.x; b.y = BALL_EDIT.start.y; }
    }
    BALL_EDIT.dragId = null;
    BALL_EDIT.start = null;
    if (G && G.draggingCue) {
      G.draggingCue = false;
      const lv = G.lastValidCue;
      if (lv) { cueBall().x = lv.x; cueBall().y = lv.y; }
      updateHUD();
    }
    pointerActive = false;
  });
  canvas.addEventListener('contextmenu', (e) => e.preventDefault());

  $('#btnSound').addEventListener('click', () => {
    S.sound = !S.sound;
    saveSettings();
    updateHUD();
    if (S.sound) { ensureAudio(); tone(660, 0.08, 'sine', 0.05); }
  });
  $('#btnAim').addEventListener('click', () => {
    S.aim = !S.aim;
    saveSettings();
    G._hintKey = null;
    updateHUD();
  });
  $('#btnMenu').addEventListener('click', () => {
    if (!G) return;
    openModal('menuModal');
  });
  $('#resumeBtn').addEventListener('click', () => closeModal('menuModal'));
  $('#menuNew').addEventListener('click', () => {
    if (G && G.net) {
      if (G.net.role === 'host') { closeAllModals(); lanHostRestart(); }
      else showToast('等待房主重新开局', true);
      return;
    }
    closeAllModals(); paused = false; newGame();
  });
  $('#menuSettings').addEventListener('click', openSettings);
  $('#menuRules').addEventListener('click', () => openModal('rulesModal'));
  $('#menuExit').addEventListener('click', () => {
    if (window.Android && window.Android.exit) window.Android.exit();
    else window.close();
  });
  $('#btnNew').addEventListener('click', () => {
    if (G && G.net) {
      if (G.net.role === 'host') lanHostRestart();
      else showToast('等待房主重新开局', true);
      return;
    }
    newGame();
  });
  $('#btnSettings').addEventListener('click', openSettings);

  $$('[data-close]').forEach((b) => b.addEventListener('click', () => closeModal(b.dataset.close)));
  $$('.overlay').forEach((ov) => {
    ov.addEventListener('click', (e) => {
      if (e.target !== ov) return;
      if (ov.id === 'welcome' || ov.id === 'gameSelect' || ov.id === 'overModal') return;
      closeModal(ov.id);
    });
  });

  $$('.mode-seg button').forEach((b) => b.addEventListener('click', () => {
    S.seats = readSeatsFromUI();
    S.mode = b.dataset.mode;
    saveSettings();
    updateWelcome();
  }));
  $$('.opp-seg button').forEach((b) => b.addEventListener('click', () => {
    S.opponent = b.dataset.opp;
    updateWelcome();
  }));
  ['0', '1'].forEach((i) => {
    ['#seat' + i + 'Type', '#seat' + i + 'Difficulty', '#seat' + i + 'Think'].forEach((sel) => {
      const el = $(sel);
      if (el) el.addEventListener('change', () => {
        const prevType = S.seats && S.seats[i] ? S.seats[i].type : null;
        S.seats = readSeatsFromUI();
        const nextType = S.seats[i] ? S.seats[i].type : 'human';
        if (nextType === 'ai' && prevType !== 'ai') {
          S.seats[i].thinkLevel = 'low';
          const thinkEl = $('#seat' + i + 'Think');
          if (thinkEl) thinkEl.value = 'low';
        } else if (nextType !== 'ai') {
          S.seats[i].thinkLevel = 'none';
          const thinkEl = $('#seat' + i + 'Think');
          if (thinkEl) thinkEl.value = 'none';
        }
        S.opponent = seatsOpponent(S.seats);
        S.difficulty = S.seats[1].difficulty || S.difficulty;
        syncSeatControls();
        updateSeatNote();
        updateStartButtons();
        saveSettings();
      });
    });
  });
  $('#aiProfileSelect').addEventListener('change', (e) => switchAiProfile(e.target.value));
  $('#aiProfileAdd').addEventListener('click', addAiProfile);
  $('#aiProfileDel').addEventListener('click', deleteAiProfile);
  $('#pickBilliards').addEventListener('click', () => { $('#gameSelect').classList.remove('show'); $('#welcome').classList.add('show'); });
  $('#pickCurling').addEventListener('click', () => { location.href = 'curling.html'; });
  $('#pickMarbles').addEventListener('click', () => { location.href = 'marbles.html'; });
  $('#pickFoosball').addEventListener('click', () => { location.href = 'foosball.html'; });
  $('#gameSelectSettings').addEventListener('click', () => openSettings());
  $('#seat0TypeBtn').addEventListener('click', () => openSeatTypePicker(0));
  $('#seat1TypeBtn').addEventListener('click', () => openSeatTypePicker(1));
  $('#startGame').addEventListener('click', startGame);
  $('#moreStart').addEventListener('click', startGame);
  $('#welcomeMore').addEventListener('click', () => { paused = true; $('#billiardMoreModal').classList.add('show'); });
  $('#welcomeBack').addEventListener('click', () => { closeAllModals(); $('#welcome').classList.remove('show'); $('#gameSelect').classList.add('show'); });
  $('#welcomeLan').addEventListener('click', () => { saveSettings(); openProtocolModal(); });
  $('#welcomeReplay').addEventListener('click', openReplay);
  $('#freeBallBtn').addEventListener('click', () => {
    if (!G || !isHumanTurn() || G.phase === 'shooting' || G.phase === 'over') return;
    G.ballInHand = true; G.freeBallDrag = true; G.phase = 'ballInHand';
    const c = cueBall(); if (c) G.lastValidCue = { x: c.x, y: c.y };
    updateHUD(); showToast('拖动白球到新位置');
  });
  $('#roomBadge').addEventListener('click', () => { if (G && G.net) openRoomModal(); else openLanModal('host'); });
  $('#adbLogBadge').addEventListener('click', openAdbModal);
  $('#sandboxBtn').addEventListener('click', enterPlayerSandbox);
  $('#scoreboard').addEventListener('click', (e) => {
    const card = e.target.closest('[data-trustee-seat]');
    if (card) openSeatCard(Number(card.dataset.trusteeSeat));
  });
  $('#menuTrustee').addEventListener('click', openTrusteePicker);
  $('#welcomeImport').addEventListener('click', importReplayArchive);
  $('#settingsHome').addEventListener('click', returnHome);
  $('#menuHome').addEventListener('click', returnHome);
  $('#welcomeSettings').addEventListener('click', openSettings);

  // settings
  $('#settingsTabs').addEventListener('click', (e) => {
    const b = e.target.closest('[data-tab]');
    if (b) switchSettingsTab(b.dataset.tab);
  });
  $('#setProvider').addEventListener('change', () => {
    const key = $('#setProvider').value;
    const p = providerDefaults(key);
    if (key !== 'custom') {
      const models = getModelList(key);
      $('#setBase').value = p.base;
      $('#setModel').value = models[0] || '';
      $('#setProtocol').value = p.protocol;
      renderModelChips(p, models);
    }
  });
  $('#fetchModels').addEventListener('click', fetchAvailableModels);
  $('#modelChips').addEventListener('click', (e) => {
    const b = e.target.closest('[data-model]');
    if (b) $('#setModel').value = b.dataset.model;
  });
  $('#toggleKey').addEventListener('click', () => {
    const input = $('#setKey');
    const show = input.type === 'password';
    input.type = show ? 'text' : 'password';
    $('#toggleKey').textContent = show ? '隐藏' : '显示';
  });
  $('#testApi').addEventListener('click', () => {
    withFormConfig(testApiConnection);
  });
  $('#customAlgoPick').addEventListener('click', pickCustomAlgo);
  bindCppCompilerModal();
  const addPriceRow = () => {
    const host = $('#priceRows');
    if (host) host.insertAdjacentHTML('beforeend', priceRowHtml({ currency: S.priceCurrency || 'CNY' }));
  };
  $('#addPriceRow').addEventListener('click', addPriceRow);
  $('#priceRows').addEventListener('click', (e) => {
    const btn = e.target.closest('.removePriceRow');
    if (btn) { const row = btn.closest('.price-row'); if (row) row.remove(); }
  });
  $('#resetTokenUsage').addEventListener('click', () => {
    S.tokenUsage = { calls: 0, input: 0, output: 0, cached: 0, cacheWrite: 0, estimated: 0, cost: {} };
    saveSettings();
    updateTokenUsageUI();
    showToast('Token 统计已清零');
  });
  $('#saveSettings').addEventListener('click', saveSettingsAndReturn);

  // LAN
  $('#menuLan').addEventListener('click', openProtocolModal);
  $('#menuRoom').addEventListener('click', openRoomModal);
  $('#roomModal').addEventListener('click', (e) => {
    const ai = e.target.closest('[data-room-ai]');
    if (ai) { openTrusteePicker(Number(ai.dataset.roomAi)); return; }
    const cancelAi = e.target.closest('[data-room-cancel-ai]');
    if (cancelAi) { lanRequestRoomAction({ type: 'trustee-cancel', seat: Number(cancelAi.dataset.roomCancelAi) }); return; }
    const empty = e.target.closest('[data-room-empty]');
    if (empty) { lanRequestRoomAction({ type: 'empty-seat', seat: Number(empty.dataset.roomEmpty) }); return; }
    const client = e.target.closest('[data-room-client]');
    if (client) {
      const seat = Number(client.dataset.roomSeat);
      const targetId = client.dataset.roomClient;
      if (seat < 0) { const seatOfTarget = roomSeatOf(roomInfoNow(), targetId); if (seatOfTarget >= 0) lanRequestRoomAction({ type: 'empty-seat', seat: seatOfTarget }); }
      else lanRequestRoomAction({ type: 'seat', seat, targetId });
      return;
    }
    const sit = e.target.closest('[data-room-sit]');
    if (sit) { lanRequestRoomAction({ type: 'sit-request', seat: Number(sit.dataset.roomSit) }); return; }
    const pending = e.target.closest('[data-room-pending]');
    if (pending) { lanRequestRoomAction({ type: 'pending', id: pending.dataset.roomPending, approve: pending.dataset.roomApprove === '1' }); return; }
  });
  $('#roomRule').addEventListener('change', (e) => { if (G && G.net && G.net.role === 'host') lanRequestRoomAction({ type: 'seat-rule', value: Number(e.target.value) }); });
  $('#lanTabs').addEventListener('click', (e) => {
    const b = e.target.closest('[data-lan-tab]');
    if (b) lanSwitchTab(b.dataset.lanTab);
  });
  $$('#protocolModal [data-proto]').forEach((b) => b.addEventListener('click', () => chooseProtocol(b.dataset.proto)));
  $('#lanSandboxEnabled').addEventListener('change', syncLanSandbox);
  $('#lanSandboxTurn').addEventListener('change', syncLanSandbox);
  $('#lanSandboxShot').addEventListener('change', syncLanSandbox);
  $('#lanHostBtn').addEventListener('click', () => lanStartHost());
  $('#lanWebHostBtn').addEventListener('click', () => lanStartHost());
  $('#lanWebMode').addEventListener('change', () => { if (!LAN.hostRunning && !LAN.role) { LAN.web = webLanEnabled(); updateLanUI(); } });
  $('#lanLeave').addEventListener('click', () => lanLeave());
  $('#lanHostNew').addEventListener('click', () => lanHostRestart());
  $('#lanDiscover').addEventListener('click', discoverLanHost);
  $('#lanJoinBtn').addEventListener('click', () => lanJoin());
  $('#lanJoinAddr').addEventListener('keydown', (e) => { if (e.key === 'Enter') lanJoin(); });
  $('#openUsbNet').addEventListener('click', () => { if (window.Android && window.Android.openNetworkSettings) window.Android.openNetworkSettings('usb'); else showToast('APK 版可直接打开系统设置'); });
  $('#openHotspot').addEventListener('click', () => { if (window.Android && window.Android.openNetworkSettings) window.Android.openNetworkSettings('wifi'); else showToast('APK 版可直接打开系统设置'); });
  $('#adbConnectBtn').addEventListener('click', adbStart);
  $('#adbJoinBtn').addEventListener('click', adbJoin);
  $('#btHostBtn').addEventListener('click', btHostStart);
  $('#btRefresh').addEventListener('click', refreshBtDevices);
  $('#btJoinBtn').addEventListener('click', btJoin);
  $('#btSettings').addEventListener('click', () => { try { window.Android.btOpenSettings(); } catch (e) {} });
  $('#openLocalHotspot').addEventListener('click', () => {
    if (!window.Android || typeof window.Android.startLocalOnlyHotspot !== 'function') { showToast('仅局域网热点仅在 APK 内可用', true); return; }
    try {
      const r = JSON.parse(window.Android.startLocalOnlyHotspot());
      if (!r.ok) showToast(r.error || '无法启动本地热点', true);
      else showToast('正在启动仅局域网热点…');
    } catch (e) { showToast('启动失败：' + e.message, true); }
  });
  if (!lanBridge()) { const cb = $('#lanWebMode'); if (cb) { cb.checked = true; cb.disabled = true; const wrap = cb.closest('.lan-web-toggle'); if (wrap) wrap.classList.add('disabled'); } }

  // over
  $('#overAgain').addEventListener('click', () => {
    if (G && G.net) {
      if (G.net.role === 'host') { $('#overModal').classList.remove('show'); lanHostRestart(); }
      else showToast('等待房主重新开局', true);
      return;
    }
    $('#overModal').classList.remove('show');
    paused = false;
    closeAllModals();
    newGame();
  });
  $('#overMenu').addEventListener('click', () => {
    $('#overModal').classList.remove('show');
    if (G && G.net) { lanLeave(); return; }
    showWelcome();
  });

  window.addEventListener('resize', () => { resizeCanvas(); });
  if (window.ResizeObserver) {
    try { new ResizeObserver(() => resizeCanvas()).observe($('#stage')); } catch (e) { /* ignore */ }
  }
  document.addEventListener('visibilitychange', () => {
    appSuspended = document.hidden;
    if (!appSuspended && G && G.phase !== 'over' && !paused) maybeAi();
  });
  window.addEventListener('keydown', (e) => {
    if (['INPUT', 'SELECT', 'TEXTAREA'].includes(document.activeElement?.tagName)) return;
    if (e.key === 'ArrowLeft') { adjustAim(-0.0025); e.preventDefault(); }
    else if (e.key === 'ArrowRight') { adjustAim(0.0025); e.preventDefault(); }
    else if (e.key === 'Escape') { window.appBack(); }
  });
}

/* ---------------- lifecycle ---------------- */
function drawStatic() {
  resizeCanvas();
  tableCache = null;
}

function loop(now) {
  const dt = Math.min(0.05, Math.max(0, (now - (loop._last || now)) / 1000));
  loop._last = now;
  if (!paused && !appSuspended && G && G.phase === 'shooting') updatePhysics(dt);
  try { render(now); } catch (e) { console.error('render error', e); }
  requestAnimationFrame(loop);
}

function boot() {
  if (booted) return;
  booted = true;
  populateProviders();
  bindEvents();
  resizeCanvas();
  refreshCustomAlgoStatus();
  updateWelcome();
  loadReplayArchives();

  // preview table behind the welcome card
  newGame({ mode: S.mode, opponent: S.opponent, silent: true, preview: true });
  paused = true;
  $('#gameSelect').classList.add('show');
  updateHUD();
  requestAnimationFrame((t) => { loop._last = t; loop(t); });
}

window.appBack = function () {
  if ($('#gameSelect').classList.contains('show')) return true;
  if (REPLAY_ACTIVE) { closeReplay(); return true; }
  const over = $('#overModal').classList.contains('show');
  if (over) {
    $('#overModal').classList.remove('show');
    showWelcome();
    return true;
  }
  const opened = $$('.overlay.show').filter((el) => el.id !== 'welcome');
  if (opened.length) {
    const top = opened[opened.length - 1];
    closeModal(top.id);
    return true;
  }
  if ($('#welcome').classList.contains('show')) { $('#welcome').classList.remove('show'); $('#gameSelect').classList.add('show'); closeAllModals(); return true; }
  if (G && G.phase !== 'over') {
    openModal('menuModal');
    return true;
  }
  return false;
};

window.appPause = function () {
  appSuspended = true;
  clearTimeout(aiTimer);
};
window.appResume = function () {
  appSuspended = false;
  resizeCanvas();
  if (G && G.phase !== 'over' && !paused) maybeAi();
};

window.addEventListener('load', boot);
if (document.readyState === 'complete' || document.readyState === 'interactive') {
  // script is at end of body; run on microtask to let layout settle
  setTimeout(() => boot(), 0);
}

// debug / test hooks
window.__billiards = {
  get game() { return G; },
  get settings() { return S; },
  newGame, shoot, buildCandidates, legalTargets, resolveShot, updatePhysics,
  chooseAiCuePosition, chooseCppFreefallPosition, cppNativeFreefallState, runCppFreefallHandler, snapAimPocket, targetPocketGuide, traceCueRoute, aiTakeShot, maybeAi, aimPreview, simulateStep, callLLM, askModel, parseModelChoice, modelAngleCandidate, isAI, isHumanTurn, simulateShotInSandbox, aiThinkRounds, aiSandboxPerShot, isLanGame, updateHUD, stateForModel, askModelWithSandbox,
  runTerminalCommand, endShot, DEV, PHYS,
  get recorder() { return RECORDER; }, get replays() { return REPLAYS; }, get replayActive() { return REPLAY_ACTIVE; }, openReplay, closeReplay,
  get paused() { return paused; }, LAN, WEB_LAN,
  get view() { return view; },
  moveCueTo, prepareCueForHand,
  setPaused(v) { paused = !!v; },
  S, encryptReplayText, decryptReplayText, compactReplay, expandCompactReplay,
  buildBallInHandCandidates, ballInHandPlacements, chooseAiCuePosition, chooseCppFreefallPosition, applyCandidateCue, stateForModel, parseModelChoice, runFreeballTool, runCppShotTool, applyFreeballToolPosition, freeballToolState, recordApiFailure, apiConnCount, apiRespCount, apiFailureError,
  CAPS, PROTOCOLS, PLATFORM, protocolSupported, protocolReason, adapterHint, exeAdapters, platformTag,
  openProtocolModal, chooseProtocol, updateLanUI, lanStartHost, lanJoin, lanLeave, EXE_NATIVE,
  httpPost, httpGet, lanPost, lanPollHost, lanHandleHostRequest, BT_LAN, btBridge, btPoll, btReply, btStop, discoverLanHost,
  adbBridge, openAdbModal, refreshAdbStatus, adbJoin, adbStart,
  get __appVersion() { return APP_VERSION; }, get __netVersion() { return LAN_NET_VERSION; },
  lanInitRoom, lanHostStartMatch, lanHandleHostRequest, lanHandleRoomAction, lanRoomInfo, lanSeatOfClient, applyLanState, gameSnapshot, updateRoomUI, openRoomModal,
};

})();
