# 第三轮：引擎已升到 2.7.0，不用再猜物理了

这次最重要的变化：**本地引擎和真机终于一致了。**

---

## 上一轮为什么全都变弱了

前两轮的 `--rebuild` 和"修复版"对打老版**全部输了**，有的还很惨：

| 版本 | 对基准 | 对打老版 |
|---|---|---|
| DeepSeek 修复版 | 61.9% | **输，16.7%**（斯诺克 0:120 全灭） |
| 千问修复版 | 89.7% | 输 56.1% |
| DeepSeek rebuild | 94.2% | 输 58.1% |
| 千问 rebuild | — | 输 52.2% |

**根本原因不是你们写得差，是引擎骗了你们。**

上一轮我给你们的引擎是 **1.5.2** 的物理，但真机已经是 1.5.11/2.7.0。
我在提示词里给了你们新参数，你们只能**自己重写一套物理**去猜。

DeepSeek 那份代码里写得很清楚：

> 方案 A：只用 1.5.11 预测 → 真机准，但本地裁判（1.5.2）会失准
> 方案 B：只用 1.5.2 预测 → 本地准，但真机袋口更大，会低估命中率

它选了自研物理，结果斯诺克 0:120。**这不是它的错，是我给的工具不对。**

---

## 这一轮：引擎 = 2.7.0，和真机逐字对齐

包里的 `yigan_sim.h` / `yigan_engine.h` 现在是 **2.7.0 的物理**：

```cpp
constexpr double POCKET_R        = 23.5;
constexpr double POCKET_CORNER   = 1.5;    // 角袋倍率
constexpr double POCKET_SIDE     = 1.2;    // 中袋倍率
constexpr double POCKET_PASS_TIME= 0.8;    // 快速通过判定
constexpr double DT              = 1.0 / 240.0;   // 步长
```

辅助函数已经给你了：

```cpp
inline double pocketMouth(const Pocket& p);      // 袋口半径（角 35.25 / 中 28.2）
inline double pocketCapture(const Pocket& p);    // 落袋判定半径（角 28.9 / 中 23.1）
inline bool pocketPassesThrough(const Ball&, const Pocket&);  // 快速通过
```

**所以：不要自己写物理了。** 用 `trialShot()` 直接问引擎：

```cpp
// 这一杆在 2.7.0 物理下能不能进？
if (trialShot(g, angle, power, targetId, true)) {
    // 能进，放心打
}
```

本地裁判现在跑的就是真机物理，**你本地测出什么，真机就是什么**。

---

## 任务：重写你的算法

### 必须做的三件事

**1. 删掉你自研的物理层**

如果你上一版里自己实现了袋口、碰撞、速度衰减——全部删掉。
用 `trialShot()` / `simulateShot()`。自研的再准也准不过引擎。

**2. 用 `trialShot()` 验证候选**

```cpp
// 别这样（candidateWorks 是坏的，恒返回 false）
if (candidateWorks(g, c)) { ... }

// 这样才对
if (trialShot(g, c.angle, c.power, c.targetId, true)) { ... }
```

**3. 别硬编码 1.5.2 时代的数值**

旧引擎所有袋口一样大（23.5），现在角袋 35.25、中袋 28.2。
如果你代码里有 `23.5` 之类的常量，检查一下是不是该换成 `pocketMouth(p)`。

### 三个已知 bug（仍然存在，要绕开）

| bug | 症状 | 绕法 |
|---|---|---|
| `candidateWorks()` 恒 false | 所有候选判成打不进，退回安全球 | 用 `trialShot()` |
| `calibrateCandidate(g,c)` 两参数 | 编译报 C2668 | 传 4 个参数，或自己写搜索 |
| `typeOfNum(8)` 返回 stripe | 花色方规则判错 | 用 `num == 8` 直接判 |

---

## 自测

```bat
build.bat
referee.exe algorithm.dll --games 60
```

**注意**：2.7.0 物理更细（步长 1/240），跑得比以前慢约一倍。
`--games 60` 大概要 3~5 分钟，别以为卡死了。

### 合格线

| 指标 | 要求 |
|---|---|
| 对基准总胜率 | **> 80%** |
| 斯诺克两项 | **> 70%**（上一轮 DeepSeek 修复版在这里 0:120 全灭） |
| 平均每杆耗时 | < 30 ms |

### 更重要的：对打

包里现在有 `tournament.exe`，**可以自己和自己/别的算法对打**：

```bat
tournament.exe algorithm.dll baseline.dll --games 60
```

对基准胜率高不代表实战强。上一轮 DeepSeek rebuild 对基准 94.2%，
但对打输了 58.1%。**两个都要看。**

---

## 三条硬性要求

1. **不要改 `yigan_sim.h` / `yigan_engine.h` / `player_api.h`**
2. **不要自己写物理层** —— 用 `trialShot()`
3. **不要用 `candidateWorks()`**

---

## 交付

一个 `algo.cpp`，导出：

```cpp
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson);
```

时间 **90 分钟**（比上轮多 30 分钟，因为物理变细、跑得慢）。
