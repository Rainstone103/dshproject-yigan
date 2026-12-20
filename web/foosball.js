(() => {
'use strict';
const $ = (s) => document.querySelector(s);
const W = 1000, H = 550;
const FIELD = { x: 260, y: 25, w: 480, h: 500 };
const GOAL_W = 170, GOAL_D = 18, R = 8, PR = 9;
const TEAM = ['#e05a5a', '#5a9ae0'];
function lsGet(k){ try{ if(window.Android&&typeof window.Android.storeGet==='function'){ const v=window.Android.storeGet(k); if(v){ try{localStorage.removeItem(k);}catch(e){} return String(v); } } }catch(e){} try{return localStorage.getItem(k)||'';}catch(e){return '';} }
function lsSet(k,v){ const s=String(v); try{ if(window.Android&&typeof window.Android.storeSet==='function'){ window.Android.storeSet(k,s); try{localStorage.removeItem(k);}catch(e){} return; } }catch(e){} try{localStorage.setItem(k,s);}catch(e){} }
function loadSharedSettings(){ let raw=''; try{ if(window.Android&&typeof window.Android.loadPrefs==='function') raw=window.Android.loadPrefs()||''; }catch(e){} if(!raw){try{raw=lsGet('yigan.settings.v1')||'';}catch(e){}} try{return raw?JSON.parse(raw):{};}catch(e){return {};} }
function saveSharedSettings(){ const raw=JSON.stringify(S); try{lsSet('yigan.settings.v1',raw);}catch(e){} try{if(window.Android&&typeof window.Android.savePrefs==='function') window.Android.savePrefs(raw);}catch(e){} }
const S = loadSharedSettings();
const clamp = (v,a,b)=>Math.max(a,Math.min(b,v));
const canvas=$('#fTable'), ctx=canvas.getContext('2d');
let view={scale:1,ox:0,oy:0,dpr:1};
let M=null, raf=0, last=0; const pointers=new Map();
const ROD_LAYOUT = [
  { team:0, y:75,  count:1 },
  { team:1, y:135, count:2 },
  { team:0, y:195, count:3 },
  { team:1, y:255, count:5 },
  { team:0, y:315, count:5 },
  { team:1, y:375, count:3 },
  { team:0, y:435, count:2 },
  { team:1, y:495, count:1 },
];
function makeRods(){
  return ROD_LAYOUT.map((r)=>({ team:r.team, y:r.y, count:r.count, offset:0, vel:0, kick:0, cooldown:0, rot:0, rotVel:0 }));
}
function figureXs(rod){
  const out=[]; const gap=68;
  for(let i=0;i<rod.count;i++) out.push(500+rod.offset+(i-(rod.count-1)/2)*gap);
  return out;
}
function resetBall(dir){
  M.ball={ x:500, y:275, vx:0, vy:0, r:R };
  setTimeout(()=>{ if(M && M.phase==='play'){ const a=(Math.random()-.5)*1.2; M.ball.vx=Math.sin(a)*260; M.ball.vy=(dir||1)*260; } }, 700);
}
function newGame(mode){
  const m = mode || ($('#fMode') && $('#fMode').value) || 'ai';
  const diff = ($('#fDifficulty') && $('#fDifficulty').value) || S.foosballDifficulty || 'normal';
  S.foosballMode=m; S.foosballDifficulty=diff; saveSharedSettings();
  M={ mode:m, difficulty:diff, score:[0,0], rods:makeRods(), ball:{x:500,y:275,vx:0,vy:0,r:R}, phase:'play', winner:null, log:[], activeRod:null, rounds:0, aiThink:0, aiRod:null, aiWindup:0, stuck:0 };
  $('#fModeTag').textContent = (m==='pvp'?'2P':'1P')+' · FIRST TO 5';
  $('#fTeam0').textContent = m==='pvp' ? '红方' : 'AI';
  $('#fTeam1').textContent = m==='pvp' ? '蓝方' : '你';
  $('#fOverModal').classList.remove('show');
  $('#fRound').textContent='先到 5 球';
  updateHud(); resetBall(1);
}
function addLog(t){ if(!M) return; M.log=(M.log||[]); M.log.push(t); if(M.log.length>16)M.log.shift(); const el=$('#fLog'); if(el) el.innerHTML=M.log.slice(-4).map(x=>`<div class="log-line">${x}</div>`).join(''); }
function updateHud(){
  if(!M) return;
  $('#fScore0').textContent=M.score[0]; $('#fScore1').textContent=M.score[1];
  $('#fMatchLine').textContent = M.winner!==null ? (M.winner===-1?'平局':(M.winner===0?'红方获胜':'蓝方获胜')) : (M.mode==='pvp'?'双人对战':(M.phase==='goal'?'进球！准备开球':'比赛中'));
}
function draw(){
  if(!M) return;
  ctx.clearRect(0,0,W,H); ctx.fillStyle='#0b0e0b'; ctx.fillRect(0,0,W,H);
  // table wood
  roundRect(FIELD.x-22,FIELD.y-22,FIELD.w+44,FIELD.h+44,18); ctx.fillStyle='#4b2f1d'; ctx.fill(); ctx.strokeStyle='rgba(227,193,115,.35)'; ctx.lineWidth=2; ctx.stroke();
  // felt
  ctx.fillStyle='#1f5b3d'; ctx.fillRect(FIELD.x,FIELD.y,FIELD.w,FIELD.h);
  // markings
  ctx.strokeStyle='rgba(255,255,255,.45)'; ctx.lineWidth=2; ctx.strokeRect(FIELD.x+8,FIELD.y+8,FIELD.w-16,FIELD.h-16);
  ctx.beginPath(); ctx.moveTo(FIELD.x+8,275); ctx.lineTo(FIELD.x+FIELD.w-8,275); ctx.stroke();
  ctx.beginPath(); ctx.arc(500,275,58,0,Math.PI*2); ctx.stroke();
  // goals
  ctx.fillStyle='#101512'; ctx.fillRect(500-GOAL_W/2,FIELD.y,GOAL_W,GOAL_D); ctx.fillRect(500-GOAL_W/2,FIELD.y+FIELD.h-GOAL_D,GOAL_W,GOAL_D);
  ctx.strokeStyle='rgba(227,193,115,.7)'; ctx.lineWidth=2; ctx.strokeRect(500-GOAL_W/2+1,FIELD.y+1,GOAL_W-2,GOAL_D-2); ctx.strokeRect(500-GOAL_W/2+1,FIELD.y+FIELD.h-GOAL_D+1,GOAL_W-2,GOAL_D-2);
  // rods and figures
  for(const rod of M.rods){
    const selected = M.activeRod===rod;
    ctx.strokeStyle = rod.team===0 ? 'rgba(224,90,90,.55)' : 'rgba(90,154,224,.55)';
    if(selected) ctx.strokeStyle='#e3c173';
    ctx.lineWidth = selected?4:2; ctx.beginPath(); ctx.moveTo(FIELD.x+4,rod.y); ctx.lineTo(FIELD.x+FIELD.w-4,rod.y); ctx.stroke();
    const xs=figureXs(rod);
    for(const x of xs){
      const kickLift = rod.kick>0 ? Math.sin((1-rod.kick)*Math.PI)*3 : 0;
      const sy=Math.max(.18,Math.abs(Math.cos(rod.rot)));
      ctx.beginPath(); ctx.ellipse(x,rod.y-kickLift,PR+1,Math.max(3,PR*sy),0,0,Math.PI*2); ctx.fillStyle=rod.team===0?TEAM[0]:TEAM[1]; ctx.fill();
      ctx.strokeStyle='rgba(0,0,0,.45)'; ctx.lineWidth=2; ctx.stroke();
      const legY=rod.y + Math.sin(rod.rot)*14;
      ctx.strokeStyle=rod.team===0?'#ffb1a8':'#a9ceff'; ctx.lineWidth=3; ctx.beginPath(); ctx.moveTo(x,rod.y-kickLift); ctx.lineTo(x,legY); ctx.stroke();
      ctx.beginPath(); ctx.arc(x-2,rod.y-kickLift-2,3,0,Math.PI*2); ctx.fillStyle='rgba(255,255,255,.45)'; ctx.fill();
    }
  }
  // ball
  const b=M.ball;
  ctx.beginPath(); ctx.arc(b.x,b.y,b.r,0,Math.PI*2); ctx.fillStyle='#f4f0e4'; ctx.fill(); ctx.strokeStyle='rgba(0,0,0,.55)'; ctx.lineWidth=2; ctx.stroke();
  ctx.beginPath(); ctx.arc(b.x-2,b.y-2,2.4,0,Math.PI*2); ctx.fillStyle='rgba(255,255,255,.9)'; ctx.fill();
  if(M.phase==='goal'){ ctx.fillStyle='rgba(0,0,0,.35)'; ctx.fillRect(0,0,W,H); }
}
function roundRect(x,y,w,h,r){ ctx.beginPath(); ctx.moveTo(x+r,y); ctx.arcTo(x+w,y,x+w,y+h,r); ctx.arcTo(x+w,y+h,x,y+h,r); ctx.arcTo(x,y+h,x,y,r); ctx.arcTo(x,y,x+w,y,r); ctx.closePath(); }
function kickRod(rod, strength=1, rotDir=null){
  if(!rod) return;
  rod.kick=0.22; rod.cooldown=0.16;
  rod.rotVel = (rotDir === null ? (rod.team === 0 ? 1 : -1) : rotDir) * (4 + strength * 7);
  const dir = rod.team===0 ? 1 : -1;
  for(const x of figureXs(rod)){
    const dx=M.ball.x-x, dy=M.ball.y-rod.y;
    if(Math.hypot(dx,dy)<38){
      M.ball.vy = dir * (180 + 200*strength);
      M.ball.vx += (Math.random()-.5)*90;
      addLog(rod.team===0?'红方踢球':'蓝方踢球');
      break;
    }
  }
}
function nearestRod(team, y){
  let best=null, bd=35;
  for(const rod of M.rods){ if(rod.team!==team) continue; const d=Math.abs(rod.y-y); if(d<bd){bd=d;best=rod;} }
  return best;
}
function step(dt){
  if(!M || M.phase!=='play') return;
  const b=M.ball;
  b.x+=b.vx*dt; b.y+=b.vy*dt; b.vx*=Math.pow(.992,dt*60); b.vy*=Math.pow(.992,dt*60);
  if(Math.abs(b.vx)<3)b.vx=0; if(Math.abs(b.vy)<3)b.vy=0;
  // anti-stuck: ball trapped in a corner / against a rod
  const sp0=Math.hypot(b.vx,b.vy);
  if(sp0<28) M.stuck=(M.stuck||0)+dt; else M.stuck=0;
  if(M.stuck>1.0){
    const cx=500-b.x, cy=275-b.y, n=Math.hypot(cx,cy)||1;
    b.vx += (cx/n)*90 + (Math.random()-.5)*60; b.vy += (cy/n)*90 + (Math.random()-.5)*60; M.stuck=0;
    if(Math.hypot(cx,cy)<30){ b.x=500; b.y=275; b.vx=(Math.random()-.5)*200; b.vy=220; }
    addLog('球卡住，已弹开');
  }
  // walls
  if(b.x<FIELD.x+14){b.x=FIELD.x+14;b.vx=Math.abs(b.vx)*.8;} if(b.x>FIELD.x+FIELD.w-14){b.x=FIELD.x+FIELD.w-14;b.vx=-Math.abs(b.vx)*.8;}
  if(b.y<FIELD.y+GOAL_D){ if(Math.abs(b.x-500)<GOAL_W/2){goal(1);return;} b.y=FIELD.y+GOAL_D;b.vy=Math.abs(b.vy)*.8; }
  if(b.y>FIELD.y+FIELD.h-GOAL_D){ if(Math.abs(b.x-500)<GOAL_W/2){goal(0);return;} b.y=FIELD.y+FIELD.h-GOAL_D;b.vy=-Math.abs(b.vy)*.8; }
  for(const rod of M.rods){
    if(rod.kick>0) rod.kick=Math.max(0,rod.kick-dt);
    rod.rot += rod.rotVel * dt;
    rod.rotVel *= Math.pow(rod.kick > 0 ? .992 : .90, dt * 60);
    if(rod.cooldown>0) rod.cooldown=Math.max(0,rod.cooldown-dt);
    rod.vel*=Math.pow(.85,dt*60);
    for(const x of figureXs(rod)){
      const dx=b.x-x, dy=b.y-rod.y, d=Math.hypot(dx,dy), min=b.r+PR;
      if(d<min){
        const nx=d?dx/d:0, ny=d?dy/d:1, ov=min-d;
        b.x+=nx*ov; b.y+=ny*ov;
        const rvx=b.vx-rod.vel, rvy=b.vy;
        const vn=rvx*nx+rvy*ny;
        if(vn<0){ b.vx-=1.35*vn*nx; b.vy-=1.35*vn*ny; }
        b.vx += rod.vel*.45;
        if(Math.abs(rod.rotVel) > 1){
          const dir=rod.team===0?1:-1;
          b.vy += dir * Math.min(260, Math.abs(rod.rotVel) * 26);
          b.vx += (Math.random()-.5) * Math.min(80, Math.abs(rod.rotVel)*8);
        }
        if(rod.kick>0){
          const dir=rod.team===0?1:-1;
          b.vy = dir*Math.max(260,Math.abs(b.vy)+110);
          b.vx += (Math.random()-.5)*70;
          rod.kick=0;
        }
      }
    }
  }
  // AI with reaction time + slow rods
  if(M.mode==='ai'){
    const ai = M.rods.filter(r=>r.team===0);
    M.aiThink -= dt;
    if(M.aiThink <= 0){
      let best=ai[0], bd=1e9;
      for(const r of ai){ const d=Math.abs(r.y-b.y); if(d<bd){bd=d;best=r;} }
      M.aiRod=best;
      const delay = M.difficulty==='easy'?0.85:M.difficulty==='master'?0.36:0.58;
      M.aiThink = delay * (0.85 + Math.random()*0.3);
    }
    const rod=M.aiRod || ai[0];
    if(rod){
      const speed = M.difficulty==='easy'?70:M.difficulty==='master'?155:105;
      const target = clamp(b.x-500, -110, 110);
      rod.offset += clamp(target-rod.offset, -speed*dt, speed*dt);
      const near = Math.abs(rod.y-b.y)<30 && figureXs(rod).some(x=>Math.abs(x-b.x)<32);
      if(near){
        M.aiWindup += dt;
        const windup = M.difficulty==='easy'?0.42:M.difficulty==='master'?0.18:0.30;
        if(M.aiWindup >= windup && rod.cooldown<=0){ kickRod(rod, M.difficulty==='master'?.75:.55, 1); M.aiWindup=0; }
      } else M.aiWindup=0;
    }
  }
  // keep rods in range
  for(const rod of M.rods) rod.offset=clamp(rod.offset,-110,110);
}
function goal(team){
  if(!M || M.phase!=='play') return;
  M.score[team]++; M.rounds++; M.phase='goal'; M.winner=null; M.ball.vx=0; M.ball.vy=0;
  addLog(`${team===0?'红方':'蓝方'}进球 ${M.score[0]}:${M.score[1]}`);
  updateHud();
  if(M.score[team]>=5){
    M.winner=team; M.phase='over'; updateHud();
    const localTeam = M.mode==='pvp' ? -2 : 1;
    const win = M.mode==='pvp' ? true : team===localTeam;
    $('#fOverTitle').textContent = win ? 'VICTORY' : 'LOSE';
    $('#fOverEmblem').textContent = win ? '🏆' : '⚽';
    $('#fOverSub').textContent = win ? '你赢了' : '你输了';
    $('#fOverScore').textContent = `${M.score[0]} : ${M.score[1]}`;
    $('#fOverModal').classList.add('show');
    return;
  }
  setTimeout(()=>{ if(M && M.phase==='goal'){ M.phase='play'; resetBall(team===0?1:-1); updateHud(); } }, 1000);
}
function ptrPos(e){ const r=canvas.getBoundingClientRect(); return {x:(e.clientX-r.left-view.ox)/view.scale, y:(e.clientY-r.top-view.oy)/view.scale}; }
function allowedTeams(){ return M && M.mode==='pvp' ? [0,1] : [1]; }
function bindInput(){
  canvas.addEventListener('pointerdown',(e)=>{
    if(!M || M.phase!=='play') return;
    const p=ptrPos(e); const rod=M.rods.find(r=>allowedTeams().includes(r.team) && Math.abs(r.y-p.y)<36);
    if(!rod) return;
    M.activeRod=rod;
    pointers.set(e.pointerId,{id:e.pointerId,x:e.clientX,y:e.clientY,lastT:performance.now(),rod,moved:0,mode:null,rotDir:0,rotSpeed:0});
    try{canvas.setPointerCapture(e.pointerId);}catch(err){}
    e.preventDefault(); draw();
  });
  canvas.addEventListener('pointermove',(e)=>{
    const ptr=pointers.get(e.pointerId); if(!ptr) return;
    const now=performance.now(), dt=Math.max(8,now-ptr.lastT)/1000;
    const dx=e.clientX-ptr.x, dy=e.clientY-ptr.y;
    ptr.moved+=Math.abs(dx)+Math.abs(dy);
    if(!ptr.mode && ptr.moved>8) ptr.mode = Math.abs(dy) > Math.abs(dx) ? 'rotate' : 'slide';
    if(ptr.mode==='slide'){
      ptr.rod.offset=clamp(ptr.rod.offset+dx/view.scale,-110,110); ptr.rod.vel=dx/view.scale*18;
    } else if(ptr.mode==='rotate'){
      ptr.rod.rot += dy * .018;
      ptr.rod.rotVel = (dy/dt) * .012;
      ptr.rotDir = dy < 0 ? -1 : 1;
      ptr.rotSpeed = Math.abs(dy/dt);
    }
    ptr.x=e.clientX; ptr.y=e.clientY; ptr.lastT=now;
    e.preventDefault();
  });
  const up=(e)=>{ const ptr=pointers.get(e.pointerId); if(!ptr)return; pointers.delete(e.pointerId); if(M&&M.phase==='play'&&ptr.moved>9&&ptr.mode==='rotate'){ kickRod(ptr.rod, clamp(ptr.rotSpeed/900,.18,1), ptr.rotDir); } draw(); };
  canvas.addEventListener('pointerup',up); canvas.addEventListener('pointercancel',e=>{ pointers.delete(e.pointerId); });
  canvas.addEventListener('contextmenu',e=>e.preventDefault());
}
function resize(){
  const dpr=Math.min(2,window.devicePixelRatio||1); const r=canvas.getBoundingClientRect();
  canvas.width=Math.max(1,Math.round(r.width*dpr)); canvas.height=Math.max(1,Math.round(r.height*dpr));
  const scale=Math.min(canvas.width/W,canvas.height/H); const ox=(canvas.width-W*scale)/2, oy=(canvas.height-H*scale)/2;
  view={scale:scale/dpr,ox:ox/dpr,oy:oy/dpr,dpr}; ctx.setTransform(scale,0,0,scale,ox,oy);
}
function loop(ts){
  const dt=Math.min(.033,(ts-last)/1000||.016); last=ts;
  if(M) step(dt); draw(); raf=requestAnimationFrame(loop);
}
function openSettings(){
  $('#fMode2').value=$('#fMode').value||'ai'; $('#fDifficulty2').value=$('#fDifficulty').value||'normal';
  if(window.refreshSelectLabels) window.refreshSelectLabels();
  $('#fSettingsModal').classList.add('show');
}
function applySettings(){
  $('#fMode').value=$('#fMode2').value; $('#fDifficulty').value=$('#fDifficulty2').value;
  if(window.refreshSelectLabels) window.refreshSelectLabels();
  $('#fSettingsModal').classList.remove('show'); newGame($('#fMode').value);
}
function bindUI(){
  $('#fStart').addEventListener('click',()=>{ S.foosballMode=$('#fMode').value; S.foosballDifficulty=$('#fDifficulty').value; saveSharedSettings(); $('#fLobby').classList.remove('show'); newGame($('#fMode').value); });
  $('#fLobbySettings').addEventListener('click',openSettings); $('#fSettingsBtn').addEventListener('click',openSettings);
  $('#fBack').addEventListener('click',()=>location.href='index.html'); $('#fLobbyBtn').addEventListener('click',()=>{ $('#fLobby').classList.add('show'); });
  $('#fReset').addEventListener('click',()=>newGame($('#fMode').value));
  $('#fReplay').addEventListener('click',()=>newGame($('#fMode').value));
  $('#fApply').addEventListener('click',applySettings);
  $('#fSettingsHome').addEventListener('click',()=>location.href='index.html');
  $('#fOverAgain').addEventListener('click',()=>{ $('#fOverModal').classList.remove('show'); newGame($('#fMode').value); });
  $('#fOverMenu').addEventListener('click',()=>location.href='index.html');
  document.querySelectorAll('[data-fclose]').forEach(b=>b.addEventListener('click',()=>$('#'+b.dataset.fclose).classList.remove('show')));
  window.addEventListener('resize',resize);
  window.addEventListener('keydown',(e)=>{
    if(!M) return;
    const rod=M.activeRod||M.rods.find(r=>r.team===1);
    if(e.key==='ArrowLeft'){ rod.offset=clamp(rod.offset-24,-110,110); }
    else if(e.key==='ArrowRight'){ rod.offset=clamp(rod.offset+24,-110,110); }
    else if(e.key===' '){ e.preventDefault(); kickRod(rod); }
    else if(e.key==='z'||e.key==='Z'){ kickRod(rod,1,-1); }
    else if(e.key==='x'||e.key==='X'){ kickRod(rod,1,1); }
    else if(e.key==='q'||e.key==='Q'){ const own=M.rods.filter(r=>allowedTeams().includes(r.team)); M.activeRod=own[(own.indexOf(rod)+own.length-1)%own.length]; }
    else if(e.key==='e'||e.key==='E'){ const own=M.rods.filter(r=>allowedTeams().includes(r.team)); M.activeRod=own[(own.indexOf(rod)+1)%own.length]; }
  });
}
bindInput(); bindUI(); resize(); newGame(S.foosballMode||'ai'); requestAnimationFrame(loop);
})();
