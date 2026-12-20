// algo.cpp — 一杆清台 · C++ 台球算法
//
// 核心思路
//   1. 以裁判给的候选表为「合法性依据」：cands[].target 是**球号(num)**，
//      带袋口的那些就是本杆可以合法先碰、并且几何上可能进的球。
//      （自己重新推断分组很容易错，裁判的候选表最可靠。）
//   2. 对每个「球号 → 袋口」组合，用与 game.js 一致的几何解算出角度/力度，
//      再用真实物理模拟做数值搜索**校准**（纯几何解命中率只有 15~30%）。
//   3. 用模拟结果评估「进球 + 走位」：进球后白球停在哪、下一杆好不好打。
//   4. 模式规则：八球不提前碰黑八、九球/十球按号、轮转按号、斯诺克红彩交替。
//   5. 实在进不去就打安全球（不犯规比冒险划算）。
//
// 协议：入口 const char* yigan_decide(const char* stateJson)
//       出口 {"id":"A3"} 或 {"angle":45.2,"power":70}
//
// 约束：标准 C++17，无第三方依赖，不修改 yigan_sim.h / yigan_engine.h / player_api.h。

#include "player_api.h"

#include <string>
#include <vector>
#include <set>
#include <map>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>

using namespace yigan;

namespace {

constexpr double DEG = PI / 180.0;

// ---------------------------------------------------------------- 基础工具
inline double dist2(double x1, double y1, double x2, double y2) {
    double dx = x2 - x1, dy = y2 - y1;
    return std::sqrt(dx * dx + dy * dy);
}

inline double angleTo(double x1, double y1, double x2, double y2) {
    return std::atan2(y2 - y1, x2 - x1);
}

inline double segDistL(double ax, double ay, double bx, double by, double px, double py) {
    double dx = bx - ax, dy = by - ay;
    double l2 = dx * dx + dy * dy;
    if (l2 < 1e-12) return dist2(ax, ay, px, py);
    double t = ((px - ax) * dx + (py - ay) * dy) / l2;
    if (t < 0) t = 0; else if (t > 1) t = 1;
    return dist2(ax + t * dx, ay + t * dy, px, py);
}

// 袋口显示名 -> 索引
int pocketIndexByName(const std::string& s) {
    for (int i = 0; i < 6; i++) if (s == POCKETS[i].name) return i;
    // 容错：按包含关系
    for (int i = 0; i < 6; i++) {
        std::string n = POCKETS[i].name;
        if (s == n) return i;
    }
    return -1;
}

Mode modeFromName(const std::string& g) {
    if (g.find("八球") != std::string::npos) return M_8BALL;
    if (g.find("九球") != std::string::npos) return M_9BALL;
    if (g.find("十球") != std::string::npos) return M_10BALL;
    if (g.find("轮转") != std::string::npos) return M_ROTATION;
    if (g.find("6") != std::string::npos) return M_SNOOKER6;
    return M_SNOOKER;
}

BallType typeFromChar(char c) {
    switch (c) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
        default:  return CUE;
    }
}

// ---------------------------------------------------------------- 局面上下文
struct Ctx {
    Game g;
    Mode mode = M_8BALL;
    bool isSnooker = false, isRot = false, is9or10 = false;
    bool openTable = false, breakShot = false, inHand = false;
    int keyNum = 9;
    int myGroup = -1;                  // 八球：0 全色 / 1 花色 / -1 未知
    std::vector<Ball*> onTable;        // 台面非白球
    Ball* cue = nullptr;
    // 跨回合记忆（静态）
    static int& memGroup() { static int g = -1; return g; }
};

// 一次模拟的完整评估结果
struct Eval {
    bool ok = false;
    bool targetPotted = false;
    bool cuePotted = false;
    bool firstLegal = false;
    bool keyPotted = false;      // 关键球（九球/十球的 9/10）入袋
    int firstId = -1;
    int pottedCount = 0;
    double cueEndX = 0, cueEndY = 0;
};

// ---------------------------------------------------------------- 候选结构
struct Shot {
    bool valid = false;
    int targetId = -1;
    int targetNum = 0;
    int pocketIdx = -1;
    double angle = 0;      // 弧度
    double power = 0.5;
    double cutDeg = 0;
    double cueDist = 0;
    bool isSafety = false;
    int quality = 0;       // 1=几何解，2=校准成功
    double score = 0;
    Eval ev;
};

// 路径遮挡检测
bool pathClearL(const Game& g, double ax, double ay, double bx, double by,
                const Ball* ia, const Ball* ib, double thr) {
    for (const auto& b : g.balls) {
        if (!b.active || &b == ia || &b == ib) continue;
        if (segDistL(ax, ay, bx, by, b.x, b.y) < thr) return false;
    }
    return true;
}

// 与 game.js potCandidate 一致的几何解
bool potSolve(const Game& g, Ball* cue, Ball* target, const Pocket& pocket,
              double ox, double oy, Shot& out) {
    double R = g.R;
    double dx = pocket.x - target->x, dy = pocket.y - target->y;
    double dl = std::sqrt(dx * dx + dy * dy);
    if (dl < 1e-9) return false;
    double odx = dx / dl, ody = dy / dl;
    double gx = target->x - odx * 2 * R;
    double gy = target->y - ody * 2 * R;

    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return false;

    double cdx = gx - ox, cdy = gy - oy;
    double cueDist = std::sqrt(cdx * cdx + cdy * cdy);
    if (cueDist < 2 * R) return false;

    double cutCos = (cdx / cueDist) * odx + (cdy / cueDist) * ody;
    double cut = std::acos(clampd(cutCos, -1, 1));
    if (cut > 80 * DEG) return false;

    if (!pathClearL(g, ox, oy, gx, gy, cue, target, 2 * R - 0.5)) return false;
    if (!pathClearL(g, target->x, target->y, pocket.x, pocket.y, target, cue, 2 * R - 0.5)) return false;

    out.targetId = target->id;
    out.targetNum = target->num;
    out.pocketIdx = (int)(&pocket - POCKETS);
    out.cutDeg = cut / DEG;
    out.angle = std::atan2(gy - oy, gx - ox);
    out.cueDist = cueDist;
    out.valid = true;
    double p = 0.34 + out.cutDeg / 90.0 * 0.26 + (cueDist + dl) / 1400.0;
    out.power = clampd(p, 0.28, 0.92);
    return true;
}

// ---------------------------------------------------------------- 评估一杆
Eval evalShot(const Game& g, double angle, double power,
              const std::vector<Ball*>& legal, int targetId, int keyNum = -1) {
    Eval e;
    Game t = g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);
    e.pottedCount = (int)t.pottedThisShot.size();
    for (int id : t.pottedThisShot) if (id == 0) e.cuePotted = true;
    Ball* tb = t.findById(targetId);
    e.targetPotted = (tb && !tb->active);
    if (keyNum > 0) {
        for (auto& b : t.balls) if (b.num == keyNum && !b.active) { e.keyPotted = true; break; }
    }
    if (t.firstContact) {
        e.firstId = t.firstContact->id;
        for (auto* lt : legal) if (lt->id == t.firstContact->id) { e.firstLegal = true; break; }
    }
    Ball* cb = t.findById(0);
    if (cb && cb->active) { e.cueEndX = cb->x; e.cueEndY = cb->y; }
    e.ok = true;
    return e;
}

// ---------------------------------------------------------------- 校准
// 数值搜索出真正能进的 angle/power。budget 为允许的最大模拟次数。
bool calibrate(Ctx& ctx, Shot& sh, const std::vector<Ball*>& legal, int budget) {
    int used = 0;
    int keyNum = ctx.is9or10 ? ctx.keyNum : -1;

    auto attempt = [&](double a, double p) -> bool {
        if (used >= budget) return false;
        used++;
        Eval e = evalShot(ctx.g, a, p, legal, sh.targetId, keyNum);
        if (!e.targetPotted || e.cuePotted || !e.firstLegal) return false;
        sh.angle = a; sh.power = p; sh.quality = 2; sh.ev = e;
        return true;
    };

    // 1) 原始几何解
    if (attempt(sh.angle, sh.power)) return true;

    // 2) 固定角度，换力度
    const double p1[] = {0.30, 0.36, 0.42, 0.50, 0.58, 0.66, 0.74, 0.82, 0.90};
    for (double p : p1) if (attempt(sh.angle, p)) return true;

    // 3) 小范围角度扫描（每档 2~3 个力度）
    const double step = 0.12 * DEG;
    for (int ring = 1; ring <= 5 && used < budget; ring++) {
        for (int s = -1; s <= 1; s += 2) {
            double a = sh.angle + s * ring * step;
            const double p2[] = {0.36, 0.46, 0.58, 0.70, 0.82};
            for (double p : p2) {
                if (attempt(a, p)) return true;
                if (used >= budget) break;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------- 走位评估
// 白球停在 (cx,cy) 时，下一杆最好的进球质量（越大越好）
double nextPotQuality(Ctx& ctx, double cx, double cy, const std::vector<int>& nextNums) {
    Ball* cue = ctx.g.findById(0);
    if (!cue) return -1e9;
    double best = -1e9;
    for (auto* t : ctx.onTable) {
        bool want = false;
        for (int n : nextNums) if (n == t->num) { want = true; break; }
        if (!want) continue;
        for (int pi = 0; pi < 6; pi++) {
            const Pocket& p = POCKETS[pi];
            if (dist2(t->x, t->y, p.x, p.y) < 2 * ctx.g.R) continue;
            Shot s;
            if (!potSolve(ctx.g, cue, t, p, cx, cy, s)) continue;
            double q = 1200.0 - s.cutDeg * 9.0 - s.cueDist * 0.12;
            if (q > best) best = q;
        }
    }
    if (best < -1e8) {
        // 下一杆没几何解：用「离目标球多远、能不能瞄到」粗估
        double b2 = -1e9;
        for (auto* t : ctx.onTable) {
            bool want = false;
            for (int n : nextNums) if (n == t->num) { want = true; break; }
            if (!want) continue;
            double d = dist2(cx, cy, t->x, t->y);
            bool clear = pathClearL(ctx.g, cx, cy, t->x, t->y, nullptr, t, 2 * ctx.g.R - 0.5);
            b2 = std::max(b2, 600.0 - d * 0.6 - (clear ? 0.0 : 300.0));
        }
        return b2;
    }
    return best;
}

// 下一杆的合法目标集合
std::vector<int> nextLegalNums(Ctx& ctx, int pottedNum) {
    std::vector<int> v;
    std::vector<int> remaining;
    for (auto* b : ctx.onTable) if (b->num != pottedNum) remaining.push_back(b->num);

    if (ctx.is9or10 || ctx.isRot) {
        if (!remaining.empty()) {
            int lo = 99;
            for (int n : remaining) lo = std::min(lo, n);
            v.push_back(lo);
        }
        return v;
    }
    if (ctx.mode == M_8BALL) {
        for (int n : remaining) {
            if (n == 8) continue;
            if (ctx.myGroup < 0 || typeOfNum(n) == ctx.myGroup) v.push_back(n);
        }
        if (v.empty()) {
            // 自己组清完了 → 下一杆是黑八
            for (int n : remaining) if (n == 8) v.push_back(n);
        }
        return v;
    }
    // 斯诺克：红球之后是彩球，彩球之后是红球
    bool pottedRed = false;
    for (auto* b : ctx.onTable) if (b->num == pottedNum && b->type == RED) pottedRed = true;
    if (pottedNum == 0) {
        // 斯诺克红球 num 都是 0
        for (auto* b : ctx.onTable) if (b->type == COLOR) v.push_back(b->num);
        return v;
    }
    if (pottedRed) {
        for (auto* b : ctx.onTable) if (b->type == COLOR) v.push_back(b->num);
    } else {
        for (auto* b : ctx.onTable) if (b->type == RED) v.push_back(b->num);
    }
    return v;
}

// ---------------------------------------------------------------- 合法目标（自己推断）
std::vector<Ball*> legalByRules(Ctx& ctx) {
    std::vector<Ball*> out;
    if (!ctx.cue) return out;
    if (ctx.is9or10 || ctx.isRot) {
        Ball* low = nullptr;
        for (auto* b : ctx.onTable) if (!low || b->num < low->num) low = b;
        if (low) out.push_back(low);
        return out;
    }
    if (ctx.mode == M_8BALL) {
        if (ctx.openTable || ctx.myGroup < 0) {
            for (auto* b : ctx.onTable) if (b->num != 8) out.push_back(b);
            if (out.empty()) for (auto* b : ctx.onTable) if (b->num == 8) out.push_back(b);
            return out;
        }
        for (auto* b : ctx.onTable) if (typeOfNum(b->num) == ctx.myGroup) out.push_back(b);
        if (out.empty()) for (auto* b : ctx.onTable) if (b->num == 8) out.push_back(b);
        return out;
    }
    const std::string& on = ctx.g.ballOn;
    if (on == "red") {
        for (auto* b : ctx.onTable) if (b->type == RED) out.push_back(b);
    } else if (on == "color" || on == "last-color") {
        for (auto* b : ctx.onTable) if (b->type == COLOR) out.push_back(b);
    } else {
        int val = std::atoi(on.c_str());
        for (auto* b : ctx.onTable) if (b->type == COLOR && b->value == val) out.push_back(b);
    }
    return out;
}

// ---------------------------------------------------------------- 安全球
struct Safety { bool valid = false; double angle = 0; double power = 0.4; int targetNum = 0; double score = 0; };

Safety buildSafety(Ctx& ctx, const std::vector<Ball*>& legal) {
    Safety best;
    if (!ctx.cue || legal.empty()) return best;
    double bestScore = -1e18;
    for (auto* t : legal) {
        double a = angleTo(ctx.cue->x, ctx.cue->y, t->x, t->y);
        for (double p : {0.26, 0.32, 0.38, 0.46, 0.55}) {
            Eval e = evalShot(ctx.g, a, p, legal, t->id);
            if (!e.firstLegal) continue;        // 必须先碰到合法目标球
            if (e.cuePotted) continue;
            double s = 0;
            if (e.targetPotted) s += 600.0;     // 意外进了也不亏
            // 目标球离所有袋口都远 → 对手难打（取最近袋口距离的最小值，越大越好）
            double near = 1e9;
            for (int i = 0; i < 6; i++) near = std::min(near, dist2(t->x, t->y, POCKETS[i].x, POCKETS[i].y));
            s += std::min(near, 600.0) * 0.35;
            // 白球停在哪儿
            s += nextPotQuality(ctx, e.cueEndX, e.cueEndY, nextLegalNums(ctx, t->num)) * 0.10;
            if (s > bestScore) {
                bestScore = s;
                best.valid = true; best.angle = a; best.power = p;
                best.targetNum = t->num; best.score = s;
            }
        }
    }
    return best;
}

// ====================================================================
//  主决策
// ====================================================================
std::string decide(const State& st) {
    Ctx ctx;
    ctx.mode = modeFromName(st.game);
    ctx.isSnooker = (ctx.mode == M_SNOOKER || ctx.mode == M_SNOOKER6);
    ctx.isRot = (ctx.mode == M_ROTATION);
    ctx.is9or10 = (ctx.mode == M_9BALL || ctx.mode == M_10BALL);
    ctx.openTable = st.openTable;
    ctx.breakShot = st.breakShot;
    ctx.inHand = st.inHand;
    ctx.keyNum = (ctx.mode == M_10BALL) ? 10 : 9;

    ctx.g.mode = ctx.mode;
    ctx.g.R = st.R;
    ctx.g.current = st.current;
    ctx.g.openTable = st.openTable;
    ctx.g.breakShot = st.breakShot;
    ctx.g.ballInHand = st.inHand;
    ctx.g.ballOn = st.target.empty() ? "red" : st.target;
    ctx.g.players[0].name = "me";
    ctx.g.players[1].name = "op";

    for (auto& bi : st.balls) {
        Ball b;
        b.id = bi.id; b.num = bi.num; b.x = bi.x; b.y = bi.y;
        b.type = typeFromChar(bi.type);
        if (b.type == COLOR) b.value = bi.num;
        ctx.g.balls.push_back(b);
    }
    ctx.cue = ctx.g.findById(0);
    for (auto& b : ctx.g.balls) if (b.active && b.id != 0) ctx.onTable.push_back(&b);

    if (!ctx.cue) return "{\"angle\":0,\"power\":40,\"reason\":\"nocue\"}";

    // ---------------------------------------------------------- 解析裁判候选
    // cands[].target 是球号(num)；pocket 为空表示安全球候选。
    std::map<int, std::vector<int>> refPots;   // 球号 -> 袋口索引列表
    std::vector<int> refSafetyNums;
    for (auto& c : st.cands) {
        if (c.pocket.empty()) { refSafetyNums.push_back(c.target); continue; }
        int pi = pocketIndexByName(c.pocket);
        if (pi < 0) continue;
        refPots[c.target].push_back(pi);
    }

    // 按球号找台面上的球
    auto ballByNum = [&](int num) -> Ball* {
        for (auto* b : ctx.onTable) if (b->num == num) return b;
        return nullptr;
    };

    // 组别推断：裁判候选（进球候选 + 安全球候选）里除黑八以外的目标全属于我方组
    int gFromRef = -1;
    {
        int nS = 0, nT = 0;
        auto tally = [&](int num) {
            if (num == 8) return;
            if (typeOfNum(num) == 0) nS++; else nT++;
        };
        for (auto& kv : refPots) tally(kv.first);
        for (int n : refSafetyNums) tally(n);
        if (nS > 0 && nT == 0) gFromRef = 0;
        else if (nT > 0 && nS == 0) gFromRef = 1;
    }
    if (gFromRef >= 0) Ctx::memGroup() = gFromRef;
    // 开放球桌时分组还没定，视为未知（这样黑八一定不会被碰）
    ctx.myGroup = (ctx.mode == M_8BALL && !ctx.openTable) ? Ctx::memGroup() : -1;
    ctx.g.players[0].group = ctx.myGroup;
    ctx.g.players[1].group = ctx.myGroup >= 0 ? 1 - ctx.myGroup : -1;

    // 我方组是否已清完 → 只有清完了才允许打黑八（提前入袋＝直接判负）
    bool ownCleared = false;
    if (ctx.mode == M_8BALL && ctx.myGroup >= 0) {
        int ownLeft = 0;
        for (auto* b : ctx.onTable)
            if (b->num != 8 && typeOfNum(b->num) == ctx.myGroup) ownLeft++;
        ownCleared = (ownLeft == 0);
    }

    // ---------------------------------------------------------- 合法目标集合
    // 只有八球用裁判候选（它带有权威的分组信息）；
    // 九/十球、轮转、斯诺克必须严格按规则：否则会把「碰错球」当成合法球。
    std::vector<Ball*> legal;
    if (ctx.mode == M_8BALL) {
        std::set<int> seen;
        auto addNum = [&](int num) {
            if (seen.count(num)) return;
            Ball* b = ballByNum(num);
            if (b) { seen.insert(num); legal.push_back(b); }
        };
        for (auto& kv : refPots) addNum(kv.first);
        for (int n : refSafetyNums) addNum(n);
    }
    if (legal.empty()) legal = legalByRules(ctx);

    // 八球：没清完时从合法目标里剔除黑八（裁判有时会把黑八也列进安全候选）
    if (ctx.mode == M_8BALL && !ownCleared) {
        std::vector<Ball*> f;
        for (auto* b : legal) if (b->num != 8) f.push_back(b);
        if (!f.empty()) legal = f;
    }

    // ---------------------------------------------------------- 开球
    if (ctx.breakShot) {
        Ball* apex = nullptr;
        for (auto* b : ctx.onTable) { apex = b; break; }
        if (apex) {
            double a = angleTo(ctx.cue->x, ctx.cue->y, apex->x, apex->y);
            char buf[128];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":96,\"reason\":\"break\"}", a / DEG);
            return buf;
        }
    }

    // ---------------------------------------------------------- 构造进球候选
    std::vector<Shot> shots;
    // 九/十球：先碰必须是最低号球，但**关键球（9/10号）随时可打**（打进即获胜）
    std::vector<Ball*> potTargets = legal;
    if (ctx.is9or10) {
        potTargets.clear();
        for (auto* b : legal) potTargets.push_back(b);
        for (auto* b : ctx.onTable)
            if (b->num == ctx.keyNum) { potTargets.push_back(b); break; }
    }
    for (auto* t : potTargets) {
        // 八球：自己组没清完时绝不碰黑八（提前入袋直接判负）
        if (ctx.mode == M_8BALL && t->num == 8 && !ownCleared) continue;

        std::vector<int> pockets;
        auto it = refPots.find(t->num);
        if (it != refPots.end()) pockets = it->second;
        else {
            for (int pi = 0; pi < 6; pi++) pockets.push_back(pi);
        }
        for (int pi : pockets) {
            if (pi < 0 || pi > 5) continue;
            const Pocket& p = POCKETS[pi];
            if (dist2(t->x, t->y, p.x, p.y) < 2 * ctx.g.R) continue;
            Shot s;
            if (!potSolve(ctx.g, ctx.cue, t, p, ctx.cue->x, ctx.cue->y, s)) continue;
            s.pocketIdx = pi;
            s.quality = 1;
            shots.push_back(s);
        }
    }

    // 几何分排序（先试最有希望的，省时间）
    std::sort(shots.begin(), shots.end(), [](const Shot& a, const Shot& b) {
        double sa = 1100.0 - a.cutDeg * 8.5 - a.cueDist * 0.18;
        double sb = 1100.0 - b.cutDeg * 8.5 - b.cueDist * 0.18;
        return sa > sb;
    });

    // ---------------------------------------------------------- 校准 + 评分
    // 时间预算：单次模拟约 0.5ms，这里最多 ~70 次 → ~35ms，留足余量
    const int TOTAL_BUDGET = 70;
    int used = 0;
    std::vector<Shot> good;

    for (auto& s : shots) {
        if (used >= TOTAL_BUDGET) break;
        if ((int)good.size() >= 4) break;
        Shot c = s;
        int per = std::min(16, TOTAL_BUDGET - used);
        used += per;
        if (calibrate(ctx, c, legal, per)) good.push_back(c);
    }
    // 校准失败时用几何解再评估一次（可能也能进，只是首触/白球有问题）
    if (good.empty()) {
        for (auto& s : shots) {
            if ((int)good.size() >= 4) break;
            if (used >= TOTAL_BUDGET) break;
            used += 1;
            Eval e = evalShot(ctx.g, s.angle, s.power, legal, s.targetId);
            if (e.targetPotted && !e.cuePotted && e.firstLegal) {
                s.ev = e; s.quality = 1;
                good.push_back(s);
            }
        }
    }

    // 评分：进球收益 + 难度 + 走位 + 模式权重
    for (auto& s : good) {
        Eval e = s.ev;
        if (!e.ok) {
            e = evalShot(ctx.g, s.angle, s.power, legal, s.targetId, ctx.is9or10 ? ctx.keyNum : -1);
            s.ev = e;
        }
        double val = 1000.0;
        val -= s.cutDeg * 7.0;
        val += (e.pottedCount - 1) * 150.0;
        // 九球/十球：把 9/10 号球打进＝直接获胜，权重极高
        if (ctx.is9or10 && e.keyPotted) val += 60000.0;
        if (ctx.is9or10 && s.targetNum == ctx.keyNum) val += 6000.0;
        // 轮转追分：按球号计分，高分球优先
        if (ctx.isRot) val += s.targetNum * 45.0;
        // 斯诺克：彩球高分优先
        if (ctx.isSnooker && s.targetNum > 1) val += s.targetNum * 50.0;
        // 八球：清完自己组后黑八价值高
        if (ctx.mode == M_8BALL && s.targetNum == 8) val += 5000.0;
        // 走位
        auto nextNums = nextLegalNums(ctx, s.targetNum);
        val += nextPotQuality(ctx, e.cueEndX, e.cueEndY, nextNums) * 0.45;
        s.score = val;
    }
    std::sort(good.begin(), good.end(), [](const Shot& a, const Shot& b) { return a.score > b.score; });

    if (!good.empty()) {
        const Shot& s = good.front();
        char buf[200];
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"pot n%d pk%d cut%.0f\"}",
                      s.angle / DEG, s.power * 100.0, s.targetNum, s.pocketIdx, s.cutDeg);
        return buf;
    }

    // ---------------------------------------------------------- 安全球
    Safety saf = buildSafety(ctx, legal);
    if (saf.valid) {
        char buf[160];
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"safe n%d\"}",
                      saf.angle / DEG, saf.power * 100.0, saf.targetNum);
        return buf;
    }

    // ---------------------------------------------------------- 兜底
    // 沿每个合法目标球做「角度微调 + 力度扫描」，找一杆一定碰到合法球的球
    {
        double bestScore = -1e18;
        Shot bestS;
        for (auto* t : legal) {
            double base = angleTo(ctx.cue->x, ctx.cue->y, t->x, t->y);
            for (double da : {0.0, 0.6, -0.6, 1.2, -1.2, 2.0, -2.0, 3.5, -3.5}) {
                for (double p : {0.30, 0.38, 0.46, 0.55, 0.64}) {
                    double a = base + da * DEG;
                    Eval e = evalShot(ctx.g, a, p, legal, t->id);
                    if (!e.firstLegal || e.cuePotted) continue;
                    double sc = 0;
                    if (e.targetPotted) sc += 800.0;
                    sc -= e.cueEndX * 0.0;   // 位置中性
                    sc += nextPotQuality(ctx, e.cueEndX, e.cueEndY, nextLegalNums(ctx, t->num)) * 0.20;
                    if (sc > bestScore) {
                        bestScore = sc;
                        bestS.valid = true; bestS.angle = a; bestS.power = p;
                        bestS.targetNum = t->num;
                    }
                }
            }
        }
        if (bestS.valid) {
            char buf[160];
            std::snprintf(buf, sizeof buf,
                          "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"probe n%d\"}",
                          bestS.angle / DEG, bestS.power * 100.0, bestS.targetNum);
            return buf;
        }
    }
    double ang = 0;
    if (!legal.empty()) ang = angleTo(ctx.cue->x, ctx.cue->y, legal[0]->x, legal[0]->y);
    char buf[160];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":45,\"reason\":\"fallback\"}", ang / DEG);
    return buf;
}

}  // namespace

// ====================================================================
//  导出入口
// ====================================================================
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    try {
        State st = parseState(stateJson);
        out = decide(st);
    } catch (...) {
        out = "{\"angle\":0,\"power\":40,\"reason\":\"err\"}";
    }
    if (out.empty()) out = "{\"angle\":0,\"power\":40}";
    return out.c_str();
}
