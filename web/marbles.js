(() => {
'use strict';
const $ = (s) => document.querySelector(s);
const W = 1000, H = 550;
const FIELD = { x: 250, y: 25, w: 500, h: 500 };
const CIRCLE = { x: 500, y: 275, r: 97.75 };
const START = { x: 500, y: 505 };
const HOLES = [
  { x: 385, y: 150, r: 14, death: false, label: '1' },
  { x: 615, y: 150, r: 14, death: false, label: '2' },
  { x: 385, y: 400, r: 14, death: false, label: '3' },
  { x: 615, y: 400, r: 14, death: false, label: '4' },
  { x: 500, y: 275, r: 27, death: true, label: '死' },
];
const R = 9;
const canvas = $('#mField'), ctx = canvas.getContext('2d');
let view = { scale: 1, ox: 0, oy: 0, dpr: 1 };
let M = null, power = .55, angle = -Math.PI / 2, fine = 0, replaying = false, last = 0;
let net = { role: '', peer: null, conn: null, code: '', connected: false };
function lsGet(k){ try{ if(window.Android&&typeof window.Android.storeGet==='function'){ const v=window.Android.storeGet(k); if(v){ try{localStorage.removeItem(k);}catch(e){} return String(v); } } }catch(e){} try{return localStorage.getItem(k)||'';}catch(e){return '';} }
function lsSet(k,v){ const s=String(v); try{ if(window.Android&&typeof window.Android.storeSet==='function'){ window.Android.storeSet(k,s); try{localStorage.removeItem(k);}catch(e){} return; } }catch(e){} try{localStorage.setItem(k,s);}catch(e){} }
function loadSharedSettings() {
  let raw = '';
  try { if (window.Android && typeof window.Android.loadPrefs === 'function') raw = window.Android.loadPrefs() || ''; } catch (e) {}
  if (!raw) { try { raw = lsGet('yigan.settings.v1') || ''; } catch (e) {} }
  try { return raw ? JSON.parse(raw) : {}; } catch (e) { return {}; }
}
function saveSharedSettings() {
  const raw = JSON.stringify(S);
  try { lsSet('yigan.settings.v1', raw); } catch (e) {}
  try { if (window.Android && typeof window.Android.savePrefs === 'function') window.Android.savePrefs(raw); } catch (e) {}
}
const S = loadSharedSettings();
const TEAM = ['#e05a5a', '#5a9ae0', '#e0b45a', '#8fd08f'];
const MARBLE_NAMES = ['P1', 'P2', 'P3', 'P4'];
const clamp = (v, a, b) => Math.max(a, Math.min(b, v));
const clone = (v) => JSON.parse(JSON.stringify(v));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const MODEL_AVATARS = {deepseek:'avatars/deepseek.png',openai:'avatars/gpt.png',claude:'avatars/claude.png',gemini:'avatars/gemini.png',zhipu:'avatars/glm.png',qwen:'avatars/qwen.png',moonshot:'avatars/kimi.png'};
function avatarForProfile(p){ if(!p) return ''; const k=String(p.provider||'').toLowerCase(); if(MODEL_AVATARS[k]) return MODEL_AVATARS[k]; const t=(String(p.model||'')+' '+String(p.name||'')).toLowerCase(); for(const [x,v] of Object.entries(MODEL_AVATARS)){ if(t.includes(x)||(x==='openai'&&t.includes('gpt'))||(x==='zhipu'&&t.includes('glm'))||(x==='moonshot'&&t.includes('kimi'))) return v; } if(t.includes('grok')) return 'avatars/grok.png'; return ''; }
const M_SEAT_TYPES = (value) => { const v=String(value||'human'); if(v.startsWith('llm:')) return {type:'llm', aiId:v.slice(4)}; return {type:v}; };
function renderMSeats(){ const profiles=Array.isArray(S.aiProfiles)?S.aiProfiles:[]; for(let i=0;i<4;i++){ const el=$('#mSeat'+i); if(!el) continue; const old=el.value; el.innerHTML='<option value="human">玩家</option><option value="local">本地算法</option>'+profiles.map(p=>`<option value="llm:${p.id}">LLM · ${p.name||p.id}</option>`).join(''); if([...el.options].some(o=>o.value===old)) el.value=old; else el.value=i===0?'human':'local'; } syncMSeats(); if(window.refreshSelectLabels) window.refreshSelectLabels(); }
function syncMSeats(){ const n=clamp(parseInt(($('#mPlayers')&&$('#mPlayers').value)||S.marblePlayers||'2',10)||2,2,4); for(let i=0;i<4;i++){ const card=document.querySelector('.m-seat-card[data-mi="'+i+'"]'); if(card) card.hidden=i>=n; const type=$('#mSeat'+i)&&$('#mSeat'+i).value; const diff=$('#mSeat'+i+'Diff'), think=$('#mSeat'+i+'Think'); const isAi=String(type||'').startsWith('llm:')||type==='local'; if(diff) diff.disabled=!isAi; if(think) think.disabled=!String(type||'').startsWith('llm:'); } }
function readMSeats(n){ const out=[]; for(let i=0;i<n;i++){ const v=($('#mSeat'+i)&&$('#mSeat'+i).value)||(i===0?'human':'local'); const s=M_SEAT_TYPES(v); s.difficulty=($('#mSeat'+i+'Diff')&&$('#mSeat'+i+'Diff').value)||'normal'; s.thinkLevel=($('#mSeat'+i+'Think')&&$('#mSeat'+i+'Think').value)||'low'; out.push(s); } return out; }
function newGame(mode) {
  const m = mode || ($('#mMode') ? $('#mMode').value : 'ai');
  const n = clamp(parseInt(($('#mPlayers') && $('#mPlayers').value) || S.marblePlayers || '2', 10) || 2, 2, 4);
  S.marblePlayers = n;
  const rule = ($('#mRule') && $('#mRule').value) || S.marbleRule || 'ring';
  S.marbleRule = rule;
  const seats = readMSeats(n);
  if (m === 'lan-host') seats[1] = { type: 'human', difficulty: 'normal', thinkLevel: 'none' };
  M = { mode: m, rule, players: n, seats, scores: Array(n).fill(0), current: 0, targets: [], holes: rule === 'hole' ? HOLES.map(h => ({...h})) : [], shooter: null, phase: 'aim', history: [], winner: null, end: 0, log: [], holeKeep: false };
  if (rule !== 'hole') for (let t = 0; t < 9; t++) {
    const a = Math.random() * Math.PI * 2, rr = Math.random() * (CIRCLE.r - 22);
    M.targets.push({ x: CIRCLE.x + Math.cos(a) * rr, y: CIRCLE.y + Math.sin(a) * rr, vx: 0, vy: 0, team: t % n, moving: false });
  }
  resetShooter();
  $('#mSettingsModal').classList.remove('show'); $('#mReplayModal').classList.remove('show');
  updateHud(); draw();
  if (M.seats && M.seats[0] && M.seats[0].type !== 'human') aiTurn();
}
function resetShooter() {
  const off = (M.current - (M.players - 1) / 2) * 48;
  M.shooter = { x: START.x + off, y: START.y, vx: 0, vy: 0, team: M.current, moving: false };
}
function humanTurn() {
  if (!M || M.winner || replaying) return false;
  if (M.mode === 'lan-host') return M.current === 0 && net.connected;
  if (M.mode === 'lan-guest') return M.current === 1 && net.connected;
  return !!(M.seats && M.seats[M.current] && M.seats[M.current].type === 'human');
}
function updateHud() {
  $('#mScore').innerHTML = M.scores.map((s, i) => `<div class="pcard ${M.current === i ? 'active' : ''}"><div class="pava" style="color:${TEAM[i]}">${i === 0 ? '你' : 'AI'}</div><div class="pmain"><div class="ptop"><b>${MARBLE_NAMES[i]}</b><span class="ptag">${i === 0 ? 'YOU' : 'AI'}</span></div><div class="pballs"><span class="log-line">弹珠</span></div></div><div class="pnum"><b>${s}</b><small>分</small></div></div>`).join('');
  let who = M.mode === 'pvp' ? `P${M.current + 1}` : (M.current === 0 ? '你' : `AI ${M.current}`);
  const mt = $('#mMatchLine'); if (mt) mt.textContent = `${who} 回合`;
  const tl = $('#mTargetLine'); if (tl) tl.textContent = M.rule === 'hole' ? '打进 1~4 号洞 · 避开中间死洞' : '把圈内弹珠打出圈';
  $('#mModeTag2').textContent = `${M.players}P` + (M.rule === 'hole' ? '·洞' : '');
  $('#mStatus').textContent = (M.winner !== null && M.winner !== undefined) ? (M.winner === -1 ? '平局' : `${M.winner === 0 ? '你' : MARBLE_NAMES[M.winner]}获胜`) : `${who}：拖拽瞄准，拉动弹珠松手`;
  const fill = $('#mCueFill'); if (fill) fill.style.height = (power * 100) + '%';
  const stick = $('#mCueStick'); if (stick) stick.style.transform = `translateY(${power * 46}px)`;
  const lg = $('#mLog'); if (lg) lg.innerHTML = (M.log || []).slice(-4).map((t) => `<div class="log-line">${t}</div>`).join('');
}
function addLog(t) {
  if (!M) return;
  M.log = M.log || []; M.log.push(String(t)); if (M.log.length > 20) M.log.shift();
  updateHud();
}
function drawRod() {
  const a = angle + fine, cx = M.shooter.x, cy = M.shooter.y;
  ctx.save(); ctx.beginPath(); ctx.rect(FIELD.x, FIELD.y, FIELD.w, FIELD.h); ctx.clip();
  const len = 40 + power * 90;
  const x1 = cx - Math.cos(a) * (R + 9), y1 = cy - Math.sin(a) * (R + 9);
  const x2 = cx - Math.cos(a) * (R + 9 + len), y2 = cy - Math.sin(a) * (R + 9 + len);
  ctx.save(); ctx.lineCap = 'round'; ctx.strokeStyle = '#3a2417'; ctx.lineWidth = 8; ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x2, y2); ctx.stroke();
  ctx.strokeStyle = '#c8a05c'; ctx.lineWidth = 2.5; ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x2, y2); ctx.stroke(); ctx.fillStyle = '#e3c173'; ctx.beginPath(); ctx.arc(x2, y2, 4, 0, Math.PI * 2); ctx.fill(); ctx.restore(); ctx.restore();
}

function draw() {
  ctx.save(); ctx.setTransform(1, 0, 0, 1, 0, 0); ctx.clearRect(0, 0, canvas.width, canvas.height); ctx.restore();
  ctx.fillStyle = '#0b0e0b'; ctx.fillRect(0, 0, W, H);
  // ground
  const g = ctx.createLinearGradient(0, FIELD.y, 0, FIELD.y + FIELD.h);
  g.addColorStop(0, '#b8a98c'); g.addColorStop(1, '#8f8168');
  ctx.fillStyle = g; ctx.fillRect(FIELD.x, FIELD.y, FIELD.w, FIELD.h);
  ctx.strokeStyle = 'rgba(40,35,25,.65)'; ctx.lineWidth = 4; ctx.strokeRect(FIELD.x, FIELD.y, FIELD.w, FIELD.h);
  // ring in ring-mode; holes in hole-mode
  if (M.rule === 'hole') {
    for (const h of M.holes) {
      const hg = ctx.createRadialGradient(h.x, h.y, 2, h.x, h.y, h.r);
      hg.addColorStop(0, '#050505'); hg.addColorStop(.72, '#17120b'); hg.addColorStop(1, '#4a3a22');
      ctx.beginPath(); ctx.arc(h.x, h.y, h.r, 0, Math.PI * 2); ctx.fillStyle = hg; ctx.fill();
      ctx.strokeStyle = h.death ? 'rgba(255,120,90,.85)' : 'rgba(250,225,160,.8)'; ctx.lineWidth = h.death ? 3 : 2; ctx.stroke();
      ctx.fillStyle = h.death ? 'rgba(255,160,130,.9)' : 'rgba(250,240,205,.85)'; ctx.font = 'bold 12px system-ui'; ctx.textAlign = 'center'; ctx.textBaseline = 'middle'; ctx.fillText(h.label, h.x, h.y + 1);
    }
    ctx.textAlign = 'start'; ctx.textBaseline = 'alphabetic';
  } else {
    ctx.beginPath(); ctx.arc(CIRCLE.x, CIRCLE.y, CIRCLE.r, 0, Math.PI * 2);
    ctx.strokeStyle = 'rgba(250,250,235,.82)'; ctx.lineWidth = 3; ctx.setLineDash([10, 8]); ctx.stroke(); ctx.setLineDash([]);
  }
  if (M.holeFlash && performance.now() < M.holeFlash.until) {
    const f = M.holeFlash; ctx.beginPath(); ctx.arc(f.x, f.y, 20 + (800 - (f.until - performance.now())) * .04, 0, Math.PI * 2);
    ctx.strokeStyle = `rgba(255,220,130,.9)`; ctx.lineWidth = 4; ctx.stroke();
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
  const dec = 360 * dt;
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
  if (M.rule === 'hole' && (M.phase === 'play' || M.phase === 'sliding')) {
    const list = [M.shooter, ...M.targets].filter(Boolean);
    for (const b of list) {
      let sink = -1;
      for (let i = 0; i < M.holes.length; i++) {
        const h = M.holes[i];
        const d = Math.hypot(b.x - h.x, b.y - h.y);
        // 普通洞总摩擦 1.4 倍；死洞 1.8 倍
        if (d < h.r + R) {
          const sp = Math.hypot(b.vx, b.vy);
          if (sp > 0) {
            const ns = Math.max(0, sp - (h.death ? 288 : 144) * dt);
            if (ns <= 0) { b.vx = 0; b.vy = 0; b.moving = false; }
            else { const k = ns / sp; b.vx *= k; b.vy *= k; }
          }
        }
        // 只有在洞里停下才算进洞；高速路过不吸进去
        if (!b.moving && d < h.r + R * .5) { sink = i; break; }
      }
      if (sink >= 0) {
        if (b === M.shooter) { sinkHole(sink); return; }
        const idx = M.targets.indexOf(b);
        if (idx >= 0) M.targets.splice(idx, 1);
        const h = M.holes[sink];
        M.scores[M.current] = Math.max(0, M.scores[M.current] + (h.death ? -1 : 1));
        addLog(`${h.death ? '目标弹珠掉死洞' : '目标弹珠进 ' + h.label + ' 号洞'} ${h.death ? '-1' : '+1'}`);
        if (M.scores[M.current] >= 5) { M.winner = M.current; M.phase = 'over'; updateHud(); draw(); showMarblesOver(); if (net.role === 'host') sendNetState(); return; }
      }
    }
  }
  for (let i = 0; i < M.targets.length; i++) {
    const a = M.targets[i];
    for (const b of [M.shooter, ...M.targets.slice(i + 1)]) {
      if (!b || a === b) continue;
      if (Math.hypot(b.x - a.x, b.y - a.y) < 2 * R) collide(a, b);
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
  const win = M.winner === -1 ? '' : (M.winner === local ? 'VICTORY' : 'LOSE');
  $('#mOverTitle').textContent = M.winner === -1 ? 'DRAW' : win;
  $('#mOverEmblem').textContent = M.winner === -1 ? '🤝' : (M.winner === local ? '🏆' : '●');
  $('#mOverSub').textContent = M.winner === -1 ? '平局' : (M.winner === local ? '你赢了' : `${MARBLE_NAMES[M.winner]}赢了`);
  $('#mOverScore').textContent = M.scores.join(' : ');
  $('#mOverModal').classList.add('show');
}

function sinkHole(i) {
  if (!M || (M.phase !== 'play' && M.phase !== 'sliding') || M.rule !== 'hole') return;
  const h = M.holes[i], sh = M.shooter;
  sh.vx = 0; sh.vy = 0; sh.moving = false;
  if (h.death) { M.scores[M.current] = Math.max(0, M.scores[M.current] - 1); M.holeKeep = false; addLog(`P${M.current + 1} 掉进死洞，扣 1 分`); }
  else { M.scores[M.current]++; M.holeKeep = true; addLog(`P${M.current + 1} 进 ${h.label} 号洞 +1`); }
  M.holeFlash = { x: h.x, y: h.y, team: M.current, until: performance.now() + 800 };
  M.phase = 'goal'; updateHud(); draw();
  if (M.scores[M.current] >= 5) { M.winner = M.current; M.phase = 'over'; updateHud(); draw(); showMarblesOver(); if (net.role === 'host') sendNetState(); return; }
  setTimeout(() => {
    if (!M || M.phase !== 'goal') return;
    if (!M.holeKeep) M.current = (M.current + 1) % M.players;
    M.phase = 'aim'; resetShooter(); updateHud(); draw();
    if (net.role === 'host') sendNetState();
    if (M.seats && M.seats[M.current] && M.seats[M.current].type !== 'human') aiTurn();
  }, 900);
}

function finishShot(before, frames) {
  const sh = M.shooter;
  if (M.rule === 'hole') {
    if (M.phase === 'goal' || M.phase === 'over' || M.phase === 'waiting') return;
    M.end++; addLog('未进洞，保留弹珠，换人');
    if (sh) M.targets.push({ x: sh.x, y: sh.y, vx: 0, vy: 0, team: M.current, moving: false });
    M.current = (M.current + 1) % M.players;
    resetShooter(); M.phase = 'aim'; updateHud(); draw();
    if (net.role === 'host') sendNetState();
    if (M.seats && M.seats[M.current] && M.seats[M.current].type !== 'human') aiTurn();
    return;
  }
  const outside = M.targets.filter((b) => Math.hypot(b.x - CIRCLE.x, b.y - CIRCLE.y) > CIRCLE.r);
  M.targets = M.targets.filter((b) => !outside.includes(b));
  M.scores[M.current] += outside.length;
  M.history.push({ team: M.current, angle, power, before, frames, knocked: outside.length });
  const inside = Math.hypot(sh.x - CIRCLE.x, sh.y - CIRCLE.y) <= CIRCLE.r;
  const keepTurn = inside && outside.length > 0 && M.players === 2;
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
  if (inside) {
    M.targets.push({ x: sh.x, y: sh.y, vx: 0, vy: 0, team: M.current, moving: false });
  }
  if (!keepTurn) M.current = (M.current + 1) % M.players;
  resetShooter();
  M.phase = 'aim'; updateHud(); draw();
  if (net.role === 'host') sendNetState();
  if (M.seats && M.seats[M.current] && M.seats[M.current].type !== 'human') aiTurn();
}
function aiTurn() {
  if (!M || M.winner || M.phase !== 'aim' || M.mode === 'lan-guest' || humanTurn()) return;
  setTimeout(async () => {
    if (!M || M.winner || M.phase !== 'aim' || M.mode === 'lan-guest' || humanTurn()) return;
    let t;
    if (M.rule === 'hole') {
      const hs = M.holes.filter(h => !h.death);
      t = hs.sort((a,b)=>Math.hypot(a.x-M.shooter.x,a.y-M.shooter.y)-Math.hypot(b.x-M.shooter.x,b.y-M.shooter.y))[0];
    } else t = M.targets.filter((b) => Math.hypot(b.x - CIRCLE.x, b.y - CIRCLE.y) < CIRCLE.r)[0] || M.targets[0];
    let a = t ? Math.atan2(t.y - M.shooter.y, t.x - M.shooter.x) : -Math.PI / 2;
    let p = .55;
    const seat = M.seats && M.seats[M.current];
    if (seat && seat.type === 'llm') { const r = await askLLM(seat); if (r) { a = r.angle; p = r.power; } }
    else {
      const diff = (seat && seat.difficulty) || S.difficulty || 'normal';
      const err = diff === 'easy' ? .08 : diff === 'master' ? .015 : .035;
      a += (Math.random() * 2 - 1) * err;
      if (M.rule === 'hole' && t) {
        const d = Math.hypot(t.x - M.shooter.x, t.y - M.shooter.y);
        const v = Math.sqrt(2 * 360 * Math.max(40, d)) * 1.16;
        p = clamp((v - 260) / 720, .14, .94);
      } else {
        p = clamp(.45 + Math.hypot((t ? t.x : CIRCLE.x) - M.shooter.x, (t ? t.y : CIRCLE.y) - M.shooter.y) / 900, .4, .95);
      }
      a = Math.atan2(t.y - M.shooter.y, t.x - M.shooter.x) + (Math.random() * 2 - 1) * err;
    }
    M.log = M.log || []; M.log.push(`${M.current === 0 ? '你' : 'AI ' + M.current}：角度 ${(a * 180 / Math.PI).toFixed(1)}° · 力度 ${Math.round(p * 100)}%`); if (M.log.length > 20) M.log.shift();
    angle = a; fine = 0; power = p; updateHud(); draw();
    setTimeout(() => { if (M && M.phase === 'aim' && M.current !== 0) fire(a, p, true); }, 450);
  }, 600);
}
async function askLLM(seat=null) {
  try {
    const profiles = Array.isArray(S.aiProfiles) ? S.aiProfiles : [];
    const profile = (seat && seat.aiId && profiles.find((x) => x.id === seat.aiId)) || profiles.find((x) => x.id === ($('#mProfile') && $('#mProfile').value)) || profiles[0];
    if (!profile || !profile.baseUrl || !profile.model || !profile.apiKey) return null;
    const thinkLevel = (seat && seat.thinkLevel) || ($('#mThink') && $('#mThink').value) || S.marbleThink || 'low';
    const body = { model: profile.model, messages: [{ role: 'system', content: '思考强度=' + thinkLevel + '。只返回 JSON: {"angle":角度,"power":0到1}' }, { role: 'user', content: JSON.stringify({ circle: [CIRCLE.x, CIRCLE.y, CIRCLE.r], shooter: [M.shooter.x, M.shooter.y], targets: M.targets.map((b) => [Math.round(b.x), Math.round(b.y)]), holes: (M.holes||[]).map((h) => [Math.round(h.x), Math.round(h.y), h.death?1:0]) }) }], temperature: .3, max_tokens: 80 };
    const res = await fetch(profile.baseUrl.replace(/\/$/, '') + '/chat/completions', { method: 'POST', headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ' + profile.apiKey }, body: JSON.stringify(body) });
    const data = await res.json(); const text = data.choices?.[0]?.message?.content || '';
    const m = text.match(/\{[\s\S]*\}/); if (!m) return null; const o = JSON.parse(m[0]);
    return { angle: Number(o.angle) * Math.PI / 180, power: clamp(Number(o.power), .1, 1) };
  } catch (e) { return null; }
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
function netSend(obj) { if (!net.conn || !net.connected) return false; try { net.conn.send(obj); return true; } catch (e) { return false; } }
function sendNetState() { if (net.conn && net.connected) netSend({ type: 'state', state: snapshotM() }); }
function applyNetState(state) {
  if (!state) return;
  M = clone(state); M.mode = net.role === 'guest' ? 'lan-guest' : 'lan-host';
  M.history = []; net.connected = true;
  draw(); updateHud();
  if (M.winner !== null && M.winner !== undefined) showMarblesOver();
}
function netStatus(t, bad) { const el = $('#mNetStatus'); if (el) { el.textContent = t; if (bad) el.style.color = '#ffb4ab'; } }
function hostMarble() {
  const kind = $('#mNetKind').value;
  if (kind === 'wifi') { wifiHostMarble(); return; }
  const code = ($('#mRoomCode').value || '').trim() || String(1000 + Math.floor(Math.random() * 9000));
  if (net.peer) try { net.peer.destroy(); } catch (e) {}
  net = { role: 'host', peer: new Peer('yigan-marble-' + code, { debug: 0 }), conn: null, code, connected: false };
  netStatus('正在创建房间 ' + code + ' …');
  net.peer.on('open', () => netStatus('房间 ' + code + ' 已创建，等待加入'));
  net.peer.on('error', (e) => netStatus('联机错误：' + (e.type || e.message || '未知'), true));
  net.peer.on('connection', (conn) => {
    net.conn = conn; net.connected = true;
    conn.on('data', (d) => {
      if (d && d.type === 'request' && M && M.phase === 'aim' && M.current === 1) fire(Number(d.angle), Number(d.power), true);
      else if (d && d.type === 'getReplay') try { conn.send({ type: 'replay', history: M.history }); } catch (e) {}
    });
    conn.on('close', () => { net.connected = false; netStatus('加入者已断开', true); });
    newGame('lan-host'); netStatus('已连接加入者，房主执 P1'); sendNetState();
  });
}
function joinMarble() {
  const kind = $('#mNetKind').value;
  if (kind === 'wifi') { wifiJoinMarble(); return; }
  const code = ($('#mRoomCode').value || '').trim();
  if (!code) { netStatus('先输入房间码', true); return; }
  if (net.peer) try { net.peer.destroy(); } catch (e) {}
  net = { role: 'guest', peer: new Peer({ debug: 0 }), conn: null, code, connected: false };
  netStatus('正在连接 ' + code + ' …');
  net.peer.on('error', (e) => netStatus('联机错误：' + (e.type || e.message || '未知'), true));
  net.peer.on('open', () => {
    const conn = net.peer.connect('yigan-marble-' + code, { reliable: true });
    net.conn = conn;
    conn.on('open', () => { net.connected = true; netStatus('已连接，等待房主开局'); });
    conn.on('data', (d) => { if (d && d.type === 'state') applyNetState(d.state); });
    conn.on('close', () => { net.connected = false; netStatus('房主已断开', true); });
  });
}
const wifiPending = new Map(); let wifiSeq = 0;
window.__nativeHttpResult = function (id, status, b64) {
  const p = wifiPending.get(id); if (!p) return; wifiPending.delete(id); clearTimeout(p.timer);
  let text = ''; try { const bin = atob(b64 || ''); const b = new Uint8Array(bin.length); for (let i = 0; i < bin.length; i++) b[i] = bin.charCodeAt(i); text = new TextDecoder().decode(b); } catch (e) {}
  p.resolve({ status, text });
};
function wifiPost(body, timeout = 4000) {
  return new Promise((resolve, reject) => {
    if (!window.Android || typeof window.Android.httpPost !== 'function') { reject(new Error('WiFi 接口不可用')); return; }
    const ip = ($('#mWifiIp').value || '').trim(); if (!ip) { reject(new Error('先填房主 IP')); return; }
    const id = 'mw' + (++wifiSeq) + Date.now().toString(36);
    const timer = setTimeout(() => { wifiPending.delete(id); reject(new Error('WiFi 超时')); }, timeout);
    wifiPending.set(id, { resolve, reject, timer });
    try { window.Android.httpPost(id, 'http://' + ip + ':8767/', 'Content-Type: application/json', JSON.stringify(body)); }
    catch (e) { clearTimeout(timer); wifiPending.delete(id); reject(e); }
  });
}
function wifiHostMarble() {
  if (!window.Android || typeof window.Android.lanStart !== 'function') { netStatus('当前环境不支持 WiFi', true); return; }
  let r = {}; try { r = JSON.parse(window.Android.lanStart(8767)); } catch (e) { r = { ok: false, error: String(e) }; }
  if (!r.ok) { netStatus('WiFi 开服失败：' + (r.error || '未知'), true); return; }
  net = { role: 'host', peer: null, conn: null, code: 'WIFI', connected: true };
  newGame('lan-host'); netStatus('WiFi 房主：' + (r.ip || '本机 IP') + ':8767');
  wifiHostLoopMarble();
}
function wifiHostLoopMarble() {
  if (!net || net.role !== 'host' || net.code !== 'WIFI') return;
  let reqs = []; try { reqs = JSON.parse(window.Android.lanPoll ? window.Android.lanPoll() : '[]'); } catch (e) {}
  for (const req of reqs || []) {
    let body = {}; try { body = JSON.parse(req.body || '{}'); } catch (e) {}
    if (body.type === 'state') window.Android.lanReply(req.id, JSON.stringify({ ok: true, state: snapshotM() }));
    else if (body.type === 'throw' && M && M.phase === 'aim' && M.current === 1) { fire(Number(body.angle), Number(body.power), true); window.Android.lanReply(req.id, JSON.stringify({ ok: true })); }
    else window.Android.lanReply(req.id, JSON.stringify({ ok: false }));
  }
  setTimeout(wifiHostLoopMarble, 120);
}
function wifiJoinMarble() {
  const ip = ($('#mWifiIp').value || '').trim(); if (!ip) { netStatus('先填房主 IP', true); return; }
  net = { role: 'guest', peer: null, conn: null, code: 'WIFI', connected: true };
  netStatus('正在通过 WiFi 接收房主状态…'); wifiGuestPollMarble();
}
async function wifiGuestPollMarble() {
  if (!net || net.role !== 'guest' || net.code !== 'WIFI') return;
  try { const r = await wifiPost({ type: 'state' }, 2500); if (r.text) { const d = JSON.parse(r.text); if (d.state) applyNetState(d.state); } } catch (e) {}
  if (net && net.role === 'guest' && net.code === 'WIFI') setTimeout(wifiGuestPollMarble, 450);
}

function openSettings() {
  const ps = Array.isArray(S.aiProfiles) ? S.aiProfiles : [];
  $('#mProfile').innerHTML = ps.map((p) => `<option value="${p.id}">${p.name || p.id}</option>`).join('') || '<option value="">无配置</option>';
  if (S.marbleMode) $('#mMode').value = S.marbleMode;
  const _ps=Array.isArray(S.aiProfiles)?S.aiProfiles:[]; const _p=_ps[0]; const _av=$('#mProfileAvatar'); if(_av) _av.src=avatarForProfile(_p);
  if (S.marblePlayers) $('#mPlayers').value = String(S.marblePlayers);
  if (S.marbleRule) { $('#mRule2').value = S.marbleRule; $('#mRule').value = S.marbleRule; }
  if (S.marbleThink) $('#mThink').value = S.marbleThink;
  if (S.difficulty) $('#mDifficulty').value = S.difficulty;
  if (window.refreshSelectLabels) window.refreshSelectLabels();
  $('#mSettingsModal').classList.add('show');
}
function applySettings() { S.marbleMode = $('#mMode').value; S.marbleRule = $('#mRule2').value; $('#mRule').value = S.marbleRule; S.marblePlayers = parseInt($('#mPlayers').value, 10) || 2; S.difficulty = $('#mDifficulty').value; S.marbleThink = $('#mThink').value; saveSharedSettings(); newGame(S.marbleMode); }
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
if (S.marbleRule) { $('#mRule').value = S.marbleRule; $('#mRule2').value = S.marbleRule; }
renderMSeats();
$('#mPlayers').addEventListener('change',()=>{syncMSeats(); if(window.refreshSelectLabels) window.refreshSelectLabels();});
[0,1,2,3].forEach(i=>{const el=$('#mSeat'+i); if(el) el.addEventListener('change',()=>{syncMSeats(); if(window.refreshSelectLabels) window.refreshSelectLabels();});});
newGame('ai');
resize();
})();
