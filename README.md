# 清台冰壶

一个基于 Android WebView + HTML5 Canvas 的 2D 物理游戏合集。  
应用包名：`com.dsh.billiards`  
当前版本：**3.2.7**（versionCode 219）  
Android：minSdk 24 / targetSdk 34

## 游戏

| 游戏 | 内容 |
|---|---|
| **一杆清台** | 经典八球、九球、十球、三球、六球、轮转追分、斯诺克、6 红球斯诺克 |
| **冰壶对决** | 4 局；双球 8 壶、单球 8 壶、双球 32 壶、单球 32 壶、单球 64 壶；按离圆心距离计分 |
| **打弹子** | 出圈、五洞进洞；2~4 人；每局 9 颗；保留弹珠可被撞击 |
| **桌上足球** | 8 根红蓝交错球杆；多指触控；上下滑动松手踢球；先到 5 球 |

## 主要功能

- **桌球**
  - 真实碰撞物理、瞄准辅助线、力度控制、微调旋钮。
  - 单机 / 本地算法 / LLM / 联机。
  - 模型头像、难度对应沙箱次数、思考强度参数。
  - 回放、导出、导入、沙箱、内置 Shell。
  - 难度：休闲 0 / 标准 1 / 中档 3 / 专家 5 / 极限 8 / 破限 12 / 究极 20 次普通沙箱。
  - 高级沙箱：模拟一整回合连续出杆，单次最多 255 杆；回放按每一杆拆分并逐杆换色；极限 1 / 破限 2 / 究极 5 次；每次调用只消耗 1 次高级 + 1 次普通（与模拟杆数无关）。AI 可指定从第几步续跑。
  - 沙箱结果附加：目标球是否落袋、其他合法球是否落袋、是否犯规，犯规时提醒 AI 改正。
  - LLM API Token 计数器：优先使用 API 返回的 usage，缺失时本地估算。
  - Token 计价器：官方模型内置 CNY/USD 参考价（每百万 Token），可自定义模型匹配、输入/输出/缓存价格与任意币种；统计累计并保留在 API 调用详情中。
  - 回放显示从开局到当前正式击球（或当前沙箱杆）的累计费用，使用录制时已保存的价格。
  - 每个 AI 玩家槽右下角用小号字显示该模型本局累计费用；回放面板右下角用液态玻璃样式显示 `>A座 本局￥0.060` / ` B座 本局￥0.012`，箭头表示当前操作者，币种按回放录制时的对局币种；没有调用过 API 的一方不显示费用：CNY 保留 3 位小数，USD 保留 4 位；默认绿色，>0.06 CNY 橙色，>0.1 CNY 红色，低于最小精度显示 `<0.001`/`<0.0001` 并用天蓝色。
- **冰壶**
  - 桌球同款界面、拉杆、微调、计分板、日志。
  - 模型座位、难度、思考强度、沙箱日志。
  - 更换模式不会重置座位选择。
  - 内置 C++ 算法仅兼容 8/9/10 球、轮转、斯诺克、6 红球；3 球/6 球模式选择 C++ 时开始按钮变灰并提示。
  - GPT6.3 旧版为主，旧版报错/非法角度时自动使用新版兜底一次。
  - LLM 可调用自由球算法：DeepSeek 1017 / DeepSeek 1214 / GPT-6.1 / MiniMax M3.1 C++；C++ 返回坐标后由 LLM 确认应用。
  - 本地 C++ 座位自由球按难度分档：破限/究极→一档 GPT6 Luna / GPT6.1 / Qwen4 Max / GPT6.2 Sol / MiniMax M3.1 / HY4.1；专家/极限→二档 Gemini 4 Hydrogen / Kimi K3.2 Flash / Ernie 5.5 / WorkbuddyGlobal AutoMax / MiniMax M2.7；标准/中档→三档 DeepSeek 1214 / Qwen3.8 Flash / seedcode；休闲→四档 Doubao 2.2 Turbo / DeepSeek 1017 / Grok 4.7 / Qwen3.7 Flash。档内随机，失败逐档下降；全部失败后兜底 I GPT6.1、兜底 II GPT6 Luna。C++ 座位自带原生自由球处理时优先用原生。新增原生自由球处理器按对拔高基准自动划档（≥75% 一档、55–75% 二档、20–55% 三档、<20% 四档）；WorkbuddyGlobal AutoMax 手动归二档，SeedCode 2.7 new 放三档。
  - 超时：C++ 出杆 886ms/次；随机算法自由球 256ms/次；原生自由球 886ms/次。
  - 修正 C++ 斯诺克目标字段：传给 C++ 的 target 使用 red / color / last-color / 球分值，LLM 仍使用中文标签，避免 GPT6.3 等在斯诺克中反复输出 0°。
  - 本地 JS 座位仍按原难度分派自由球；LLM 自由球工具仍显式选择算法，不自动降级。
  - LLM 可调用 GPT6.3 C++ 出杆沙箱；究极每局5次、破限2次、极限1次；成功推演才扣普通沙箱和每局 C++ 次数。LLM 工具调用不自动降级。
  - 内置 C++ 算法（WASM）：DeepSeek 2.7 high/low、MiniMax 2.7 low/M2.7、Doubao 2.7/2.2/SeedCode/SeedCode 2.7 new、HY4 2.7、MiMo 2.7 low、STEP5 2.7 low、GLM 5.4 low、GPT6.3 Astra 2.7 low、GPT6 Luna、Gemini 4 Hydrogen、Kimi K3.2 Flash、Qwen4 Max、Claude Haiku 5.5（新版主用，跨版本老版中转站隐藏兜底）、Muse Spark 1.3、Baidu Ernie 5.5 Flash Preview、GPT6.2 Sol、Gemini 4 Helium/Neon、HY4.1 High；Qwen-C++ 1.0（旧版保留）。
  - PeerJS / 蓝牙 / 同 WiFi / 安卓热点。
- **打弹子**
  - PeerJS / WiFi 联机。
  - P1~P4 座位、LLM 模型、难度、思考强度。
- **桌上足球**
  - 1P vs AI / 双人同机。
  - 多指同时控制多根球杆。
  - 上下滑动蓄力，松手按滑动速度踢球；球杆和小人带惯性。
- **通用**
  - 所有 `com.dsh.*` 应用使用统一签名密钥。
  - 内建选择菜单，不使用原生下拉弹窗。
  - 4 个游戏都有座位选择。
  - 支持横屏与竖屏。

## 存档位置

台球的业务存档全部写到应用专属外置目录：

```text
/sdcard/Android/data/com.dsh.billiards/files/清台冰壶-data.json
```

回放目录：

```text
/sdcard/Android/data/com.dsh.billiards/files/reviews/
```

旧版本存档会自动迁移：

- `/sdcard/Download/DSH-Go/清台冰壶-data.json`
- `/data/data/com.dsh.billiards` 内的 SharedPreferences / WebView localStorage

迁移完成后清空旧的业务数据。WebView 引擎自身的缓存仍由 Android 系统管理。

## 项目结构

```text
web/
  index.html        桌球主界面
  game.js           桌球规则、AI、联机、设置
  curling.*         冰壶
  marbles.*         打弹子
  foosball.*        桌上足球
  select-ui.js      内置选择菜单
  avatars/          模型头像
android/
  AndroidManifest.xml
  src/com/dsh/billiards/MainActivity.java
build.sh            APK 构建与签名脚本
tools/
  dsh-unified.keystore  统一签名私钥（已按项目要求公开）
  DSH-UNIFIED-SIGNING.md
```

## 构建

依赖 Android SDK、`aapt2`、`javac`、`d8`、`apksigner`：

```bash
./build.sh
```

产物：

```text
dist/一杆清台-v3.2.7.apk
```

脚本默认使用：

```text
tools/dsh-unified.keystore
alias: dsh
password: dsh2026
```

统一证书 SHA-256：

```text
9e86959a0847f1a2ae9f6a3e4ffe8f3cde08d5c6ea1a83923c163f167565bfa3
```

## 网页版

HTML 分支：`html_version`  
仓库：<https://github.com/Rainstone103/dshproject-yigan>  
GitHub Pages：<https://rainstone103.github.io/dshproject-yigan/>

## 升级说明

由于所有 `com.dsh.*` 应用已经统一签名，之后更新只需：

```bash
adb install -r -d <新版本.apk>
```

如果从旧签名版本升级，需要先 `pm uninstall -k <包名>` 再安装。`-k` 会尽量保留数据，实际是否保留取决于 Android 版本。

## License

本项目采用 [MITNC-1.1（MIT + No Capture License）](https://github.com/the-shop/mitnc)（SPDX：`LicenseRef-MITNC-1.1`，source-available，非 OSI 开源许可）。完整条款见 [LICENSE](LICENSE)。


## Token 价目来源（2026-12-20 校准）

官方预设价每百万 Token；**有官方 CNY 标价时优先用官方 CNY**，其余 USD→CNY 按 **7:1** 折算；DeepSeek 按北京时间工作日 9:00–12:00、14:00–18:00 为高峰价，其余为空闲半价。厂商会调整价格，实际扣费以账单为准。

- DeepSeek：<https://api-docs.deepseek.com/zh-cn/quick_start/pricing>
- OpenAI：<https://openai.com/zh-Hans-CN/api-fast-mode/>（标准价）
- Anthropic：<https://platform.claude.com/docs/zh-CN/about-claude/pricing>
- Google Gemini：<https://cloud.google.com/model-garden/pricing>、<https://blog.google/innovation-and-ai/models-and-research/gemini-models/3-8-flash-and-3-8-flash-cyber/>
- 智谱：<https://open.bigmodel.cn/pricing>、<https://docs.bigmodel.cn/cn/guide/start/pricing>、<https://docs.z.ai/guides/overview/pricing>
- 阿里云百炼：<https://help.aliyun.com/zh/model-studio/qwen3-8-flash>、<https://help.aliyun.com/zh/model-studio/qwen3-8-max>
- 火山方舟：<https://docs.volcengine.com/docs/82379/1544106>
- Kimi：<https://www.kimi.com/resources/kimi-k3-pricing>、<https://www.kimi.com/membership/pricing?tab=api>
- StepFun：<https://platform.stepfun.com/docs/zh/guides/pricing/details>
- MiMo：<https://mimo.mi.com/models/zh-CN/mimo-v2.6-flash>
- 其他对照：<https://models.dev/api.json>
- DSH 计价插件参考：<https://github.com/vitas/dsh-model-pricing>

## 形象署名

角色形象设计参考：小叶子XIYZ（B站）；美术和制作：喵了个猫了个咪了个猫。

部分头像裁切、参考自 [chen-006/meow-ai-arena](https://github.com/chen-006/meow-ai-arena)（MIT License）。明细见 [CREDITS.md](CREDITS.md)，许可文本见 [THIRD_PARTY_LICENSES/meow-ai-arena-MIT.txt](THIRD_PARTY_LICENSES/meow-ai-arena-MIT.txt)。

## 辅助线与 C++ 模型选择

- 辅助线模式：更短（只显示球台宽度 1/8）、标准、更长（未撞球时显示两次库边反射；撞球后沿白球偏转方向继续显示两次库边反射；第二次撞球显示绿线表示第二颗球移动方向）、对标（目标球中心指向最近袋口；与进洞方向偏差 0.2° 内自动吸附）。
- 微调旋钮支持 ±10800°。
- C++ 座位选择按厂商横向滚动分组；厂商条保留滚动位置。最左「内置」页包含「自定义 cpp/so/wasm」「内置算法」以及导入 cpp / wasm / .so 三个入口。混元与 Workbuddy 归在 workbuddy 同一组。

- Qwen-C++ 1.0 已从可选 C++ 模型中撤下。

- 新增 GLM5.3 Flash、Kimi K2.7 Code、MiMo V2.6 Pro high、DeepSeek V4.1 Flash 1017 xhigh 四个 C++ 模型，来源为上游 `AI-cpp-beating2.7` 分支 12-28 交卷。

- 新增 MiniMax M3.1 Flash C++ 模型（上游 `AI-cpp-beating2.7` 分支 12-29 交卷）。

- 三球/六球检测：Kimi K2.7 Code、MiMo V2.6 Pro high、DeepSeek V4.1 Flash 1017 xhigh、MiniMax M3.1 Flash 已有显式三/六模式处理，已开放；GLM5.3 Flash 与稍远期的 10 个模型（Qwen3.7 Flash、Qwen3.8 Flash high、Workbuddy AutoFast、Workbuddy AutoMax、DeepSeek V4 Pro、Kimi K2.5、Qwen Long、Qwen4 35B-a3b、Qwen3.5 Flash、Qwen3.5 397B-a17b）未发现显式三/六处理，暂未开放。另测 Grok 4.7 也不支持。
- 三球/六球选座页：不支持的 C++ 模型禁用并叠加灰度滤镜；支持的模型保持正常显示。
- 厂商内 C++ 模型按新老排序；混元组顺序为 HY4.1 > HY4 > Workbuddy AutoMax > Workbuddy AutoFast。
- 支持原生自由球的 C++ 模型在模型列表中显示「原生自由球」标记。

- 导入 cpp 时会提示下载 C++ 编译器：CppPlaygroundSelfHosted（Clang 23.1.1，支持 C++17 / C++23 / C++26），预估 47MB；提供 GitHub、镜像站和暂不下载。清华镜像暂未收录，镜像按钮使用 ghproxy。

- C++ 编译器下载改为原生下载到 Android/data/com.dsh.billiards/files/compiler，并解压到 cpp-playground；三个导入按钮改为一行。

- 新增 DeepSeek V4 Pro、Kimi K2.5、Qwen Long、Qwen4 35B-a3b 四个 C++ 模型。

- 新增模型的自由球检测：DeepSeek V4 Pro、Kimi K2.5、Qwen Long 可原生处理自由球；Qwen4 35B-a3b 不处理自由球摆位，使用现有自由球兜底链。

- 自由球分档清理：已删除只返回候选 ID 的自由球处理副本；DeepSeek V4 Pro、Kimi K2.5、Qwen Long 仍保留各自的原生自由球处理。

- 所有有原生自由球处理的模型优先使用自身原生处理；只返回候选 ID 的副本已从自由球分档库移除。

- 加长辅助线按截图调整：白球路径改为白色实线，第一目标球方向绿色，第二目标球方向蓝色，白球后撞路径最多两次库边反射。

- 更长辅助线的后撞路线：撞球和撞库都各计 1 次反弹；总计 2 次后结束，并在末尾沿最后方向延长 1/8 个球台宽。

- 更长辅助线后撞结束条件改为：累计 2 次撞球 或 累计 2 次撞库，先满足之一即停止；撞球与撞库分别计数，中间夹 1 次球不影响撞库计数。末尾仍延长 1/8 球台宽。

- 修正为撞球与撞库合并计数：每撞 1 次球或 1 次库都占用 1 次反弹额度，总计 2 次后停止，并延长 1/8 球台宽。

- 辅助线撞球颜色：第一颗被撞球方向蓝色，后续被撞球方向绿色。

- 新增 Qwen3.5 Flash C++ 模型，归入阿里云，使用原生自由球处理。
- GPT6.3 C++ 名称去掉连字符。

- SeedCode 2.7 new high v2.7 的内部键与显示名改为 `seedcode`；保留隐藏旧键 `doubao-code-new` 用于兼容旧存档。

- 新增 Qwen3.5 397B-a17b（自称对内置基准仅 12.8% 胜率的“全网最菜 C++”），归入阿里云，使用原生自由球处理。

- 加长辅助线的白球主路径与后撞路线改回虚线显示。

- 加长辅助线的所有引导线段（白球、蓝/绿撞球方向、接触线、后撞路线）统一改为虚线；仅箭头头部保持实心。

- 修正反弹计数：第一颗被撞球计入第 1 次反弹，之后最多再 1 次撞球或撞库，总计 2 次后停止并延长 1/8 球台宽。

- 蓝/绿撞球方向箭头改为 v2.10 样式（细实线、7px 箭头、较低透明度），并绘制在球体最上层。

- 更长模式撤下第一次碰撞后的蓝色方向箭头，保留绿色第二颗撞球方向箭头与白球虚线路径。

- 更长模式白球辅助线：撞球前黄色，撞球后橙色，第二次碰撞后的延长段红色；短/标准/对标三种模式的线条样式回退 v2.10。

- 恢复 1 号球等第一颗被撞球的蓝色方向箭线。

- 反弹计数改为全程合计：撞球前撞库也计入总 2 次；第一颗球计入 1 次，剩余次数由后撞路径使用，避免累计 3 次。

- 对标模式目标点内移：r 取洞口半径；角袋沿 45° 向中心内移 r/2，边袋垂直向中心内移 r/2。

- 对标模式自动吸附容差由 0.2° 放宽到 1°：截图里白球路径仅差约 0.4°，原 0.2° 不会触发吸附，导致目标球方向偏移未进袋。

- 项目许可证由 SSPL-1.0 切换为 MITNC-1.1（MIT + No Capture License）。

- 3.0.1 回放支持从当前帧直接开打；对方回合自动换座（交换双方分数/分组并切到本地 0 号席）。
- 回放中可选择 C++ 或 LLM 代打当前一杆，代打结束后交回给你继续；新录制的回放标记为「残局回放」。
- 回放每一帧可点击「保存残局」生成单独的残局记录；残局与回放存档兼容，可通过现有导入流程载入并在回放中开打。

- 3.0.2 回放工具栏重新排版，模型选择移出顶栏并改为与座位设置一致的厂商/模型选择界面。

- 3.1.1 新增回放中「摆球」：可拖动任意球、点球列表收放球，自己编辑残局球面后保存或开打。
- 斯诺克/九球/三球/六球只有白球、八球没有黑八等非法残局会提示「残局不合法」，不再保存或开打；中间帧会自动校正目标球与袋中状态。

- 3.1.2 对局中新增「托管」：顶栏或暂停菜单打开座位选择 UI，选择 C++/LLM（或内置算法）后由模型持续代打本家；选择「自己打」取消。
- 回放残局选中 C++/LLM 后可选择「让它打一杆」或「让它继续打」；回放中关闭选座/弹窗后保持暂停不再变成可操作球桌，结束/非法帧无法从该处开打。

- 3.1.3 残局校验会检测台面球是否已进入袋口捕获范围；例如黑八停在袋口内时按已进袋处理，八球残局会提示「残局不合法」，避免任意一杆自动落八导致 AI 必输。

- 3.1.4 托管入口改为直接点击自己的记分板：卡片上显示「托管」/「托管中」，点击后可选择 C++/LLM 或选「自己打」取消；不再占用顶栏。

- 3.1.5 回放顶栏新增「清理缓存」：确认后删除已保存的回放/残局缓存文件和回放列表；当前未结束的对局录制不中断。

- 3.2.7 C++ 厂商内模型排序修正：DeepSeek 未标注的 V4.1 Flash 1214 排在 1017 xhigh 上方；Gemini 4 按元素周期表顺序（Hydrogen > Helium > Neon）；排序优先级为版本号 > 后缀名 > 闭源/开源 > 思考强度。

- 3.2.6 联机协议提升至 3.2.6（与 3.2.5 及更早版本不互通）。

- 3.2.5 袋口吸附：边袋方向角为上边袋 30°~150°、下边袋 -150°~-30°；四个角袋以左下角袋 -235°~-45°为基准按 90° 旋转窗口；范围内无论速度均捕获（标准数学角度）。

- 3.2.4 记分板托管标记只保留托管中的「托管中」，未托管时不再显示「托管」标签。

- 3.2.3 三球/六球选座灰度提示、厂商内模型新老排序、原生自由球标记；检测稍远期 10 个模型，均不支持三球/六球。

- 3.2.2 新增上游 C++ 模型 MiniMax M3.1 Flash；Kimi K2.7 Code、MiMo V2.6 Pro high、DeepSeek V4.1 Flash 1017 xhigh、MiniMax M3.1 Flash 支持三球/六球。

- 3.2.1 新增 4 个上游 C++ 模型：GLM5.3 Flash、Kimi K2.7 Code、MiMo V2.6 Pro high、DeepSeek V4.1 Flash 1017 xhigh。

- 3.2.0 联机协议 3.2：
  - 点击座位可更换 C++/LLM/托管；本地两人座位都可点。
  - 联机支持多客户端房间；房主可设置 5 档入座/换座规则；房间成员可托管、换座、邀请观众；观众可申请入座（按规则由房主和目标座位成员审批）。
  - 托管使用点击者的 C++/LLM 配置（谁点托管烧谁 Token）；座位保留原玩家，取消后恢复。
  - 局域网 HTTP 与跨端配对码支持多客户端/观众；蓝牙仍只支持两人托管，不改变座位成员。
