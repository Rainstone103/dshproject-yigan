// algo.cpp — 一杆清台 C++ 算法
//
// 核心：把局面还原成引擎状态，用 simulate/shoot 对候选杆做数值校准，
// 只选真实可进、首触合法、白球安全的球，并按下一杆可打性做简单走位评分。
// 标准 C++17，无第三方依赖。

#include "player_api.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace yigan;

namespace {

struct Vec2 { double x = 0, y = 0; };

inline Vec2 unit(double x, double y) {
    double l = std::sqrt(x * x + y * y);
    if (l < 1e-9) return {1, 0};
    return {x / l, y / l};
}

inline double degOf(double r) { return r * 180.0 / PI; }
inline double radOf(double d) { return d * PI / 180.0; }
inline double clampv(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }

Mode parseMode(const std::string& game) {
    if (game.find("八球") != std::string::npos) return M_8BALL;
    if (game.find("九球") != std::string::npos) return M_9BALL;
    if (game.find("十球") != std::string::npos) return M_10BALL;
    if (game.find("轮转") != std::string::npos) return M_ROTATION;
    if (game.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

BallType ballType(char c) {
    switch (c) {
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
        default:  return CUE;
    }
}

int parseGroup(const std::string& s) {
    if (s == "S" || s == "0" || s.find("全色") != std::string::npos ||
        s.find("solid") != std::string::npos) return 0;
    if (s == "T" || s == "1" || s.find("花色") != std::string::npos ||
        s.find("strip") != std::string::npos) return 1;
    return -1;
}

int pocketIndex(const State& st, const std::string& name) {
    static const char* names[6] = {
        "左上角袋", "上中袋", "右上角袋",
        "左下角袋", "下中袋", "右下角袋"
    };
    for (int i = 0; i < 6; i++) if (name == names[i]) return i;
    // 兜底：用短名匹配（真机偶尔只给 tl/tm/...）
    static const char* shortNames[6] = {"tl", "tm", "tr", "bl", "bm", "br"};
    for (int i = 0; i < 6; i++) if (name == shortNames[i]) return i;
    return -1;
}

const BallInfo* findTargetBall(const State& st, int token) {
    for (const auto& b : st.balls) if (b.id != 0 && b.id == token) return &b;
    for (const auto& b : st.balls) if (b.id != 0 && b.num == token) return &b;
    return nullptr;
}

Game buildGame(const State& st, const JVal& root) {
    Game g;
    g.mode = parseMode(st.game);
    g.R = st.R;
    g.balls.clear();

    for (const auto& b : st.balls) {
        Ball x;
        x.id = b.id;
        x.num = b.num;
        x.type = ballType(b.type);
        x.x = b.x;
        x.y = b.y;
        x.vx = x.vy = 0;
        x.active = true;
        x.value = (x.type == COLOR) ? x.num : 0;
        x.colorName = "";
        g.balls.push_back(x);
    }

    const JVal& players = root["players"];
    for (int i = 0; i < 2; i++) {
        g.players[i].name = players[(size_t)i][(size_t)0].s();
        g.players[i].score = (int)players[(size_t)i][(size_t)1].n();
        g.players[i].group = parseGroup(players[(size_t)i][(size_t)2].s());
    }
    g.current = (st.current == 1) ? 1 : 0;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.over = false;
    g.winner = -1;

    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        int reds = 0;
        for (const auto& b : g.balls) if (b.type == RED) reds++;
        g.redsLeft = reds;
        bool colorOn = false;
        for (const auto& c : st.cands) {
            if (c.pocket.empty()) continue;
            const BallInfo* b = findTargetBall(st, c.target);
            if (b && b->type == 'C') colorOn = true;
        }
        if (reds == 0) g.ballOn = "last-color";
        else g.ballOn = colorOn ? "color" : "red";
    }
    return g;
}

// 候选杆的几何基准杆：返回目标球、袋口、ghost-ball 角度与切角
struct Resolved {
    bool ok = false;
    const BallInfo* target = nullptr;
    int pocketIdx = -1;
    double angle = 0;   // 弧度
    double cut = 0;     // 度
    double power = 0.5; // 0..1
    bool potShot = false;
};

Resolved resolveCandidate(const State& st, const CandInfo& c, bool useCuePos) {
    Resolved r;
    r.power = clampv(c.powerPct / 100.0, 0.1, 1.0);
    r.target = findTargetBall(st, c.target);
    if (!r.target) return r;

    double cx = (st.cue.size() == 2) ? st.cue[0] : c.cueX;
    double cy = (st.cue.size() == 2) ? st.cue[1] : c.cueY;
    if (useCuePos && (st.cue.size() != 2)) { cx = c.cueX; cy = c.cueY; }

    if (c.pocket.empty()) {
        // 安全球：直接朝目标球中心推
        r.angle = std::atan2(r.target->y - cy, r.target->x - cx);
        r.cut = 0;
        r.ok = true;
        r.potShot = false;
        // 若 token 同时匹配多球（如斯诺克红球 num=0），优先离白球近且有遮挡风险的
        for (const auto& b : st.balls) {
            if (b.id == 0 || (b.id != c.target && b.num != c.target)) continue;
            if (b.num != 0) continue;
            double d = std::hypot(b.x - cx, b.y - cy);
            double bd = std::hypot(r.target->x - cx, r.target->y - cy);
            if (d < bd) r.target = &b;
        }
        r.angle = std::atan2(r.target->y - cy, r.target->x - cx);
        return r;
    }

    int pi = pocketIndex(st, c.pocket);
    if (pi < 0 || (int)st.pockets.size() < 12) return r;
    double px = st.pockets[(size_t)pi * 2];
    double py = st.pockets[(size_t)pi * 2 + 1];
    Vec2 od = unit(px - r.target->x, py - r.target->y);
    double gx = r.target->x - od.x * (2 * st.R);
    double gy = r.target->y - od.y * (2 * st.R);

    // 在 id / num 均可能匹配时，用切角与候选给出的 cutDeg 对齐，挑出真正目标球
    const BallInfo* best = nullptr;
    double bestErr = 1e18, bestAng = 0, bestCut = 0;
    for (const auto& b : st.balls) {
        if (b.id == 0 || (b.id != c.target && b.num != c.target)) continue;
        Vec2 bd = unit(px - b.x, py - b.y);
        double bgx = b.x - bd.x * (2 * st.R);
        double bgy = b.y - bd.y * (2 * st.R);
        Vec2 cd = unit(bgx - cx, bgy - cy);
        double dot = cd.x * bd.x + cd.y * bd.y;
        double cut = degOf(std::acos(clampv(dot, -1, 1)));
        double err = std::fabs(cut - c.cutDeg);
        if (err < bestErr) {
            bestErr = err;
            best = &b;
            bestAng = std::atan2(bgy - cy, bgx - cx);
            bestCut = cut;
        }
    }
    if (!best || bestErr > 12.0) {
        // 几何误差太大时仍用默认匹配，但让物理校准去修正
        best = r.target;
        Vec2 bd = unit(px - best->x, py - best->y);
        double bgx = best->x - bd.x * (2 * st.R);
        double bgy = best->y - bd.y * (2 * st.R);
        bestAng = std::atan2(bgy - cy, bgx - cx);
        Vec2 cd = unit(bgx - cx, bgy - cy);
        bestCut = degOf(std::acos(clampv(cd.x * bd.x + cd.y * bd.y, -1, 1)));
    }
    r.target = best;
    r.pocketIdx = pi;
    r.angle = bestAng;
    r.cut = bestCut;
    r.ok = true;
    r.potShot = true;
    return r;
}

// 下一杆可打性：越大越好
double nextShotQuality(Game& g, double R) {
    Ball* cue = g.cueBall();
    if (!cue) return 0;
    auto targets = legalTargets(g);
    double best = 0;
    for (Ball* b : targets) {
        if (!b || !b->active) continue;
        for (int i = 0; i < 6; i++) {
            Vec2 od = unit(POCKETS[i].x - b->x, POCKETS[i].y - b->y);
            double gx = b->x - od.x * (2 * R);
            double gy = b->y - od.y * (2 * R);
            if (gx < TABLE_X + R || gx > TABLE_X + TABLE_W - R ||
                gy < TABLE_Y + R || gy > TABLE_Y + TABLE_H - R) continue;
            Vec2 cd = unit(gx - cue->x, gy - cue->y);
            double cut = degOf(std::acos(clampv(cd.x * od.x + cd.y * od.y, -1, 1)));
            if (cut > 72) continue;
            if (!pathClear(g, cue->x, cue->y, gx, gy, cue, b, 2 * R - 0.6)) continue;
            if (!pathClear(g, b->x, b->y, POCKETS[i].x, POCKETS[i].y, b, cue, 2 * R - 0.6)) continue;
            double d1 = std::hypot(gx - cue->x, gy - cue->y);
            double d2 = std::hypot(POCKETS[i].x - b->x, POCKETS[i].y - b->y);
            double q = 110 - cut * 0.45 - d1 * 0.025 - d2 * 0.012;
            if (q > best) best = q;
        }
    }
    return best;
}

struct Eval {
    bool targetPotted = false;
    bool cuePotted = false;
    bool firstLegal = false;
    bool badEight = false;
    bool noFoul = false;
    bool validPot = false;
    int pottedScore = 0;
    double cueEndX = 0, cueEndY = 0;
    double quality = 0;
};

bool isLegalFirst(const Game& g, Ball* first) {
    if (!first) return false;
    Game& gg = const_cast<Game&>(g);
    auto legal = legalTargets(gg);
    for (Ball* b : legal) if (b && b->id == first->id) return true;
    return false;
}

Eval evaluateShot(const Game& g, double angle, double power, int targetId,
                  bool isPotShot, bool wantPosition) {
    Game t = g;
    shoot(t, angle, power);

    Eval e;
    e.firstLegal = isLegalFirst(g, t.firstContact);
    e.pottedScore = 0;
    bool eightOnTable = false;
    for (const auto& b : g.balls) if (b.active && b.num == 8) eightOnTable = true;

    for (int id : t.pottedThisShot) {
        if (id == 0) { e.cuePotted = true; continue; }
        Ball* b = t.findById(id);
        if (!b) continue;
        if (id == targetId) e.targetPotted = true;
        e.pottedScore += (g.mode == M_ROTATION) ? b->num : 1;
        if (b->num == 8 && g.mode == M_8BALL) {
            // 自己球没清完（或开放桌）时打进黑八直接判负
            int ownLeft = 0;
            int group = g.players[g.current].group;
            if (!g.openTable && group >= 0) {
                for (const auto& x : g.balls)
                    if (x.active && x.id != 0 && typeOfNum(x.num) == group) ownLeft++;
            } else {
                ownLeft = eightOnTable ? 1 : 0;
            }
            if (ownLeft > 0) e.badEight = true;
        }
    }
    e.noFoul = e.firstLegal && !e.cuePotted && !e.badEight;
    e.validPot = isPotShot && e.firstLegal && !e.cuePotted && !e.badEight && e.targetPotted;

    Ball* cue = t.cueBall();
    if (cue) { e.cueEndX = cue->x; e.cueEndY = cue->y; }
    if (wantPosition && e.validPot) e.quality = nextShotQuality(t, g.R);
    return e;
}

struct Choice {
    bool found = false;
    double angle = 0, power = 0.5;
    double score = -1e18;
    bool pot = false;
    int targetId = -1;
};

inline void clampAngle(double& a) {
    while (a > PI) a -= 2 * PI;
    while (a < -PI) a += 2 * PI;
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    State st = parseState(stateJson);

    JParser jp(stateJson);
    JVal root = jp.parse();
    Game g = buildGame(st, root);

    auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::milliseconds(28);
    auto timeUp = [&]() { return std::chrono::steady_clock::now() >= deadline; };

    Choice best;
    int simulations = 0;

    auto tryShot = [&](double angle, double power, int targetId, bool potShot, double bonus) -> bool {
        if (timeUp() || simulations > 750) return false;
        simulations++;
        clampAngle(angle);
        Eval e = evaluateShot(g, angle, clampv(power, 0.1, 1.0), targetId, potShot, potShot);
        double sc = -1e18;
        if (e.validPot) {
            sc = 1000.0 + e.quality - power * 35.0 + bonus;
            if (g.mode == M_9BALL || g.mode == M_10BALL) {
                for (int num : {9, 10}) {
                    if ((g.mode == M_9BALL && num == 9) || (g.mode == M_10BALL && num == 10)) {
                        for (const auto& b : g.balls)
                            if (b.active && b.num == num && b.id == targetId) sc += 300;
                    }
                }
            }
        } else if (!potShot && e.noFoul) {
            sc = 200.0 - power * 25.0 + bonus;
            // 安全球：白球离袋口远一些更好
            double bestPocketDist = 1e9;
            for (int i = 0; i < 6; i++) {
                double d = std::hypot(e.cueEndX - st.pockets[(size_t)i * 2],
                                      e.cueEndY - st.pockets[(size_t)i * 2 + 1]);
                if (d < bestPocketDist) bestPocketDist = d;
            }
            sc += std::min(80.0, bestPocketDist * 0.08);
        }
        bool good = potShot ? e.validPot : e.noFoul;
        if (sc > best.score) {
            best.found = true;
            best.score = sc;
            best.angle = angle;
            best.power = clampv(power, 0.1, 1.0);
            best.pot = potShot;
            best.targetId = targetId;
        }
        return good;
    };

    // ---------------- 开球 ----------------
    if (st.breakShot && !st.cands.empty()) {
        Resolved r = resolveCandidate(st, st.cands[0], false);
        if (r.ok) {
            int targetId = r.target ? r.target->id : st.cands[0].target;
            double base = r.angle;
            const double offs[] = {0, 0.4, -0.4, 0.9, -0.9, 1.5, -1.5};
            const double pows[] = {0.95, 1.0, 0.88, 0.8};
            for (double d : offs)
                for (double p : pows) tryShot(base + radOf(d), p, targetId, false, 40);
            if (best.found) {
                char buf[160];
                std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"break\"}",
                              degOf(best.angle), best.power * 100.0);
                out = buf;
                return out.c_str();
            }
            char buf[160];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":95,\"reason\":\"break\"}",
                          degOf(base));
            out = buf;
            return out.c_str();
        }
    }

    // ---------------- 逐个校准进球候选 ----------------
    std::vector<Resolved> resolved;
    resolved.reserve(st.cands.size());
    for (const auto& c : st.cands) resolved.push_back(resolveCandidate(st, c, st.inHand));

    const double angleOffsets[] = {
        0, 0.025, -0.025, 0.05, -0.05, 0.08, -0.08,
        0.12, -0.12, 0.18, -0.18, 0.26, -0.26,
        0.38, -0.38, 0.55, -0.55, 0.8, -0.8
    };

    for (size_t i = 0; i < resolved.size() && !timeUp(); i++) {
        const Resolved& r = resolved[i];
        if (!r.ok || !r.potShot || !r.target) continue;
        int tid = r.target->id;

        // 先在同一几何角度上扫力度；候选力度不一定是真能进的力度
        double baseP = r.power;
        const double ps[] = {
            baseP, 0.95, 0.85, 0.75, 0.65, 0.55, 0.45, 0.35,
            baseP * 0.85, baseP * 0.7, 1.0
        };
        bool got = false;
        for (double p : ps) {
            if (tryShot(r.angle, p, tid, true, 0)) { got = true; break; }
        }

        // 力度不行再微调瞄准点；小角度扰动即可覆盖几何误差
        // 一旦这颗球找到真实可进杆，立刻转去评估后面的候选，避免把预算耗在同一颗球上。
        const double scanP[] = {baseP, 0.75, 0.55, 0.9, 0.4};
        for (double off : angleOffsets) {
            if (timeUp() || got) break;
            for (double p : scanP) {
                if (tryShot(r.angle + radOf(off), p, tid, true, 0)) { got = true; break; }
            }
        }
    }

    // ---------------- 没有可靠进球就打安全球 ----------------
    if (!best.found || !best.pot) {
        Choice safeBest = best;
        best.found = safeBest.found && !safeBest.pot;
        if (!safeBest.found || safeBest.pot) { best.found = false; best.score = -1e18; }
        else best = safeBest;

        const double safeOffs[] = {0, 0.15, -0.15, 0.35, -0.35, 0.7, -0.7, 1.2, -1.2};
        const double safePow[] = {0.28, 0.38, 0.48, 0.2, 0.58};
        for (size_t i = 0; i < resolved.size() && !timeUp(); i++) {
            const Resolved& r = resolved[i];
            if (!r.ok || r.potShot || !r.target) continue;
            int tid = r.target->id;
            bool got = false;
            for (double off : safeOffs) {
                if (timeUp() || got) break;
                for (double p : safePow) {
                    if (tryShot(r.angle + radOf(off), p, tid, false, 0)) { got = true; break; }
                }
            }
        }
        // 再从合法目标里补几个安全球（候选里的安全球可能只有两个）
        if (!best.found && !timeUp()) {
            auto targets = legalTargets(g);
            Ball* cue = g.cueBall();
            if (cue) {
                for (Ball* b : targets) {
                    if (!b || timeUp()) continue;
                    double a = std::atan2(b->y - cue->y, b->x - cue->x);
                    bool got = false;
                    for (double off : safeOffs) {
                        if (timeUp() || got) break;
                        for (double p : safePow) {
                            if (tryShot(a + radOf(off), p, b->id, false, 0)) { got = true; break; }
                        }
                    }
                }
            }
        }
    }

    if (!best.found) {
        // 极端兜底：朝最近合法目标轻推，至少先碰到球
        Ball* cue = g.cueBall();
        double a = 0;
        if (cue) {
            auto targets = legalTargets(g);
            double bd = 1e18;
            for (Ball* b : targets) {
                if (!b) continue;
                double d = std::hypot(b->x - cue->x, b->y - cue->y);
                if (d < bd) { bd = d; a = std::atan2(b->y - cue->y, b->x - cue->x); }
            }
        }
        best.angle = a;
        best.power = 0.35;
    }

    char buf[192];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"cal\"}",
                  degOf(best.angle), best.power * 100.0);
    out = buf;
    return out.c_str();
}
