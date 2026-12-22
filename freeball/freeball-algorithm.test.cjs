// Unit-test the free-ball placement functions with deterministic geometry stubs.
const fs = require('fs');
const vm = require('vm');
const assert = require('assert');
const source = fs.readFileSync('src/game.js', 'utf8');
function extract(name) {
  const start = source.indexOf('function ' + name + '(');
  assert(start >= 0, 'missing ' + name);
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
  addLog() {}, Math, Number,
};
ctx.G.balls = [ctx.cue, ctx.target];
vm.createContext(ctx);
vm.runInContext([
  'validCuePosition','pickDiversePlacements',
  'ballInHandPlacementsOriginal','ballInHandPlacementsGpt','ballInHandPlacementsMiddle','ballInHandPlacements',
  'findAnyLegalCuePosition','randomCenterCuePosition',
  'findAiCuePositionOriginal','findAiCuePositionGpt','findAiCuePositionMiddle',
  'applyAiCuePosition','chooseAiCuePosition',
].map(extract).join('\n'), ctx);

assert.strictEqual(ctx.validCuePosition(NaN, 200, ctx.cue), false);
assert.strictEqual(ctx.validCuePosition(200, Infinity, ctx.cue), false);
assert.strictEqual(ctx.validCuePosition(700, 275, ctx.cue), false);
assert.strictEqual(ctx.validCuePosition(50, 50, ctx.cue), false);

// normal (1017 original): straight sampling finds nothing when only oblique paths exist,
// so ballInHandPlacements falls back to GPT sampling and still returns valid points.
ctx.diff = 'normal';
const places = ctx.ballInHandPlacements(5);
assert(places.length > 0 && places.length <= 5);
assert(places.every(p => ctx.validCuePosition(p.x,p.y,ctx.cue)));
assert(places.some(p => Math.abs(p.y-275)>10));

// middle (1214 grid sweep): finds valid placements.
ctx.diff = 'middle';
const mid = ctx.ballInHandPlacementsMiddle(5);
assert(mid.length > 0 && mid.length <= 5);
assert(mid.every(p => ctx.validCuePosition(p.x,p.y,ctx.cue)));
assert(mid.some(p => Math.abs(p.y-275)>10));

// master/exhard (GPT-6.1): angled sampling.
ctx.diff = 'master';
const gpt = ctx.ballInHandPlacementsGpt(5);
assert(gpt.length > 0 && gpt.every(p => ctx.validCuePosition(p.x,p.y,ctx.cue)));

for (const diff of ['normal','middle','master','exhard']) {
  ctx.diff = diff;
  ctx.cue.x = 200; ctx.cue.y = 275;
  ctx.G.phase = 'ballInHand'; ctx.G.ballInHand = true;
  ctx.chooseAiCuePosition();
  assert(ctx.validCuePosition(ctx.cue.x,ctx.cue.y,ctx.cue), diff + ' placement invalid');
  assert.strictEqual(ctx.G.phase, 'aim');
  assert.strictEqual(ctx.G.ballInHand, false);
}

// Straight-line placement must be preferred for the original (1017) straight sampling.
ctx.diff = 'normal';
ctx.potCandidate = () => ({ score: 100 });
ctx.cue.x = 200; ctx.cue.y = 275;
ctx.G.phase = 'ballInHand'; ctx.G.ballInHand = true;
ctx.chooseAiCuePosition();
assert(Math.abs(ctx.cue.y - 275) < 0.001, '原版应优先使用直线摆位');
assert(ctx.ballInHandPlacements(5).every(p => Math.abs(p.y - 275) < 0.001), '直线可用时应返回直线摆位');

// No pot candidate: all three variants still pick a legal checked position.
ctx.potCandidate = () => null;
for (const diff of ['normal','middle','master']) {
  ctx.diff = diff;
  ctx.G.phase = 'ballInHand'; ctx.G.ballInHand = true;
  ctx.chooseAiCuePosition();
  assert(ctx.validCuePosition(ctx.cue.x,ctx.cue.y,ctx.cue), diff + ' no-pot fallback invalid');
  assert.strictEqual(ctx.G.phase, 'aim');
}

// Fallback chain: higher tier fails -> lower tier is used.
const saved = {
  gpt: ctx.ballInHandPlacementsGpt,
  mid: ctx.ballInHandPlacementsMiddle,
  orig: ctx.ballInHandPlacementsOriginal,
};
ctx.potCandidate = () => ({ score: 100 });
ctx.diff = 'master';
ctx.ballInHandPlacementsGpt = () => [];               // GPT unavailable
ctx.ballInHandPlacementsMiddle = () => [{ x: 400, y: 275 }];
ctx.ballInHandPlacementsOriginal = () => [];
ctx.cue.x = 200; ctx.cue.y = 275;
ctx.G.phase = 'ballInHand'; ctx.G.ballInHand = true;
ctx.chooseAiCuePosition();
assert.strictEqual(ctx.cue.x, 400, 'GPT 失败后应降级到中档');
assert.strictEqual(ctx.cue.y, 275);

// When 1017 is unavailable too, GPT is asked once more (second call succeeds).
ctx.ballInHandPlacementsMiddle = () => [];
let gptCalls = 0;
ctx.ballInHandPlacementsGpt = () => (++gptCalls === 1 ? [] : [{ x: 420, y: 275 }]);
ctx.diff = 'master';
ctx.cue.x = 200; ctx.cue.y = 275;
ctx.G.phase = 'ballInHand'; ctx.G.ballInHand = true;
ctx.chooseAiCuePosition();
assert.strictEqual(ctx.cue.x, 420, '1017 不可用后应再问一次 GPT');
assert.strictEqual(gptCalls, 2);

// Everything unavailable -> random legal point in the center (>= 1/6 table width from edges).
ctx.ballInHandPlacementsGpt = () => [];
ctx.ballInHandPlacementsOriginal = () => [];
ctx.diff = 'normal';
ctx.cue.x = 200; ctx.cue.y = 275;
for (let i = 0; i < 20; i++) {
  ctx.G.phase = 'ballInHand'; ctx.G.ballInHand = true;
  ctx.chooseAiCuePosition();
  const inset = ctx.TABLE.w / 6;
  assert(ctx.cue.x >= ctx.TABLE.x + inset && ctx.cue.x <= ctx.TABLE.x + ctx.TABLE.w - inset);
  assert(ctx.cue.y >= ctx.TABLE.y + inset && ctx.cue.y <= ctx.TABLE.y + ctx.TABLE.h - inset);
  assert(ctx.validCuePosition(ctx.cue.x, ctx.cue.y, ctx.cue));
}
ctx.ballInHandPlacementsGpt = saved.gpt;
ctx.ballInHandPlacementsMiddle = saved.mid;
ctx.ballInHandPlacementsOriginal = saved.orig;

// No legal location: must throw without resetting phase or moving the cue.
ctx.validCuePosition = () => false;
for (const diff of ['normal','middle','master']) {
  ctx.diff = diff;
  ctx.G.phase = 'ballInHand'; ctx.G.ballInHand = true;
  const old = {x:ctx.cue.x,y:ctx.cue.y};
  assert.throws(() => ctx.chooseAiCuePosition(), /找不到合法/);
  assert.strictEqual(ctx.G.phase, 'ballInHand');
  assert.strictEqual(ctx.G.ballInHand, true);
  assert.deepStrictEqual({x:ctx.cue.x,y:ctx.cue.y}, old);
}
console.log('自由球摆位单元测试通过（1017 / 1214 / GPT-6.1 分派 + 降级链 + 中央随机兜底）');
