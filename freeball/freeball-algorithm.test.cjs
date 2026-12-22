// Unit-test the free-ball placement / dispatch functions with deterministic geometry stubs.
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');
const source = fs.readFileSync(path.join(__dirname, '../toy/game.js'), 'utf8');
function extract(name) {
  let start = source.indexOf('function ' + name + '(');
  assert(start >= 0, 'missing ' + name);
  if (source.slice(start - 6, start) === 'async ') start -= 6;
  const end = source.indexOf('\nfunction ', start + 1);
  assert(end > start);
  return source.slice(start, end);
}
const ctx = {
  TABLE: {x: 50, y: 50, w: 900, h: 450},
  POCKETS: [{x: 950, y: 275}],
  G: {R: 11.2, mode: '8ball', balls: [], ballInHand: true, phase: 'ballInHand', current: 0},
  cue: {id: 0, x: 200, y: 275, active: true},
  target: {id: 1, x: 700, y: 275, active: true},
  diff: 'normal',
  norm(x,y) { const d = Math.hypot(x,y); return {x:x/d,y:y/d}; },
  pocketMouth() {return 30;},
  cueBall() {return ctx.cue;},
  legalTargets() {return [ctx.target];},
  seatDifficulty() {return ctx.diff;},
  pathClear() {return true;},
  potCandidate(c,t,p,at) {return Math.abs(at.y-275)>10 ? {score: 100-Math.abs(at.y-275)/100} : null;},
  findFreeSpot() {return {x: NaN,y: NaN};},
  buildBallInHandCandidates() {return [{id:'A1', cue:{x: 400, y: 275}}];},
  runFreeballTool: async function () { throw new Error('minimax unavailable'); },
  addLog() {}, Math, Number,
};
ctx.G.balls = [ctx.cue, ctx.target];
vm.createContext(ctx);
vm.runInContext([
  'validCuePosition','pickDiversePlacements',
  'ballInHandPlacementsOriginal','ballInHandPlacementsGpt','ballInHandPlacementsMiddle','ballInHandPlacements',
  'randomCenterCuePosition','applyAiCuePosition','chooseAiCuePosition',
].map(extract).join('\n'), ctx);

function reset(diff) {
  ctx.diff = diff;
  ctx.G.phase = 'ballInHand';
  ctx.G.ballInHand = true;
  ctx.cue.x = 200;
  ctx.cue.y = 275;
  ctx.cue.active = true;
  ctx.G.balls = [ctx.cue, ctx.target];
}
function point(x, y) { return [{ x: x, y: y, score: 1 }]; }

(async function main() {
  assert.strictEqual(ctx.validCuePosition(NaN, 200, ctx.cue), false);
  assert.strictEqual(ctx.validCuePosition(200, Infinity, ctx.cue), false);
  assert.strictEqual(ctx.validCuePosition(700, 275, ctx.cue), false);
  assert.strictEqual(ctx.validCuePosition(50, 50, ctx.cue), false);

  // middle (1214 grid sweep): finds valid placements.
  const mid = ctx.ballInHandPlacementsMiddle(5);
  assert(mid.length > 0 && mid.length <= 5, '1214 should return placements');
  assert(mid.every(p => ctx.validCuePosition(p.x, p.y, ctx.cue)), '1214 placements invalid');
  assert(mid.some(p => Math.abs(p.y - 275) > 10), '1214 should explore off the straight line');

  // GPT-6.1 angled sampling.
  const gpt = ctx.ballInHandPlacementsGpt(5);
  assert(gpt.length > 0 && gpt.every(p => ctx.validCuePosition(p.x, p.y, ctx.cue)), 'GPT placements invalid');

  // 1017 straight sampling follows the ghost-ball line.
  ctx.potCandidate = () => ({ score: 100 });
  const orig = ctx.ballInHandPlacements(5);
  assert(orig.length > 0 && orig.every(p => Math.abs(p.y - 275) < 0.001), '1017 should sample the straight line');

  // Dispatch by difficulty: easy/normal 1017, middle 1214, master MiniMax, exhard GPT.
  let calls = [];
  const saved = {
    orig: ctx.ballInHandPlacements, mid: ctx.ballInHandPlacementsMiddle, gpt: ctx.ballInHandPlacementsGpt, mini: ctx.runFreeballTool,
  };
  ctx.ballInHandPlacements = () => { calls.push('1017'); return point(310, 275); };
  ctx.ballInHandPlacementsMiddle = () => { calls.push('1214'); return point(320, 275); };
  ctx.ballInHandPlacementsGpt = () => { calls.push('gpt'); return point(330, 275); };
  ctx.runFreeballTool = async () => { calls.push('minimax'); return { x: 340, y: 275 }; };
  const expect = { easy: ['1017', 310], normal: ['1017', 310], middle: ['1214', 320], master: ['minimax', 340], exhard: ['gpt', 330] };
  for (const diff of Object.keys(expect)) {
    calls = [];
    reset(diff);
    await ctx.chooseAiCuePosition();
    assert.deepStrictEqual(calls, [expect[diff][0]], diff + ' dispatch');
    assert.strictEqual(ctx.cue.x, expect[diff][1], diff + ' placement');
    assert.strictEqual(ctx.G.phase, 'aim');
    assert.strictEqual(ctx.G.ballInHand, false);
  }

  // Master: minimal fails -> 1214 fallback.
  ctx.runFreeballTool = async () => { throw new Error('no minimax'); };
  ctx.ballInHandPlacementsMiddle = () => point(400, 275);
  ctx.ballInHandPlacements = () => [];
  ctx.ballInHandPlacementsGpt = () => [];
  reset('master');
  await ctx.chooseAiCuePosition();
  assert.strictEqual(ctx.cue.x, 400, 'minimax 失败后应降级到中档');
  assert.strictEqual(ctx.cue.y, 275);

  // exhard: gpt fails -> minimax -> 1214 -> 1017 -> gpt retry.
  let gptCalls = 0;
  ctx.ballInHandPlacements = () => [];
  ctx.ballInHandPlacementsMiddle = () => [];
  ctx.runFreeballTool = async () => { throw new Error('no minimax'); };
  ctx.ballInHandPlacementsGpt = () => (++gptCalls === 1 ? [] : point(420, 275));
  reset('exhard');
  await ctx.chooseAiCuePosition();
  assert.strictEqual(ctx.cue.x, 420, '1017 不可用后应再问一次 GPT');
  assert.strictEqual(gptCalls, 2);

  // Everything unavailable -> random legal point in the center (>= 1/6 table width from edges).
  ctx.ballInHandPlacementsGpt = () => [];
  ctx.ballInHandPlacementsMiddle = () => [];
  ctx.ballInHandPlacements = () => [];
  ctx.runFreeballTool = async () => { throw new Error('no minimax'); };
  reset('normal');
  for (let i = 0; i < 20; i++) {
    reset('normal');
    await ctx.chooseAiCuePosition();
    const inset = ctx.TABLE.w / 6;
    assert(ctx.cue.x >= ctx.TABLE.x + inset && ctx.cue.x <= ctx.TABLE.x + ctx.TABLE.w - inset, 'x outside center band');
    assert(ctx.cue.y >= ctx.TABLE.y + inset && ctx.cue.y <= ctx.TABLE.y + ctx.TABLE.h - inset, 'y outside center band');
    assert(ctx.validCuePosition(ctx.cue.x, ctx.cue.y, ctx.cue));
  }

  // Restore real functions; no legal position: throw without mutating cue/phase.
  ctx.ballInHandPlacements = saved.orig;
  ctx.ballInHandPlacementsMiddle = saved.mid;
  ctx.ballInHandPlacementsGpt = saved.gpt;
  ctx.runFreeballTool = saved.mini;
  ctx.validCuePosition = () => false;
  for (const diff of ['normal', 'middle', 'master', 'exhard']) {
    reset(diff);
    const old = { x: ctx.cue.x, y: ctx.cue.y };
    let threw = false;
    try { await ctx.chooseAiCuePosition(); } catch (e) { threw = /找不到合法/.test(e.message); }
    assert(threw, diff + ' should throw');
    assert.strictEqual(ctx.G.phase, 'ballInHand');
    assert.strictEqual(ctx.G.ballInHand, true);
    assert.deepStrictEqual({ x: ctx.cue.x, y: ctx.cue.y }, old);
  }
  console.log('自由球摆位单元测试通过（1017 / 1214 / MiniMax / GPT-6.1 分派 + 降级链 + 中央随机兜底）');
})().catch((e) => { console.error(e); process.exit(1); });