(() => {
'use strict';
const $ = (s) => document.querySelector(s);
const W = 1000, H = 550;
const SHEET = { x: 45, y: 60, w: 910, h: 429 };
const HOUSE = { x: 850, y: 275 };
const START = { x: 130, y: 275 };
const R = 11, HOG = 430, RING = 62;
const RED = '#d9534f', BLUE = '#4f8fd9';
let ICE_DEC = 100, CURL_ACC = 12;
const canvas = $('#cSheet'), ctx = canvas.getContext('2d');
let view = { scale: 1, ox: 0, oy: 0, dpr: 1 };
let C = null, raf = 0, last = 0, power = 0.55, angle = 0, fine = 0, spin = 1;
let replaying = false;
let net = { role: '', peer: null, conn: null, code: '', connected: false, guestName: '加入者' };
function loadSharedSettings() {
  let raw = '';
  try { if (window.__ANDROID_BRIDGE__ && typeof window.__ANDROID_BRIDGE__.loadPrefs === 'function') raw = window.__ANDROID_BRIDGE__.loadPrefs() || ''; } catch (e) {}
  if (!raw) { try { raw = localStorage.getItem('yigan.settings.v1') || ''; } catch (e) {} }
  try { return raw ? JSON.parse(raw) : {}; } catch (e) { return {}; }
}
function saveSharedSettings() {
  const raw = JSON.stringify(S);
  try { localStorage.setItem('yigan.settings.v1', raw); } catch (e) {}
  try { if (window.__ANDROID_BRIDGE__ && typeof window.__ANDROID_BRIDGE__.savePrefs === 'function') window.__ANDROID_BRIDGE__.savePrefs(raw); } catch (e) {}
}
const S = loadSharedSettings();

function clamp(v, a, b) { return Math.max(a, Math.min(b, v)); }
const esc = (v) => String(v == null ? '' : v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
function clone(v) { return JSON.parse(JSON.stringify(v)); }
function sleep(ms) { return new Promise((r) => setTimeout(r, ms)); }

const MODEL_AVATARS = {deepseek:'avatars/deepseek.png',openai:'avatars/gpt.png',claude:'avatars/claude.png',gemini:'avatars/gemini.png',zhipu:'avatars/glm.png',qwen:'avatars/qwen.png',moonshot:'avatars/kimi.png',minimax:'avatars/minimax.png',doubao:'avatars/doubao.png',volc:'avatars/doubao.png',step:'avatars/stepfun.png',mimo:'avatars/mimo.png',stepfun:'avatars/stepfun.png'};
function avatarForProfile(p){ if(!p) return ''; const k=String(p.provider||'').toLowerCase(); if(MODEL_AVATARS[k]) return MODEL_AVATARS[k]; const t=(String(p.model||'')+' '+String(p.name||'')).toLowerCase(); for(const [x,v] of Object.entries(MODEL_AVATARS)){ if(t.includes(x)||(x==='openai'&&t.includes('gpt'))||(x==='zhipu'&&t.includes('glm'))||(x==='moonshot'&&t.includes('kimi'))) return v; } if(t.includes('grok')) return 'avatars/grok.png'; return ''; }
function curlingSeatValue(v) {
  const s = String(v || '');
  if (s.startsWith('llm:')) return { type: 'llm', aiId: s.slice(4) };
  return { type: s || 'human' };
}
function syncCurlingSeatControls() {
  for (let i = 0; i < 2; i++) {
    const type = $('#cSeat' + i) && $('#cSeat' + i).value;
    const diff = $('#cSeat' + i + 'Diff');
    const think = $('#cSeat' + i + 'Think');
    const isAi = String(type || '').startsWith('llm:') || type === 'local';
    if (diff) diff.disabled = !isAi;
    if (think) think.disabled = !String(type || '').startsWith('llm:');
  }
}
function renderCurlingSeats() {
  const profiles = Array.isArray(S.aiProfiles) ? S.aiProfiles : [];
  for (const id of ['cSeat0', 'cSeat1']) {
    const el = $('#' + id); if (!el) continue;
    const old = el.value;
    /* 保留玩家自备 LLM 的选项。
     * 现在平台只开放官方模型，但这条路径要一直留着 ——
     * 以后权限放开了直接能用，不用重写。
     * 没有配置任何 profile 时，只显示「玩家 / 本地算法」。 */
    el.innerHTML = '<option value="human">玩家</option><option value="local">本地算法</option>' +
      profiles.map((p) => `<option value="llm:${esc(p.id)}">LLM · ${esc(p.name || p.id)}</option>`).join('');
    if ([...el.options].some((o) => o.value === old)) el.value = old;
    else el.value = id === 'cSeat1' ? 'local' : 'human';
  }
  syncCurlingSeatControls();
  if (window.refreshSelectLabels) window.refreshSelectLabels();
}
const CURLING_MODES = { double8: { stones: 8, perTurn: 2 }, single8: { stones: 8, perTurn: 1 }, double32: { stones: 32, perTurn: 2 }, single32: { stones: 32, perTurn: 1 }, single64: { stones: 64, perTurn: 1 } };
function curlingModeCfg() { const k = ($('#cSubMode') && $('#cSubMode').value) || S.curlingSubMode || 'double8'; return CURLING_MODES[k] || CURLING_MODES.double8; }
function readCurlingSeats() {
  const one = (i) => {
    const s = curlingSeatValue($('#cSeat' + i) && $('#cSeat' + i).value);
    s.difficulty = ($('#cSeat' + i + 'Diff') && $('#cSeat' + i + 'Diff').value) || 'normal';
    s.thinkLevel = ($('#cSeat' + i + 'Think') && $('#cSeat' + i + 'Think').value) || 'low';
    return s;
  };
  return [one(0), one(1)];
}
function newGame(mode, seats) {
  const m = mode || ($('#cMode') ? $('#cMode').value : 'ai');
  const ss = Array.isArray(seats) ? seats : readCurlingSeats();
  const cfg = curlingModeCfg();
  C = {
    mode: m, seats: ss, maxStones: cfg.stones, perTurn: cfg.perTurn, end: 1, maxEnds: 4, score: [0, 0], stones: [], current: 0,
    throws: [0, 0], turnShots: 0, hammer: 1, phase: 'aim', angle: 0, power: 0.55, spin: 1,
    history: [], winner: null, sweep: false, log: [], sandboxUsed: 0, lastResult: '',
  };
  startEnd();
  $('#cSettingsModal').classList.remove('show');
  $('#cReplayModal').classList.remove('show');

  /* 冰壶与桌球共用同一份 AI 局数配额。
   *
   * 计费口径与桌球一致：双方座位都是官方 LLM 就扣 2 局，
   * 只有一方是官方 LLM 扣 1 局。
   * 判断「是不是官方 LLM」看座位类型：
   *   type==='local' 走本地算法（0 份）
   *   type==='llm'   走玩家自备 Key（0 份，不消耗平台额度）
   *   其余非 human   走官方模型（1 份）
   */
  try {
    if (window.ToyQuota) {
      const officialSeats = ss.filter(function (s) {
        return s && s.type !== 'human' && s.type !== 'local' && s.type !== 'llm';
      });
      const hasAi = ss.some(function (s) { return s && s.type !== 'human'; });
      if (hasAi) {
        const need = officialSeats.length >= 2 ? 2 : 1;
        const think = (officialSeats[0] || {}).thinkLevel || 'low';
        window.ToyQuota.beginGame('curling', think, need);
        window.ToyQuota.render();
      } else {
        window.ToyQuota.endGame();
      }
    }
  } catch (e) {}

  if (C.seats && C.seats[C.current] && C.seats[C.current].type !== 'human') aiTurn();
}

function startEnd() {
  C.stones = [];
  C.throws = [0, 0];
  C.turnShots = 0;
  C.current = 1 - C.hammer;
  C.phase = 'aim';
  C.live = true;
  C.localSeat = 0;
  C.history = C.history || [];
  updateHud();
}
function teamAvatar(t) {
  if (!C || !C.seats || !C.seats[t]) return '';
  if (C.seats[t].type === 'local') return 'avatars/local.png';
  if (C.seats[t].type !== 'llm') return '';
  const p = (S.aiProfiles || []).find((x) => x.id === C.seats[t].aiId);
  return p ? avatarForProfile(p) : '';
}
function teamAvatarText(t) {
  if (C && C.seats && C.seats[t] && C.seats[t].type === 'llm') {
    const n = teamName(t).replace(/\s+/g, '');
    return n.slice(0, 2).toUpperCase();
  }
  if (C && C.seats && C.seats[t] && C.seats[t].type === 'human') return '你';
  if (C && C.seats && C.seats[t] && C.seats[t].type === 'local') return 'AI';
  return t === 0 ? '红' : '蓝';
}
function teamName(t) {
  if (!C) return t === 0 ? '红队' : '蓝队';
  if (C.mode === 'lan-host') return t === 0 ? '你' : (net.guestName || '加入者');
  if (C.mode === 'lan-guest') return t === 1 ? '你' : '房主';
  const seat = C.seats && C.seats[t];
  if (seat) {
    if (seat.type === 'human') return t === C.localSeat ? '你' : (t === 0 ? '玩家1' : '玩家2');
    if (seat.type === 'local') return '本地算法';
    if (seat.type === 'llm') {
      const p = (S.aiProfiles || []).find((x) => x.id === seat.aiId);
      return p ? (p.name || p.model || 'LLM') : 'LLM';
    }
  }
  return t === 0 ? '红队' : '蓝队';
}
function addCurLog(text) { if (!C) return; C.log = C.log || []; C.log.push(String(text)); if (C.log.length > 20) C.log.shift(); renderCurLog(); }
function renderCurLog() { const el = $('#cLog'); if (!el || !C) return; el.innerHTML = (C.log || []).slice(-4).map((t) => `<div class="log-line">${esc(t)}</div>`).join(''); }
function housePoints(d) { if (d > RING) return 0; if (d <= RING * .25) return 4; if (d <= RING * .5) return 3; if (d <= RING * .75) return 2; return 1; }
function humanTurn() {
  if (!C || C.winner || replaying) return false;
  if (C.mode === 'lan-host') return C.current === 0 && net.connected;
  if (C.mode === 'lan-guest') return C.current === 1 && net.connected;
  return !C.seats || (C.seats[C.current] && C.seats[C.current].type === 'human');
}

function updateHud() {
  const live = [0, 0];
  if (C.live !== false) for (const s of C.stones) live[s.team] += housePoints(Math.hypot(s.x - HOUSE.x, s.y - HOUSE.y));
  const tn0 = $('#cTeam0'), tn1 = $('#cTeam1'); if (tn0) tn0.textContent = teamName(0); if (tn1) tn1.textContent = teamName(1);
  /* 大厅里的座位卡标题保持「红队 / 蓝队」。
   * teamName() 会按座位类型返回「你」「本地算法」等，那是给对局中的
   * 计分板用的；大厅是在选队伍，显示队名才对。
   * 判定依据：大厅遮罩 #cLobby 是否可见。newGame('ai') 在页面加载时
   * 就会跑（上游行为），所以不能靠 C 是否为 null 判断。 */
  const l0 = $('#cSeatLabel0'), l1 = $('#cSeatLabel1');
  const lobbyEl = $('#cLobby');
  const inLobby = !!(lobbyEl && lobbyEl.classList.contains('show'));
  if (l0) l0.textContent = inLobby ? '红队' : teamName(0);
  if (l1) l1.textContent = inLobby ? '蓝队' : teamName(1);
  for (const t of [0, 1]) {
    const im = $('#cAvatar' + t), fb = $('#cAvatarFallback' + t);
    const src = teamAvatar(t);
    if (im) {
      if (src) { im.src = src; im.hidden = false; if (fb) fb.hidden = true; }
      else { im.hidden = true; if (fb) { fb.hidden = false; fb.textContent = teamAvatarText(t); } }
    }
  }
  $('#cRedScore').textContent = C.score[0] + live[0];
  $('#cBlueScore').textContent = C.score[1] + live[1];
  $('#cEnd').textContent = `第 ${C.end} / ${C.maxEnds} 局`;
  let who;
  if (C.mode === 'lan-host') who = C.current === 0 ? '你' : '加入者';
  else if (C.mode === 'lan-guest') who = C.current === 1 ? '你' : '房主';
  else if (C.seats && C.seats[C.current]) who = C.seats[C.current].type === 'human' ? '你' : 'AI';
  else who = C.current === 0 ? '你' : 'AI';
  const left = (C.maxStones || 8) - C.throws[C.current];
  $('#cStatus').textContent = C.winner ? `${teamName(C.winner)}获胜` : `${who}· 拉冰壶松手投出 · 本局还剩 ${left} 壶`;
  const fill = $('#cCueFill'); if (fill) fill.style.height = (power * 100) + '%';
  const stick = $('#cCueStick'); if (stick) stick.style.transform = `translateY(${power * 46}px)`;
  $('#cSpinL').classList.toggle('active', spin < 0);
  $('#cSpinR').classList.toggle('active', spin > 0);
}

function drawRod() {
  const a = angle + fine, cx = START.x, cy = START.y;
  const len = 30 + power * 60;
  const x1 = cx - Math.cos(a) * (R + 10), y1 = cy - Math.sin(a) * (R + 10);
  const x2 = cx - Math.cos(a) * (R + 10 + len), y2 = cy - Math.sin(a) * (R + 10 + len);
  ctx.save(); ctx.lineCap = 'round'; ctx.strokeStyle = '#2a2418'; ctx.lineWidth = 9;
  ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x2, y2); ctx.stroke();
  ctx.strokeStyle = '#c8a05c'; ctx.lineWidth = 3;
  ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x2, y2); ctx.stroke();
  ctx.fillStyle = '#e3c173'; ctx.beginPath(); ctx.arc(x2, y2, 4, 0, Math.PI * 2); ctx.fill();
  ctx.restore();
}

function draw() {
  ctx.clearRect(0, 0, W, H);
  ctx.fillStyle = '#0b0e0b'; ctx.fillRect(0, 0, W, H);
  const g = ctx.createLinearGradient(0, SHEET.y, 0, SHEET.y + SHEET.h);
  g.addColorStop(0, '#d9edf5'); g.addColorStop(.5, '#c8e2ee'); g.addColorStop(1, '#b7d5e4');
  ctx.fillStyle = g; ctx.fillRect(SHEET.x, SHEET.y, SHEET.w, SHEET.h);
  ctx.strokeStyle = 'rgba(30,70,90,.55)'; ctx.lineWidth = 2;
  ctx.strokeRect(SHEET.x, SHEET.y, SHEET.w, SHEET.h);
  // hack / back line
  ctx.fillStyle = 'rgba(30,70,90,.55)';
  ctx.fillRect(START.x - 8, START.y - 16, 8, 32);
  ctx.fillStyle = 'rgba(30,70,90,.35)';
  ctx.fillRect(SHEET.x, SHEET.y, 3, SHEET.h);
  // hog line + center line
  ctx.strokeStyle = 'rgba(30,70,90,.4)'; ctx.lineWidth = 2;
  ctx.beginPath(); ctx.moveTo(HOG, SHEET.y); ctx.lineTo(HOG, SHEET.y + SHEET.h); ctx.stroke();
  ctx.setLineDash([5, 7]); ctx.strokeStyle = 'rgba(30,70,90,.25)';
  ctx.beginPath(); ctx.moveTo(SHEET.x, HOUSE.y); ctx.lineTo(SHEET.x + SHEET.w, HOUSE.y); ctx.stroke(); ctx.setLineDash([]);
  // house
  const rings = [62, 46, 30, 15];
  rings.forEach((r, i) => {
    ctx.beginPath(); ctx.arc(HOUSE.x, HOUSE.y, r, 0, Math.PI * 2);
    ctx.fillStyle = i % 2 ? '#f2f7fa' : '#e04a4a'; ctx.fill();
    ctx.strokeStyle = 'rgba(30,70,90,.3)'; ctx.lineWidth = 1; ctx.stroke();
  });
  ctx.beginPath(); ctx.arc(HOUSE.x, HOUSE.y, 4, 0, Math.PI * 2); ctx.fillStyle = '#fff'; ctx.fill();
  // stones
  for (const s of C.stones) drawStone(s);
  if (C.phase === 'aim') drawRod();
  // aim
  if (C.phase === 'aim' && humanTurn()) {
    ctx.save(); ctx.setLineDash([8, 8]); ctx.strokeStyle = 'rgba(227,193,115,.9)'; ctx.lineWidth = 2;
    ctx.beginPath(); ctx.moveTo(START.x, START.y); ctx.lineTo(START.x + Math.cos(angle + fine) * 260, START.y + Math.sin(angle + fine) * 260); ctx.stroke(); ctx.restore();
  }
}

function drawStone(s) {
  ctx.save();
  ctx.beginPath(); ctx.arc(s.x, s.y, R + 2, 0, Math.PI * 2); ctx.fillStyle = 'rgba(0,0,0,.2)'; ctx.fill();
  ctx.beginPath(); ctx.arc(s.x, s.y, R, 0, Math.PI * 2);
  const g = ctx.createRadialGradient(s.x - 4, s.y - 5, 2, s.x, s.y, R);
  g.addColorStop(0, '#f4f0e6'); g.addColorStop(.55, s.team === 0 ? '#d46a66' : '#6f9fd6'); g.addColorStop(1, s.team === 0 ? '#8e2d2d' : '#2b4f80');
  ctx.fillStyle = g; ctx.fill();
  ctx.beginPath(); ctx.arc(s.x, s.y, 5, 0, Math.PI * 2); ctx.fillStyle = s.team === 0 ? '#b52d2d' : '#2d5f9e'; ctx.fill();
  ctx.beginPath(); ctx.arc(s.x, s.y, 2, 0, Math.PI * 2); ctx.fillStyle = '#f4f0e6'; ctx.fill();
  ctx.restore();
}

function step(dt) {
  const dec = ICE_DEC * dt;
  for (const s of C.stones) {
    if (!s.moving) continue;
    const sp = Math.hypot(s.vx, s.vy);
    if (sp > 0) {
      const nx = s.vx / sp, ny = s.vy / sp;
      s.vx += -ny * s.spin * CURL_ACC * dt;
      s.vy += nx * s.spin * CURL_ACC * dt;
      const ns = Math.max(0, sp - dec);
      s.vx = nx * ns + (-ny * s.spin * CURL_ACC * dt);
      s.vy = ny * ns + (nx * s.spin * CURL_ACC * dt);
      if (ns <= 1) { s.vx = 0; s.vy = 0; s.moving = false; }
    }
    s.x += s.vx * dt; s.y += s.vy * dt;
  }
  // collisions
  for (let i = 0; i < C.stones.length; i++) for (let j = i + 1; j < C.stones.length; j++) {
    const a = C.stones[i], b = C.stones[j];
    let dx = b.x - a.x, dy = b.y - a.y, d = Math.hypot(dx, dy);
    if (d >= R * 2 || d < .001) continue;
    const nx = dx / d, ny = dy / d, ov = R * 2 - d;
    a.x -= nx * ov / 2; a.y -= ny * ov / 2; b.x += nx * ov / 2; b.y += ny * ov / 2;
    const rv = (b.vx - a.vx) * nx + (b.vy - a.vy) * ny;
    if (rv < 0) {
      const imp = -(1.9) * rv / 2;
      a.vx -= imp * nx; a.vy -= imp * ny; b.vx += imp * nx; b.vy += imp * ny;
      a.moving = b.moving = true;
    }
  }
  // side walls bounce; back lines exit
  for (const s of C.stones) {
    if (s.y < SHEET.y + R) { s.y = SHEET.y + R; s.vy = Math.abs(s.vy) * 0.72; }
    else if (s.y > SHEET.y + SHEET.h - R) { s.y = SHEET.y + SHEET.h - R; s.vy = -Math.abs(s.vy) * 0.72; }
  }
  C.stones = C.stones.filter((s) => s.x > SHEET.x - R && s.x < SHEET.x + SHEET.w + R);
}

function throwStone(a = angle + fine, p = power, sp = spin, force = false) {
  if (!C || C.winner || C.phase !== 'aim' || replaying) return;
  const can = force || humanTurn() || !!(C.seats && C.seats[C.current] && C.seats[C.current].type !== 'human');
  if (!can) return;
  if (C.mode === 'lan-guest' && !force) {
    if (net.code === 'BT') { btCall({ type: 'throw', angle: a, power: p, spin: sp }, 4000).catch(() => {}); }
    else if (net.code === 'WIFI') { wifiPost({ type: 'throw', angle: a, power: p, spin: sp }, 4000).catch(() => {}); }
    else netSend({ type: 'request', angle: a, power: p, spin: sp });
    C.phase = 'waiting'; updateHud(); return;
  }
  C.phase = 'sliding';
  const before = clone(C.stones);
  angle = a; power = p; spin = sp;
  const s = { x: START.x, y: START.y, vx: Math.cos(a) * (180 + p * 320), vy: Math.sin(a) * (180 + p * 320), team: C.current, moving: true, spin: sp };
  C.stones.push(s);
  const frames = [];
  const stepDt = 1 / 120;
  let t = 0;
  const tick = () => {
    step(stepDt); t += stepDt;
    if (frames.length < 900) frames.push({ t, stones: C.stones.map((x) => [x.x, x.y, x.team, x.moving]) });
    draw(); updateHud();
    if (C.stones.some((x) => x.moving)) { requestAnimationFrame(tick); return; }
    finishThrow(before, frames, s);
  };
  requestAnimationFrame(tick);
}

function finishThrow(before, frames, thrown) {
  // hog line foul: thrown stone must pass hog line
  if (thrown && thrown.x < HOG && C.stones.includes(thrown)) {
    C.stones = C.stones.filter((s) => s !== thrown);
    C.lastResult = '未过前置线，壶移除';
  } else C.lastResult = '';
  C.history.push({ team: C.current, angle, power, spin, before, frames });
  C.throws[C.current]++;
  C.turnShots++;
  if (C.throws[0] >= (C.maxStones || 8) && C.throws[1] >= (C.maxStones || 8)) { scoreEnd(); return; }
  if (C.turnShots >= (C.perTurn || 2)) { C.current = 1 - C.current; C.turnShots = 0; C.sandboxUsed = 0; }
  C.phase = 'aim';
  updateHud();
  if (net.role === 'host') sendNetState();
  if (C.seats && C.seats[C.current] && C.seats[C.current].type !== 'human') aiTurn();
}

function showCurlOver() {
  if (!C || (C.winner !== 0 && C.winner !== 1 && C.winner !== -1)) return;
  const local = C.mode === 'lan-guest' ? 1 : 0;
  const win = C.winner === -1 ? '' : (C.winner === local ? 'VICTORY' : 'LOSE');
  $('#cOverTitle').textContent = C.winner === -1 ? 'DRAW' : win;
  $('#cOverEmblem').textContent = C.winner === -1 ? '🤝' : (C.winner === local ? '🏆' : '🪨');
  $('#cOverSub').textContent = C.winner === -1 ? '平局' : (C.winner === local ? '你赢了' : '你输了');
  $('#cOverScore').textContent = `${C.score[0]} : ${C.score[1]}`;
  $('#cOverModal').classList.add('show');
}

function scoreEnd() {
  const pts = [0, 0];
  for (const s of C.stones) pts[s.team] += housePoints(Math.hypot(s.x - HOUSE.x, s.y - HOUSE.y));
  C.score[0] += pts[0]; C.score[1] += pts[1];
  C.lastResult = `红 +${pts[0]} / 蓝 +${pts[1]}`;
  addCurLog(`本局结算：红 +${pts[0]} / 蓝 +${pts[1]}`);
  C.phase = 'resolving';
  C.live = false;
  updateHud();
  setTimeout(() => {
    if (C.end >= C.maxEnds) {
      C.winner = C.score[0] === C.score[1] ? -1 : (C.score[0] > C.score[1] ? 0 : 1);
      C.phase = 'over'; updateHud(); draw(); if (net.role === 'host') sendNetState(); showCurlOver(); return;
    }
    C.end++;
    C.hammer = 1 - C.hammer;
    startEnd();
    if (net.role === 'host') sendNetState();
    if (C.seats && C.seats[C.current] && C.seats[C.current].type !== 'human') aiTurn();
  }, 1100);
}

function sandboxCurl(a, p, sp) {
  if (!C) return null;
  const saved = clone(C.stones);
  const s = { x: START.x, y: START.y, vx: Math.cos(a) * (180 + p * 320), vy: Math.sin(a) * (180 + p * 320), team: C.current, moving: true, spin: sp };
  C.stones.push(s);
  for (let i = 0; i < 1200 && C.stones.some((x) => x.moving); i++) step(1 / 120);
  const dist = Math.hypot(s.x - HOUSE.x, s.y - HOUSE.y);
  const out = s.x < SHEET.x || s.x > SHEET.x + SHEET.w || s.y < SHEET.y || s.y > SHEET.y + SHEET.h;
  C.stones = saved;
  return { dist: Math.round(dist), points: housePoints(dist), out };
}

function aiTurn() {
  if (!C || C.winner || C.phase !== 'aim' || !C.seats || !C.seats[C.current] || C.seats[C.current].type === 'human') return;
  setTimeout(async () => {
    if (!C || C.winner || C.phase !== 'aim' || !C.seats || !C.seats[C.current] || C.seats[C.current].type === 'human') return;
    let a = 0, p = 0.62, sp = 1;
    const target = C.stones.filter((s) => s.team === 0 && Math.hypot(s.x - HOUSE.x, s.y - HOUSE.y) < RING)[0];
    if (C.mode === 'llm') {
      const r = await askLLM();
      if (r) { a = r.angle; p = r.power; sp = r.spin; }
    } else {
      const tx = target ? target.x : HOUSE.x, ty = target ? target.y : HOUSE.y;
      a = Math.atan2(ty - START.y, tx - START.x);
      const diff = (C.seats && C.seats[C.current] && C.seats[C.current].difficulty) || S.difficulty || 'normal';
      const err = diff === 'easy' ? .055 : diff === 'master' ? .012 : .028;
      a += (Math.random() * 2 - 1) * err;
      const dist = Math.hypot(tx - START.x, ty - START.y);
      p = clamp(((Math.sqrt(2 * ICE_DEC * Math.max(40, dist)) - 180) / 320) + .03, .35, 1);
      sp = Math.random() < .5 ? -1 : 1;
    }
    let sandboxText = '沙箱：未调用';
    if (C.mode !== 'lan-host' && C.mode !== 'lan-guest' && C.seats[C.current].type === 'llm') {
      const lim = (C.seats[C.current].difficulty === 'master' ? 5 : C.seats[C.current].difficulty === 'normal' ? 1 : 0);
      if (a && lim > (C.sandboxUsed || 0)) { C.sandboxUsed = (C.sandboxUsed || 0) + 1; const sim = sandboxCurl(a, p, sp); sandboxText = `沙箱：${sim ? (sim.out ? '出界' : `距圆心 ${sim.dist}`) : '失败'}`; }
    }
    addCurLog(`${teamName(C.current)} AI：角度 ${(a * 180 / Math.PI).toFixed(1)}° · 力度 ${Math.round(p * 100)}% · ${sandboxText}`);
    angle = a; fine = 0; power = p; spin = sp;
    updateHud(); draw();
    setTimeout(() => { if (C && C.phase === 'aim' && C.seats && C.seats[C.current] && C.seats[C.current].type !== 'human') throwStone(); }, 500);
  }, 700);
}

/* 冰壶的内置 AI 走官方托管模型（toy.llmChat），不要求玩家自备 Key。
 *
 * 门槛与计费：
 *   · 需要充电 6 元及以上档位，否则降级到本地算法
 *   · 与桌球共用同一份 AI 次数配额（ToyQuota）
 *   · 每次投壶算 1 次调用
 *
 * 为什么共用配额：对玩家来说「AI 次数」是一个整体预算，
 * 分成桌球一份、冰壶一份反而难理解，也容易被拆分绕过。
 */
/* 冰壶的 AI 有两条路径，按优先级自动选择：
 *
 *   1. 玩家自备 Key（S.aiProfiles 里配了 baseUrl/model/apiKey）
 *      → 直接调厂商接口，不消耗平台额度，也不受充电档位限制
 *   2. 官方托管模型（toy.llmChat）
 *      → 需要充电 6 元及以上，与桌球共用同一份 AI 次数配额
 *   3. 两者都没有 → 返回 null，调用方降级到本地算法
 *
 * 为什么保留玩家自备 Key：这是给「权限到了」之后准备的接口。
 * 现在平台只开放官方模型，但玩家自己带 Key 的路径要一直留着，
 * 否则以后放开时得重写一遍。
 */
async function askLLM() {
  try {
    var seat = C.seats && C.seats[C.current];
    var thinkLevel = (seat && seat.thinkLevel) || 'low';

    /* ---- 路径 1：玩家自备 Key ---- */
    var profiles = Array.isArray(S.aiProfiles) ? S.aiProfiles : [];
    var wanted = seat && seat.type === 'llm' && seat.aiId;
    var profile = profiles.find(function (x) { return x.id === wanted; }) ||
                  profiles.find(function (x) { return x.id === ($('#cProfile') && $('#cProfile').value); }) ||
                  profiles[0];

    if (profile && profile.baseUrl && profile.model && profile.apiKey) {
      try {
        var base = profile.baseUrl.replace(/\/$/, '');
        var body = {
          model: profile.model,
          messages: [
            { role: 'system', content: '你是冰壶算法。思考强度=' + thinkLevel + '。只返回 JSON：{"angle":角度,"power":0到1,"spin":-1或1}。' },
            { role: 'user', content: JSON.stringify({
                house: [HOUSE.x, HOUSE.y], start: [START.x, START.y],
                stones: C.stones.map(function (s) { return [s.team, Math.round(s.x), Math.round(s.y)]; }),
                end: C.end, score: C.score }) }
          ],
          temperature: .3, max_tokens: 120
        };
        var res = await fetch(base + '/chat/completions', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ' + profile.apiKey },
          body: JSON.stringify(body)
        });
        var data = await res.json();
        var t1 = (data.choices && data.choices[0] && data.choices[0].message && data.choices[0].message.content) || '';
        var m1 = t1.match(/\{[\s\S]*\}/);
        if (m1) {
          var o1 = JSON.parse(m1[0]);
          return {
            angle: Number(o1.angle) * Math.PI / 180,
            power: clamp(Number(o1.power), .1, 1),
            spin: o1.spin < 0 ? -1 : 1
          };
        }
      } catch (e1) { /* 自备 Key 失败 → 继续尝试官方模型 */ }
    }

    /* ---- 路径 2：官方托管模型 ---- */
    var Q = window.ToyQuota;
    if (Q) {
      var st = Q.status();
      var paid = st.tier === 'charge6' || st.tier === 'charge30' ||
                 st.tier === 'charge88' || st.tier === 'charge998';
      if (!paid) return null;               // 未充电 → 降级本地算法
      if (!Q.allowed()) return null;        // 配额用完 → 降级
      Q.countCall();
    }

    if (!window.ToyLlm || !window.ToyLlm.isSupported()) return null;

    var mine = C.stones.filter(function (s) { return s.team === C.current; });
    var theirs = C.stones.filter(function (s) { return s.team !== C.current; });
    var inHouse = function (arr) {
      return arr.filter(function (s) { return Math.hypot(s.x - HOUSE.x, s.y - HOUSE.y) < RING; }).length;
    };

    var desc = [
      '你是冰壶选手，正在手机冰壶游戏中投壶。',
      '起点 (' + Math.round(START.x) + ',' + Math.round(START.y) + ')，大本营圆心 (' +
        Math.round(HOUSE.x) + ',' + Math.round(HOUSE.y) + ')，半径 ' + Math.round(RING) + '。',
      '当前第 ' + (C.end || 1) + ' 局，你的队是 ' + (C.current === 0 ? '红' : '蓝') + '。',
      '你方在营内 ' + inHouse(mine) + ' 个，对方 ' + inHouse(theirs) + ' 个。',
      '你方壶位：' + (mine.map(function (s) { return '(' + Math.round(s.x) + ',' + Math.round(s.y) + ')'; }).join(' ') || '无'),
      '对方壶位：' + (theirs.map(function (s) { return '(' + Math.round(s.x) + ',' + Math.round(s.y) + ')'; }).join(' ') || '无'),
      '',
      '只输出一个 JSON 对象，不要 Markdown，不要解释。格式：',
      '{"angle":数字,"power":数字,"spin":1或-1}',
      'angle 是投掷角度（度），0=向右，90=向下，-90=向上。power 是力度 0.1~1。spin 是旋转方向 1 或 -1。'
    ].join('\n');

    var r = await window.ToyLlm.chatRetry({
      messages: [
        { role: 'system', content: '你是冰壶算法，只输出 JSON。思考强度=' + thinkLevel },
        { role: 'user', content: desc }
      ],
      maxTokens: 200,
      temperature: 0.3
    }, 2);

    var text = (r && r.content) || '';
    var m = text.match(/\{[\s\S]*\}/);
    if (!m) return null;
    var o = JSON.parse(m[0]);
    return {
      angle: Number(o.angle) * Math.PI / 180,
      power: clamp(Number(o.power), .1, 1),
      spin: o.spin < 0 ? -1 : 1
    };
  } catch (e) {
    if (e && e.llmCode === 'up_quota_exceeded' && window.ToyQuota) {
      try { window.ToyQuota.markPlatformLimit(); } catch (e2) {}
    }
    return null;
  }
}
function sandbox() {
  if (!C || C.winner || C.phase !== 'aim' || !humanTurn()) return;
  const save = clone(C.stones);
  const s = { x: START.x, y: START.y, vx: Math.cos(angle + fine) * (180 + power * 320), vy: Math.sin(angle + fine) * (180 + power * 320), team: C.current, moving: true, spin };
  C.stones.push(s);
  for (let i = 0; i < 900 && C.stones.some((x) => x.moving); i++) step(1 / 120);
  const best = C.stones.filter((x) => Math.hypot(x.x - HOUSE.x, x.y - HOUSE.y) < RING).length;
  C.stones = save;
  draw();
  $('#cStatus').textContent = `沙箱结果：预计 ${best} 壶在大本营`;
  setTimeout(updateHud, 1300);
}

function openSettings() {
  const profiles = Array.isArray(S.aiProfiles) ? S.aiProfiles : [];
  $('#cProfile').innerHTML = profiles.map((p) => `<option value="${p.id}">${p.name || p.id}</option>`).join('') || '<option value="">无配置</option>';
  if (S.curlingMode) $('#cMode').value = S.curlingMode;
  if (S.curlingSubMode && $('#cSubMode')) $('#cSubMode').value = S.curlingSubMode;
  /* 头像：没有匹配的头像图时不要把 src 设成空字符串 ——
   * 空 src 会让浏览器显示「破图」图标（一个带折角的方块）。
   * 没头像就隐藏，并显示首字母兜底。 */
  const _ps=Array.isArray(S.aiProfiles)?S.aiProfiles:[];
  const _p=_ps[0];
  const _av=$('#cProfileAvatar');
  if(_av){
    const _src=avatarForProfile(_p);
    if(_src){ _av.src=_src; _av.hidden=false; }
    else { _av.removeAttribute('src'); _av.hidden=true; }
  }
  if (S.difficulty) $('#cDifficulty').value = S.difficulty;
  if (window.refreshSelectLabels) window.refreshSelectLabels();
  $('#cSettingsModal').classList.add('show');
}

function applySettings() {
  S.curlingMode = $('#cMode').value; S.difficulty = $('#cDifficulty').value;
  saveSharedSettings();
  newGame($('#cMode').value, readCurlingSeats());
}

function openReplay() {
  if (C.history.length === 0 && net.role === 'guest' && net.connected) {
    if (net.code === 'BT') btCall({ type: 'getReplay' }, 5000).then((r) => { if (r && r.history) { C.history = r.history; openReplay(); } }).catch(() => {});
    else netSend({ type: 'getReplay' });
    $('#cStatus').textContent = '正在向房主请求回放…';
    return;
  }
  const list = $('#cReplayList');
  list.innerHTML = C.history.map((h, i) => `<div class="c-replay-item"><span>#${i + 1} ${teamName(h.team)}</span><b>${(h.angle * 180 / Math.PI).toFixed(1)}° · ${Math.round(h.power * 100)}%</b></div>`).join('') || '<div class="c-replay-item">还没有投壶记录</div>';
  $('#cReplayModal').classList.add('show');
}

async function playReplay() {
  if (!C.history.length) return;
  $('#cReplayModal').classList.remove('show');
  replaying = true;
  const live = { stones: clone(C.stones), phase: C.phase, current: C.current };
  for (const h of C.history) {
    C.stones = clone(h.before);
    for (const f of h.frames) {
      C.stones = f.stones.map((s) => ({ x: s[0], y: s[1], team: s[2], moving: false, vx: 0, vy: 0 }));
      draw(); await sleep(16);
    }
    await sleep(250);
  }
  C.stones = live.stones; C.phase = live.phase; C.current = live.current;
  replaying = false; draw(); updateHud();
}

function snapshotC() {
  const o = {}; for (const k of Object.keys(C)) if (k !== 'net' && k !== 'history') o[k] = C[k]; return clone(o);
}
/* 联机在本版本不可用：P2P 需外部信令、蓝牙/WiFi 需宿主原生桥 */
const NET_UNAVAILABLE = '本版本不支持联机（需要外部网络或原生接口）';
function sendNetState() {}
function applyNetState() {}
function netSend() { netStatus(NET_UNAVAILABLE, true); }
function netStatus(msg, bad) {
  const el = $('#cNetStatus');
  if (el) { el.textContent = msg || NET_UNAVAILABLE; if (bad) el.style.color = '#ffb4ab'; }
}
function hostRoom() { netStatus(NET_UNAVAILABLE, true); }
function joinRoom() { netStatus(NET_UNAVAILABLE, true); }

const btPending = new Map(); let btSeq = 0;
const wifiPending = new Map(); let wifiSeq = 0;
window.__nativeHttpResult = function (id, status, b64) {
  const p = wifiPending.get(id); if (!p) return; wifiPending.delete(id); clearTimeout(p.timer);
  let text = ''; try { const bin = atob(b64 || ''); const bytes = new Uint8Array(bin.length); for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i); text = new TextDecoder().decode(bytes); } catch (e) {}
  p.resolve({ status, text });
};
window.__nativeBtResult = function (id, body) {
  const p = btPending.get(id); if (!p) return; btPending.delete(id); clearTimeout(p.timer);
  try { p.resolve(JSON.parse(body || '{}')); } catch (e) { p.reject(e); }
};
function btCall() { return Promise.reject(new Error(NET_UNAVAILABLE)); }
function btPollNative() { netStatus(NET_UNAVAILABLE, true); }
function btReplyNative() { netStatus(NET_UNAVAILABLE, true); }
function loadBtDevices() {}
function btHostCurl() { netStatus(NET_UNAVAILABLE, true); }
function btHostLoop() { netStatus(NET_UNAVAILABLE, true); }
function btJoinCurl() { netStatus(NET_UNAVAILABLE, true); }
async function btGuestPoll() {
  if (!net || net.role !== 'guest' || net.code !== 'BT') return;
  try {
    const r = await btCall({ type: 'state' }, 2500);
    if (r && r.state) applyNetState(r.state);
  } catch (e) {}
  if (net && net.role === 'guest' && net.code === 'BT') setTimeout(btGuestPoll, 450);
}
function shellLine(text, bad) {
  const el = $('#cShellLog'); if (!el) return;
  const d = document.createElement('div'); d.textContent = text; if (bad) d.style.color = '#ffb4ab'; el.appendChild(d); el.scrollTop = el.scrollHeight;
}
function openShell() { $('#cShellModal').classList.add('show'); setTimeout(() => $('#cShellCmd').focus(), 50); }
function runShell() {
  const el = $('#cShellCmd'); if (!el) return;
  const raw = el.value.trim(); el.value = ''; if (!raw) return;
  shellLine('> ' + raw);
  const a = raw.replace(/^#root\s+/, '').split(/\s+/), cmd = (a[0] || '').toLowerCase();
  if (cmd === 'help') shellLine('help | state | set ice <10-200> | set curl <0-40> | throw <角度> <力度> | win <0|1> | reset');
  else if (cmd === 'state') shellLine(JSON.stringify({ end: C.end, current: C.current, score: C.score, throws: C.throws, stones: C.stones.length, mode: C.mode }));
  else if (cmd === 'set' && a[1] === 'ice') { ICE_DEC = clamp(Number(a[2]) || 55, 10, 200); shellLine('ice deceleration = ' + ICE_DEC); }
  else if (cmd === 'set' && a[1] === 'curl') { CURL_ACC = clamp(Number(a[2]) || 14, 0, 40); shellLine('curl = ' + CURL_ACC); }
  else if (cmd === 'throw') { angle = clamp((Number(a[1]) || 90) * Math.PI / 180, .35, Math.PI - .35); power = clamp(Number(a[2]) || 55, 1, 100) / 100; throwStone(); shellLine('throw'); }
  else if (cmd === 'win') { const t = Number(a[1]); if (t === 0 || t === 1) { C.winner = t; C.phase = 'over'; updateHud(); draw(); shellLine('winner ' + t); } }
  else if (cmd === 'reset') { newGame(C.mode === 'lan-guest' ? 'ai' : C.mode); shellLine('reset'); }
  else shellLine('未知命令：' + cmd, true);
}

function wifiPost() { return Promise.reject(new Error(NET_UNAVAILABLE)); }
function wifiHost() { netStatus(NET_UNAVAILABLE, true); }
function wifiReply() { netStatus(NET_UNAVAILABLE, true); }
function wifiHostLoop() { netStatus(NET_UNAVAILABLE, true); }
function wifiJoin() { netStatus(NET_UNAVAILABLE, true); }
async function wifiGuestPoll() {
  if (!net || net.role !== 'guest' || net.code !== 'WIFI') return;
  try { const r = await wifiPost({ type: 'state' }, 2500); if (r.text) { const d = JSON.parse(r.text); if (d.state) applyNetState(d.state); } } catch (e) {}
  if (net && net.role === 'guest' && net.code === 'WIFI') setTimeout(wifiGuestPoll, 450);
}
function startHotspot() { netStatus(NET_UNAVAILABLE, true); }

// input
canvas.addEventListener('pointerdown', (e) => {
  if (!humanTurn() || C.phase !== 'aim') return;
  /* 用 screenToWorld 而不是直接算 —— 竖屏下画布旋转了 90°，
   * 直接算会把触摸点映射到错误的世界坐标。 */
  const w = screenToWorld(e.clientX, e.clientY);
  const x = w.x, y = w.y;
  angle = Math.atan2(y - START.y, x - START.x);
  angle = clamp(angle, -1.05, 1.05);
  fine = 0;
  C.angle = angle; draw();
});
const cueTrack = $('#cCueTrack');
function setPowerFromEvent(e) {
  const track = cueTrack.getBoundingClientRect();
  power = clamp((e.clientY - track.top) / track.height, .08, 1);
  if (C) C.power = power;
  updateHud(); draw();
}
let cueDrag = false;
if (cueTrack) {
  cueTrack.addEventListener('pointerdown', (e) => { if (!humanTurn() || C.phase !== 'aim') return; cueDrag = true; cueTrack.setPointerCapture(e.pointerId); setPowerFromEvent(e); });
  cueTrack.addEventListener('pointermove', (e) => { if (cueDrag) setPowerFromEvent(e); });
  cueTrack.addEventListener('pointerup', (e) => { if (!cueDrag) return; cueDrag = false; setPowerFromEvent(e); if (C && C.phase === 'aim' && humanTurn()) throwStone(); });
  cueTrack.addEventListener('pointercancel', () => { cueDrag = false; });
}
$('#cSpinL').addEventListener('click', () => { spin = -1; C.spin = spin; updateHud(); });
$('#cSpinR').addEventListener('click', () => { spin = 1; C.spin = spin; updateHud(); });
$('#cSandbox').addEventListener('click', sandbox);
$('#cProfile').addEventListener('change', () => { const ps=Array.isArray(S.aiProfiles)?S.aiProfiles:[]; const p=ps.find(x=>x.id===$('#cProfile').value); const im=$('#cProfileAvatar'); if(im){ const s=avatarForProfile(p); if(s){ im.src=s; im.hidden=false; } else { im.removeAttribute('src'); im.hidden=true; } } });
$('#cFineReset').addEventListener('click', () => { fine = 0; $('#cFineVal').textContent = '0.0°'; draw(); });
$('#cNet').addEventListener('click', () => { loadBtDevices(); $('#cNetModal').classList.add('show'); });
$('#cShellBtn').addEventListener('click', openShell);
$('#cShellRun').addEventListener('click', runShell);
$('#cShellCmd').addEventListener('keydown', (e) => { if (e.key === 'Enter') runShell(); });
$('#cHost').addEventListener('click', hostRoom);
$('#cHotspot').addEventListener('click', startHotspot);
$('#cJoin').addEventListener('click', joinRoom);
$('#cSettings').addEventListener('click', openSettings);
$('#cApply').addEventListener('click', applySettings);
$('#cSettingsHome').addEventListener('click', () => { location.href = 'index.html'; });
$('#cReplay').addEventListener('click', openReplay);
$('#cPlayReplay').addEventListener('click', playReplay);
$('#cBack').addEventListener('click', () => { $('#cLobby').classList.add('show'); updateHud(); });
$('#cLobbyBack').addEventListener('click', () => { location.href = 'index.html'; });
$('#cStart').addEventListener('click', () => { const sm=$('#cSubMode').value; S.curlingSubMode=sm; saveSharedSettings(); $('#cLobby').classList.remove('show'); newGame($('#cMode').value || 'ai', readCurlingSeats()); });
let cFineDrag=null;
const cKnob=$('#cFineKnob');
if(cKnob){cKnob.addEventListener('pointerdown',(e)=>{cFineDrag={id:e.pointerId,y:e.clientY,f:fine};try{cKnob.setPointerCapture(e.pointerId)}catch(err){};e.preventDefault();});cKnob.addEventListener('pointermove',(e)=>{if(!cFineDrag||e.pointerId!==cFineDrag.id)return;fine=clamp(cFineDrag.f+(e.clientY-cFineDrag.y)*0.0008,-.08,.08);$('#cFineVal').textContent=(fine*180/Math.PI).toFixed(1)+'°';cKnob.style.transform='rotate('+(fine*180/Math.PI*1.5)+'deg)';draw();});cKnob.addEventListener('pointerup',()=>{cFineDrag=null});}
$('#cLobbySettings').addEventListener('click', openSettings);
$('#cLobbyNet').addEventListener('click', () => { loadBtDevices(); $('#cNetModal').classList.add('show'); });
$('#cLobbyReplay').addEventListener('click', openReplay);
$('#cOverAgain').addEventListener('click', () => { $('#cOverModal').classList.remove('show'); newGame($('#cMode').value || 'ai', readCurlingSeats()); });
$('#cOverMenu').addEventListener('click', () => { location.href = 'index.html'; });
$('#cOverReplay').addEventListener('click', () => { $('#cOverModal').classList.remove('show'); openReplay(); });
document.querySelectorAll('[data-cclose]').forEach((b) => b.addEventListener('click', () => $('#' + b.dataset.cclose).classList.remove('show')));

/* 竖屏下把场地旋转 90°。
 *
 * 冰壶场地是 1000x550 的横向比例，竖屏下等比缩放只能占一半高度，
 * 上下全是黑边。转 90° 后长边贴着屏幕长边，场地能大近一倍。
 */
function isPortrait() {
  return window.matchMedia && window.matchMedia('(orientation: portrait)').matches;
}

function resize() {
  const dpr = Math.min(2, window.devicePixelRatio || 1);
  const r = canvas.getBoundingClientRect();
  canvas.width = Math.max(1, Math.round(r.width * dpr));
  canvas.height = Math.max(1, Math.round(r.height * dpr));

  if (isPortrait()) {
    /* 旋转后：世界宽 W 对应屏幕高，世界高 H 对应屏幕宽 */
    const scale = Math.min(canvas.height / W, canvas.width / H);
    const offsetX = (canvas.width - H * scale) / 2;
    const offsetY = (canvas.height - W * scale) / 2;

    /* 90° 旋转矩阵：屏幕 x 轴对应世界 -y，屏幕 y 轴对应世界 x。
     * 平移量保证旋转后的内容在画布内居中。 */
    ctx.setTransform(0, scale, -scale, 0, offsetX + H * scale, offsetY);

    /* tx/ty 是 setTransform 里的真实平移量（换算成 CSS 像素）。
     * 逆变换必须用它，不能用 H*scale —— 两者差一个 offsetX，
     * 竖屏下约 130px，会让触摸点整体偏掉三分之一张球台。 */
    view = {
      scale: scale / dpr,
      ox: offsetX / dpr,
      oy: offsetY / dpr,
      tx: (offsetX + H * scale) / dpr,
      ty: offsetY / dpr,
      dpr,
      rotated: true,
      sw: (H * scale) / dpr,
      sh: (W * scale) / dpr
    };
  } else {
    const scale = Math.min(canvas.width / W, canvas.height / H);
    const ox = (canvas.width - W * scale) / 2;
    const oy = (canvas.height - H * scale) / 2;
    ctx.setTransform(scale, 0, 0, scale, ox, oy);
    view = { scale: scale / dpr, ox: ox / dpr, oy: oy / dpr, dpr, rotated: false };
  }

  draw();
}

/* 屏幕坐标 → 世界坐标。竖屏旋转后要做逆变换。 */
function screenToWorld(clientX, clientY) {
  const r = canvas.getBoundingClientRect();
  const px = clientX - r.left;
  const py = clientY - r.top;

  if (view.rotated) {
    /* 正变换：screenX = tx - s*wy, screenY = ty + s*wx
     * 逆变换：wx = (screenY - ty) / s, wy = (tx - screenX) / s */
    const s = view.scale;
    return {
      x: (py - view.ty) / s,
      y: (view.tx - px) / s
    };
  }

  return {
    x: (px - view.ox) / view.scale,
    y: (py - view.oy) / view.scale
  };
}
window.addEventListener('resize', resize);
renderCurlingSeats();
['cSeat0','cSeat1'].forEach((id) => { const el=$('#'+id); if(el) el.addEventListener('change',syncCurlingSeatControls); });
newGame('ai');
resize();
})();
