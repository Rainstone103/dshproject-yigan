(() => {
'use strict';
const $ = (s) => document.querySelector(s);
const W = 1000, H = 550;
const FIELD = { x: 250, y: 25, w: 500, h: 500 };
const CIRCLE = { x: 500, y: 275, r: 97.75 };
const START = { x: 500, y: 505 };
const R = 9;
/* 五洞玩法：四个角洞 + 中间一个死洞。
 * 进 1~4 号洞各 +1 分，先到 5 分获胜；
 * 掉进中间死洞扣 1 分并换人。 */
const HOLES = [
  { x: 385, y: 150, r: 14, death: false, label: '1' },
  { x: 615, y: 150, r: 14, death: false, label: '2' },
  { x: 385, y: 400, r: 14, death: false, label: '3' },
  { x: 615, y: 400, r: 14, death: false, label: '4' },
  { x: 500, y: 275, r: 27, death: true, label: '死' },
];
const canvas = $('#mField'), ctx = canvas.getContext('2d');
let view = { scale: 1, ox: 0, oy: 0, dpr: 1 };
let M = null, power = .55, angle = -Math.PI / 2, fine = 0, replaying = false, last = 0;
let net = { role: '', peer: null, conn: null, code: '', connected: false };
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
const TEAM = ['#e05a5a', '#5a9ae0', '#e0b45a', '#8fd08f'];
const MARBLE_NAMES = ['P1', 'P2', 'P3', 'P4'];
const clamp = (v, a, b) => Math.max(a, Math.min(b, v));
const clone = (v) => JSON.parse(JSON.stringify(v));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const MODEL_AVATARS = {deepseek:'avatars/deepseek.png',openai:'avatars/gpt.png',claude:'avatars/claude.png',gemini:'avatars/gemini.png',zhipu:'avatars/glm.png',qwen:'avatars/qwen.png',moonshot:'avatars/kimi.png'};
function avatarForProfile(p){ if(!p) return ''; const k=String(p.provider||'').toLowerCase(); if(MODEL_AVATARS[k]) return MODEL_AVATARS[k]; const t=(String(p.model||'')+' '+String(p.name||'')).toLowerCase(); for(const [x,v] of Object.entries(MODEL_AVATARS)){ if(t.includes(x)||(x==='openai'&&t.includes('gpt'))||(x==='zhipu'&&t.includes('glm'))||(x==='moonshot'&&t.includes('kimi'))) return v; } if(t.includes('grok')) return 'avatars/grok.png'; return ''; }
function newGame(mode) {
  const m = mode || ($('#mMode') ? $('#mMode').value : 'ai');
  const n = clamp(parseInt(($('#mPlayers') && $('#mPlayers').value) || S.marblePlayers || '2', 10) || 2, 2, 4);
  S.marblePlayers = n;
  /* 玩法：ring（出圈，原玩法）/ hole（五洞进洞） */
  const rule = ($('#mRule') && $('#mRule').value) || S.marbleRule || 'ring';
  S.marbleRule = rule;
  M = { mode: m, rule, players: n, scores: Array(n).fill(0), current: 0, targets: [], shooter: null, phase: 'aim', history: [], winner: null, end: 0, log: [] };
  /* 五洞玩法铺 5 个洞，出圈玩法铺 9 颗彩头 */
  M.holes = rule === 'hole' ? HOLES.map((h) => ({ ...h })) : [];
  M.holeKeep = false;
  if (rule === 'ring') {
    for (let t = 0; t < 9; t++) {
      const a = Math.random() * Math.PI * 2, rr = Math.random() * (CIRCLE.r - 22);
      M.targets.push({ x: CIRCLE.x + Math.cos(a) * rr, y: CIRCLE.y + Math.sin(a) * rr, vx: 0, vy: 0, team: t % n, moving: false });
    }
  }
  resetShooter();
  $('#mSettingsModal').classList.remove('show'); $('#mReplayModal').classList.remove('show');
  updateHud(); draw();

  /* 打弹子与桌球、冰壶共用同一份 AI 局数配额。 */
  try {
    if (window.ToyQuota && M.mode !== 'pvp') {
      const think = ($('#mThink') && $('#mThink').value) || 'low';
      window.ToyQuota.beginGame('marbles', think, 1);
      window.ToyQuota.render();
    } else if (window.ToyQuota) {
      window.ToyQuota.endGame();
    }
  } catch (e) {}

  if (M.mode === 'ai' || M.mode === 'llm') aiTurn();
}
function resetShooter() {
  const off = (M.current - (M.players - 1) / 2) * 48;
  M.shooter = { x: START.x + off, y: START.y, vx: 0, vy: 0, team: M.current, moving: false };
}
function humanTurn() {
  if (!M || M.winner || replaying) return false;
  if (M.mode === 'lan-host') return M.current === 0 && net.connected;
  if (M.mode === 'lan-guest') return M.current === 1 && net.connected;
  return M.mode === 'pvp' || M.current === 0;
}
function updateHud() {
  $('#mScore').innerHTML = M.scores.map((s, i) => `<div class="pcard ${M.current === i ? 'active' : ''}"><div class="pava" style="color:${TEAM[i]}">${i === 0 ? '你' : 'AI'}</div><div class="pmain"><div class="ptop"><b>${MARBLE_NAMES[i]}</b><span class="ptag">${i === 0 ? 'YOU' : 'AI'}</span></div><div class="pballs"><span class="log-line">弹珠</span></div></div><div class="pnum"><b>${s}</b><small>分</small></div></div>`).join('');
  let who = M.mode === 'pvp' ? `P${M.current + 1}` : (M.current === 0 ? '你' : `AI ${M.current}`);
  const mt = $('#mMatchLine'); if (mt) mt.textContent = `${who} 回合`;
  $('#mModeTag2').textContent = `${M.players}P` + (M.rule === 'hole' ? '·洞' : '');
  /* 底部提示按玩法切换 */
  const _hint = M.rule === 'hole' ? '打进 1~4 号洞 · 避开中间死洞' : '把圈内弹珠打出圈';
  $('#mStatus').textContent = (M.winner !== null && M.winner !== undefined)
    ? (M.winner === -1 ? '平局' : `${M.winner === 0 ? '你' : MARBLE_NAMES[M.winner]}获胜`)
    : `${who}：拖拽瞄准 · ${_hint}`;
  const fill = $('#mCueFill'); if (fill) fill.style.height = (power * 100) + '%';
  const stick = $('#mCueStick'); if (stick) stick.style.transform = `translateY(${power * 46}px)`;
  const lg = $('#mLog'); if (lg) lg.innerHTML = (M.log || []).slice(-4).map((t) => `<div class="log-line">${t}</div>`).join('');
}
function drawRod() {
  const a = angle + fine, cx = M.shooter.x, cy = M.shooter.y;
  const len = 40 + power * 90;
  const x1 = cx - Math.cos(a) * (R + 9), y1 = cy - Math.sin(a) * (R + 9);
  const x2 = cx - Math.cos(a) * (R + 9 + len), y2 = cy - Math.sin(a) * (R + 9 + len);
  ctx.save(); ctx.lineCap = 'round'; ctx.strokeStyle = '#3a2417'; ctx.lineWidth = 8; ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x2, y2); ctx.stroke();
  ctx.strokeStyle = '#c8a05c'; ctx.lineWidth = 2.5; ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x2, y2); ctx.stroke(); ctx.fillStyle = '#e3c173'; ctx.beginPath(); ctx.arc(x2, y2, 4, 0, Math.PI * 2); ctx.fill(); ctx.restore();
}

function addLog(t) {
  if (!M) return;
  M.log = M.log || [];
  M.log.push(String(t));
  if (M.log.length > 20) M.log.shift();
  updateHud();
}
function draw() {
  ctx.clearRect(0, 0, W, H); ctx.fillStyle = '#0b0e0b'; ctx.fillRect(0, 0, W, H);
  // ground
  const g = ctx.createLinearGradient(0, FIELD.y, 0, FIELD.y + FIELD.h);
  g.addColorStop(0, '#b8a98c'); g.addColorStop(1, '#8f8168');
  ctx.fillStyle = g; ctx.fillRect(FIELD.x, FIELD.y, FIELD.w, FIELD.h);
  ctx.strokeStyle = 'rgba(40,35,25,.65)'; ctx.lineWidth = 4; ctx.strokeRect(FIELD.x, FIELD.y, FIELD.w, FIELD.h);
  /* 五洞玩法：画五个洞；出圈玩法：画粉笔圈 */
  if (M.rule === 'hole') {
    for (const h of M.holes) {
      const gg = ctx.createRadialGradient(h.x, h.y, 1, h.x, h.y, h.r);
      gg.addColorStop(0, '#000'); gg.addColorStop(.72, '#141410'); gg.addColorStop(1, 'rgba(60,52,38,.9)');
      ctx.beginPath(); ctx.arc(h.x, h.y, h.r, 0, Math.PI * 2); ctx.fillStyle = gg; ctx.fill();
      ctx.strokeStyle = h.death ? 'rgba(220,90,90,.85)' : 'rgba(250,250,235,.5)';
      ctx.lineWidth = h.death ? 2.5 : 1.8; ctx.stroke();
      ctx.fillStyle = h.death ? 'rgba(230,110,110,.95)' : 'rgba(250,250,235,.8)';
      ctx.font = `bold ${h.death ? 11 : 10}px sans-serif`;
      ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
      ctx.fillText(h.label, h.x, h.y - h.r - 8);
    }
  } else {
    // chalk circle
    ctx.beginPath(); ctx.arc(CIRCLE.x, CIRCLE.y, CIRCLE.r, 0, Math.PI * 2);
    ctx.strokeStyle = 'rgba(250,250,235,.82)'; ctx.lineWidth = 3; ctx.setLineDash([10, 8]); ctx.stroke(); ctx.setLineDash([]);
  }
  // start line
  ctx.strokeStyle = 'rgba(250,250,235,.55)'; ctx.lineWidth = 2;
  ctx.beginPath(); ctx.moveTo(FIELD.x + 30, START.y); ctx.lineTo(FIELD.x + FIELD.w - 30, START.y); ctx.stroke();
  for (const t of M.targets) drawMarble(t, false);
  if (M.shooter) drawMarble(M.shooter, true);
  if (M.phase === 'aim' && M.shooter) drawRod();
  if (M.phase === 'aim' && humanTurn()) {
    ctx.save(); ctx.setLineDash([8, 8]); ctx.strokeStyle = 'rgba(227,193,115,.9)'; ctx.lineWidth = 2;
    ctx.beginPath(); ctx.moveTo(M.shooter.x, M.shooter.y); ctx.lineTo(M.shooter.x + Math.cos(angle + fine) * 180, M.shooter.y + Math.sin(angle + fine) * 180); ctx.stroke(); ctx.restore();
  }
}
function drawMarble(b, shooter) {
  ctx.save();
  ctx.beginPath(); ctx.arc(b.x + 2, b.y + 3, R + 1, 0, Math.PI * 2); ctx.fillStyle = 'rgba(0,0,0,.25)'; ctx.fill();
  const c = TEAM[b.team] || '#ddd';
  const g = ctx.createRadialGradient(b.x - 3, b.y - 4, 1, b.x, b.y, R);
  g.addColorStop(0, '#fff'); g.addColorStop(.35, c); g.addColorStop(1, '#1a1a1a');
  ctx.beginPath(); ctx.arc(b.x, b.y, R, 0, Math.PI * 2); ctx.fillStyle = g; ctx.fill();
  ctx.strokeStyle = shooter ? '#f5e7b0' : 'rgba(255,255,255,.35)'; ctx.lineWidth = shooter ? 2 : 1; ctx.stroke();
  ctx.restore();
}
function step(dt) {
  const all = [...M.targets, M.shooter].filter(Boolean);
  const dec = 140 * dt;
  for (const b of all) {
    if (!b.moving) continue;
    const sp = Math.hypot(b.vx, b.vy);
    if (sp <= dec) { b.vx = 0; b.vy = 0; b.moving = false; }
    else { const k = (sp - dec) / sp; b.vx *= k; b.vy *= k; }
    b.x += b.vx * dt; b.y += b.vy * dt;
  }
  // wall bounce
  for (const b of all) {
    if (b.x < FIELD.x + R) { b.x = FIELD.x + R; b.vx = Math.abs(b.vx) * .72; }
    else if (b.x > FIELD.x + FIELD.w - R) { b.x = FIELD.x + FIELD.w - R; b.vx = -Math.abs(b.vx) * .72; }
    if (b.y < FIELD.y + R) { b.y = FIELD.y + R; b.vy = Math.abs(b.vy) * .72; }
    else if (b.y > FIELD.y + FIELD.h - R) { b.y = FIELD.y + FIELD.h - R; b.vy = -Math.abs(b.vy) * .72; }
  }
  for (let i = 0; i < M.targets.length; i++) {
    const a = M.targets[i];
    for (const b of [M.shooter, ...M.targets.slice(i + 1)]) {
      if (!b || a === b) continue;
      if (Math.hypot(b.x - a.x, b.y - a.y) < 2 * R) collide(a, b);
    }
  }
  /* 五洞玩法：白球和目标弹珠都可能在洞边减速后落入。
   * 洞边有摩擦：普通洞 144/s、死洞 288/s；
   * 只有在洞里停下才算进洞，高速路过不会被吸进去。 */
  if (M.rule === 'hole' && (M.phase === 'play' || M.phase === 'sliding')) {
    const list = [M.shooter, ...M.targets].filter(Boolean);
    for (const b of list) {
      let sink = -1;
      for (let i = 0; i < M.holes.length; i++) {
        const h = M.holes[i];
        const d = Math.hypot(b.x - h.x, b.y - h.y);
        if (d < h.r + R) {
          const sp = Math.hypot(b.vx, b.vy);
          if (sp > 0) {
            const ns = Math.max(0, sp - (h.death ? 288 : 144) * dt);
            if (ns <= 0) { b.vx = 0; b.vy = 0; b.moving = false; }
            else { const k = ns / sp; b.vx *= k; b.vy *= k; }
          }
        }
        if (!b.moving && d < h.r + R * .5) { sink = i; break; }
      }
      if (sink >= 0) {
        if (b === M.shooter) { sinkHole(sink); return; }
        /* 目标弹珠进洞：移出场地，按洞的性质加减分 */
        const idx = M.targets.indexOf(b);
        if (idx >= 0) M.targets.splice(idx, 1);
        const h = M.holes[sink];
        M.scores[M.current] = Math.max(0, M.scores[M.current] + (h.death ? -1 : 1));
        addLog(`${h.death ? '目标弹珠掉死洞' : '目标弹珠进 ' + h.label + ' 号洞'} ${h.death ? '-1' : '+1'}`);
        if (M.scores[M.current] >= 5) {
          M.winner = M.current; M.phase = 'over'; updateHud(); draw(); showMarblesOver();
          if (net.role === 'host') sendNetState();
          return;
        }
      }
    }
  }
}
function collide(a, b) {
  let dx = b.x - a.x, dy = b.y - a.y, d = Math.hypot(dx, dy);
  if (d < .001) { dx = .1; dy = 0; d = .1; }
  const nx = dx / d, ny = dy / d, ov = 2 * R - d;
  a.x -= nx * ov / 2; a.y -= ny * ov / 2; b.x += nx * ov / 2; b.y += ny * ov / 2;
  const rv = (b.vx - a.vx) * nx + (b.vy - a.vy) * ny;
  if (rv < 0) {
    const imp = -(1.88) * rv / 2;
    a.vx -= imp * nx; a.vy -= imp * ny; b.vx += imp * nx; b.vy += imp * ny;
    a.moving = b.moving = true;
  }
}
function fire(a = angle + fine, p = power, force = false) {
  if (!M || M.winner || M.phase !== 'aim' || (!force && !humanTurn())) return;
  if (M.mode === 'lan-guest' && !force) { netSend({ type: 'request', angle: a, power: p }); M.phase = 'waiting'; updateHud(); return; }
  angle = a; power = p; M.phase = 'sliding';
  const before = clone({ targets: M.targets, shooter: M.shooter });
  const sh = M.shooter;
  sh.vx = Math.cos(a) * (260 + p * 720); sh.vy = Math.sin(a) * (260 + p * 720); sh.moving = true;
  const frames = [];
  const tick = () => {
    step(1 / 120);
    if (frames.length < 700) frames.push({ targets: M.targets.map((b) => [b.x, b.y, b.moving]), shooter: [sh.x, sh.y, sh.moving] });
    draw();
    if (M.targets.some((b) => b.moving) || sh.moving) { requestAnimationFrame(tick); return; }
    finishShot(before, frames);
  };
  requestAnimationFrame(tick);
}
function showMarblesOver() {
  if (!M || (M.winner !== 0 && M.winner !== 1 && M.winner !== 2 && M.winner !== 3 && M.winner !== -1)) return;
  const local = M.mode === 'lan-guest' ? 1 : 0;
  /* 对局结束：结算配额，平台上限打断会走补偿。 */
  try {
    if (window.ToyQuota) {
      const comp = window.ToyQuota.endGame();
      if (comp && comp.points) {
        showToast('平台次数用完，本局已返还额度并补偿 ' + comp.points + ' 积分', false);
      }
    }
  } catch (e) {}

  const win = M.winner === -1 ? '' : (M.winner === local ? 'VICTORY' : 'LOSE');
  $('#mOverTitle').textContent = M.winner === -1 ? 'DRAW' : win;
  $('#mOverEmblem').textContent = M.winner === -1 ? '🤝' : (M.winner === local ? '🏆' : '●');
  $('#mOverSub').textContent = M.winner === -1 ? '平局' : (M.winner === local ? '你赢了' : `${MARBLE_NAMES[M.winner]}赢了`);
  $('#mOverScore').textContent = M.scores.join(' : ');
  $('#mOverModal').classList.add('show');
}

function sinkHole(i) {
  if (!M || M.phase !== 'play' && M.phase !== 'sliding' || M.rule !== 'hole') return;
  const h = M.holes[i], sh = M.shooter;
  sh.vx = 0; sh.vy = 0; sh.moving = false;
  if (h.death) {
    M.scores[M.current] = Math.max(0, M.scores[M.current] - 1);
    M.holeKeep = false;
    addLog(`P${M.current + 1} 掉进死洞，扣 1 分`);
  } else {
    M.scores[M.current]++;
    M.holeKeep = true;
    addLog(`P${M.current + 1} 进 ${h.label} 号洞 +1`);
  }
  M.phase = 'goal'; updateHud(); draw();
  if (M.scores[M.current] >= 5) {
    M.winner = M.current; M.phase = 'over'; updateHud(); draw(); showMarblesOver(); return;
  }
  setTimeout(() => {
    if (!M || M.phase !== 'goal') return;
    if (!M.holeKeep) M.current = (M.current + 1) % M.players;
    M.phase = 'aim'; resetShooter(); updateHud(); draw();
    if (M.mode === 'ai' || M.mode === 'llm') aiTurn();
  }, 900);
}

function finishShot(before, frames) {
  const sh = M.shooter;
  /* 五洞玩法：没进洞就换人。进洞走 sinkHole，不进这里。 */
  if (M.rule === 'hole') {
    if (M.phase === 'goal' || M.phase === 'over' || M.phase === 'waiting') return;
    M.end++;
    addLog('未进洞，换人');
    M.current = (M.current + 1) % M.players;
    resetShooter(); M.phase = 'aim'; updateHud(); draw();
    if ((M.mode === 'ai' || M.mode === 'llm') && M.current !== 0) aiTurn();
    return;
  }
  const outside = M.targets.filter((b) => Math.hypot(b.x - CIRCLE.x, b.y - CIRCLE.y) > CIRCLE.r);
  M.targets = M.targets.filter((b) => !outside.includes(b));
  M.scores[M.current] += outside.length;
  M.history.push({ team: M.current, angle, power, before, frames, knocked: outside.length });
  const inside = Math.hypot(sh.x - CIRCLE.x, sh.y - CIRCLE.y) <= CIRCLE.r;
  /* 2.1.9：自己的弹珠停在圈内、且确实打出了弹珠，才继续（keepTurn）
   * 2.1.11：3~4 人局只有 P1 能续杆，避免多人局一人连打到底 */
  const keepTurn = inside && outside.length > 0 && (M.players === 2 || M.current === 0);
  M.end++;
  M.log = M.log || [];
  M.log.push(`${M.current === 0 ? '你' : 'AI ' + M.current}：打出 ${outside.length} 颗${keepTurn ? '，继续' : '，换人'}`);
  if (M.log.length > 20) M.log.shift();
  if (M.targets.length === 0) {
    const mx = Math.max(...M.scores);
    const winners = M.scores.map((x, i) => x === mx ? i : -1).filter((i) => i >= 0);
    M.winner = winners.length === 1 ? winners[0] : -1;
    M.phase = 'over'; updateHud(); draw(); showMarblesOver(); if (net.role === 'host') sendNetState(); return;
  }
  /* 2.1.11：自己的弹珠留在圈内就变成场上目标，下杆还能被打 */
  if (inside) {
    M.targets.push({ x: sh.x, y: sh.y, vx: 0, vy: 0, team: M.current, moving: false });
  }
  if (!keepTurn) M.current = (M.current + 1) % M.players;
  resetShooter();
  M.phase = 'aim'; updateHud(); draw();
  if (net.role === 'host') sendNetState();
  if ((M.mode === 'ai' || M.mode === 'llm' || M.mode === 'lan-host') && M.current !== 0) aiTurn();
}
function aiTurn() {
  if (!M || M.winner || M.phase !== 'aim' || M.current === 0 || M.mode === 'lan-guest') return;
  setTimeout(async () => {
    if (!M || M.winner || M.phase !== 'aim' || M.current === 0 || M.mode === 'lan-guest') return;
    /* 五洞玩法瞄准最近的活洞；出圈玩法瞄准圈内彩头 */
    let t;
    if (M.rule === 'hole') {
      const hs = M.holes.filter((h) => !h.death);
      t = hs.sort((a, b) => Math.hypot(a.x - M.shooter.x, a.y - M.shooter.y) - Math.hypot(b.x - M.shooter.x, b.y - M.shooter.y))[0];
    } else {
      t = M.targets.filter((b) => Math.hypot(b.x - CIRCLE.x, b.y - CIRCLE.y) < CIRCLE.r)[0] || M.targets[0];
    }
    let a = t ? Math.atan2(t.y - M.shooter.y, t.x - M.shooter.x) : -Math.PI / 2;
    let p = .55;
    if (M.mode === 'llm' && M.current === 1) { const r = await askLLM(); if (r) { a = r.angle; p = r.power; } }
    else {
      const diff = S.difficulty || 'normal';
      const err = diff === 'easy' ? .08 : diff === 'master' ? .015 : .035;
      a += (Math.random() * 2 - 1) * err;
      p = clamp(.45 + Math.hypot((t ? t.x : CIRCLE.x) - M.shooter.x, (t ? t.y : CIRCLE.y) - M.shooter.y) / 900, .4, .95);
      a = Math.atan2(t.y - M.shooter.y, t.x - M.shooter.x) + (Math.random() * 2 - 1) * err;
    }
    M.log = M.log || []; M.log.push(`${M.current === 0 ? '你' : 'AI ' + M.current}：角度 ${(a * 180 / Math.PI).toFixed(1)}° · 力度 ${Math.round(p * 100)}%`); if (M.log.length > 20) M.log.shift();
    angle = a; fine = 0; power = p; updateHud(); draw();
    setTimeout(() => { if (M && M.phase === 'aim' && M.current !== 0) fire(a, p, true); }, 450);
  }, 600);
}
/* 打弹子的 AI 与冰壶同构，两条路径：
 *
 *   1. 玩家自备 Key → 直接调厂商接口，不消耗平台额度
 *   2. 官方托管模型 → 需充电 6 元及以上，与桌球共用 AI 次数
 *   3. 都没有 → 返回 null，降级本地算法
 *
 * 保留玩家自备 Key 是给「权限到了」之后准备的接口。
 */
async function askLLM() {
  try {
    var thinkLevel = ($('#mThink') && $('#mThink').value) || S.marbleThink || 'low';

    /* ---- 路径 1：玩家自备 Key ---- */
    var profiles = Array.isArray(S.aiProfiles) ? S.aiProfiles : [];
    var profile = profiles.find(function (x) { return x.id === ($('#mProfile') && $('#mProfile').value); }) || profiles[0];

    if (profile && profile.baseUrl && profile.model && profile.apiKey) {
      try {
        var body = {
          model: profile.model,
          messages: [
            { role: 'system', content: '思考强度=' + thinkLevel + '。只返回 JSON: {"angle":角度,"power":0到1}' },
            { role: 'user', content: JSON.stringify({
                circle: [CIRCLE.x, CIRCLE.y, CIRCLE.r],
                shooter: [M.shooter.x, M.shooter.y],
                targets: M.targets.map(function (b) { return [Math.round(b.x), Math.round(b.y)]; }) }) }
          ],
          temperature: .3, max_tokens: 80
        };
        var res = await fetch(profile.baseUrl.replace(/\/$/, '') + '/chat/completions', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ' + profile.apiKey },
          body: JSON.stringify(body)
        });
        var data = await res.json();
        var t1 = (data.choices && data.choices[0] && data.choices[0].message && data.choices[0].message.content) || '';
        var m1 = t1.match(/\{[\s\S]*\}/);
        if (m1) {
          var o1 = JSON.parse(m1[0]);
          return { angle: Number(o1.angle) * Math.PI / 180, power: clamp(Number(o1.power), .1, 1) };
        }
      } catch (e1) { /* 自备 Key 失败 → 尝试官方模型 */ }
    }

        /* 打弹子暂不支持官方托管模型。
     * 保留自备 Key 路径（上面那段），官方模型等平台放开后再接。
     * 返回 null 让调用方降级到本地算法。 */
    return null;  } catch (e) {
    if (e && e.llmCode === 'up_quota_exceeded' && window.ToyQuota) {
      try { window.ToyQuota.markPlatformLimit(); } catch (e2) {}
    }
    return null;
  }
}
function sandbox() {
  if (!M || M.winner || M.phase !== 'aim' || !humanTurn()) return;
  const save = clone({ targets: M.targets, shooter: M.shooter });
  const sh = M.shooter; sh.vx = Math.cos(angle) * (260 + power * 720); sh.vy = Math.sin(angle) * (260 + power * 720); sh.moving = true;
  for (let i = 0; i < 700 && (M.targets.some((b) => b.moving) || sh.moving); i++) step(1 / 120);
  const out = M.targets.filter((b) => Math.hypot(b.x - CIRCLE.x, b.y - CIRCLE.y) > CIRCLE.r).length;
  M.targets = save.targets; M.shooter = save.shooter; draw();
  $('#mStatus').textContent = `沙箱：预计打出 ${out} 颗彩头`;
  setTimeout(updateHud, 1300);
}
function snapshotM() {
  const o = {}; for (const k of Object.keys(M)) if (k !== 'history') o[k] = M[k]; return clone(o);
}
/* ==========================================================================
 * 联机模块 —— 本版本不提供
 * --------------------------------------------------------------------------
 * 上游支持两种联机，在本 Toy 版本里都不可用：
 *   · P2P 配对  需要访问外部信令云服务
 *   · 同 WiFi   需要宿主 App 原生桥 + 本机监听端口
 * 界面上这些入口已用红封条标注「不支持联机」。
 * 这里只保留同名空函数，避免按钮点击报错。
 * ========================================================================== */
function netSend() { return false; }
function sendNetState() {}
function applyNetState() {}
function netStatus(t, bad) {
  const el = $('#mNetStatus');
  if (el) { el.textContent = t || '本版本不支持联机'; if (bad) el.style.color = '#ff8f8f'; }
}
const NET_UNAVAILABLE = '本版本不支持联机（需要外部网络或原生接口）';
function hostMarble() { netStatus(NET_UNAVAILABLE, true); }
function joinMarble() { netStatus(NET_UNAVAILABLE, true); }
function wifiHostMarble() { netStatus(NET_UNAVAILABLE, true); }
function wifiJoinMarble() { netStatus(NET_UNAVAILABLE, true); }
function wifiGuestPollMarble() {}
function startHotspotMarble() { netStatus(NET_UNAVAILABLE, true); }

function openSettings() {
  const ps = Array.isArray(S.aiProfiles) ? S.aiProfiles : [];
  $('#mProfile').innerHTML = ps.map((p) => `<option value="${p.id}">${p.name || p.id}</option>`).join('') || '<option value="">无配置</option>';
  if (S.marbleMode) $('#mMode').value = S.marbleMode;
  const _ps=Array.isArray(S.aiProfiles)?S.aiProfiles:[]; const _p=_ps[0]; const _av=$('#mProfileAvatar'); if(_av) _av.src=avatarForProfile(_p);
  if (S.marblePlayers) $('#mPlayers').value = String(S.marblePlayers);
  if (S.marbleThink) $('#mThink').value = S.marbleThink;
  if (S.difficulty) $('#mDifficulty').value = S.difficulty;
  if (window.refreshSelectLabels) window.refreshSelectLabels();
  $('#mSettingsModal').classList.add('show');
}
function applySettings() { S.marbleMode = $('#mMode').value; S.marblePlayers = parseInt($('#mPlayers').value, 10) || 2; S.difficulty = $('#mDifficulty').value; S.marbleThink = $('#mThink').value; saveSharedSettings(); newGame(S.marbleMode); }
function openReplay() {
  $('#mReplayList').innerHTML = M.history.map((h, i) => `<div class="m-replay-item"><span>#${i + 1} P${h.team + 1}</span><b>${Math.round(h.power * 100)}% · 出圈 ${h.knocked}</b></div>`).join('') || '<div class="m-replay-item">还没有投弹记录</div>';
  $('#mReplayModal').classList.add('show');
}
async function playReplay() {
  if (!M.history.length) return; $('#mReplayModal').classList.remove('show'); replaying = true;
  const live = clone({ targets: M.targets, shooter: M.shooter, phase: M.phase });
  for (const h of M.history) {
    M.targets = clone(h.before.targets); M.shooter = clone(h.before.shooter);
    for (const f of h.frames) {
      M.targets = f.targets.map((x, i) => ({ ...M.targets[i], x: x[0], y: x[1], vx: 0, vy: 0, moving: false }));
      M.shooter = { ...M.shooter, x: f.shooter[0], y: f.shooter[1], vx: 0, vy: 0, moving: false };
      draw(); await sleep(16);
    }
    await sleep(220);
  }
  M.targets = live.targets; M.shooter = live.shooter; M.phase = live.phase; replaying = false; draw(); updateHud();
}
// input
canvas.addEventListener('pointerdown', (e) => {
  if (!humanTurn() || M.phase !== 'aim') return;
  const r = canvas.getBoundingClientRect();
  const x = (e.clientX - r.left - view.ox) / view.scale, y = (e.clientY - r.top - view.oy) / view.scale;
  angle = Math.atan2(y - M.shooter.y, x - M.shooter.x); fine = 0; draw();
});
const mCueTrack = $('#mCueTrack');
function setPower(e) { const t = mCueTrack.getBoundingClientRect(); power = clamp((e.clientY - t.top) / t.height, .08, 1); updateHud(); draw(); }
let mCueDrag = false;
if (mCueTrack) {
  mCueTrack.addEventListener('pointerdown', (e) => { if (!humanTurn() || M.phase !== 'aim') return; mCueDrag = true; mCueTrack.setPointerCapture(e.pointerId); setPower(e); });
  mCueTrack.addEventListener('pointermove', (e) => { if (mCueDrag) setPower(e); });
  mCueTrack.addEventListener('pointerup', (e) => { if (!mCueDrag) return; mCueDrag = false; setPower(e); if (M && M.phase === 'aim' && humanTurn()) fire(); });
  mCueTrack.addEventListener('pointercancel', () => { mCueDrag = false; });
}
$('#mProfile').addEventListener('change', () => { const ps=Array.isArray(S.aiProfiles)?S.aiProfiles:[]; const p=ps.find(x=>x.id===$('#mProfile').value); const im=$('#mProfileAvatar'); if(im) im.src=avatarForProfile(p); });
$('#mFineReset').addEventListener('click', () => { fine = 0; $('#mFineVal').textContent = '0.0°'; draw(); });
$('#mNet').addEventListener('click', () => $('#mNetModal').classList.add('show'));
$('#mLobbyNet').addEventListener('click', () => $('#mNetModal').classList.add('show'));
$('#mHost').addEventListener('click', hostMarble);
$('#mJoin').addEventListener('click', joinMarble);
$('#mSandbox').addEventListener('click', sandbox);
let mFineDrag=null;
const mKnob=$('#mFineKnob');
if(mKnob){mKnob.addEventListener('pointerdown',(e)=>{mFineDrag={id:e.pointerId,y:e.clientY,f:fine};try{mKnob.setPointerCapture(e.pointerId)}catch(err){};e.preventDefault();});mKnob.addEventListener('pointermove',(e)=>{if(!mFineDrag||e.pointerId!==mFineDrag.id)return;fine=clamp(mFineDrag.f+(e.clientY-mFineDrag.y)*0.0008,-.08,.08);$('#mFineVal').textContent=(fine*180/Math.PI).toFixed(1)+'°';mKnob.style.transform='rotate('+(fine*180/Math.PI*1.5)+'deg)';draw();});mKnob.addEventListener('pointerup',()=>{mFineDrag=null});}
$('#mSettings').addEventListener('click', openSettings);
$('#mApply').addEventListener('click', applySettings);
$('#mSettingsHome').addEventListener('click', () => { location.href = 'index.html'; });
$('#mReplay').addEventListener('click', openReplay);
$('#mPlayReplay').addEventListener('click', playReplay);
$('#mBack').addEventListener('click', () => { $('#mLobby').classList.add('show'); });
$('#mLobbyBack').addEventListener('click', () => { location.href = 'index.html'; });
$('#mStart').addEventListener('click', () => { $('#mLobby').classList.remove('show'); newGame($('#mMode').value || 'ai'); });
$('#mLobbySettings').addEventListener('click', openSettings);
$('#mLobbyReplay').addEventListener('click', openReplay);
$('#mOverAgain').addEventListener('click', () => { $('#mOverModal').classList.remove('show'); newGame($('#mMode').value || 'ai'); });
$('#mOverMenu').addEventListener('click', () => { location.href = 'index.html'; });
$('#mOverReplay').addEventListener('click', () => { $('#mOverModal').classList.remove('show'); openReplay(); });
document.querySelectorAll('[data-mclose]').forEach((b) => b.addEventListener('click', () => $('#' + b.dataset.mclose).classList.remove('show')));
function resize() {
  const dpr = Math.min(2, window.devicePixelRatio || 1);
  const r = canvas.getBoundingClientRect();
  canvas.width = Math.max(1, Math.round(r.width * dpr));
  canvas.height = Math.max(1, Math.round(r.height * dpr));
  const scale = Math.min(canvas.width / W, canvas.height / H);
  const ox = (canvas.width - W * scale) / 2;
  const oy = (canvas.height - H * scale) / 2;
  view = { scale: scale / dpr, ox: ox / dpr, oy: oy / dpr, dpr };
  ctx.setTransform(scale, 0, 0, scale, ox, oy);
  draw();
}
window.addEventListener('resize', resize);
newGame('ai');
resize();
})();
