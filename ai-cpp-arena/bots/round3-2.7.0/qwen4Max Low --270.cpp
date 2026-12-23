// algo.cpp — 一杆清台 C++ 台球算法
// 核心：数值校准候选 -> 物理验证进球 -> 走位评分 -> 安全球/自由球/开球分模式策略。
// 物理与规则引擎 (yigan_sim.h / yigan_engine.h) 在 2.7.0 与 2.8.2 完全一致，
// 故本地模拟对两个版本均精确成立。
#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <algorithm>
#include <csetjmp>
#include <csignal>

using namespace yigan;

// 崩溃保护网：极罕见的非法内存访问时长jmp回退到安全杆，避免拖垮裁判进程。
static jmp_buf g_jmp;
static volatile sig_atomic_t g_guard = 0;
static void crashHandler(int) {
    if (g_guard) { g_guard = 0; longjmp(g_jmp, 1); }
}

// ---------------------------------------------------------------- 时间预算
static std::chrono::steady_clock::time_point g_t0;
static double g_budgetMs = 30.0;
static inline double elapsedMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_t0).count();
}
static inline bool timeUp() { return elapsedMs() > g_budgetMs; }

// ---------------------------------------------------------------- 模式映射
static Mode modeFromName(const std::string& n) {
    if (n.find("斯诺克") != std::string::npos)
        return (n.find("6") != std::string::npos) ? M_SNOOKER6 : M_SNOOKER;
    if (n.find("八球") != std::string::npos) return M_8BALL;
    if (n.find("九球") != std::string::npos) return M_9BALL;
    if (n.find("十球") != std::string::npos) return M_10BALL;
    if (n.find("轮转") != std::string::npos) return M_ROTATION;
    // 2.8.2 额外模式：三球 / 六球，按「先碰最小号」的轮转规则兼容处理
    if (n.find("三球") != std::string::npos) return M_ROTATION;
    if (n.find("六球") != std::string::npos) return M_ROTATION;
    return M_8BALL;
}

static BallType typeFromChar(char c) {
    switch (c) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    return SOLID;
}

// 八球我方组别（跨杆记忆）。裁判不回填 players，cands 又含两组球，
// 故只能靠「开放球桌首进定组」规则自行跟踪：我首进则该组为我方，对手首进则取反。
static int g_myGroup = -1;

// 从局面重建 Game
static Game reconstruct(const State& st) {
    Game g;
    g.mode = modeFromName(st.game);
    g.R = st.R;
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.over = false; g.winner = -1;
    g.players[0].name = "me"; g.players[1].name = "opp";
    g.players[0].group = -1; g.players[1].group = -1;

    for (const auto& bi : st.balls) {
        Ball b;
        b.id = bi.id; b.num = bi.num; b.x = bi.x; b.y = bi.y;
        b.vx = b.vy = 0; b.active = true;
        b.type = typeFromChar(bi.type);
        if (b.type == COLOR) {
            b.value = bi.num;
            switch (bi.num) {
                case 2: b.colorName = "yellow"; break;
                case 3: b.colorName = "green"; break;
                case 4: b.colorName = "brown"; break;
                case 5: b.colorName = "blue"; break;
                case 6: b.colorName = "pink"; break;
                case 7: b.colorName = "black"; break;
            }
        }
        g.balls.push_back(b);
    }

    // 斯诺克 ballOn 来自 target 字段
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        g.ballOn = st.target.empty() ? "red" : st.target;
        int reds = 0;
        for (auto& b : g.balls) if (b.active && b.type == RED) reds++;
        g.redsLeft = reds;
        if (reds == 0 && g.ballOn == "red") g.ballOn = "last-color";
    }

    // 八球分组：用跨杆记忆的 g_myGroup（在 decide 中按首进规则更新）
    if (g.mode == M_8BALL) {
        if (g.breakShot) g_myGroup = -1;
        if (st.potted.empty() && g.openTable) g_myGroup = -1;
        if (!g.openTable && g_myGroup < 0) {
            // 对手在开放球桌首进定组 → 我方取反
            for (int n : st.potted) {
                if (n >= 1 && n <= 7) { g_myGroup = 1; break; }
                if (n >= 9 && n <= 15) { g_myGroup = 0; break; }
            }
        }
        if (!g.openTable && g_myGroup >= 0) {
            g.players[g.current].group = g_myGroup;
            g.players[1 - g.current].group = 1 - g_myGroup;
        }
    }
    return g;
}

// ---------------------------------------------------------------- 几何_pot
// 从任意白球位置 (cx,cy) 对目标球 target 打向袋 p 的几何评分；非法返回 -1。
static double potGeometry(Game& g, double cx, double cy, Ball* target, const Pocket& p,
                          double& angleOut, double& powerOut, double& cutOut) {
    double R = g.R;
    Vec objDir = normv(p.x - target->x, p.y - target->y);
    double gx = target->x - objDir.x * 2 * R;
    double gy = target->y - objDir.y * 2 * R;
    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return -1;
    Vec cueDir = normv(gx - cx, gy - cy);
    double cueDist = hypot2(gx - cx, gy - cy);
    if (cueDist < 2 * R) return -1;
    double cutCos = cueDir.x * objDir.x + cueDir.y * objDir.y;
    double cut = std::acos(clampd(cutCos, -1, 1));
    if (cut > (80 * PI) / 180) return -1;
    Ball* cue = g.cueBall();
    if (!pathClear(g, cx, cy, gx, gy, cue, target, 2 * R - 0.5)) return -1;
    if (!pathClear(g, target->x, target->y, p.x, p.y, target, cue, 2 * R - 0.5)) return -1;
    double objDist = hypot2(p.x - target->x, p.y - target->y);
    double cutDeg = cut * 180 / PI;
    double score = 1100 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
    if (!p.corner) score -= 14;
    angleOut = std::atan2(gy - cy, gx - cx);
    powerOut = clampd(0.34 + cutDeg / 90.0 * 0.26 + (cueDist + objDist) / 1400.0, 0.28, 0.92);
    cutOut = cutDeg;
    return score;
}

// 走位评分：进球后白球停在 (cx,cy)，下一杆合法目标的最佳几何得分（越高越好）。
static double positionScore(Game& g, double cx, double cy, int pottedTargetId) {
    Game g2 = g;
    Ball* pt = g2.findById(pottedTargetId);
    if (pt) pt->active = false;
    // 斯诺克红彩交替
    if (g2.mode == M_SNOOKER || g2.mode == M_SNOOKER6) {
        if (g2.ballOn == "red") g2.ballOn = "color";
        else if (g2.ballOn == "color") {
            int reds = 0; for (auto& b : g2.balls) if (b.active && b.type == RED) reds++;
            g2.ballOn = reds > 0 ? "red" : "last-color";
        }
    }
    // 临时把白球移到 cx,cy 以便 pathClear 忽略白球自身
    Ball* cue2 = g2.cueBall();
    if (cue2) { cue2->x = cx; cue2->y = cy; }
    auto next = legalTargets(g2);
    double best = -1e9;
    for (auto* t : next) {
        for (auto& p : POCKETS) {
            if (hypot2(p.x - t->x, p.y - t->y) < 2 * g2.R) continue;
            double a, pw, cut;
            double s = potGeometry(g2, cx, cy, t, p, a, pw, cut);
            if (s > best) best = s;
        }
    }
    if (best < -1e8) {
        // 没有可进线路：用距最近目标球的距离衡量（越近越好）
        double md = 1e9;
        for (auto* t : next) md = std::min(md, hypot2(cx - t->x, cy - t->y));
        if (md > 1e8) md = 400;
        return -200 - md * 0.3;
    }
    return best;
}

// ---------------------------------------------------------------- 候选搜索
struct ShotEval {
    double angle = 0;       // 弧度
    double power = 0.5;     // 0..1
    int targetId = -1;
    double score = -1e18;
    double cueX = 0, cueY = 0;   // 自由球摆放位置
    bool hasCue = false;
    bool isSafety = false;
    bool pots = false;
};

// 八球：本杆是否会把黑八提前打进（未清完自己组=直接判负）
static bool eightBad(Game& g, const SimResult& r) {
    if (g.mode != M_8BALL) return false;
    bool eightIn = false;
    for (int n : r.pottedNums) if (n == 8) eightIn = true;
    if (!eightIn) return false;
    if (g.breakShot) return false; // 开球黑八回摆
    Player& p = g.players[g.current];
    if (g.openTable || p.group < 0) return true; // 开放球桌进黑八=负
    int ownBefore = countGroup(g, g.current, p.group);
    int ownPotted = 0;
    for (int n : r.pottedNums) if (n != 8 && typeOfNum(n) == p.group) ownPotted++;
    return (ownBefore - ownPotted) > 0;
}

// 对一个几何候选做数值校准，找到首个「目标进+白球不进+首触合法」的参数。
static bool calibrate(Game& g, double baseAngle, double basePower, int targetId,
                      double& outA, double& outP) {
    const double powers[] = {basePower, 0.45, 0.55, 0.65, 0.35, 0.75, 0.30, 0.85, 0.90};
    // 先试几何角度 + 多力度
    for (double p : powers) {
        if (timeUp()) return false;
        SimResult r = simulateShot(g, baseAngle, p, targetId);
        if (r.targetPotted && !r.cuePotted && r.firstLegal && !eightBad(g, r)) { outA = baseAngle; outP = p; return true; }
    }
    // 再搜角度偏移
    const double offs[] = {0.3, -0.3, 0.6, -0.6, 0.9, -0.9, 1.3, -1.3, 1.8, -1.8};
    const double sp[] = {basePower, 0.5, 0.65, 0.4};
    for (double od : offs) {
        double a = baseAngle + od * PI / 180.0;
        for (double p : sp) {
            if (timeUp()) return false;
            SimResult r = simulateShot(g, a, p, targetId);
            if (r.targetPotted && !r.cuePotted && r.firstLegal && !eightBad(g, r)) { outA = a; outP = p; return true; }
        }
    }
    return false;
}

// 模式相关加分
static double modeBonus(Game& g, const SimResult& r, int targetId) {
    Ball* tb = g.findById(targetId);
    double bonus = 0;
    if (g.mode == M_8BALL) {
        if (tb && tb->num == 8) bonus += 5000; // 清台后打黑八=获胜
    } else if (g.mode == M_9BALL || g.mode == M_10BALL) {
        int key = (g.mode == M_10BALL) ? 10 : 9;
        for (int n : r.pottedNums) if (n == key) bonus += 5000; // 打进关键球=获胜
        // 鼓励多进球
        bonus += r.pottedCount * 30;
    } else if (g.mode == M_ROTATION) {
        for (int n : r.pottedNums) bonus += n * 12; // 按号码计分
    } else if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        if (tb) {
            if (tb->type == COLOR) bonus += tb->value * 40; // 彩球分值越高越好
            else bonus += 20;
        }
        bonus += r.pottedCount * 15;
    }
    return bonus;
}

// 生成并评估所有进球候选，返回最佳。
static ShotEval bestPotShot(Game& g) {
    ShotEval best;
    auto targets = legalTargets(g);
    Ball* cue = g.cueBall();
    if (!cue || targets.empty()) return best;

    // 生成几何候选
    struct Gen { Ball* t; const Pocket* p; double score, angle, power, cut; };
    std::vector<Gen> gens;
    for (auto* t : targets) {
        // 八球未清完自己组时绝不碰黑八
        if (g.mode == M_8BALL && t->num == 8) {
            Player& p = g.players[g.current];
            int own = p.group >= 0 ? countGroup(g, g.current, p.group) : 1;
            if (own > 0) continue;
        }
        for (auto& p : POCKETS) {
            if (hypot2(p.x - t->x, p.y - t->y) < 2 * g.R) continue;
            double a, pw, cut;
            double s = potGeometry(g, cue->x, cue->y, t, p, a, pw, cut);
            if (s < 0) continue;
            if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6)
                s += (t->value ? t->value : 1) * 11;
            gens.push_back({t, &p, s, a, pw, cut});
        }
    }
    std::sort(gens.begin(), gens.end(), [](const Gen& a, const Gen& b) { return a.score > b.score; });

    int maxCands = 8;
    int tried = 0;
    for (auto& gen : gens) {
        if (tried >= maxCands || timeUp()) break;
        tried++;
        double a, p;
        if (!calibrate(g, gen.angle, gen.power, gen.t->id, a, p)) continue;
        SimResult r = simulateShot(g, a, p, gen.t->id);
        if (!r.targetPotted || r.cuePotted || !r.firstLegal || eightBad(g, r)) continue;
        double pos = positionScore(g, r.cueEndX, r.cueEndY, gen.t->id);
        double potEase = 1000 - gen.cut * 6.0;
        double total = potEase * 0.45 + pos * 0.55 + modeBonus(g, r, gen.t->id);
        if (total > best.score) {
            best.angle = a; best.power = p; best.targetId = gen.t->id;
            best.score = total; best.pots = true;
            best.cueX = cue->x; best.cueY = cue->y; best.hasCue = true;
        }
    }
    return best;
}

// ---------------------------------------------------------------- 安全球
static ShotEval bestSafety(Game& g) {
    ShotEval best;
    auto targets = legalTargets(g);
    Ball* cue = g.cueBall();
    if (!cue || targets.empty()) return best;
    const double powers[] = {0.30, 0.40, 0.50, 0.62, 0.75};
    for (auto* t : targets) {
        if (g.mode == M_8BALL && t->num == 8) {
            Player& p = g.players[g.current];
            int own = p.group >= 0 ? countGroup(g, g.current, p.group) : 1;
            if (own > 0) continue;
        }
        double baseA = std::atan2(t->y - cue->y, t->x - cue->x);
        // 直接撞向目标球 + 轻微偏移，制造不同白球停点
        const double offs[] = {0.0, 0.06, -0.06};
        for (double od : offs) {
            double a = baseA + od;
            for (double p : powers) {
                if (timeUp()) return best;
                SimResult r = simulateShot(g, a, p, t->id);
                if (!r.firstLegal || r.cuePotted || eightBad(g, r)) continue;
                // 对手下一杆最佳几何得分（越低对我越有利）
                double oppEase = -1e9;
                {
                    Game g2 = g;
                    Ball* c2 = g2.cueBall();
                    if (c2) { c2->x = r.cueEndX; c2->y = r.cueEndY; }
                    // 交换击球方
                    g2.current = 1 - g2.current;
                    if (g2.mode == M_SNOOKER || g2.mode == M_SNOOKER6) {
                        // 安全球后目标球类型可能切换，近似保持
                    }
                    auto ot = legalTargets(g2);
                    for (auto* tt : ot) {
                        for (auto& pk : POCKETS) {
                            double aa, pp, cc;
                            double s = potGeometry(g2, r.cueEndX, r.cueEndY, tt, pk, aa, pp, cc);
                            if (s > oppEase) oppEase = s;
                        }
                    }
                }
                double total = -oppEase * 0.6 - hypot2(r.cueEndX - t->x, r.cueEndY - t->y) * 0.05;
                if (r.pottedCount > 0) total += 400; // 安全球意外进球=继续出杆，很好
                if (total > best.score) {
                    best.angle = a; best.power = p; best.targetId = t->id;
                    best.score = total; best.isSafety = true; best.pots = r.pottedCount > 0;
                    best.cueX = cue->x; best.cueY = cue->y; best.hasCue = true;
                }
            }
        }
    }
    return best;
}

// ---------------------------------------------------------------- 自由球摆放
static bool placementValid(Game& g, double x, double y) {
    double R = g.R;
    if (x < TABLE_X + R || x > TABLE_X + TABLE_W - R ||
        y < TABLE_Y + R || y > TABLE_Y + TABLE_H - R) return false;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0) continue;
        if (hypot2(b.x - x, b.y - y) < 2 * R + 0.5) return false;
    }
    return true;
}

static ShotEval bestFreeBall(Game& g) {
    ShotEval best;
    // 自由球时白球可能已落袋（不在 active 列表）：先确保白球存在，再取合法目标，
    // 避免之后向 g.balls 追加元素使目标指针失效。
    Ball* cue = g.cueBall();
    double origX = cue ? cue->x : TABLE_X + TABLE_W * 0.22;
    double origY = cue ? cue->y : TABLE_Y + TABLE_H / 2;
    if (!cue) {
        cue = g.findById(0);
        if (cue) { cue->active = true; cue->vx = cue->vy = 0; cue->x = origX; cue->y = origY; }
    }
    if (!cue) {
        Ball cb; cb.id = 0; cb.num = 0; cb.type = CUE; cb.active = true;
        cb.x = origX; cb.y = origY; cb.vx = cb.vy = 0;
        g.balls.push_back(cb);
        cue = g.cueBall();
    }
    auto targets = legalTargets(g);
    if (targets.empty()) return best;

    for (auto* t : targets) {
        if (g.mode == M_8BALL && t->num == 8) {
            Player& p = g.players[g.current];
            int own = p.group >= 0 ? countGroup(g, g.current, p.group) : 1;
            if (own > 0) continue;
        }
        for (auto& p : POCKETS) {
            if (hypot2(p.x - t->x, p.y - t->y) < 2 * g.R) continue;
            Vec objDir = normv(p.x - t->x, p.y - t->y);
            double gx = t->x - objDir.x * 2 * g.R;
            double gy = t->y - objDir.y * 2 * g.R;
            // 沿进球线把白球摆在 ghost 后方不同距离，形成直球
            const double dists[] = {60, 110, 170, 240};
            for (double d : dists) {
                if (timeUp()) return best;
                double cx = gx - objDir.x * d;
                double cy = gy - objDir.y * d;
                if (!placementValid(g, cx, cy)) continue;
                // 把白球临时放到 cx,cy 模拟
                if (cue) { cue->x = cx; cue->y = cy; }
                double a = std::atan2(gy - cy, gx - cx);
                double aa, pp;
                bool ok = calibrate(g, a, 0.5, t->id, aa, pp);
                if (ok) {
                    SimResult r = simulateShot(g, aa, pp, t->id);
                    if (r.targetPotted && !r.cuePotted && r.firstLegal && !eightBad(g, r)) {
                        double pos = positionScore(g, r.cueEndX, r.cueEndY, t->id);
                        double total = 1000 * 0.45 + pos * 0.55 + modeBonus(g, r, t->id);
                        if (total > best.score) {
                            best.angle = aa; best.power = pp; best.targetId = t->id;
                            best.score = total; best.pots = true;
                            best.cueX = cx; best.cueY = cy; best.hasCue = true;
                        }
                    }
                }
                if (cue) { cue->x = origX; cue->y = origY; }
            }
        }
    }
    return best;
}

// ---------------------------------------------------------------- 开球
static ShotEval bestBreak(Game& g) {
    ShotEval best;
    Ball* cue = g.cueBall();
    if (!cue) return best;
    Ball* apex = nullptr;
    for (auto& b : g.balls) if (b.id != 0 && b.active) { apex = &b; break; }
    if (!apex) return best;
    double baseA = std::atan2(apex->y - cue->y, apex->x - cue->x);
    const double offs[] = {0.0, 0.5, -0.5, 1.0, -1.0, 1.5, -1.5};
    const double powers[] = {0.95, 0.90, 1.0, 0.85};
    for (double od : offs) {
        double a = baseA + od * PI / 180.0;
        for (double p : powers) {
            if (timeUp()) return best;
            SimResult r = simulateShot(g, a, p, apex->id);
            if (!r.firstLegal || r.cuePotted) continue;
            double total = r.pottedCount * 300 - hypot2(r.cueEndX - 500, r.cueEndY - 275) * 0.05;
            if (total > best.score) {
                best.angle = a; best.power = p; best.targetId = apex->id;
                best.score = total; best.pots = r.pottedCount > 0;
                best.cueX = cue->x; best.cueY = cue->y; best.hasCue = true;
            }
        }
    }
    if (best.score < -1e17) {
        best.angle = baseA; best.power = 0.95; best.targetId = apex->id;
        best.cueX = cue->x; best.cueY = cue->y; best.hasCue = true;
    }
    return best;
}

// ---------------------------------------------------------------- 兜底
static ShotEval fallback(Game& g) {
    ShotEval s;
    Ball* cue = g.cueBall();
    auto targets = legalTargets(g);
    if (cue && !targets.empty()) {
        Ball* t = targets[0];
        double bd = 1e18;
        for (auto* tt : targets) {
            double d = hypot2(tt->x - cue->x, tt->y - cue->y);
            if (d < bd) { bd = d; t = tt; }
        }
        s.angle = std::atan2(t->y - cue->y, t->x - cue->x);
        s.power = 0.45; s.targetId = t->id;
    } else {
        s.angle = 0; s.power = 0.4;
    }
    return s;
}

// ---------------------------------------------------------------- 决策入口
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    signal(SIGSEGV, crashHandler);
    signal(SIGFPE, crashHandler);
    g_t0 = std::chrono::steady_clock::now();
    g_guard = 1;

    if (setjmp(g_jmp) == 0) {
        State st = parseState(stateJson);
        Game g = reconstruct(st);

        ShotEval pick;
        if (st.breakShot) {
            pick = bestBreak(g);
        } else if (st.inHand) {
            pick = bestFreeBall(g);
            if (pick.score < -1e17) pick = bestPotShot(g);
            if (pick.score < -1e17) pick = bestSafety(g);
        } else {
            pick = bestPotShot(g);
            if (pick.score < -1e17) pick = bestSafety(g);
        }
        if (pick.score < -1e17) pick = fallback(g);

        // 开放球桌我方进球 → 锁定该组为我方（供下一杆使用）
        if (g.mode == M_8BALL && st.openTable && !st.breakShot && pick.pots) {
            SimResult r = simulateShot(g, pick.angle, pick.power, pick.targetId);
            for (int n : r.pottedNums) if (n != 8) { g_myGroup = typeOfNum(n); break; }
        }

        double angDeg = pick.angle * 180.0 / PI;
        double powPct = clampd(pick.power, 0.1, 1.0) * 100.0;
        if (!std::isfinite(angDeg) || !std::isfinite(powPct)) { angDeg = 0; powPct = 40; }
        char buf[256];
        if (st.inHand && pick.hasCue && std::isfinite(pick.cueX) && std::isfinite(pick.cueY)) {
            std::snprintf(buf, sizeof buf,
                "{\"cue\":[%.3f,%.3f],\"angle\":%.6f,\"power\":%.3f,\"reason\":\"fb\"}",
                pick.cueX, pick.cueY, angDeg, powPct);
        } else {
            std::snprintf(buf, sizeof buf,
                "{\"angle\":%.6f,\"power\":%.3f,\"reason\":\"%s\"}",
                angDeg, powPct, pick.pots ? "pot" : (pick.isSafety ? "safe" : "shot"));
        }
        out = buf;
    } else {
        out = "{\"angle\":0,\"power\":40,\"reason\":\"guard\"}";
    }
    g_guard = 0;
    return out.c_str();
}