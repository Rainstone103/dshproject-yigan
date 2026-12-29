// algo.cpp — 一杆清台 · C++ 台球算法（自主实现，标准 C++17，无第三方依赖）
//
// 导出：extern "C" __declspec(dllexport) const char* yigan_decide(const char* stateJson)
//
// 设计要点：
//  1. 不信任候选杆：cands 只用来判断「合法目标」和「自由球摆位」，
//     进球几何全部自己算（ghost ball + 袋口瞄准点）。
//  2. 不完全相信内置物理：每杆都用 simulateShot 验证（进球 / 首触合法 / 不洗白），
//     并额外做「扰动鲁棒性」测试（角度±、力度±），只选扰动后仍然进的解，
//     避免擦边球这种真机上会走样的解。
//  3. 走位：进球后按「下一杆好不好打」重新给候选打分。
//  4. 自由球（inHand / cue 为空）：自己挑一个白球摆位 + 配套角度力度。
//  5. 模式感知：八球分组、九球/十球/三球/六球/轮转先碰最小号球、斯诺克红彩交替。
//     三球/六球（3.2.1 新增）与九球同族：先碰最小号球，进 3 号 / 6 号获胜。
//
// 编译：
//   build.bat
//   g++ -shared -O2 -std=c++17 -o algorithm.dll algo.cpp
//   cl /LD /utf-8 /O2 /EHsc /std:c++17 algo.cpp /Fe:algorithm.dll

#include "player_api.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace yigan;
using namespace std;

// ================================================================
//  基础工具
// ================================================================

static inline double rad2deg(double r) { return r * 180.0 / PI; }
static inline double deg2rad(double d) { return d * PI / 180.0; }

static inline double angDiff(double a, double b) {
    double d = a - b;
    while (d > PI) d -= 2.0 * PI;
    while (d < -PI) d += 2.0 * PI;
    return d;
}

static inline double dist2(double x1, double y1, double x2, double y2) {
    double dx = x1 - x2, dy = y1 - y2;
    return std::sqrt(dx * dx + dy * dy);
}

// 球型
static inline BallType typeFromChar(char c, int num) {
    switch (c) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    if (num == 0) return CUE;
    if (num == 8) return EIGHT;
    return num < 8 ? SOLID : STRIPE;
}

// 组别：0 = 全色(1~7)，1 = 花色(9~15)
static inline int groupOfNum(int num) { return num < 8 ? 0 : 1; }

// ================================================================
//  模式
// ================================================================

enum ModeTag { T_8BALL, T_9BALL, T_10BALL, T_3BALL, T_6BALL, T_ROT, T_SNOOKER };

static ModeTag tagFromName(const string& name, int& keyNum) {
    keyNum = 0;
    if (name.find("三球") != string::npos) { keyNum = 3; return T_3BALL; }
    if (name.find("六球") != string::npos) { keyNum = 6; return T_6BALL; }
    if (name.find("八球") != string::npos) return T_8BALL;
    if (name.find("十球") != string::npos) { keyNum = 10; return T_10BALL; }
    if (name.find("九球") != string::npos) { keyNum = 9; return T_9BALL; }
    if (name.find("轮转") != string::npos) return T_ROT;
    if (name.find("斯诺克") != string::npos) return T_SNOOKER;
    return T_8BALL;
}

// ================================================================
//  上下文
// ================================================================

struct Ctx {
    Game g;
    ModeTag tag = T_8BALL;
    int keyNum = 0;        // 9 / 10 / 3 / 6：直接进这颗获胜
    int myIdx = 0;         // 我在 players 里的下标
    int myGroup = -1;      // 八球：0 全色 / 1 花色，-1 未知
    bool groupFromState = false;  // 状态里直接给了分组（3.2.1）
    string ballOn = "red";        // 斯诺克
    double cueX = 0, cueY = 0;
    bool haveCue = false;
    vector<Ball*> legal;
};

// 合法目标球
static vector<Ball*> legalTargetsFor(const Ctx& c, Game& g, int myGroup, bool openTable) {
    vector<Ball*> out;
    vector<Ball*> all;
    for (auto& b : g.balls) if (b.active && b.id != 0) all.push_back(&b);

    switch (c.tag) {
        case T_8BALL: {
            if (openTable || myGroup < 0) {
                for (auto* b : all) if (b->num != 8) out.push_back(b);
                if (out.empty()) for (auto* b : all) if (b->num == 8) out.push_back(b);
            } else {
                for (auto* b : all) if (groupOfNum(b->num) == myGroup) out.push_back(b);
                if (out.empty()) for (auto* b : all) if (b->num == 8) out.push_back(b);
            }
            return out;
        }
        case T_9BALL:
        case T_10BALL:
        case T_3BALL:
        case T_6BALL:
        case T_ROT: {
            Ball* low = nullptr;
            for (auto* b : all) if (!low || b->num < low->num) low = b;
            if (low) out.push_back(low);
            return out;
        }
        case T_SNOOKER: {
            if (c.ballOn == "red") {
                for (auto* b : all) if (b->type == RED) out.push_back(b);
            } else if (c.ballOn == "color" || c.ballOn == "last-color") {
                for (auto* b : all) if (b->type == COLOR) out.push_back(b);
            } else {
                int v = atoi(c.ballOn.c_str());
                for (auto* b : all) if (b->type == COLOR && b->value == v) out.push_back(b);
            }
            return out;
        }
    }
    return out;
}

// 对手下一杆的目标球（用来估计「这杆打完之后对手好不好打」）
static vector<Ball*> opponentTargetsFor(const Ctx& c, Game& g, int myGroup, bool openTable) {
    vector<Ball*> out;
    switch (c.tag) {
        case T_8BALL: {
            for (auto& b : g.balls) {
                if (!b.active || b.id == 0 || b.num == 8) continue;
                if (openTable || myGroup < 0) out.push_back(&b);
                else if (groupOfNum(b.num) != myGroup) out.push_back(&b);
            }
            if (out.empty()) for (auto& b : g.balls) if (b.active && b.num == 8) out.push_back(&b);
            return out;
        }
        case T_SNOOKER: {
            for (auto& b : g.balls) {
                if (!b.active || b.id == 0) continue;
                if (c.ballOn == "red") { if (b.type == COLOR) out.push_back(&b); }
                else { if (b.type == RED) out.push_back(&b); }
            }
            return out;
        }
        default:
            return legalTargetsFor(c, g, myGroup, openTable);
    }
}

// ================================================================
//  一次仿真（自己包一层，拿到结束时的球台，用于走位评估）
// ================================================================

struct ShotSim {
    int  firstNum = -1;
    bool targetPotted = false;
    bool cuePotted = false;
    bool firstLegal = false;
    bool foul = false;
    int  pottedCount = 0;
    int  potValue = 0;         // 斯诺克/轮转的得分
    int  pottedTargetNum = -1;
    double cueX = 0, cueY = 0;
    vector<int> pottedIds;
    Game after;
};

static int potScoreOf(const Ctx& c, const Ball* b) {
    if (c.tag == T_SNOOKER) return (b->type == RED) ? 1 : b->value;
    if (c.tag == T_ROT) return b->num;
    return 0;
}

static ShotSim runShot(const Ctx& c, const Game& g, double angle, double power, int targetId) {
    ShotSim s;
    Game t = g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);

    for (int id : t.pottedThisShot) {
        if (id == 0) { s.cuePotted = true; continue; }
        s.pottedIds.push_back(id);
        Ball* b = t.findById(id);
        if (b) {
            if (id == targetId) s.targetPotted = true;
            s.potValue += potScoreOf(c, b);
            if (s.pottedTargetNum < 0) s.pottedTargetNum = b->num;
        }
    }
    s.pottedCount = (int)s.pottedIds.size();

    if (t.firstContact) {
        s.firstNum = t.firstContact->num;
        for (auto* lt : c.legal) if (lt->id == t.firstContact->id) { s.firstLegal = true; break; }
    }
    s.foul = (!t.firstContact) || (!s.firstLegal) || s.cuePotted;

    Ball* cb = t.findById(0);
    if (cb && cb->active) { s.cueX = cb->x; s.cueY = cb->y; }
    s.after = t;
    return s;
}

// ================================================================
//  几何
// ================================================================

struct Geom {
    bool ok = false;
    double angle = 0;      // 弧度：白球 -> ghost ball
    double cut = 0;        // 切角（度）
    double cueDist = 0;
    double objDist = 0;
    double gx = 0, gy = 0;
    double score = 0;
};

// 路径是否被其他球挡住
static bool segBlocked(const Game& g, double ax, double ay, double bx, double by,
                       const Ball* ignoreA, const Ball* ignoreB, double threshold) {
    for (auto& b : g.balls) {
        if (!b.active) continue;
        if (&b == ignoreA || &b == ignoreB) continue;
        double d = segDist(ax, ay, bx, by, b.x, b.y);
        if (d < threshold) return true;
    }
    return false;
}

// 引擎的首碰检测（等价于 game.js 的 traceFirstHit）：
// 沿球头射线找第一个「球心到射线距离 < 2R」的球。
// 真机上如果这条射线先蹭到别的球，这杆就变成犯规 —— 所以选杆时必须先过这一关。
static Ball* traceFirstHit(Game& g, double cx, double cy, double ang) {
    double dx = std::cos(ang), dy = std::sin(ang);
    double rr = 2.0 * g.R;
    Ball* best = nullptr;
    double bestT = 1e18;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0) continue;
        double ex = b.x - cx, ey = b.y - cy;
        double proj = ex * dx + ey * dy;
        if (proj <= 0.01) continue;
        double perp2 = ex * ex + ey * ey - proj * proj;
        if (perp2 > rr * rr) continue;
        double t = proj - std::sqrt(rr * rr - perp2);
        if (t <= 0.01) continue;
        if (t < bestT) { bestT = t; best = &b; }
    }
    return best;
}

// 射线与圆的最近相交距离（game.js 的 rayCircle 等价实现）
static double rayCircleT(double ox, double oy, double dx, double dy,
                         double cx, double cy, double r) {
    double ex = cx - ox, ey = cy - oy;
    double proj = ex * dx + ey * dy;
    if (proj <= 0.0) return -1.0;
    double perp2 = ex * ex + ey * ey - proj * proj;
    if (perp2 > r * r) return -1.0;
    double t = proj - std::sqrt(r * r - perp2);
    return t <= 0.01 ? -1.0 : t;
}

// 严格首碰检查：
// 目标球按 2R 算，其它球按 2R + margin 算，谁先到谁算命中。
// margin 用来吸收「状态坐标被取整」带来的误差 —— 真机上位置略有偏差，
// 擦边的球可能变成先碰别人，所以宁可放弃这种球。
static bool traceSafeHit(const Game& g, double cx, double cy, double ang, int targetId, double margin) {
    double dx = std::cos(ang), dy = std::sin(ang);
    double rrT = 2.0 * g.R;
    double tTarget = -1.0;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0 || b.id != targetId) continue;
        double t = rayCircleT(cx, cy, dx, dy, b.x, b.y, rrT);
        if (t > 0 && (tTarget < 0 || t < tTarget)) tTarget = t;
    }
    if (tTarget < 0) return false;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0 || b.id == targetId) continue;
        double t = rayCircleT(cx, cy, dx, dy, b.x, b.y, rrT + margin);
        if (t > 0 && t < tTarget) return false;   // 别人会先被打到
    }
    return true;
}

// 路径净空：其它球心到射线的距离要留出余量，避免真机上的「蹭球」顺序翻转
static double pathClearance(const Game& g, double cx, double cy, double ang, double len) {
    double dx = std::cos(ang), dy = std::sin(ang);
    double ex = cx + dx * len, ey = cy + dy * len;
    double best = 1e18;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0) continue;
        double d = segDist(cx, cy, ex, ey, b.x, b.y);
        if (d < best) best = d;
    }
    return best;
}

// 目标球 -> 某个袋 的几何解
static Geom geomFor(const Game& g, const Ball* cue, const Ball* target, int pocketIdx) {
    Geom out;
    const Pocket& P = POCKETS[pocketIdx];
    double R = g.R;
    double dx = P.x - target->x, dy = P.y - target->y;
    double objDist = std::sqrt(dx * dx + dy * dy);
    if (objDist < 1e-6) return out;
    double ox = dx / objDist, oy = dy / objDist;
    double gx = target->x - ox * 2.0 * R;
    double gy = target->y - oy * 2.0 * R;

    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return out;

    double cx = cue->x, cy = cue->y;
    double cueDist = dist2(cx, cy, gx, gy);
    if (cueDist < 2.0 * R) return out;

    double ux = (gx - cx) / cueDist, uy = (gy - cy) / cueDist;
    double cutCos = ux * ox + uy * oy;
    double cut = std::acos(clampd(cutCos, -1.0, 1.0));
    double cutDeg = cut * 180.0 / PI;
    if (cutDeg > 82.0) return out;

    // 目标球到袋口、 白球到 ghost ball 的路径
    // 阈值取 2R + 0.5：宁可放弃这杆，也不要出现「蹭到别的球」的顺序风险
    if (segBlocked(g, target->x, target->y, P.x, P.y, target, cue, 2.0 * R + 0.5)) return out;
    if (segBlocked(g, cx, cy, gx, gy, cue, target, 2.0 * R + 0.5)) return out;

    out.ok = true;
    out.angle = std::atan2(gy - cy, gx - cx);
    out.cut = cutDeg;
    out.cueDist = cueDist;
    out.objDist = objDist;
    out.gx = gx; out.gy = gy;
    // 几何分：切角越小越好，距离越近越好，角袋略优于中袋
    out.score = 1000.0 - cutDeg * 9.0 - cueDist * 0.16 - objDist * 0.25 + (P.corner ? 15.0 : 0.0);
    return out;
}

// 下一杆好不好打：位置评估
static double nextShotValue(const Game& g, double cx, double cy, const vector<Ball*>& targets) {
    double best = -1e9;
    for (auto* t : targets) {
        if (!t || !t->active) continue;
        for (int i = 0; i < 6; i++) {
            const Pocket& P = POCKETS[i];
            double dx = P.x - t->x, dy = P.y - t->y;
            double objDist = std::sqrt(dx * dx + dy * dy);
            if (objDist < 2.0 * g.R) continue;
            double ox = dx / objDist, oy = dy / objDist;
            double gx = t->x - ox * 2.0 * g.R, gy = t->y - oy * 2.0 * g.R;
            double cueDist = dist2(cx, cy, gx, gy);
            if (cueDist < 2.0 * g.R || cueDist > 620.0) continue;
            double ux = (gx - cx) / cueDist, uy = (gy - cy) / cueDist;
            double cut = std::acos(clampd(ux * ox + uy * oy, -1.0, 1.0)) * 180.0 / PI;
            if (cut > 70.0) continue;
            if (segBlocked(g, cx, cy, gx, gy, nullptr, t, 2.0 * g.R - 0.5)) continue;
            if (segBlocked(g, t->x, t->y, P.x, P.y, t, nullptr, 2.0 * g.R - 0.5)) continue;
            double v = 100.0 - cut * 1.35 - cueDist * 0.10 - objDist * 0.22 + (P.corner ? 8.0 : 0.0);
            if (v > best) best = v;
        }
    }
    return best;
}

// 某颗球离袋口有多近、路线通不通（不看白球位置，只看球本身好不好打）
static double ballPotValue(const Game& g, const Ball* t) {
    if (!t) return 0;
    double best = 0;
    for (int i = 0; i < 6; i++) {
        const Pocket& P = POCKETS[i];
        double dx = P.x - t->x, dy = P.y - t->y;
        double objDist = std::sqrt(dx * dx + dy * dy);
        if (objDist < 2.0 * g.R) continue;
        double v = 100.0 - objDist * 0.38 + (P.corner ? 6.0 : 0.0);
        if (!segBlocked(g, t->x, t->y, P.x, P.y, t, nullptr, 2.0 * g.R + 0.5)) v += 22.0;
        if (v > best) best = v;
    }
    return best;
}

// 洗白风险：白球停在库边 / 贴球 的惩罚
static double scratchRisk(const Game& g, double cx, double cy) {
    double r = 0.0;
    double edge = std::min(std::min(cx - TABLE_X, TABLE_X + TABLE_W - cx),
                            std::min(cy - TABLE_Y, TABLE_Y + TABLE_H - cy));
    if (edge < g.R + 6.0) r += (g.R + 6.0 - edge) * 1.6;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0) continue;
        double d = dist2(cx, cy, b.x, b.y);
        if (d < 2.0 * g.R + 3.0) r += (2.0 * g.R + 3.0 - d) * 1.1;
    }
    return r;
}

// ================================================================
//  方案
// ================================================================

struct Plan {
    bool ok = false;
    bool safety = false;
    double angle = 0;      // 弧度
    double power = 0.5;
    int targetId = -1;
    int targetNum = 0;
    int pocketIdx = -1;
    double geo = 0;
    double robust = 0;     // 0..1
    double pos = 0;
    double value = -1e18;
    string note;
};

// ================================================================
//  八球分组推断（2.7.0 的裁判不给分组，只能自己追）
// ================================================================

struct GroupMemory {
    string game;
    int myIdx = 0;
    int myGroup = -1;
    bool valid = false;
    set<int> lastPotted;
    bool lastOpen = true;
    // 上一杆我打向的球
    int aimedNum = -1;
    bool aimedWasBreak = false;
    int pottedCountAtLast = 0;
};

static GroupMemory g_mem;

static void inferGroup(Ctx& c, const State& st, const set<int>& pottedNow) {
    if (c.tag != T_8BALL) return;

    // 1) 状态里直接给了分组（3.2.1: "group": "S"/"T"）
    if (!c.groupFromState) {
        // 2) 用「上一杆我打向的球」推断
        bool flipped = g_mem.valid && g_mem.lastOpen && !st.openTable;
        if (flipped) {
            set<int> newly;
            for (int n : pottedNow) if (!g_mem.lastPotted.count(n)) newly.insert(n);
            // 上一杆不是开球，且我打的那颗球进了 -> 这次分组是我定的
            if (g_mem.aimedNum >= 0 && !g_mem.aimedWasBreak && newly.count(g_mem.aimedNum)) {
                c.myGroup = groupOfNum(g_mem.aimedNum);
            } else if (!newly.empty()) {
                // 对手定的分组：台面上剩余球更少的那一组是对手的组
                int cnt[2] = {0, 0};
                for (auto& b : c.g.balls) {
                    if (!b.active || b.id == 0 || b.num == 8) continue;
                    cnt[groupOfNum(b.num)]++;
                }
                int assignGroup = -1;
                int g0 = -1, g1 = -1;
                for (int n : newly) {
                    if (n == 8) continue;
                    int gr = groupOfNum(n);
                    if (gr == 0) g0 = gr; else g1 = gr;
                }
                // 用「新落袋的球」和「剩余球数」两个信号投票
                int voteNew = -1;
                {
                    int c0 = 0, c1 = 0;
                    for (int n : newly) {
                        if (n == 8) continue;
                        if (groupOfNum(n) == 0) c0++; else c1++;
                    }
                    if (c0 > c1) voteNew = 0; else if (c1 > c0) voteNew = 1;
                }
                int voteLeft = -1;
                if (cnt[0] < cnt[1]) voteLeft = 0; else if (cnt[1] < cnt[0]) voteLeft = 1;
                if (voteNew >= 0 && voteLeft >= 0 && voteNew == voteLeft) assignGroup = voteNew;
                else if (voteNew >= 0) assignGroup = voteNew;
                else if (voteLeft >= 0) assignGroup = voteLeft;
                if (assignGroup >= 0) c.myGroup = 1 - assignGroup;
            }
        } else if (!g_mem.valid && !st.openTable) {
            // 第一次看到就已经是封闭球桌：对手开球并定的组
            int cnt[2] = {0, 0};
            for (auto& b : c.g.balls) {
                if (!b.active || b.id == 0 || b.num == 8) continue;
                cnt[groupOfNum(b.num)]++;
            }
            int assignGroup = (cnt[0] < cnt[1]) ? 0 : ((cnt[1] < cnt[0]) ? 1 : -1);
            if (assignGroup >= 0) c.myGroup = 1 - assignGroup;
        }
    }

    if (c.myGroup >= 0) g_mem.myGroup = c.myGroup;

    g_mem.game = st.game;
    g_mem.myIdx = c.myIdx;
    g_mem.valid = true;
    g_mem.lastOpen = st.openTable;
    g_mem.lastPotted = pottedNow;
}

// ================================================================
//  搜索
// ================================================================

struct Budget {
    chrono::steady_clock::time_point t0;
    double ms = 30.0;
    int sims = 0;
    bool expired() const {
        if (sims > 90) return true;
        double el = chrono::duration<double, std::milli>(chrono::steady_clock::now() - t0).count();
        return el > ms;
    }
};

struct RawPair {
    Ball* target;
    int pocketIdx;
    Geom geo;
};

static double powerBase(const Geom& gm) {
    double p = 0.34 + gm.cut / 90.0 * 0.26 + (gm.cueDist + gm.objDist) / 1400.0;
    return clampd(p, 0.26, 0.92);
}

// 找进球方案
static bool findPotPlan(Ctx& c, Budget& bud, Plan& best) {
    Ball* cue = c.g.cueBall();
    if (!cue) return false;

    vector<RawPair> pairs;
    for (auto* t : c.legal) {
        if (!t || !t->active) continue;
        for (int i = 0; i < 6; i++) {
            Geom gm = geomFor(c.g, cue, t, i);
            if (!gm.ok) continue;
            RawPair rp; rp.target = t; rp.pocketIdx = i; rp.geo = gm;
            pairs.push_back(rp);
        }
    }
    if (pairs.empty()) return false;
    sort(pairs.begin(), pairs.end(), [](const RawPair& a, const RawPair& b) {
        return a.geo.score > b.geo.score;
    });

    static const double ANG_OFF[] = {0.0, 0.18, -0.18, 0.38, -0.38, 0.62, -0.62, 0.95, -0.95, 1.4, -1.4};

    struct Found { Plan plan; double geo; };
    vector<Found> found;

    // 第一轮：前若干个几何最优组合，先用标准力度试
    const size_t K = min<size_t>(pairs.size(), 8);
    for (size_t i = 0; i < K && !bud.expired(); i++) {
        const RawPair& rp = pairs[i];
        // 首碰必须就是目标球（和引擎的首碰判定保持一致，并留出坐标取整的余量）
        if (!traceSafeHit(c.g, cue->x, cue->y, rp.geo.angle, rp.target->id, 3.0)) continue;
        double pb = powerBase(rp.geo);
        double pows[3] = {pb, clampd(pb - 0.10, 0.25, 0.95), clampd(pb + 0.10, 0.25, 0.95)};
        bool got = false;
        for (int pi = 0; pi < 3 && !got; pi++) {
            if (bud.expired()) break;
            ShotSim s = runShot(c, c.g, rp.geo.angle, pows[pi], rp.target->id);
            bud.sims++;
            if (s.targetPotted && !s.cuePotted && s.firstLegal) {
                Plan p;
                p.ok = true; p.angle = rp.geo.angle; p.power = pows[pi];
                p.targetId = rp.target->id; p.targetNum = rp.target->num;
                p.pocketIdx = rp.pocketIdx; p.geo = rp.geo.score;
                // 走位：进球之后白球停在哪，下一杆好不好打
                ShotSim sim = s;
                // 下一杆的合法目标
                Ctx c2 = c;
                int g2 = c.myGroup; bool open2 = c.g.openTable;
                if (c.tag == T_8BALL && c.g.openTable && sim.pottedTargetNum >= 0 && sim.pottedTargetNum != 8) {
                    g2 = groupOfNum(sim.pottedTargetNum);
                    open2 = false;
                }
                vector<Ball*> nxt = legalTargetsFor(c2, sim.after, g2, open2);
                double nv = nextShotValue(sim.after, sim.cueX, sim.cueY, nxt);
                if (nv < -1e8) nv = 0;
                p.pos = nv;
                p.value = 600.0 + 130.0 * (1.0 - rp.geo.cut / 82.0) + 1.1 * nv
                          + 40.0 * (double)(sim.pottedCount - 1)
                          + (c.tag == T_SNOOKER ? 26.0 * sim.potValue : 0.0)
                          + (c.tag == T_ROT ? 3.0 * sim.potValue : 0.0)
                          - 2.2 * scratchRisk(sim.after, sim.cueX, sim.cueY);
                found.push_back({p, rp.geo.score});
                got = true;
            }
        }
    }

    // 第二轮：前面都没成的，扩大角度搜索
    if (found.empty()) {
        const size_t K2 = min<size_t>(pairs.size(), 5);
        for (size_t i = 0; i < K2 && !bud.expired(); i++) {
            const RawPair& rp = pairs[i];
            double pb = powerBase(rp.geo);
            for (size_t a = 0; a < sizeof(ANG_OFF) / sizeof(double) && !bud.expired(); a++) {
                if (a < 3) continue;   // 第一轮已经试过 ±0.18
                double ang = rp.geo.angle + deg2rad(ANG_OFF[a]);
                if (!traceSafeHit(c.g, cue->x, cue->y, ang, rp.target->id, 3.0)) continue;
                double pows[2] = {pb, clampd(pb + 0.10, 0.25, 0.95)};
                for (int pi = 0; pi < 2; pi++) {
                    if (bud.expired()) break;
                    ShotSim s = runShot(c, c.g, ang, pows[pi], rp.target->id);
                    bud.sims++;
                    if (s.targetPotted && !s.cuePotted && s.firstLegal) {
                        Plan p;
                        p.ok = true; p.angle = ang; p.power = pows[pi];
                        p.targetId = rp.target->id; p.targetNum = rp.target->num;
                        p.pocketIdx = rp.pocketIdx; p.geo = rp.geo.score;
                        Ctx c2 = c;
                        int g2 = c.myGroup; bool open2 = c.g.openTable;
                        if (c.tag == T_8BALL && c.g.openTable && s.pottedTargetNum >= 0 && s.pottedTargetNum != 8) {
                            g2 = groupOfNum(s.pottedTargetNum); open2 = false;
                        }
                        vector<Ball*> nxt = legalTargetsFor(c2, s.after, g2, open2);
                        double nv = nextShotValue(s.after, s.cueX, s.cueY, nxt);
                        if (nv < -1e8) nv = 0;
                        p.pos = nv;
                        p.value = 520.0 + 130.0 * (1.0 - rp.geo.cut / 82.0) + 1.1 * nv - 2.2 * scratchRisk(s.after, s.cueX, s.cueY);
                        found.push_back({p, rp.geo.score});
                        goto donePhase2;
                    }
                }
            }
        }
    }
donePhase2:

    if (found.empty()) return false;

    // 鲁棒性：扰动角度/力度后还能不能进（真机物理和本地模拟会有偏差，
    // 坐标取整、碰撞时序都可能让擦边球走样，所以只认「扰动后仍然稳」的打法）
    sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        return a.plan.value > b.plan.value;
    });
    const size_t M = min<size_t>(found.size(), 4);
    for (size_t i = 0; i < M; i++) {
        double okCnt = 0, tot = 0;
        double pert[8][2] = {
            {0.25, 0.0}, {-0.25, 0.0}, {0.45, 0.0}, {-0.45, 0.0},
            {0.0, 0.05}, {0.0, -0.05}, {0.22, 0.05}, {-0.22, -0.05}
        };
        for (int k = 0; k < 8; k++) {
            if (bud.expired()) break;
            double a = found[i].plan.angle + deg2rad(pert[k][0]);
            double p = clampd(found[i].plan.power + pert[k][1], 0.22, 0.98);
            ShotSim s = runShot(c, c.g, a, p, found[i].plan.targetId);
            bud.sims++;
            tot += 1.0;
            if (s.targetPotted && !s.cuePotted && s.firstLegal) okCnt += 1.0;
        }
        found[i].plan.robust = tot > 0 ? okCnt / tot : 0.0;
        found[i].plan.value += 220.0 * found[i].plan.robust;
    }
    // 扰动测试后重新排序，稳健的打法优先
    sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        return a.plan.value > b.plan.value;
    });
    // 硬门槛：扰动后连一半都进不去的球，不值得赌 —— 真机上坐标取整、
    // 碰撞时序的微小差异就会让这种球走样。
    for (size_t i = 0; i < found.size(); i++) {
        if (found[i].plan.robust >= 0.5) continue;
        found[i].plan.value -= 400.0;
    }
    sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        return a.plan.value > b.plan.value;
    });

    best = found[0].plan;
    return best.ok;
}

// 打不进的时候走「做球/安全球」：必须先碰合法目标球，
// 目标是自己下一杆更好打（同时别给对手送好球）。
static bool findPositionPlan(Ctx& c, Budget& bud, Plan& best) {
    Ball* cue = c.g.cueBall();
    if (!cue || c.legal.empty()) return false;

    struct Cand2 { double angle; double off; int targetId; double d; };
    vector<Cand2> cands;
    for (auto* t : c.legal) {
        if (!t || !t->active) continue;
        double d = dist2(cue->x, cue->y, t->x, t->y);
        if (d < 1e-6) continue;
        double base = std::atan2(t->y - cue->y, t->x - cue->x);
        // 接触锥：只有落在锥内才可能碰到这颗球（±asin(2R/d)）
        double cone = std::asin(clampd(2.0 * c.g.R / d, 0.0, 0.999));
        // 只取锥内 75% 的角度，保证接触点离球心足够远（对坐标误差免疫）
        double lim = cone * 0.75;
        double step = std::max(deg2rad(0.8), lim / 5.0);
        for (double off = -lim; off <= lim + 1e-9; off += step) {
            Cand2 cd; cd.angle = base + off; cd.off = off; cd.targetId = t->id; cd.d = d;
            cands.push_back(cd);
        }
    }
    if (cands.empty()) return false;
    // 近的球先试
    sort(cands.begin(), cands.end(), [&](const Cand2& a, const Cand2& b) {
        if (a.d != b.d) return a.d < b.d;
        return std::fabs(a.off) < std::fabs(b.off);
    });

    const size_t K = min<size_t>(cands.size(), 26);
    double bestVal = -1e18;
    bool have = false;
    for (size_t i = 0; i < K && !bud.expired(); i++) {
        const Cand2& cd = cands[i];
        Ball* tgt = c.g.findById(cd.targetId);
        if (!tgt) continue;
        // 首碰必须是合法目标球，且不能有「差一点点就蹭到别人」的风险
        if (!traceSafeHit(c.g, cue->x, cue->y, cd.angle, cd.targetId, 1.5)) continue;

        for (double pw : {0.32, 0.45, 0.60, 0.78, 0.92}) {
            if (bud.expired()) break;
            ShotSim s = runShot(c, c.g, cd.angle, pw, cd.targetId);
            bud.sims++;
            if (s.foul) continue;             // 犯规就不要
            // 意外进球：那就是好球，直接接受
            if (s.targetPotted) {
                double nv = 0;
                Ctx c2 = c;
                int g2 = c.myGroup; bool open2 = c.g.openTable;
                if (c.tag == T_8BALL && c.g.openTable && s.pottedTargetNum >= 0 && s.pottedTargetNum != 8) {
                    g2 = groupOfNum(s.pottedTargetNum); open2 = false;
                }
                vector<Ball*> nxt = legalTargetsFor(c2, s.after, g2, open2);
                nv = nextShotValue(s.after, s.cueX, s.cueY, nxt);
                if (nv < -1e8) nv = 0;
                double val = 700.0 + 1.1 * nv - 2.0 * scratchRisk(s.after, s.cueX, s.cueY);
                if (val > bestVal) {
                    bestVal = val; have = true;
                    best.ok = true; best.angle = cd.angle; best.power = pw;
                    best.targetId = cd.targetId; best.targetNum = tgt->num;
                    best.value = val; best.note = "pos";
                }
                continue;
            }
            // 自己下一杆（还是那组合法目标）好不好打
            Ctx c2 = c;
            int g2 = c.myGroup; bool open2 = c.g.openTable;
            vector<Ball*> mine = legalTargetsFor(c2, s.after, g2, open2);
            double myNext = nextShotValue(s.after, s.cueX, s.cueY, mine);
            if (myNext < -1e8) myNext = 0;
            vector<Ball*> theirs = opponentTargetsFor(c2, s.after, g2, open2);
            double oppNext = nextShotValue(s.after, s.cueX, s.cueY, theirs);
            if (oppNext < -1e8) oppNext = 0;
            // 目标球本身被run到多好的位置（僵局时把球赶向袋口比什么都强）
            double ballV = 0;
            for (auto* mb : mine) {
                double v = ballPotValue(s.after, mb);
                if (v > ballV) ballV = v;
            }
            double val = 120.0 + 1.35 * myNext - 0.95 * oppNext + 1.15 * ballV
                         - 2.0 * scratchRisk(s.after, s.cueX, s.cueY);
            if (val > bestVal) {
                bestVal = val; have = true;
                best.ok = true; best.safety = true;
                best.angle = cd.angle; best.power = pw;
                best.targetId = cd.targetId; best.targetNum = tgt->num;
                best.value = val; best.note = "pos";
            }
        }
    }
    return have;
}

// 开球：试几组角度力度，挑一个不犯规、能进球或留下好局面的
static bool findBreakPlan(Ctx& c, Budget& bud, Plan& best) {
    Ball* cue = c.g.cueBall();
    if (!cue) return false;
    Ball* apex = nullptr;
    for (auto& b : c.g.balls) if (b.active && b.id != 0) { apex = &b; break; }
    if (!apex) return false;

    double base = std::atan2(apex->y - cue->y, apex->x - cue->x);
    double bestVal = -1e18;
    bool have = false;
    for (double off : {0.0, 0.6, -0.6, 1.4, -1.4, 2.6, -2.6}) {
        for (double pw : {0.95, 0.80, 1.0}) {
            if (bud.expired()) return have;
            ShotSim s = runShot(c, c.g, base + deg2rad(off), pw, apex->id);
            bud.sims++;
            if (s.foul) continue;              // 开球必须先碰到球、不能洗白
            double val = 100.0 + 26.0 * s.pottedCount;
            // 开球后：自己下一杆好不好打 / 对手好不好打
            vector<Ball*> all;
            for (auto& b : s.after.balls) if (b.active && b.id != 0 && b.num != 8) all.push_back(&b);
            double mine = nextShotValue(s.after, s.cueX, s.cueY, all);
            if (mine < -1e8) mine = 0;
            val += 0.7 * mine;
            // 对手从白球当前位置开打
            double theirs = nextShotValue(s.after, s.cueX, s.cueY, all);
            if (theirs < -1e8) theirs = 0;
            val -= 0.25 * theirs;
            if (c.tag == T_8BALL && s.pottedTargetNum == 8) val -= 40.0;  // 黑八虽然回摆但别碰
            if (val > bestVal) {
                bestVal = val;
                best.ok = true; best.angle = base + deg2rad(off); best.power = pw;
                best.targetId = apex->id; best.targetNum = apex->num;
                best.value = val; best.note = "break";
                have = true;
            }
        }
    }
    return have;
}

// ================================================================
//  自由球：挑白球摆位
// ================================================================

struct FreeBallChoice {
    bool hasId = false;
    string id;
    double power = 50.0;
    bool hasAngle = false;
    double angleDeg = 0.0;
    double cueX = 0, cueY = 0;
    double value = -1e18;
};

// 从候选里挑白球摆位：把白球放到该位置，用引擎自己的几何角度打，看能不能进
static FreeBallChoice chooseFreeBall(Ctx& c, Budget& bud, const State& st) {
    FreeBallChoice out;
    Ball* cue = c.g.cueBall();
    if (!cue) return out;

    // 候选的 target 可能是球号也可能是球 id，用 cutDeg 做几何自洽性来消歧
    for (auto& cd : st.cands) {
        if (cd.cueX <= 0 || cd.cueY <= 0) continue;

        int pocketIdx = -1;
        for (int i = 0; i < 6; i++) if (POCKETS[i].name == cd.pocket) { pocketIdx = i; break; }

        // 找出这个候选对应的目标球
        Ball* target = nullptr; double bestDiff = 1e9;
        for (auto& b : c.g.balls) {
            if (!b.active || b.id == 0) continue;
            bool hit = (b.num == cd.target) || (b.id == cd.target);
            if (!hit) continue;
            double diff = std::fabs((double)b.num - (double)cd.target);
            if (pocketIdx >= 0) {
                // 用切角做校验：候选给的 cutDeg 应当和几何算出来的一致
                Geom gm = geomFor(c.g, cue, &b, pocketIdx);
                if (gm.ok) diff = std::fabs(gm.cut - cd.cutDeg) + 0.001 * diff;
            }
            if (diff < bestDiff) { bestDiff = diff; target = &b; }
        }
        if (!target) continue;

        // 把白球放到候选位置（自由球状态下 state 里可能根本没有白球）
        Game g2 = c.g;
        Ball* c2 = g2.cueBall();
        if (!c2) {
            Ball nb; nb.id = 0; nb.num = 0; nb.type = CUE;
            nb.x = cd.cueX; nb.y = cd.cueY; nb.active = true;
            g2.balls.push_back(nb);
            c2 = g2.cueBall();
        }
        if (!c2) continue;
        c2->x = cd.cueX; c2->y = cd.cueY;

        Ball* t2 = g2.findById(target->id);
        if (!t2) continue;
        double bestLocal = -1e18;
        double bestAng = 0, bestPow = clampd(cd.powerPct / 100.0, 0.18, 1.0);
        if (pocketIdx >= 0) {
            Geom gm = geomFor(g2, c2, t2, pocketIdx);
            if (gm.ok) {
                bestAng = gm.angle;
                bestPow = powerBase(gm);
                // 首碰校验
                if (traceSafeHit(g2, c2->x, c2->y, gm.angle, t2->id, 3.0)) {
                    for (double pw : {bestPow, clampd(bestPow - 0.10, 0.25, 0.95), clampd(bestPow + 0.10, 0.25, 0.95)}) {
                        if (bud.expired()) break;
                        ShotSim s = runShot(c, g2, gm.angle, pw, t2->id);
                        bud.sims++;
                        if (s.targetPotted && !s.cuePotted && s.firstLegal) {
                            bestLocal = 1000.0 - gm.cut * 5.0;
                            bestAng = gm.angle; bestPow = pw;
                            break;
                        }
                    }
                }
            }
        }
        if (bestLocal < -1e17) {
            // 没有可用袋口角度：至少保证是合法首触，不洗白
            double ang = std::atan2(t2->y - c2->y, t2->x - c2->x);
            bestAng = ang; bestPow = 0.45;
            if (!bud.expired()) {
                ShotSim s = runShot(c, g2, ang, 0.45, t2->id);
                bud.sims++;
                if (s.foul) continue;
                bestLocal = 100.0;
            } else continue;
        }
        if (bestLocal <= out.value) continue;
        out.value = bestLocal;
        out.hasId = true;
        out.id = cd.id;
        out.power = clampd(bestPow, 0.18, 1.0) * 100.0;
        out.hasAngle = true;
        out.angleDeg = rad2deg(bestAng);
        out.cueX = cd.cueX;
        out.cueY = cd.cueY;
    }
    return out;
}

// 兜底：候选杆的几何自己重算一遍，逐个试，挑一个不犯规的。
// 候选的原始角度不可信（纯几何），但它至少指明了「打哪颗球、进哪个袋」。
static bool fallbackFromCands(Ctx& c, Budget& bud, const State& st, Plan& best) {
    Ball* cue = c.g.cueBall();
    if (!cue) return false;
    double bestVal = -1e18;
    bool have = false;
    const size_t N = min<size_t>(st.cands.size(), 10);
    for (size_t i = 0; i < N; i++) {
        const CandInfo& cd = st.cands[i];
        if (bud.expired()) break;
        Ball* target = nullptr;
        for (auto& b : c.g.balls) {
            if (!b.active || b.id == 0) continue;
            if (b.num == cd.target || b.id == cd.target) { target = &b; break; }
        }
        if (!target) continue;
        int pocketIdx = -1;
        for (int i2 = 0; i2 < 6; i2++) if (POCKETS[i2].name == cd.pocket) { pocketIdx = i2; break; }

        double ang = 0, pw = clampd(cd.powerPct / 100.0, 0.20, 0.95);
        bool good = false;
        if (pocketIdx >= 0) {
            Geom gm = geomFor(c.g, cue, target, pocketIdx);
            if (gm.ok) { ang = gm.angle; pw = powerBase(gm); good = true; }
        }
        if (!good) {
            // 安全球式：正打目标球
            ang = std::atan2(target->y - cue->y, target->x - cue->x);
            pw = 0.42;
        }
        if (!traceSafeHit(c.g, cue->x, cue->y, ang, target->id, 1.0)) continue;

        for (double mul : {1.0, 0.75}) {
            if (bud.expired()) break;
            double p2 = clampd(pw * mul, 0.20, 0.95);
            ShotSim s = runShot(c, c.g, ang, p2, target->id);
            bud.sims++;
            if (s.foul) continue;
            double val = 100.0;
            if (s.targetPotted) val += 500.0;
            // 落点评价
            vector<Ball*> mine = legalTargetsFor(c, s.after, c.myGroup, s.after.openTable);
            double nv = nextShotValue(s.after, s.cueX, s.cueY, mine);
            if (nv < -1e8) nv = 0;
            val += 0.8 * nv - 2.0 * scratchRisk(s.after, s.cueX, s.cueY);
            if (val > bestVal) {
                bestVal = val; have = true;
                best.ok = true; best.safety = !s.targetPotted;
                best.angle = ang; best.power = p2;
                best.targetId = target->id; best.targetNum = target->num;
                best.value = val; best.note = "cand";
            }
        }
    }
    return have;
}

// ================================================================
//  主入口
// ================================================================

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static string out;
    Budget bud;
    bud.t0 = chrono::steady_clock::now();
    bud.ms = 30.0;

    State st = parseState(stateJson);
    Ctx c;

    // ---- 模式 ----
    c.tag = tagFromName(st.game, c.keyNum);

    // ---- 解析原始 JSON 里的额外字段（group / target / players / freeBall） ----
    bool freeBallPending = false;
    {
        JParser jp(st.raw.c_str());
        JVal root = jp.parse();
        string grp = root["group"].s();
        if (!grp.empty() && grp != "-") {
            if (grp == "S" || grp.find("全") != string::npos) { c.myGroup = 0; c.groupFromState = true; }
            else if (grp == "T" || grp.find("花") != string::npos) { c.myGroup = 1; c.groupFromState = true; }
        }
        if (c.tag == T_SNOOKER) {
            string tb = root["target"].s();
            if (!tb.empty()) c.ballOn = tb;
        }
        const JVal& fb = root["freeBall"];
        if (fb.isObj()) {
            bool active = fb["active"].kind == JVal::BOOL ? fb["active"].b : false;
            bool placed = fb["cuePlaced"].kind == JVal::BOOL ? fb["cuePlaced"].b : false;
            if (active && !placed) freeBallPending = true;
        }
        // 找到我的座位下标和分组
        const JVal& pls = root["players"];
        for (size_t i = 0; i < pls.size(); i++) {
            const JVal& p = pls[i];
            if (!p.isArr() || p.size() < 3) continue;
            string nm = p[0].s();
            if (nm == st.you) {
                c.myIdx = (int)i;
                if (!c.groupFromState) {
                    if (p[2].isNum()) { c.myGroup = (int)p[2].num; c.groupFromState = true; }
                    else {
                        string gs = p[2].s();
                        if (gs == "S") { c.myGroup = 0; c.groupFromState = true; }
                        else if (gs == "T") { c.myGroup = 1; c.groupFromState = true; }
                    }
                }
            }
        }
    }

    // ---- 建球台 ----
    c.g.mode = (c.tag == T_SNOOKER) ? M_SNOOKER :
               (c.tag == T_10BALL) ? M_10BALL :
               (c.tag == T_ROT) ? M_ROTATION :
               (c.tag == T_8BALL) ? M_8BALL : M_9BALL;
    c.g.R = st.R > 0 ? st.R : 11.2;
    for (auto& b : st.balls) {
        Ball bb;
        bb.id = b.id; bb.num = b.num;
        bb.type = typeFromChar(b.type, b.num);
        bb.x = b.x; bb.y = b.y; bb.active = true;
        c.g.balls.push_back(bb);
    }
    c.g.players[0].name = st.you;
    c.g.players[1].name = "对手";
    c.g.current = c.myIdx;
    c.g.breakShot = st.breakShot;
    c.g.openTable = st.openTable;
    c.g.ballInHand = st.inHand;
    c.g.players[c.myIdx].group = c.myGroup;
    if (st.cue.size() == 2) { c.cueX = st.cue[0]; c.cueY = st.cue[1]; c.haveCue = true; }

    // ---- 八球分组推断 ----
    {
        set<int> pottedNow;
        for (int n : st.potted) pottedNow.insert(n);
        inferGroup(c, st, pottedNow);
        c.g.players[c.myIdx].group = c.myGroup;
    }

    // ---- 合法目标 ----
    c.legal = legalTargetsFor(c, c.g, c.myGroup, c.g.openTable);

    // 记录这一杆打向哪颗球（给下一杆的分组推断用）
    int aimedNum = -1; bool aimedBreak = false;

    // 更新记忆，供下一杆推断八球分组
    auto remember = [&](int num, bool wasBreak) {
        set<int> pottedNow;
        for (int n : st.potted) pottedNow.insert(n);
        g_mem.game = st.game;
        g_mem.myIdx = c.myIdx;
        g_mem.aimedNum = num;
        g_mem.aimedWasBreak = wasBreak;
        g_mem.lastOpen = st.openTable;
        g_mem.lastPotted = pottedNow;
        g_mem.valid = true;
        if (c.myGroup >= 0) g_mem.myGroup = c.myGroup;
    };

    // ---- 自由球 ----
    // 判定依据：inHand 标记 / 白球坐标为空 / 3.2.1 的 freeBall 字段
    bool freeBall = st.inHand || !c.haveCue || freeBallPending;
    bool nativeFreefall = (!c.haveCue && st.phase == "ballInHand");
    if (freeBall) {
        FreeBallChoice fb = chooseFreeBall(c, bud, st);
        if (fb.hasId) {
            char buf[128];
            if (nativeFreefall) {
                // 原生自由球通道：引擎直接收坐标
                snprintf(buf, sizeof buf, "{\"cue\":[%.0f,%.0f],\"reason\":\"freeball\"}", fb.cueX, fb.cueY);
            } else {
                // 标准通道：返回候选 id，引擎会把白球放到该候选的 cueX/cueY
                snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"freeball\"}", fb.id.c_str(), fb.power);
            }
            out = buf;
            return out.c_str();
        }
    }

    // ---- 开球 ----
    if (c.g.breakShot && !freeBall) {
        Plan bp;
        if (findBreakPlan(c, bud, bp)) {
            char buf[128];
            snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"break\"}",
                     rad2deg(bp.angle), bp.power * 100.0);
            out = buf;
            remember(bp.targetNum, true);
            return out.c_str();
        }
    }

    // ---- 正常击球 ----
    Plan best;
    bool got = findPotPlan(c, bud, best);

    if (!got) {
        // 实在打不进，走做球/安全球
        Plan sp;
        if (findPositionPlan(c, bud, sp)) {
            best = sp; got = true;
        }
    }

    if (!got) {
        // 连做球都做不出来：用候选杆重算一遍几何，至少挑个不犯规的
        Plan fp;
        if (fallbackFromCands(c, bud, st, fp)) {
            best = fp; got = true;
        }
    }

    if (got && best.ok && !best.safety) {
        aimedNum = best.targetNum;
        aimedBreak = false;
    }

    if (got && best.ok) {
        char buf[128];
        snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"%s\"}",
                 rad2deg(best.angle), best.power * 100.0,
                 best.safety ? "safe" : "pot");
        out = buf;
    } else {
        // 兜底：选第一个候选
        if (!st.cands.empty()) {
            const CandInfo& cd = st.cands[0];
            char buf[160];
            snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"fallback\"}",
                     cd.id.c_str(), cd.powerPct);
            out = buf;
        } else {
            double ang = 0;
            if (c.haveCue && !c.legal.empty()) {
                Ball* t = c.legal[0];
                ang = std::atan2(t->y - c.cueY, t->x - c.cueX);
            }
            char buf[128];
            snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":45,\"reason\":\"none\"}", rad2deg(ang));
            out = buf;
        }
    }

    // 更新记忆，供下一杆推断分组
    remember(aimedNum, aimedBreak);

    if (getenv("YIGAN_DEBUG")) {
        static ofstream fs("yigan_debug.log", ios::app);
        fs << "G=" << st.game << " cur=" << st.current << " open=" << st.openTable
           << " legal=";
        for (auto* l : c.legal) fs << l->num << ",";
        fs << " cue=" << c.cueX << "," << c.cueY << " tgt=" << aimedNum
           << " out=" << out << "\n";
        // 重新模拟一次这一杆，记录引擎视角的首碰
        double ang = 0, pw = 0.5;
        if (out.find("\"angle\"") != string::npos) {
            sscanf(out.c_str(), "{\"angle\":%lf,\"power\":%lf", &ang, &pw);
            pw /= 100.0;
            ShotSim ds = runShot(c, c.g, deg2rad(ang), pw, aimedNum);
            fs << "   -> simFirst=" << ds.firstNum << " potted=" << ds.pottedCount
               << " cuePotted=" << ds.cuePotted << " foul=" << ds.foul << "\n";
        }
        fs.flush();
    }

    return out.c_str();
}
