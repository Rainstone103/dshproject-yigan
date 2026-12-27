// 把 exe/snippets/* 的 EXE 适配层打回 web/（基线：上游 1.4.37）。
// game.js 是 CRLF，片段在写入前统一换行。
// 幂等：重复运行会先剥离旧补丁再重新应用。
const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..');
const gamePath = path.join(root, 'web', 'game.js');
const htmlPath = path.join(root, 'web', 'index.html');
const cssPath = path.join(root, 'web', 'style.css');

let game = fs.readFileSync(gamePath, 'utf8');

// 换行自适应：上游 2.1.11 起 game.js 改成裸 LF（之前是 CRLF）。
// 所有锚点都用 NL 拼，片段也统一转成 NL，否则 indexOf 一律找不到。
const NL = game.includes('\r\n') ? '\r\n' : '\n';
const toNL = (s) => s.replace(/\r?\n/g, NL);
const snippet = (name) => {
  const s = toNL(fs.readFileSync(path.join(__dirname, 'snippets', name), 'utf8'));
  return s.endsWith(NL) ? s.slice(0, -NL.length) : s;
};

function findBlock(src, header) {
  const start = src.indexOf(header);
  if (start < 0) throw new Error('未找到：' + header);
  let i = src.indexOf('{', start + header.length - 1);
  if (i < 0) throw new Error('未找到函数体：' + header);
  let depth = 0;
  for (let j = i; j < src.length; j++) {
    if (src[j] === '{') depth++;
    else if (src[j] === '}') {
      depth--;
      if (depth === 0) return { start, end: j + 1 };
    }
  }
  throw new Error('花括号不匹配：' + header);
}

function replaceFunction(src, header, body) {
  const { start, end } = findBlock(src, header);
  // 吞掉函数体后面的空行，否则每次 apply 都会多留几行，导致幂等性丢失
  let tail = end;
  while (tail < src.length && (src[tail] === '\n' || src[tail] === '\r')) tail++;
  const clean = body.replace(/[\r\n]+$/, '');
  return src.slice(0, start) + clean + src.slice(tail);
}

/* ---------- 1. 能力检测层 ---------- */
const CAPS_START = NL + '/* ---------------- 平台能力检测（APK / EXE / 浏览器） ---------------- */';
const CAPS_END = NL + 'function lanClientName(id) {';
let capsStart = game.indexOf(CAPS_START);
if (capsStart >= 0) {
  const endIdx = game.indexOf(CAPS_END, capsStart);
  if (endIdx < 0) throw new Error('能力层结尾锚点丢失');
  game = game.slice(0, capsStart) + game.slice(endIdx);
}
if (!game.includes(CAPS_END)) throw new Error('未找到 lanClientName 锚点');
game = game.replace(CAPS_END, CAPS_START + NL + snippet('caps.js') + NL + CAPS_END.slice(NL.length));

/* ---------- 2. 协议选择弹窗 ---------- */
const protoSrc = snippet('protocol.js');
const protoSplit = protoSrc.indexOf('function chooseProtocol(p) {');
if (protoSplit < 0) throw new Error('protocol.js 缺少 chooseProtocol');
game = replaceFunction(game, 'function openProtocolModal() {', protoSrc.slice(0, protoSplit).replace(/\r\n+$/, '') + NL);
game = replaceFunction(game, 'function chooseProtocol(p) {', protoSrc.slice(protoSplit).replace(/\n+$/, '\n'));

/* ---------- 2b. ADB 隧道（覆盖上游 APK 版实现，改用 adb forward/reverse） ---------- */
const adbSrc = snippet('adb.js');
const adbSplit = adbSrc.indexOf('function adbBridge() {');
if (adbSplit < 0) throw new Error('adb.js 缺少 adbBridge');
const adbBody = adbSrc.slice(adbSplit);
const adbNames = ['function openAdbModal() {', 'function adbStart() {', 'async function adbJoin() {'];
for (const name of adbNames) {
  if (!game.includes(name)) throw new Error('未找到上游 adb 函数：' + name);
}
// 一次性替换整段：从 adbBridge 起，到 adbJoin 结束，再拼上 refreshAdbStatus
const adbStartIdx = game.indexOf('function adbBridge() {');
if (adbStartIdx < 0) {
  // 上游没有 adbBridge（1.4.37 及以前），直接插在 openAdbModal 之前
  game = game.replace('function openAdbModal() {', adbBody + '\nfunction openAdbModal() {');
} else {
  const { end } = findBlock(game, 'async function adbJoin() {');
  game = game.slice(0, adbStartIdx) + adbBody + game.slice(end);
}


/* ---------- 2c. 恢复上游 1.4.36 误删的 PeerJS 跨端联机实现 ----------
   1.4.36 移除 USB 裸数据接口时，把同处的 webHostStart / webGuestConnect /
   webRequest / webLanReset / webRoomCode / webLanSupported 一起删了，
   但调用点（跨端开服、配对码加入、lanLeave）全都还在，
   导致配对码通道整体不可用。这里补回缺失的定义。 */
if (!game.includes('function webGuestConnect(')) {
  const peerSrc = snippet('peerjs.js').replace(/[\r\n]+$/, '');
  const anchor = 'function lanBridge() {';
  if (!game.includes(anchor)) throw new Error('未找到 lanBridge 锚点，无法恢复 PeerJS');
  game = game.replace(anchor, peerSrc + '\r\n\r\n' + anchor);
}

/* ---------- 2d. C++ 自定义算法：EXE 用 .dll，Android 用 .so ----------
   上游只实现了 Android（System.load + JNI），EXE 侧用 LoadLibrary + 导出函数
   nativeChoose，接口名保持一致，这里只改文案与文件类型提示。 */
game = game.replace(
  "showToast('自定义 C++ 算法仅在 APK 内可用', true); return;",
  "showToast('自定义 C++ 算法不可用：当前环境缺少插件接口', true); return;"
);
// 提示文案按平台区分：APK 是 .so，EXE 是 .dll
game = game.replace(
  "showToast('请先在设置中载入 C++ .so', true);",
  "showToast('请先在设置中载入 C++ 算法插件', true);"
);
// EXE 下把选文件的类型提示改成 dll
if (game.indexOf("CAPS.exe") >= 0) {
  game = game.replace(
    "const file = await pickOpenFile('*/*');",
    "const file = await pickOpenFile(CAPS.exe ? '.dll' : '*/*');"
  );
}

/* ---------- 3. 联机面板刷新 ---------- */
game = replaceFunction(game, 'function updateLanUI() {', snippet('updateLanUI.js'));

/* ---------- 4. 版本号显示 ---------- */
game = game.replace(
  /  if \(ver\) \{?[^\n]*ver\.textContent = 'v' \+ [^\n]*\n/,
  "  if (ver) { ver.textContent = 'v' + (CAPS.exe ? (exeVersion() || APP_VERSION) : APP_VERSION); ver.title = platformTag() + ' · 连续点击 7 次开启开发者模式'; }\r\n"
);

/* ---------- 5. 测试钩子导出 ---------- */
const EXPORT_ANCHOR = '  buildBallInHandCandidates, ballInHandPlacements, chooseAiCuePosition, chooseCppFreefallPosition, applyCandidateCue, stateForModel, parseModelChoice, runFreeballTool, runCppShotTool, applyFreeballToolPosition, freeballToolState, recordApiFailure, apiConnCount, apiRespCount, apiFailureError,';
if (!game.includes(EXPORT_ANCHOR)) throw new Error('未找到导出锚点');
const exportBlock = [
  '  CAPS, PROTOCOLS, PLATFORM, protocolSupported, protocolReason, adapterHint, exeAdapters, platformTag,',
  '  openProtocolModal, chooseProtocol, updateLanUI, lanStartHost, lanJoin, lanLeave, EXE_NATIVE,',
  '  httpPost, httpGet, lanPost, lanPollHost, lanHandleHostRequest, BT_LAN, btBridge, btPoll, btReply, btStop, discoverLanHost,',
  '  adbBridge, openAdbModal, refreshAdbStatus, adbJoin, adbStart,',
  // 运行时版本号：自测/诊断从这里取，避免在 C# 里硬编码上游版本
  '  get __appVersion() { return APP_VERSION; }, get __netVersion() { return LAN_NET_VERSION; },',
].join(NL);
// 先移除旧导出块，保证幂等
game = game.replace(/\r?\n  CAPS, PROTOCOLS, PLATFORM[\s\S]*?\n\};/g, '\n};');
game = game.replace(EXPORT_ANCHOR, EXPORT_ANCHOR + NL + exportBlock);

/* ---------- 5b. APP_VERSION 对齐 EXE 的 AppVersion ---------- */
// 上游偶尔只改 AndroidManifest / index.html 而忘改 game.js 的 APP_VERSION（2.9.3 就这样）。
// 联机 join 上报的 appVersion 取这里，必须跟 Android versionName 一致。
{
  const progPath = path.join(root, 'exe', 'Yigan', 'Program.cs');
  const prog = fs.readFileSync(progPath, 'utf8');
  const m = prog.match(/AppVersion\s*=\s*"([^"]+)"/);
  if (m) {
    const next = game.replace(/const APP_VERSION = '[^']*';/, "const APP_VERSION = '" + m[1] + "';");
    if (next !== game) { game = next; console.log('APP_VERSION 对齐为 ' + m[1]); }
  }
}

fs.writeFileSync(gamePath, game, 'utf8');
console.log('game.js patched');

/* ---------- 冒烟：确认 IIFE 真能跑完（导出块引用不存在的标识符会在这里暴露） ---------- */
{
  const vm = require('vm');
  const noop = () => {};
  const el = () => ({
    classList: { add: noop, remove: noop, toggle: noop, contains: () => false },
    style: {}, addEventListener: noop, appendChild: noop, remove: noop,
    querySelector: () => null, querySelectorAll: () => [], getContext: () => null,
    textContent: '', innerHTML: '', hidden: false, dataset: {}, value: '', checked: false,
    closest: () => null,
  });
  const doc = {
    getElementById: () => el(), querySelector: () => el(), querySelectorAll: () => [],
    addEventListener: noop, createElement: () => el(), body: el(), documentElement: el(),
  };
  const sb = {
    window: {}, document: doc, console, setTimeout, setInterval, clearTimeout, clearInterval,
    requestAnimationFrame: noop, navigator: { userAgent: 'node' }, addEventListener: noop,
    localStorage: { getItem: () => null, setItem: noop, removeItem: noop },
    location: { href: '' }, crypto: { subtle: {} },
    fetch: () => Promise.reject(new Error('no network')), performance: { now: () => 0 },
    Math, Date, JSON, Promise, parseInt, parseFloat, isNaN,
    encodeURIComponent, decodeURIComponent, atob: noop, btoa: noop, URL,
    Blob: function () {}, TextEncoder: function () {}, Audio: function () {}, Image: function () {},
  };
  sb.window = sb; sb.globalThis = sb;
  try {
    vm.createContext(sb);
    vm.runInContext(game, sb, { filename: 'game.js' });
  } catch (e) {
    console.error('\n[FAIL] game.js 运行时报错：' + e.message);
    console.error(String(e.stack || '').split('\n').slice(0, 5).join('\n'));
    process.exit(1);
  }
  if (typeof sb.window.__billiards !== 'object' || !sb.window.__billiards) {
    console.error('\n[FAIL] window.__billiards 未导出');
    process.exit(1);
  }
  console.log('game.js 冒烟通过（__billiards 已导出）');
}

/* ---------- HTML ---------- */
let html = fs.readFileSync(htmlPath, 'utf8');
const nl = html.includes(NL) ? NL : '\n';
const setAttr = (needle, replacement, label) => {
  if (html.includes(replacement)) return;
  if (!html.includes(needle)) throw new Error('index.html 未找到：' + label);
  html = html.replace(needle, replacement);
};

setAttr('<p class="protocol-note">HTML 版只能用跨端联机；USB/热点/蓝牙需要 APK。</p>',
  '<p class="protocol-note" id="protocolNote">HTML 版只能用跨端联机；USB/热点/蓝牙需要 APK。</p>', 'protocolNote');

setAttr('<div><div class="eyebrow">LAN PLAY</div><h2>局域网联机</h2></div>',
  '<div><div class="eyebrow">LAN PLAY</div><h2 id="lanTitle">局域网联机</h2><div class="lan-proto" id="lanProtoName">主机 IP 直连</div></div>', 'lanTitle');


html = html.replace('<small>APK↔APK，经典蓝牙 RFCOMM</small>', '<small>经典蓝牙 RFCOMM，APK↔APK / APK↔EXE</small>');

// ADB 隧道：协议菜单项 + 面板
if (!html.includes('data-proto="adb"')) {
  html = html.replace('<button data-proto="bt">',
    '<button data-proto="adb"><b>USB-C ADB 隧道</b><small>数据线直连：EXE 用 adb 转发 127.0.0.1:8765</small></button>' + nl + '      <button data-proto="bt">');
}
if (!html.includes('id="adbModal"')) {
  const adbPanel = [
    '<div class="overlay" id="adbModal">',
    '  <div class="modal protocol-modal">',
    '    <div class="modal-head"><div><div class="eyebrow">USB TUNNEL</div><h2>ADB 隧道联机</h2></div><button class="x" data-close="adbModal">✕</button></div>',
    '    <div class="protocol-list">',
    '      <button id="adbHostBtn"><b>电脑开服（手机加入）</b><small>EXE 开服后 adb reverse，手机连 127.0.0.1:8765</small></button>',
    '      <button id="adbJoinBtn"><b>加入手机房间</b><small>手机开服后 adb forward，电脑连 127.0.0.1:8765</small></button>',
    '      <div class="bt-status" id="adbStatus">未检测</div>',
    '      <div class="field-row"><button class="ghost" id="adbRefresh">刷新状态</button></div>',
    '    </div>',
    '    <p class="protocol-note">需要电脑安装 Android Platform Tools（adb.exe）并在手机上开启「USB 调试」。数据走 USB 线，不经过 Wi-Fi。</p>',
    '  </div>',
    '</div>',
  ].join(nl);
  html = html.replace('<div class="overlay" id="btModal">', adbPanel + nl + nl + '<div class="overlay" id="btModal">');
}
fs.writeFileSync(htmlPath, html, 'utf8');
console.log('index.html patched');

/* ---------- CSS ---------- */
let css = fs.readFileSync(cssPath, 'utf8');
if (!css.includes('.lan-usb-info')) {
  const cnl = css.includes(NL) ? NL : '\n';
  const anchor = '.protocol-note{padding:8px 18px 14px;font-size:8px;color:#71857a;line-height:1.4}';
  if (!css.includes(anchor)) throw new Error('style.css 未找到 protocol-note');
  const add = [
    '.protocol-list button{position:relative}',
    '.protocol-list button b{display:flex;align-items:center;gap:6px}',
    '.protocol-list button .tag{margin-top:3px;font-size:7px;line-height:1.35;color:#c9a24a;opacity:.9}',
    '.protocol-list button.ok{border-color:rgba(94,214,150,.45)}',
    '.lan-proto{margin-top:2px;font-size:8px;letter-spacing:.06em;color:#7d938a;text-transform:uppercase}',
    '.lan-usb{padding:0 18px}',
    '.lan-usb-info{padding:8px 10px;border-radius:8px;background:rgba(255,255,255,.04);border:1px solid rgba(255,255,255,.07);font-size:8px;line-height:1.5;color:#8fa79b}',
  ].join(cnl);
  css = css.replace(anchor, add + cnl + anchor);
  fs.writeFileSync(cssPath, css, 'utf8');
  console.log('style.css patched');
}

/* ---------- 滚动条：细、暗、半透明（EXE/WebView2 默认亮灰滚动条太突兀） ---------- */
if (!css.includes('slim dark scrollbars')) {
  const cnl = css.includes(NL) ? NL : '\n';
  const sb = [
    '/* slim dark scrollbars */',
    '::-webkit-scrollbar{width:6px;height:6px}',
    '::-webkit-scrollbar-track{background:transparent}',
    '::-webkit-scrollbar-thumb{background:rgba(160,190,175,.22);border-radius:3px}',
    '::-webkit-scrollbar-thumb:hover{background:rgba(160,190,175,.38)}',
    '::-webkit-scrollbar-corner{background:transparent}',
    '*{scrollbar-width:thin;scrollbar-color:rgba(160,190,175,.26) transparent}',
  ].join(cnl);
  css += cnl + sb + cnl;
  fs.writeFileSync(cssPath, css, 'utf8');
  console.log('style.css 滚动条已加');
}