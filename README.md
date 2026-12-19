<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no,viewport-fit=cover">
<title>桌上足球 · 清台冰壶</title>
<link rel="stylesheet" href="style.css">
<link rel="stylesheet" href="foosball.css">
</head>
<body class="foosball-body">
<div class="overlay show game-select" id="fLobby">
  <div class="game-select-card"><div class="eyebrow">FOOSBALL</div><h1>桌上足球</h1><p>8 根球杆 · 左右移动 · 点击踢球 · 先到 5 球</p>
    <div class="game-cards" style="grid-template-columns:1fr 1fr">
      <button class="game-card" id="fStart"><b>开始对局</b><small>1P vs AI / 双人同机</small></button>
      <button class="game-card" id="fLobbySettings"><b>设置</b><small>内置菜单</small></button>
    </div>
    <div class="f-setup"><label>对局<select id="fMode"><option value="ai">1P vs AI</option><option value="pvp">双人同机</option></select></label><label>AI 难度<select id="fDifficulty"><option value="easy">休闲</option><option value="normal" selected>标准</option><option value="master">大师</option></select></label></div>
    <div class="game-select-foot"><button class="ghost" id="fBack">返回主菜单</button></div>
  </div>
</div>

<div id="foosballApp" class="app">
  <main class="stage" id="stage">
    <canvas id="fTable" width="1000" height="550"></canvas>
    <div class="stage-top"><div class="brand"><div class="logo-ball"><span>⚽</span></div><div class="brand-text"><h1>桌上足球</h1><span id="fModeTag">1P · FIRST TO 5</span></div></div>
      <div class="top-actions"><button class="icon-btn" id="fLobbyBtn">←</button><button class="icon-btn" id="fReset">↻</button></div></div>
  </main>
  <aside class="panel">
    <div class="panel-head"><span class="panel-kicker">FOOSBALL</span><span class="rule-tag" id="fRound">先到 5 球</span></div>
    <div class="scoreboard">
      <div class="pcard"><div class="pava" style="color:#e05a5a">红</div><div class="pmain"><div class="ptop"><b id="fTeam0">AI</b><span class="ptag solid">RED</span></div><div class="pballs"><span class="log-line">红队</span></div></div><div class="pnum"><b id="fScore0">0</b><small>球</small></div></div>
      <div class="pcard"><div class="pava" style="color:#5a9ae0">蓝</div><div class="pmain"><div class="ptop"><b id="fTeam1">你</b><span class="ptag stripe">BLUE</span></div><div class="pballs"><span class="log-line">蓝队</span></div></div><div class="pnum"><b id="fScore1">0</b><small>球</small></div></div>
    </div>
    <div class="match-box"><div class="match-line" id="fMatchLine">准备开球</div></div>
    <div class="log" id="fLog"></div>
    <div class="panel-foot"><button id="fReplay"><span>↻</span>重开</button><button id="fSettingsBtn"><span>⚙</span>设置</button></div>
  </aside>
</div>

<div class="overlay" id="fOverModal"><div class="modal over"><div class="over-emblem" id="fOverEmblem">🏆</div><div class="eyebrow">FOOSBALL · MATCH</div><h2 id="fOverTitle">VICTORY</h2><p id="fOverSub"></p><div class="over-score" id="fOverScore"></div><div class="modal-actions"><button class="ghost" id="fOverMenu">返回主菜单</button><button class="primary" id="fOverAgain">再来一局</button></div></div></div>

<div class="overlay" id="fSettingsModal"><div class="modal protocol-modal"><div class="modal-head"><div><div class="eyebrow">FOOSBALL</div><h2>桌上足球设置</h2></div><button class="x" data-fclose="fSettingsModal">✕</button></div>
<div class="settings-scroll"><div class="field-row"><label class="field"><span>对局</span><select id="fMode2"><option value="ai">1P vs AI</option><option value="pvp">双人同机</option></select></label><label class="field"><span>AI 难度</span><select id="fDifficulty2"><option value="easy">休闲</option><option value="normal" selected>标准</option><option value="master">大师</option></select></label></div><p class="fineprint">先到 5 球。1P 模式下你控制蓝队下方球杆，AI 控制红队上方球杆。</p></div>
<div class="modal-actions"><button class="ghost" id="fSettingsHome">返回主菜单</button><button class="ghost" data-fclose="fSettingsModal">关闭</button><button class="primary" id="fApply">应用并重开</button></div></div></div>
<script src="select-ui.js"></script>
<script src="foosball.js"></script>
</body>
</html>
