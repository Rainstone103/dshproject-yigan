# 一杆清台 · C++ 算法竞赛包 2.7.0

本分支只放 **2.7.0 版的算法竞赛资料**，不含 EXE/APK 源码。
EXE 版本在 `exe_version` 分支。

---

## 这一版最重要的变化

**引擎和真机物理终于一致了。**

前两轮的引擎停在 1.5.2，而游戏已经到 1.5.11/2.7.0，模型只能靠猜参数自己重写物理层，
结果全部变弱（DeepSeek 修复版对老版只有 16.7%，斯诺克 0:120 全灭）。

现在 `engine/yigan_sim.h` 是 2.7.0 的真实物理：

| 项 | 1.5.2（旧） | 2.7.0（新） |
|---|---|---|
| 角袋半径 | 23.5 | **35.25**（×1.5） |
| 中袋半径 | 23.5 | **28.2**（×1.2） |
| 物理步长 | 1/120 | **1/240** |
| 快速通过 | 无 | **有**（驻留 ≤0.8s 穿过） |

模型现在可以直接用 `trialShot()` 问引擎「这杆能不能进」，不用自己算。

---

## 目录

```
packages/     7 个可直接发给模型的 zip（409 KB 每个）
  yigan-cpp-deepseek-2.7.0.zip
  yigan-cpp-qwen-2.7.0.zip
  yigan-cpp-mimo-2.7.0.zip
  yigan-cpp-glm-2.7.0.zip
  yigan-cpp-kimi-2.7.0.zip
  yigan-cpp-doubao-2.7.0.zip
  yigan-cpp-stepfun-2.7.0.zip

engine/       引擎源码与裁判
  yigan_sim.h      物理与碰撞（2.7.0）
  yigan_engine.h   规则与候选生成
  player_api.h     选手可用 API
  RULES.md         协议与规则
  referee.cpp      本地裁判（对基准）
  step5_baseline.cpp  拔高基准的源码（阶跃 Step5，静态编进 referee.exe）
  tournament.cpp   对打程序
  build.bat        一键编译（GBK 编码）

bots/         本轮已交卷的算法
  Deepseek-v4.1-flash-low.cpp
  MiniMax-M4-low.cpp
  Mimo-V2.6-flash-low.cpp
  Doubao-Seed-2.1-Turbo.cpp

docs/
  PROMPT-ROUND3.md   第三轮提示词（发给模型）
```

---

## 给模型的用法

解压 zip 后：

```bat
build.bat                          :: 编译 algo.cpp -> algorithm.dll
referee.exe algorithm.dll --games 60            :: 对内置基准，看胜率
referee.exe algorithm.dll --games 60 --vs high  :: 对拔高基准（阶跃 Step5）
tournament.exe algorithm.dll baseline.dll --games 60   :: 对打
```

**两档基准**：

| 档位 | 对手 | 说明 |
|---|---|---|
| 默认 `--vs baseline` | 选前 2 候选 + 20% 失误 | 入门线，弱 |
| `--vs high` | 阶跃 Step5（静态编进 referee.exe） | 拔高，能拉开差距 |

内置基准只管「会不会打球」；对打循环赛排名才是真水平。

**注意**：2.7.0 步长 1/240（旧版 1/120），跑得慢约一倍。
`--games 60` 约需 3~5 分钟，不是卡死。

---

## 三个仍然存在的引擎 bug

这些是引擎自身的问题，选手必须绕开：

| bug | 症状 | 绕法 |
|---|---|---|
| `candidateWorks()` 恒返回 false | `SimResult::targetPotted` 从未赋值，所有候选判成打不进 | 改用 `trialShot()` |
| `calibrateCandidate(g,c)` 两参数 | 编译报 `C2668` 重载不明确 | 传 4 个参数，或自己写搜索 |
| `typeOfNum(8)` 返回 `stripe` | 花色方（group 1）规则判错 | 用 `num == 8` 直接判 |

第一条影响最大：老老实实做验证的算法会被压到 15~45%（第一轮千问就是这样）。

---

## 历史成绩

### 1.5.2 引擎（第二轮，每模式 60 局）

| 模型 | 对基准 | 对打老版 |
|---|---|---|
| DeepSeek 老版 | 91.9% | — |
| Qwen 老版 | 85.8% | — |
| DeepSeek rebuild | 94.2% | **输 58.1%** |
| Qwen rebuild | — | **输 52.2%** |
| DeepSeek 修复版 | 61.9% | **输 83.3%**（斯诺克 0:120） |
| Qwen 修复版 | 89.7% | **输 56.1%** |

**教训**：对基准胜率高 ≠ 实战强。基准太弱（选前 2 候选 + 20% 失误），
优化它等于学习「怎么欺负弱者」。必须同时看对打。

### 2.7.0 引擎（第三轮）

待测。已交卷 4 份：DeepSeek / MiniMax / Mimo / Doubao。

---

## 相关分支

| 分支 | 内容 |
|---|---|
| `exe_version` | EXE 源码（当前 2.7.0.1） |
| `main` | Android / 上游主线 |
| `AI-cpp-beating` | 第一轮竞赛资料（1.5.2 引擎） |
| `2.7.0` | **本分支**，第三轮竞赛资料 |
