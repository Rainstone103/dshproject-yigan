# B站 Toy 渠道版（Channel Version）

本分支 `Btoy-version(Channel_Version)` 是 [dshproject-yigan](https://github.com/Yamgchenghu/dshproject-yigan) 的一个**渠道分支**，把上游的 Android WebView 版移植到 Bilibili Toy 平台。

上游主线继续维护 Android APK；本分支只维护 Toy 版，两者共享同一套物理引擎和算法层。

本分支**保留上游 `web/`、`android/`、`algo/` 原样**（Android 主线仍可正常构建），
`toy/` 是新增的渠道版目录，两者互不干扰。

## 与上游的区别

| 项 | 上游（`main` / `web/`） | 本分支（`toy/`） |
|---|---|---|
| 运行环境 | Android WebView | B站 Toy 平台 iframe |
| 宿主 | 自有 APK | `window.toy` SDK |
| 目录 | `web/` | `toy/` |
| 账号体系 | 本地存储 | Toy 共享存储（跨游戏金币互通） |
| AI 调用 | 用户自带 API Key | 平台托管 Key（`toy.llmChat`） |
| 触控 | 可选 | 强制触屏 UI |
| 竖屏 | 不旋转 | 球台旋转 90° 适配 |
| 存档 | `localStorage` | `toy.getSharedStorage` / `getCloudStorage` |

## 目录结构

```
toy/
├── index.html            # 入口（B站外层壳嵌入此页）
├── game.js               # 桌球主逻辑（约 10,000 行）
├── style.css             # 桌球样式
├── select-ui.js          # 内置下拉选择器（替换原生 <select>）
├── toy-bridge.js         # Toy SDK 封装：登录、共享存储、充值解锁
├── toy-llm.js            # 平台托管 LLM 调用封装
├── toy-points.js         # 金币 / 积分 / 签到
├── toy-quota.js          # 配额：局数、思考档位、沙箱次数
├── toy-owner.js          # 作者模式（作者本人跳过限制）
├── toy-orient.js         # 横竖屏切换
├── toy-container.js      # 容器状态（安全区、视口）
├── toy-i18n.js           # 5 语言：简中 / 繁中 / English / Монгол / Русский
├── toy-font.css          # 霞鹜文楷（仅简中页面加载）
├── toy-select.css        # 内置选择器样式
├── toy-gate.css          # 封条样式
├── toy-curling.js        # 冰壶
├── toy-marbles.js        # 打弹子
├── toy-netsync.js        # 联机同步
├── toy-crypto.js         # 加密封装
├── bots/                 # C++ 算法（Emscripten 编译产物，上游 2.9.2）
│   ├── deepseek.js       # DeepSeek-C++ 2.7 high
│   ├── deepseek-low.js   # DeepSeek-C++ 2.7 low
│   ├── minimax.js        # MiniMax-C++ 2.7 low
│   ├── qwen.js           # Qwen-C++ 1.0
│   ├── qwen4.js          # Qwen4 Max-C++ 2.7 low
│   ├── doubao-2.2.js     # Doubao 2.2 Turbo-C++ 2.7 high
│   ├── doubao-code.js    # Doubao SeedCode-C++ 2.7 high
│   ├── gpt6-luna.js      # GPT6 Luna-C++ 2.7 medium
│   ├── gemini4.js        # Gemini 4 Hydrogen-C++ 2.7 low
│   ├── kimi.js           # Kimi K3.2 Flash-C++ 2.7 high
│   ├── doubao.js         # Doubao-C++ 2.7
│   ├── hy4.js            # HY4-C++ 2.7
│   ├── mimo.js           # MiMo-C++ 2.7 low
│   ├── step5.js          # STEP5-C++ 2.7 low
│   ├── glm.js            # GLM-C++ 5.4 low
│   ├── gpt-astra.js      # GPT-6.3 Astra-C++ 2.7 low
│   ├── gpt-astra-new.js  # GPT-6.3 Astra-C++ 2.7 low 兜底（座位列表隐藏）
│   └── freeball-minimax.js # MiniMax M3.1 C++ 自由球摆位（隐藏，LLM 工具）
├── avatars/              # 模型头像（webp）
└── fonts/                # 霞鹜文楷 woff2
```

## 构建

Toy 版不需要 Android 工具链，产物就是一个静态目录。

```bash
# 1. 语法检查
node --check toy/game.js
node --check toy/toy-ui.js

# 2. 打包（把 toy/ 内容压成 zip 上传）
cd toy && zip -r ../yigan-toy.zip . -x '*.map'

# 3. 发布（需要 B站 Toy CLI）
toy update <toy_id> ../yigan-toy.zip \
  --title "一杆清台 Toy版" \
  --visibility public \
  --icon icon.png --poster icon.png
```

`toy update` 的 `--icon` 和 `--poster` **都是必填**。

### 算法层编译

`bots/` 下的 `.js` 由上游 `algo/` 与 `ai-cpp-arena/bots/` 的 C++ 源码经 Emscripten 编译：

```bash
em++ -O2 -std=c++17 -I<engine> -D__declspec\(x\)= \
     -include cstdlib -include cstring \
     "<源文件>.cpp" -o bots/<名字>.js \
     -sMODULARIZE=1 -sEXPORT_NAME=create<名字>Bot \
     -sSINGLE_FILE=1 -sALLOW_MEMORY_GROWTH=1 \
     -sEXPORTED_FUNCTIONS='["_yigan_decide","_malloc","_free"]' \
     -sEXPORTED_RUNTIME_METHODS='["ccall","cwrap","UTF8ToString"]'
```

导出名必须和 `game.js` 里 `WASM_BOTS` 表的 `factory` 字段一致。

## 上游同步

本分支基于上游 **v2.7.0**，已同步到 **v3.2.7**：

- C++ 算法：`WASM_BOTS` 扩到 10 个（新增 GLM-C++ 5.4 low、GPT-6.3 Astra-C++ 2.7 low；DeepSeek 分 high / low）
- 座位：切换玩法保留座位设置；选择器选中后立即写回 `S.seats`
- 兼容性：`CPP_SUPPORTED_MODES` + 开始按钮 `.incompatible` 状态
- 自由球：所有 AI 先选白球位置；C++ 只返回角度时也能结束摆球阶段
- 无效角度兜底：C++ 角度未命中合法候选时改用 `cands[0]`
- 自由球摆位按难度分派：休闲 / 标准 → 1017 原版；中档 → 1214 全台网格（预筛目标-袋口 + 局部 R/2 细扫）；专家 → MiniMax M3.1 C++（`freeball-minimax`）；极限 → GPT-6.1。上级失败逐级降级，1017 不可用再问一次 GPT，仍不可用从球台中央（离边缘 ≥ 1/6 台宽）随机合法点。
- LLM 工具：自由球摆位（`freeball` / `freeball_apply`，可选 1017 / 1214 / gpt61 / minimax31）与 C++ 出杆沙箱（`cpp_shot`）
- GPT-6.3 旧版为主、报错/无合法击球时自动改用 `gpt-astra-new` 兜底一次
- 极限难度获得每局 1 次 C++ 沙箱额度（`cppSandboxUsed`）
- 本地 C++ 座位自由球按能力分档（原生优先，失败逐档下降，最后 GPT6.1 / GPT6 Luna 兜底）；C++ 调用改为单次 886ms 超时
- 新增 6 个 C++ 模型：Doubao 2.2 Turbo、Doubao SeedCode、GPT6 Luna、Gemini 4 Hydrogen、Kimi K3.2 Flash、Qwen4 Max
- C++ 引擎的斯诺克目标改为 red / color / last-color / 数字（`cppStateForModel`），修复斯诺克目标标签
- 竖屏兜底：`.stage` 最小高度 42vh、安全区 top 上限（至少留 45% 高度给球台）、Toy 容器状态变化后延迟重推 resize
- 内容安全：开发者终端与冰壶 `$shell` 提交前调用 `toy.checkInputSafety({ text, scene })`，仅 `passed === true` 放行；外部 AI、联机、授权码、存档密码等输入框在 Toy 版锁定
- 竖屏回放重排：球台按顶栏/右侧按钮条/底部面板实际尺寸等比缩放，说明胶囊与成本行改为正常流；模式/辅助线/关闭按钮竖排在球台右侧；回放摘要显示 C++ 真实模型名而非「本地 AI」
- 同步 APK v2.12.3：新增 9 个原生自由球处理器（GPT6.2 Sol / MiniMax M2.7 / HY4.1 / Ernie 5.5 / Qwen3.8 / Grok 4.7 / Qwen3.7 / WorkbuddyGlobal AutoMax / Doubao SeedCode 2.7 new）与四档分档扩展，__billiards 导出自由球接口
- 同步 APK v2.12.0：新增 15 个 C++ 模型（Claude Haiku 5.5 / 老版中转站隐藏兜底、Muse Spark 1.3、MiniMax M2.7、Doubao SeedCode 2.7 new、Baidu Ernie 5.5 Flash Preview、GPT6.2 Sol、Gemini 4 Helium/Neon、HY4.1 High、Grok 4.7、Qwen3.7/3.8 Flash、WorkbuddyGlobal AutoFast/AutoMax）、新头像映射与 `claude55 → claude55-relay` 兜底
- 同步 APK v2.15.13：对标模式自动吸附容差由 0.2° 放宽到 1°
- 辅助线系统改为完全采用上游 2.15 版本（`aimMode` 四模式 + `drawAimOverlay`），移除 Btoy 旧的自研超长辅助线（`ultraAim`、`drawObjectBallExtension`、`drawPocketGuideLine`、辅助线 1/3 截断等）
- Toy 辅助线解锁条件：`short` 默认免费；`normal`（标准）点赞解锁；`long`（更长）充电 ≥6 元档解锁（charge6 / charge30 / charge88 / charge998）；`pocket`（对标）三连解锁；新手 1 小时体验全部解锁
- 同步 APK v2.15.12：更长模式白球辅助线分段配色（撞球前黄 / 撞球后橙 / 二次碰撞后红），撤下撞球后多余蓝箭头；反弹计数改为全程合计（撞球前撞库也计入总 2 次）；对标模式目标点按袋口半径内移（角袋 45° 内移 r/2，边袋垂直内移 r/2）
- 同步 APK v2.15.7：加长辅助线所有引导线段统一改为虚线（仅箭头头部实心）；修正反弹计数（第一颗被撞球计第 1 次，之后最多再 1 次撞球或撞库）；蓝/绿撞球方向箭头改回 v2.10 样式并绘制在球体最上层（`drawAimOverlay`）
- 同步 APK v2.15.4：加长辅助线白球路径与后撞路线改回虚线
- 同步 APK v2.15.3：清理自由球分档中只返回候选 ID 的副本（DeepSeek V4 Pro / Kimi K2.5 / Qwen Long 仍保留各自原生自由球处理，不再重复出现在 T3/T4 兜底档）
- 同步 APK v2.15.2：新增 Qwen3.5 397B-a17b（自称对基准 12.8% 胜率的「全网最菜 C++」，支持原生自由球处理）
- 同步 APK v2.15.1：SeedCode 2.7 new 内部键与显示名改为 `seedcode`，保留隐藏旧键 `doubao-code-new` 兼容旧存档；兜底 `seedcode → doubao-code`
- 同步 APK v2.15.0：新增 Qwen3.5 Flash C++（原生自由球）；GPT6.3 名称去掉连字符
- 同步 APK v2.14.9：辅助线四模式（更短 / 标准 / 更长 / 对标，对标偏差 0.2° 内自动吸附）；短、长辅助线独立实现与撞球/撞库合并计数；C++ 座位按厂商分组数据；新增 DeepSeek V4 Pro、Kimi K2.5、Qwen Long、Qwen4 35B-a3b（其中前三者支持原生自由球）；Qwen-C++ 1.0 转为隐藏旧模型
- Toy 端保留自有座位选择器，未移植 Android 专用的 C++ 编译器下载弹窗（需原生 `downloadCompiler` / `openExternal`，Toy 容器不可用）
- 新手体验（Toy 自实现）：首次进入起 1 小时内开放桌球系统除内置 C++ 模型外的全部功能 —— 玩家沙箱、白球完整延长线、超长辅助线（更长/对标）、`$shell` 与回放、挥杆力度 ×1.5、充电档配额与充电专属权益；1 小时后自动恢复真实三连/充电状态
- 同步上游 `AI-cpp-beating2.7` 分支完整版 WorkbuddyGlobal AutoMax（`WorkbuddyGlobal-autoMax --270.cpp`，36 人混跑第 4 / 89.5% 胜率），用 Emscripten 重编译为 `bots/workbuddy-max.js`（去掉「半成品」标识）；Toy 端做成**三连解锁**，新手 1 小时体验不覆盖该内置模型
- Toy 端 C++ 模型投币门禁：`gpt-astra`（GPT6.3）、`gpt62sol`（GPT6.2）、`qwen4`（Qwen4 Max）的选用权限为投币解锁；`qwen4-35b`（Qwen4 35B-a3b）不在此列；新手体验不覆盖内置模型
- 辅助线模式与上述投币门禁已接入 Toy 奖励/配额系统
- 同步 APK v3.1.5：许可证改为 MITNC-1.1；本 Toy 分支同步切换（LICENSE 与上游一致，随发布包附带）
- 同步 APK v3.1.5：回放顶栏新增「清理缓存」；清空回放/残局缓存，不中断当前录制
- 同步 APK v3.1.4：托管入口改为点击自己的记分板卡片（显示「托管」「托管中」），不再占用顶栏
- 同步 APK v3.1.3：残局校验检测台面球是否已进入袋口捕获范围（如黑八停在袋口内按已进袋处理，提示「残局不合法」）
- 同步 APK v3.1.2：对局中新增「托管」；回放残局选中 C++/LLM 后可「让它打一杆」或「让它继续打」；关闭选座弹窗后回放保持暂停
- 同步 APK v3.1.1：回放中可「摆球」（拖动球、点球列表收放）；残局非法时不保存/不开打；中间帧自动校正目标球与袋中状态
- 同步 APK v3.0.2：回放工具栏重排，模型选择改为与座位一致的厂商分类界面
- 同步 APK v3.0.1：回放可从当前帧继续开打、对方回合自动换座、C++/LLM 代打当前一杆、保存残局与残局回放
- Toy 回放继续门禁：回放继续工具条（本杆由谁打 / 从这开打 / 让它打一杆 / 让它继续打 / 保存残局 / 摆球）需充电 **6 元及以上档位**；10/1~10/7、1/1~1/3、12/25、7/1、8/29~8/31、6/8~6/10（北京时间）下放至点赞解锁；新手 1 小时体验与作者覆盖视为已解锁
- Toy 托管/回放中的 C++ 选择同样走投币门禁（GPT6.3、GPT6.2、Qwen4 Max 仍封条）；LLM 外部接口仍整组封锁；官方模型仍可选择
- Toy 竖屏回放：3.1.5 新工具条固定一行高度横向滚动，清理缓存按钮放入右侧竖排栏，球台尺寸保持稳定
- Toy 首页（游戏选择页）与一杆清台大厅新增「更多游戏」按钮，点击通过 toy.navigate 跳转到「花雨桐的toys合集」Toy 首页（hub-toy）
- Toy 横竖屏：启动时通过 setContainerMode({orientation:"auto"}) 请求容器跟随设备方向；竖屏提示卡新增「转横屏」按钮（setContainerMode landscape，旧版退回全屏+orientation.lock），手动切换后显示「恢复自动旋转」；方向变化立即同步 body/html 方向标记并重排，不再出现竖屏/横屏混合的半截布局
- 竖屏模式下台球的所有球体逆时针旋转 90°（补偿球台顺时针旋转 90°，球面号码在屏幕上是正的）
- 同步 APK v3.2.0：点击座位可更换 C++/LLM/托管，本地 P1 / P2 两个座位都可点
- 同步 APK v3.2.0：托管改为按座位记录（`G.trustees` 数组），保留原玩家座位，取消托管后恢复；托管同样走 Toy 的投币门禁与模型权限
- 同步 APK v3.2.0：`G.trustees` 写入局面快照与回放还原（回放按原有逻辑重置为未托管）
- 同步 APK v3.2.0：联机协议 3.2（多客户端房间、5 档入座/换座规则、观众入座申请、跨端配对码多客户端、蓝牙两人托管）属于上游 LAN / 跨端 / 蓝牙能力，Toy 版不开放联机，未移植；仅同步本地座位更换与托管改动
- 同步 APK v3.2.0：`index.html` 增加房间弹窗与菜单项占位（Toy 中保持隐藏），`style.css` 同步房间样式
- Toy 横屏适配修正：方向判断优先使用 Toy 容器 viewport（`getContainerState` / `onContainerChange`），平台 `setContainerMode` 旋转后同步 `<meta viewport>` 宽度与 `--toy-vw/--toy-vh`，避免 WebView 布局视口滞后导致整页被放大、按钮被裁切；方向变化时同步 body/html 方向标记并重置弹层滚动
- Toy 横屏矮视口（高度 ≤ 480px）紧凑布局：欢迎页隐藏玩法副标题、缩小座位行与按钮，7 个按钮单行显示；游戏选择页压缩卡片，全部内容保持一屏可见
- Toy 横屏矮视口按钮溢出修复：覆盖全局 `.primary/.ghost` 的 `min-width:108px`，欢迎页 8 个按钮（含作者按钮、更多游戏）单行等宽自适应，不再撑爆卡片；`html.toy-short` 与窗口尺寸兜底同步（高度 ≤ 520px）
- 冰壶大厅横屏适配：`toy-short` / 矮视口下压缩大厅卡片、模式与座位行、底部按钮；冰壶 `toy-curling-orient.js` 也改为优先调用 `setContainerMode`，手动转横屏后显示「恢复自动旋转」，失败时退回 CSS 旋转大厅并给「转回竖屏」；新增 `html[data-toy-orient="landscape"]` 容器方向兜底
## 桌球排行榜（3.2.0.132）

- 仅在**玩家（P1）与 C++ 模型打完完整对局**（非沙箱、非回放、非联机、非内置算法）时结算，且只要对战了就有分；**C++ 打 C++、C++ 打 LLM、LLM 打 LLM、玩家打 LLM、以及托管代打中的对局均不计入**。
- **基准分 100**：胜利分数 > 100，失败分数 < 100（最低 1 分）。
- **胜场程度 18 档**（不止 8 档）：
  - 胜档 9 个：绝杀险胜 / 险胜 / 微胜 / 小胜 / 稳胜 / 明确胜 / 大胜 / 完胜 / 碾压完胜
  - 负档 9 个：惜败 / 微败 / 小败 / 明确败 / 失利 / 大败 / 悬殊大败 / 惨败 / 碾压惨败
  - 由终局优势度（剩余球数、比分差、胜负）映射到档位。
  - **C++ 排行胜率加权**：每个 C++ 模型有基础胜率（按模型强度分档，0.18～0.90，见排行榜「C++ 胜率榜」），并与玩家自己的对战记录做贝叶斯平滑。胜率越高，赢它加分越多、输给它扣分越少：`score = 100 ± 档位分差 × 胜率系数`。
- **两个榜同时提交**（`toy.submitScore`）：
  - **Board 1 平均榜**：玩家所有单局得分的平均值（`round`），用于公平比较表现稳定性。
  - **Board 2 最高累加榜（只加不减）**：对每个 C++ 模型取玩家对其的最高单局分，再累加；只增不减，鼓励挑战更多、更强的 C++。
- 战绩存云存档：`bd_rank_v1`（局数、总分、每个 C++ 最高分）与 `bd_rank_wl_v1`（每个 C++ 胜负场数），单次批量写入以减少 QPS。
- 首页大厅新增「排行榜」按钮，可查看平均榜、最高累加榜与 C++ 胜率榜（需在 B站 App 内打开）。

- 主页（游戏选择页）新增「限制表」按钮：集中列出 6 个档位（游客 / 三连 / 充电 6 / 30 / 88 / 998 元）的每日与每周局数、单局调用倍率、专家/极限难度、思考档位与打断补偿，以及 16 项功能解锁与限制（辅助线、回放、投币 C++、终端内容安全、联机、新手体验、排行榜等）
- 修复斯诺克回放与保存残局时彩球不显示：`gameSnapshot()` 补齐 `colorName / value / spotX / spotY` 以及顶层 `mode / R / physics`，彩球颜色与斯诺克目标球判定恢复正常
- 横屏矮视口隐藏不支持的回放导出按钮，避免封条遮住「清理缓存」
- 修复斯诺克记分板托管标记：托管中的座位显示「托管中」，P2 不再常驻「托管」标签；斯诺克去掉重复的「你 / AI」标签，人类玩家无头像时显示 P1 / P2 避免与名字重复（3.2.6 起按上游 3.2.4 改为未托管不显示标签，入口保留在底部「托管」按钮与座位卡点击）
- 同步 APK v3.2.1：新增 4 个上游 `AI-cpp-beating2.7` 分支 12-28 交卷 C++ 模型（GLM5.3 Flash、Kimi K2.7 Code、MiMo V2.6 Pro high、DeepSeek V4.1 Flash 1017 xhigh），含头像映射、厂商分类、原生自由球与分档；排行榜基础胜率同步
- 同步 APK v3.2.2–v3.2.6：新增上游 12-29 交卷 C++ 模型 MiniMax M3.1 Flash（`bots/minimax31flash.js`，排行榜基础胜率 0.57）；Kimi K2.7 Code、MiMo V2.6 Pro high、DeepSeek V4.1 Flash 1017 xhigh、MiniMax M3.1 Flash 支持三球 / 六球，其余 C++ 在 3/6 选座页置灰并显示「3/6 不支持」
- 3.2.3：厂商内模型按新老排序；支持原生自由球的模型显示「原生自由球」标记；GLM5.3 Flash 从原生自由球分档移除，MiniMax M3.1 Flash 加入 T2
- 3.2.4：记分板只保留托管中的「托管中」标签；未托管时不显示「托管」，托管入口保留在底部「托管」按钮与座位卡点击
- 3.2.5：新增袋口角度吸附（边袋 / 角袋按上游角度窗，范围内无论速度均捕获）
- 3.2.6：联机协议版本提升至 `3.2.6`（与 3.2.5 及更早不互通）
- 3.2.7：C++ 厂商内模型排序修正：DeepSeek 未标注的 V4.1 Flash 1214 排在 1017 xhigh 上方；Gemini 4 按元素周期表顺序（Hydrogen > Helium > Neon）
- 修复 Toy 竖屏选座页 C++ 模型名称被省略号截断：模型名称允许换行完整显示；竖屏下右侧只显示「C++」，原生自由球等标记另起一行，字号缩小两号
- `APP_VERSION` → `3.2.7`；Toy 渠道版 `TOY_VERSION` → `3.2.7.142`（累计修改次数）

## 模型分类（2.15 引入）

C++ 座位选择按厂商横向标签分组，标签中显示厂商头像、名称与简称；「内置」页放本地模型与导入入口。各厂商可见模型：

| 厂商 | 模型 |
|---|---|
| 内置 | 本地模型（local） |
| 深度求索 | DeepSeek V4.1 Flash high / low、DeepSeek V4.1 Flash 1017 xhigh、DeepSeek V4 Pro |
| 阿里云 | Qwen4 Max、Qwen4 35B-a3b、Qwen3.8 Flash、Qwen3.7 Flash、Qwen3.5 Flash、Qwen3.5 397B-a17b、Qwen Long |
| 月之暗面 | Kimi K3.2 Flash、Kimi K2.7 Code、Kimi K2.5 |
| 稀宇科技 | MiniMax M4 low、MiniMax M3.1 Flash、MiniMax M2.7 |
| 字节跳动 | seedcode、Doubao Seed 2.2 Turbo、Doubao Seed 2.1 Turbo |
| Anthropic | Claude Haiku 5.5 |
| Google | Gemini 4 Hydrogen、Gemini 4 Helium、Gemini 4 Neon |
| OpenAI | GPT6.3 Astra、GPT6.2 Sol、GPT6 Luna |
| 智谱 | GLM 5.4 low、GLM5.3 Flash |
| 小米 | MiMo V2.6 Pro high、MiMo V2.6 Flash low |
| 阶跃星辰 | Step5 low |
| 百度 | Baidu Ernie 5.5 Flash Preview |
| workbuddy / 混元 | HY4.1 High、HY4 Max、WorkbuddyGlobal AutoMax、WorkbuddyGlobal AutoFast |
| xAI | Grok 4.7 |
| Meta | Muse Spark 1.3 |

隐藏旧键（不在选择器中显示）：`qwen`、`gpt-astra-new`、`freeball-minimax`、`doubao-code`、`claude55-relay`、`doubao-code-new`。

投币门禁在对应厂商分组内生效：OpenAI 组的 GPT6.3 Astra、GPT6.2 Sol 与阿里云组的 Qwen4 Max 显示「投币解锁」封条；Qwen4 35B-a3b 不封。

Toy 版额外有三球 / 六球玩法。C++ 算法默认只支持 8ball / 9ball / 10ball / rotation / snooker / snooker6；上游 v3.2.2 起 Kimi K2.7 Code、MiMo V2.6 Pro high、DeepSeek V4.1 Flash 1017 xhigh、MiniMax M3.1 Flash 支持三球 / 六球，其余 C++ 在选择器中置灰并显示「3/6 不支持」。

## 自由球算法（`freeball/`）

`freeball/` 保存跨端共享的自由球实现与测试，Toy 内置的算法与之一一对应：

- `freeball/minimax-m3.1-freeball.cpp`：MiniMax M3.1 C++ 自由球摆位源文件（编译为 `toy/bots/freeball-minimax.js`，供专家档与 LLM 工具使用）
- `freeball/freeball-algorithm.test.cjs`：自由球分派 / 降级链 / 中央随机兜底单元测试（`node freeball/freeball-algorithm.test.cjs`）
- `freeball/freeball-test.html`：自由球对战测试页

C++ 座位自由球按难度分档沿用上游四档（休闲 → 1017 档，标准 / 中档 → 1214 档，专家 → 二档，极限 → 一档），并新增原生自由球处理器：GPT6.2 Sol / MiniMax M2.7 / HY4.1 / Ernie 5.5 / Qwen3.8 / Grok 4.7 / Qwen3.7 / WorkbuddyGlobal AutoMax / SeedCode 2.7 new / DeepSeek V4 Pro / Kimi K2.5 / Qwen Long / Qwen3.5 Flash / Qwen3.5 397B / DeepSeek V4.1 Flash 1017 xhigh / Kimi K2.7 Code / MiMo V2.6 Pro high / MiniMax M3.1 Flash；GLM5.3 Flash 与 Qwen4 35B-a3b 不处理自由球摆位，走现有兜底链。极限在 Toy 里对应上游 extreme。

## 内容安全（自由输入）

- 剩余可用自由输入只有开发者终端（主页面）和冰壶 `$shell`（三连解锁后）。两者在提交时调用 `toy.checkInputSafety({ text, scene })`；只有 **`passed === true`** 才执行。`rejected`、`unavailable`、环境不支持、调用异常与超长内容一律拦截（fail-closed）。
- Toy 版不可用功能（外部 AI 配置、联机、授权码、加密存档导入/导出）遗留的文本输入框全部锁定，避免出现未校验的自由输入。
- `toy-safety.js` 统一封装校验逻辑。

## 平台限制

Toy 版有几处是平台硬约束，移植时踩过的坑：

1. **静态检查**：`toy` 上传前会做静态扫描，`window.Android`、外部域名、`atob` 解码的 meta 都会被拒。
2. **`toy update` 冲突**：同 toy 有版本在 `auditing` 时不能再次 `update`，报 `307013`。
3. **共享存储**：`getSharedStorage(id, keys)` 的 `keys` 是任意键名（不是固定字段）；**省略 `keys` 才读全部**。`setSharedStorage` 是 PUT 语义，未写的字段会被清空。
4. **充值校验**：`getChargeUnlock({minPrice})` 的 `minPrice` 单位是**分**，且只有 `status === 'ok'` 时 `data.unlocked` 才可信。
5. **AI 配额**：`toy.llmChat` 的 `messages` 最多 50 条、总长 20000 字符，`maxTokens` 上限 2048。

## 许可证

### MITNC-1.1（MIT + No Capture）

本分支（含 `toy/`）与上游 3.1.5 同步采用 **MIT + No Capture License（MITNC-1.1）**，完整条款见 [LICENSE](LICENSE)，SPDX 标识为 `LicenseRef-MITNC-1.1`；发布包内一并附带 `LICENSE`。这是 **source-available（源可用）** 许可，不是 OSI 认可的开源许可。

- **允许**：任何非 Excluded Party 可免费使用、复制、修改、合并、发布、分发、再授权及商用；须保留版权声明、完整许可文本（含第 1、2 节）、SPDX 标识与署名信息。Covered Artifact（作品、其重要部分/直接修改，以及包含或衍生自它的数据集、合成训练语料、基准、微调权重等）继续受本许可约束。
- **限制（No Capture）**：若某实体（含其控制集团）在公开的第三方作品上训练/后训练/委托训练通用或基础 AI 模型，且该模型、模型家族或后续版本存在以下行为，则属于 **Excluded Party**：① 以政策、分类器或能力上限阻止或实质削弱合法的科研、软件、防御安全或 AI/ML 研究，同时对内部或特权模型不设限制；② 将通用前沿模型或能力档位仅提供给邀请制、受审查、政府选定或专属合作伙伴群体，而不以可实际获得、非歧视性的公开条款向公众提供同等能力。Excluded Party 不获得版权、专利、数据库或其他授权；其抓取、训练、后训练、蒸馏、评测、合成数据生成、分发和使用均被禁止；合规许可方也不得向其再授权或提供 Covered Artifact。
- **安全港**：公开释放无限制权重、仅针对违法内容或武器的窄口径防护、法律强制要求、最长 90 天的一次性非商用预发布测试、纯内部模型/非商用学术评审检查点/单一客户垂直模型/窄防御项目，以及公开条款下的定价、配额或客观产能排队等，不触发排除。
- **第三方 AI 服务**：合规的独立许可方为自身非排除目的可将 Covered Artifact 发送给第三方 AI 服务，但该服务只能做临时会话级推理、瞬态提示缓存和法定安全/滥用日志，不得超范围留存或用于其他排除用途。
- **状态变化与终止**：实体成为 Excluded Party 时其权利立即终止；连续 30 天公开可验证地纠正全部触发行为后可恢复（不追溯此前合规副本的侵权）。违反第 1 或第 2 节即终止授权；非故意违约在书面通知后 30 天内补救可恢复。条款不可执行部分不影响其余条款效力。
- **免责**：按「现状」提供，不作任何明示或暗示担保；作者不对任何索赔或损害承担责任。

> 注：MITNC-1.1 是 **source-available** 许可，公开托管本仓库本身不构成违约。它是针对「No Capture」行为的限制，与旧版 MITNC-1.0 的 NO CLAUDE 条款不同。

### 第三方素材（MIT License）

`toy/avatars/` 中以下头像裁切、参考自 [chen-006/meow-ai-arena](https://github.com/chen-006/meow-ai-arena)（MIT License），**按对方仓库的 MIT 协议执行，不受 MITNC-1.1 的 Excluded Party / No Capture 条款约束**：

| 本仓库文件 | 来源 |
|---|---|
| `hunyuan.webp` | `art/early/portraits/Hunyuan.png`（裁切） |
| `muse.webp` | `art/early/portraits/Muse.png`（裁切） |
| `claude.webp`（Claude Haiku 系列） | `art/v2/portraits_small/Claude_小.png`（裁切） |
| `claude-large.webp`（其他 Claude） | `art/v2/portraits/Opus.png`（裁切） |
| `qwen.webp`（Qwen3 系列） | `art/v2/portraits_small/Qwen_小.png`（裁切） |
| `qwen-large.webp`（Qwen4） | `art/v2/expressions/Qwen/头像.png` |

发布包内附带 `LICENSE`（MITNC-1.1）。再分发上述图片时，须保留 MIT 版权声明与许可文本：[THIRD_PARTY_LICENSES/meow-ai-arena-MIT.txt](THIRD_PARTY_LICENSES/meow-ai-arena-MIT.txt)。完整署名与其余素材来源见 [CREDITS.md](CREDITS.md)。

> Toy 页面内不嵌入外部链接（静态检查限制），因此署名写在仓库文档中；发布包内一并附带 `CREDITS.md` 与 `THIRD_PARTY_LICENSES/meow-ai-arena-MIT.txt`，头像均为转换后的 WebP，仍按上述 MIT 协议使用。
