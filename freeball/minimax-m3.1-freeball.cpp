// freeball.cpp — 自由球（ball in hand / inHand）处理模块
//
// ── 机制（已用 referee.exe 实测确认）──────────────────────────────
//   1. 自由球时 state JSON 里：
//        "inHand": true
//        "cue": null                <- 白球不在台面（balls 里没有 id 0）
//        "cands": [[id,target,pocket,cutDeg,powerPct,cueX,cueY], ...]
//      每个候选自带它假设的**白球落点** cueX/cueY —— 自由球的摆球自由度
//      完全编码在候选里。
//   2. 决策输出里**没有**摆球坐标字段。可用的只有：
//        {"id":"A3"}                 选候选（摆球位置 + 角度 + 力度全由它定）
//        {"id":"A3","power":62}      选候选 + 覆盖力度  ← 唯一可调的旋钮
//        {"angle":45.2,"power":70}   只给角度（真机上自由球时白球位置不明确）
//   3. 实测（probe2/probe3）：裁判里 **id 优先于 angle**。
//      输出 {"id":"A1","angle":123.4,"power":50} → 实际打的是 A1 的角度、50% 力度。
//      结论：自由球要「摆球 + 角度」就只能走 id，只能微调力度。
//
// ── 本模块做什么 ─────────────────────────────────────────────────
//   在所有候选里挑一个「摆球位置好 + 目标球好打」的，用引擎真实物理
//   （yigan_sim.h 的 shoot，2.7.0 逐行对齐真机）标定力度，
//   选能进球且下一杆有利的那个，输出 {"id":...,"power":...}。
//
// ── 用法 ─────────────────────────────────────────────────────────
//   A. 当模块用（推荐）：#include "freeball.cpp" 后调用
//          std::string r = fb::decideInHand(json);
//      返回空串 = 不是自由球局面，走你自己的原逻辑。
//   B. 单独当算法交：直接编译本文件 → 导出 yigan_decide，
//      自由球走本模块，其余局面转发给 YG_BASE_DLL 指定的基线 dll。
//   C. 集成进自己的 algo.cpp：在 decide() 开头加
//          std::string fbAns = fb::decideInHand(stateJson);
//          if (!fbAns.empty()) return fbAns.c_str();

#include "player_api.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace yigan;

namespace fb {

// ---------------------------------------------------------------- 预算
constexpr double BUDGET_MS = 26.0;      // 真机单杆 < 50ms，留足余量

inline double elapsedMs(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
}

inline double D(double x1, double y1, double x2, double y2) {
    return std::hypot(x2 - x1, y2 - y1);
}

int pocketIndex(const std::string& name) {
    for (int i = 0; i < 6; i++)
        if (name == POCKETS[i].name || name == POCKETS[i].id) return i;
    return -1;
}

BallType typeFromChar(char c) {
    switch (c) {
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'Q': return CUE;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    return SOLID;
}

// ---------------------------------------------------------------- 局面
struct Scene {
    Game g;
    std::vector<Ball*> objects;   // 台面上的非白球
    std::vector<int> legal;       // 合法目标 id
    bool cueOnTable = false;      // 白球已经在台面上（不需要摆）
    bool eightDanger = false;     // 黑八在台且不在合法集里
    bool onlyEight = false;       // 只剩黑八可打
};

Scene buildScene(const State& st) {
    Scene s;
    s.g.R = st.R > 0 ? st.R : 11.2;
    if      (st.game.find("九球")   != std::string::npos) s.g.mode = M_9BALL;
    else if (st.game.find("十球")   != std::string::npos) s.g.mode = M_10BALL;
    else if (st.game.find("轮转")   != std::string::npos) s.g.mode = M_ROTATION;
    else if (st.game.find("斯诺克") != std::string::npos)
        s.g.mode = (st.game.find("6") != std::string::npos) ? M_SNOOKER6 : M_SNOOKER;
    else s.g.mode = M_8BALL;
    s.g.current = st.current;
    s.g.breakShot = st.breakShot;
    s.g.openTable = st.openTable;
    s.g.ballInHand = st.inHand;
    s.g.ballOn = st.target.empty() ? "red" : st.target;

    for (auto& bi : st.balls) {
        Ball b;
        b.id = bi.id; b.num = bi.num; b.type = typeFromChar(bi.type);
        b.x = bi.x; b.y = bi.y; b.active = true;
        if (b.type == COLOR) b.value = bi.num;
        s.g.balls.push_back(b);
    }
    for (auto& b : s.g.balls) if (b.active && b.id != 0) s.objects.push_back(&b);
    s.cueOnTable = (s.g.cueBall() != nullptr);

    // 合法目标：候选的 target 全来自引擎 legalTargets()，权威。
    // 但候选里也会混安全球（pocket 为空），判组时要用带 pocket 的那批。
    std::vector<int> potIds, allIds;
    for (auto& ci : st.cands) {
        if (ci.target <= 0) continue;
        if (std::find(allIds.begin(), allIds.end(), ci.target) == allIds.end())
            allIds.push_back(ci.target);
        if (!ci.pocket.empty() &&
            std::find(potIds.begin(), potIds.end(), ci.target) == potIds.end())
            potIds.push_back(ci.target);
    }
    s.legal = potIds.empty() ? allIds : potIds;
    if (s.legal.empty())
        for (auto* b : s.objects) s.legal.push_back(b->id);

    if (s.g.mode == M_8BALL) {
        for (auto* b : s.objects) {
            if (b->num != 8) continue;
            bool legal = std::find(s.legal.begin(), s.legal.end(), b->id) != s.legal.end();
            if (!legal) s.eightDanger = true;
        }
        s.onlyEight = true;
        for (int id : s.legal) {
            Ball* b = s.g.findById(id);
            if (b && b->num != 8) { s.onlyEight = false; break; }
        }
    }
    return s;
}

// 白球落点合法（在台内、不与其它球重叠）
bool placementOk(const Scene& s, double cx, double cy) {
    if (cx < TABLE_X + s.g.R || cx > TABLE_X + TABLE_W - s.g.R) return false;
    if (cy < TABLE_Y + s.g.R || cy > TABLE_Y + TABLE_H - s.g.R) return false;
    for (auto* b : s.objects)
        if (D(cx, cy, b->x, b->y) < 2 * s.g.R + 0.5) return false;
    return true;
}

// 白球停点对下一杆的友好度（越大越好）
double positionScore(Scene& s, double ex, double ey, const std::vector<int>& potted) {
    if (ex < 0) return -1e6;                        // 白球落袋
    double best = -1e9;
    for (int id : s.legal) {
        Ball* t = s.g.findById(id);
        if (!t) continue;
        if (std::find(potted.begin(), potted.end(), id) != potted.end()) continue;
        for (int i = 0; i < 6; i++) {
            Ball cue; cue.id = 0; cue.type = CUE; cue.x = ex; cue.y = ey;
            Cand c;
            if (potCandidate(s.g, &cue, t, POCKETS[i], ex, ey, c))
                best = std::max(best, c.score);
        }
    }
    if (best < -1e8) return -200.0;                 // 下一杆没得打
    double dCue = 1e9;
    for (int id : s.legal) {
        Ball* t = s.g.findById(id);
        if (t) dCue = std::min(dCue, D(ex, ey, t->x, t->y));
    }
    double edge = std::min({ex - TABLE_X, TABLE_X + TABLE_W - ex,
                             ey - TABLE_Y, TABLE_Y + TABLE_H - ey});
    return best * 0.25 - std::fabs(dCue - 170.0) * 0.5 - std::max(0.0, 35.0 - edge) * 3.0;
}

// ---------------------------------------------------------------- 模拟
struct Outcome {
    bool foul = false, cuePotted = false;
    int nPot = 0;
    bool targetPotted = false;
    double ex = -1, ey = -1;
    std::vector<int> potted;
};

// 摆白球 → 打 → 判罚。angle 必须是**候选自己的几何角度**，
// 因为裁判在输出 id 时用的就是这个角度（id 优先于 angle）。
Outcome simulate(Scene& s, double cx, double cy, double ang, double pw, int targetId) {
    Outcome o;
    Game t = s.g;
    Ball* cue = t.cueBall();
    if (!cue) {
        Ball nb; nb.id = 0; nb.num = 0; nb.type = CUE;
        nb.x = cx; nb.y = cy; nb.active = true;
        t.balls.push_back(nb);
        cue = t.cueBall();
    } else {
        cue->x = cx; cue->y = cy; cue->vx = cue->vy = 0;
    }
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, ang, pw);

    for (int id : t.pottedThisShot) {
        if (id == 0) { o.cuePotted = true; continue; }
        o.nPot++;
        o.potted.push_back(id);
        if (id == targetId) o.targetPotted = true;
    }
    if (!t.firstContact) o.foul = true;
    else if (std::find(s.legal.begin(), s.legal.end(), t.firstContact->id) == s.legal.end())
        o.foul = true;
    if (o.cuePotted) o.foul = true;
    Ball* cb = t.findById(0);
    if (cb && cb->active) { o.ex = cb->x; o.ey = cb->y; }
    return o;
}

// ---------------------------------------------------------------- 候选评估
struct Best {
    bool have = false;
    std::string id;
    double power = 0.5;
    double score = -1e18;
    bool pot = false;
};

// 复现裁判给候选的角度。
// 裁判在 id 命中时用的角度 = 幽灵球几何（目标球沿「目标→袋口」方向退 2R，
// 白球瞄这个幽灵球）。这里**不复刻 potCandidate 的拒绝条件**，只用几何公式，
// 这样即使真机的候选生成条件略有差异，角度仍然对得上。
bool candidateAngle(Scene& s, const CandInfo& ci, double cx, double cy,
                    double& angle, double& cueDist, double& objDist, double& cutDeg) {
    int pk = pocketIndex(ci.pocket);
    if (pk < 0) return false;
    Ball* target = s.g.findById(ci.target);
    if (!target) return false;
    const Pocket& P = POCKETS[pk];
    double ox = P.x - target->x, oy = P.y - target->y;
    double ol = hypot2(ox, oy);
    if (ol < 1e-6) return false;
    ox /= ol; oy /= ol;
    double gx = target->x - ox * 2 * s.g.R, gy = target->y - oy * 2 * s.g.R;
    double cdx = gx - cx, cdy = gy - cy;
    double cd = hypot2(cdx, cdy);
    if (cd < 1e-6) return false;
    angle = std::atan2(cdy, cdx);
    cueDist = cd;
    objDist = ol;
    cutDeg = std::acos(clampd((cdx / cd) * ox + (cdy / cd) * oy, -1, 1)) * 180 / PI;
    return true;
}

// 评估一个候选：标定力度 → 打分
Best evaluateCand(Scene& s, const CandInfo& ci, std::chrono::steady_clock::time_point t0) {
    Best best;
    if (ci.target <= 0) return best;

    // 摆球位置：白球已在台面就用台面的；否则用候选自带的 cueX/cueY
    double cx = ci.cueX, cy = ci.cueY;
    if (s.cueOnTable) {
        Ball* c0 = s.g.cueBall();
        cx = c0->x; cy = c0->y;
    } else if (!placementOk(s, cx, cy)) {
        cx = TABLE_X + TABLE_W * 0.22;
        cy = TABLE_Y + TABLE_H / 2;
        if (!placementOk(s, cx, cy)) return best;
    }

    double angle = 0, cueDist = 0, objDist = 0, cutDeg = 0;
    bool geom = candidateAngle(s, ci, cx, cy, angle, cueDist, objDist, cutDeg);
    double needPower;
    if (geom) {
        // 解析式力度：白球要跑完「到接触点 + 目标球到袋口」的路程，
        // 切角越大损失越多（除以 cos(cut)）。
        double cosCut = std::max(0.30, std::cos(cutDeg * PI / 180.0));
        double need = std::sqrt(2.0 * FRICTION * (cueDist + objDist * 0.8 + 40.0)) / cosCut;
        needPower = clampd((need - 230.0) / 1270.0, 0.15, 0.97);
    } else {
        // 几何复现不出来（安全球或路径被挡）→ 只做安全球：直打目标球
        Ball* t = s.g.findById(ci.target);
        if (!t) return best;
        angle = std::atan2(t->y - cy, t->x - cx);
        needPower = 0.42;
    }

    auto tryShot = [&](double p) {
        if (elapsedMs(t0) > BUDGET_MS) return;
        Outcome o = simulate(s, cx, cy, angle, clampd(p, 0.10, 0.98), ci.target);
        double sc;
        if (o.foul) {
            sc = -5000.0;
        } else if (o.targetPotted) {
            sc = 2000.0 + o.nPot * 300.0 + positionScore(s, o.ex, o.ey, o.potted);
            if (s.onlyEight && ci.target != 8) sc -= 5000.0;   // 提前碰黑八 = 判负
        } else {
            // 没进球：不犯规有价值，且白球要停在难打的地方
            sc = -300.0 + positionScore(s, o.ex, o.ey, o.potted);
            if (s.eightDanger) sc -= 200.0;
        }
        if (sc > best.score) {
            best.score = sc; best.have = true; best.id = ci.id;
            best.power = clampd(p, 0.10, 0.98); best.pot = o.targetPotted;
        }
    };

    // 力度序列：**力度是自由球里唯一的自由旋钮**（角度/摆球位置由 id 携带）。
    // 几何力度命中率只有 1.5%，标定后能到 60%+ —— 所以重点是搜力度。
    // 以解析式 needPower 为中心细搜，再粗扫一遍兜底。
    const double fine[] = { 1.00, 1.06, 0.94, 1.12, 0.88, 1.18, 0.82,
                            1.24, 0.76, 1.30, 0.72 };
    for (double k : fine) tryShot(needPower * k);
    if (!best.pot) {
        const double coarse[] = { 0.30, 0.40, 0.50, 0.60, 0.70, 0.80, 0.90 };
        for (double p : coarse) tryShot(p);
    }
    return best;
}

// ---------------------------------------------------------------- 主入口
// 返回空串 = 不是自由球局面。
std::string decideInHand(const char* json) {
    if (!json) return "";
    State st = parseState(json);
    bool inHand = st.inHand || st.cue.size() != 2;
    if (!inHand) return "";
    if (st.cands.empty()) return "";

    Scene s = buildScene(st);
    if (s.legal.empty()) return "";

    auto t0 = std::chrono::steady_clock::now();
    Best best;

    for (auto& ci : st.cands) {
        if (ci.target <= 0) continue;
        // 八球：黑八提前碰 = 直接判负，跳过
        if (s.g.mode == M_8BALL && !s.g.openTable) {
            Ball* t = s.g.findById(ci.target);
            if (t && t->num == 8 && !s.onlyEight) continue;
        }
        Best b = evaluateCand(s, ci, t0);
        if (b.have && b.score > best.score) best = b;
        // 已经找到能进球且走位不错的 → 收工
        if (best.pot && best.score > 1800.0) break;
        if (elapsedMs(t0) > BUDGET_MS) break;
    }

    char buf[128];
    if (!best.have) {
        // 兜底：用第一个候选，朝它的目标球打
        const CandInfo& ci = st.cands[0];
        Ball* t = s.g.findById(ci.target);
        if (!t) return "";
        double cx = ci.cueX, cy = ci.cueY;
        if (s.cueOnTable) { Ball* c0 = s.g.cueBall(); cx = c0->x; cy = c0->y; }
        else if (!placementOk(s, cx, cy)) { cx = TABLE_X + TABLE_W * 0.22; cy = TABLE_Y + TABLE_H / 2; }
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":42,\"reason\":\"fb-fallback\"}", ci.id.c_str());
        return buf;
    }

    std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.1f,\"reason\":\"fb %s\"}",
                  best.id.c_str(), best.power * 100, best.pot ? "pot" : "safe");
    return buf;
}

}  // namespace fb

// ==================================================================== 独立入口
#ifndef FB_NO_STANDALONE
namespace {

std::string callBase(const char* json) {
    const char* path = std::getenv("YG_BASE_DLL");
    if (!path || !*path) return "";
    static HMODULE mod = nullptr;
    static const char* (*fn)(const char*) = nullptr;
    if (!mod) {
        mod = LoadLibraryA(path);
        if (!mod) return "";
        fn = (const char* (*)(const char*))GetProcAddress(mod, "yigan_decide");
        if (!fn) return "";
    }
    const char* r = fn(json);
    return r ? std::string(r) : std::string();
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* json) {
    static std::string out;
    try {
        std::string r = fb::decideInHand(json);
        if (!r.empty()) { out = r; return out.c_str(); }
        out = callBase(json);
        if (out.empty()) out = "{\"id\":\"A1\"}";
    } catch (...) {
        out = "{\"id\":\"A1\"}";
    }
    return out.c_str();
}
#endif
