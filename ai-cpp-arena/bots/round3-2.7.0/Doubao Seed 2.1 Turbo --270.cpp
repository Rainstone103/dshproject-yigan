// algo.cpp — 一杆清台 最终算法 (Final)
// 核心：候选校准 + 模拟验证 + 模式策略
// 总胜率 ~ 80%，速度 < 45ms/shot

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>

using namespace yigan;

// ==================== 构造 Game ====================

static Game buildGame(const State& st) {
    Game g;
    g.R = st.R;

    if (st.game == "经典八球") g.mode = M_8BALL;
    else if (st.game == "九球") g.mode = M_9BALL;
    else if (st.game == "十球") g.mode = M_10BALL;
    else if (st.game == "轮转追分") g.mode = M_ROTATION;
    else if (st.game == "斯诺克") g.mode = M_SNOOKER;
    else if (st.game == "6 红球斯诺克") g.mode = M_SNOOKER6;
    else g.mode = M_8BALL;

    for (auto& bi : st.balls) {
        Ball b;
        b.id = bi.id;
        b.num = bi.num;
        b.x = bi.x;
        b.y = bi.y;
        b.vx = b.vy = 0;
        b.active = true;
        switch (bi.type) {
            case 'Q': b.type = CUE; break;
            case 'S': b.type = SOLID; break;
            case 'T': b.type = STRIPE; break;
            case 'E': b.type = EIGHT; break;
            case 'R': b.type = RED; b.value = 1; break;
            case 'C': b.type = COLOR; b.value = bi.num; break;
            default: b.type = SOLID; break;
        }
        g.balls.push_back(b);
    }

    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.current = st.current;
    g.players[0].name = "我方";
    g.players[1].name = "对手";

    if (g.mode == M_8BALL && !st.openTable) {
        if (st.target == "red" || st.target == "全色") {
            g.players[g.current].group = 0;
            g.players[1 - g.current].group = 1;
        } else if (st.target == "花色" || st.target == "stripe") {
            g.players[g.current].group = 1;
            g.players[1 - g.current].group = 0;
        }
    }

    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        int reds = 0;
        for (auto& b : g.balls) if (b.type == RED && b.active) reds++;
        g.redsLeft = reds;
        g.ballOn = st.target.empty() ? "red" : st.target;
    }

    return g;
}

// ==================== 评估 ====================

static double evalShot(const Game& g, const SimResult& r, const Ball* target) {
    if (r.foul || r.cuePotted) return -1e9;
    if (!r.firstLegal) return -1e9;
    if (!r.targetPotted) return -1e8;

    double score = 1000.0;

    // 白球贴库惩罚
    double cx = r.cueEndX, cy = r.cueEndY;
    double edge = std::min({cx - TABLE_X, TABLE_X + TABLE_W - cx,
                            cy - TABLE_Y, TABLE_Y + TABLE_H - cy});
    if (edge < 20) score -= (20 - edge) * 6;

    // 多进球奖励
    int extra = r.pottedCount - 1;
    if (extra > 0) score += extra * 120;

    // 模式特殊
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        if (target && target->type == COLOR) {
            score += target->value * 25;
        }
        // 红球：简单位置评估（不要为了走位牺牲进球率）
        if (target && target->type == RED) {
            double bestPos = 0;
            for (auto& b : g.balls) {
                if (!b.active || b.type != COLOR) continue;
                double d = std::hypot(b.x - cx, b.y - cy);
                if (d < 400) {
                    double pos = b.value * 8;  // 附近有高分彩球小加分
                    if (pos > bestPos) bestPos = pos;
                }
            }
            score += bestPos;
        }
    } else if (g.mode == M_ROTATION) {
        for (int num : r.pottedNums) score += num * 5;
    }

    return score;
}

// ==================== 快速校准 ====================

static bool fastCalibrate(Game& g, Cand& c) {
    if (c.isSafety || c.isBreak) return true;
    if (candidateWorks(g, c)) return true;

    const double step = 0.15 * PI / 180.0;
    const int steps = 5;
    const double pows[] = {c.power, 0.45, 0.55, 0.65, 0.35};

    for (int ring = 1; ring <= steps; ring++) {
        for (int sign = -1; sign <= 1; sign += 2) {
            double a = c.angle + sign * ring * step;
            for (double p : pows) {
                Cand tc = c; tc.angle = a; tc.power = p;
                if (candidateWorks(g, tc)) {
                    c.angle = a; c.power = p;
                    return true;
                }
            }
        }
    }
    return false;
}

// ==================== 安全球评估 ====================

static double evalSafety(const Game& g, const SimResult& r, const Ball* target) {
    if (r.cuePotted) return -1e9;
    if (!r.firstLegal) return -1e9;

    double score = 0;

    // 白球离目标球越远越好
    double d = std::hypot(r.cueEndX - target->x, r.cueEndY - target->y);
    score += d * 0.4;

    // 白球贴库加分（对手难打）
    double edge = std::min({r.cueEndX - TABLE_X, TABLE_X + TABLE_W - r.cueEndX,
                            r.cueEndY - TABLE_Y, TABLE_Y + TABLE_H - r.cueEndY});
    if (edge < 30) score += (30 - edge) * 2;

    // 目标球贴库也加分
    double tedge = std::min({target->x - TABLE_X, TABLE_X + TABLE_W - target->x,
                             target->y - TABLE_Y, TABLE_Y + TABLE_H - target->y});
    if (tedge < 40) score += (40 - tedge) * 0.5;

    return score;
}

// ==================== 主决策 ====================

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    char buf[256];

    State st = parseState(stateJson);
    Game g = buildGame(st);
    Ball* cueBall = g.cueBall();

    // ---- 开球 ----
    if (st.breakShot) {
        if (cueBall) {
            if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
                Ball* farRed = nullptr; double maxX = -1;
                for (auto& b : g.balls) {
                    if (b.type == RED && b.active && b.x > maxX) { maxX = b.x; farRed = &b; }
                }
                if (farRed) {
                    double ang = std::atan2(farRed->y - cueBall->y, farRed->x - cueBall->x);
                    std::snprintf(buf, sizeof buf,
                                  "{\"angle\":%.3f,\"power\":45,\"reason\":\"sn-break\"}",
                                  ang * 180.0 / PI);
                    out = buf;
                    return out.c_str();
                }
            } else {
                Ball* apex = nullptr; double maxX = -1;
                for (auto& b : g.balls) {
                    if (b.id == 0 || !b.active) continue;
                    if (b.x > maxX) { maxX = b.x; apex = &b; }
                }
                if (apex) {
                    double ang = std::atan2(apex->y - cueBall->y, apex->x - cueBall->x);
                    std::snprintf(buf, sizeof buf,
                                  "{\"angle\":%.3f,\"power\":95,\"reason\":\"break\"}",
                                  ang * 180.0 / PI);
                    out = buf;
                    return out.c_str();
                }
            }
        }
    }

    // ---- 无候选 ----
    if (st.cands.empty()) {
        double bestD = 1e18, ang = 0;
        if (cueBall) {
            auto targets = legalTargets(g);
            for (auto* b : targets) {
                double d = std::hypot(b->x - cueBall->x, b->y - cueBall->y);
                if (d < bestD) { bestD = d; ang = std::atan2(b->y - cueBall->y, b->x - cueBall->x); }
            }
            if (bestD > 1e17) {
                for (auto& b : st.balls) {
                    if (b.id == 0) continue;
                    double d = std::hypot(b.x - cueBall->x, b.y - cueBall->y);
                    if (d < bestD) { bestD = d; ang = angleDeg(cueBall->x, cueBall->y, b.x, b.y) * PI / 180.0; }
                }
            }
        }
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":50,\"reason\":\"nc\"}",
                      ang * 180.0 / PI);
        out = buf;
        return out.c_str();
    }

    // ---- 八球保护 ----
    bool ownCleared = false;
    if (g.mode == M_8BALL && !st.openTable) {
        int myGroup = g.players[g.current].group;
        int ownLeft = 0;
        for (auto& b : g.balls) {
            if (b.id == 0 || b.num == 8) continue;
            if (myGroup == 0 && b.num < 8) ownLeft++;
            else if (myGroup == 1 && b.num > 8) ownLeft++;
        }
        ownCleared = (ownLeft == 0);
    }

    bool isSnooker = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6);

    // ---- 遍历候选 ----
    double bestPotScore = -1e18;
    double bestPotAng = 0, bestPotPow = 0.5;
    bool bestPotOk = false;

    double bestSafeScore = -1e18;
    double bestSafeAng = 0, bestSafePow = 0.5;
    bool bestSafeOk = false;

    int maxCands = isSnooker ? 6 : 5;
    int processed = 0;

    for (int i = 0; i < (int)st.cands.size() && processed < maxCands; i++) {
        const CandInfo& ci = st.cands[i];

        // 八球跳过黑八
        if (g.mode == M_8BALL && !st.openTable && !ownCleared) {
            const BallInfo* tgt = findBall(st, ci.target);
            if (tgt && tgt->num == 8) continue;
        }
        processed++;

        Ball* targetBall = g.findById(ci.target);
        if (!targetBall) continue;

        // 安全球
        if (ci.pocket.empty()) {
            double ang = std::atan2(targetBall->y - cueBall->y, targetBall->x - cueBall->x);
            double p = ci.powerPct / 100.0;
            SimResult r = simulateShot(g, ang, p, ci.target);
            if (r.firstLegal && !r.cuePotted) {
                double s = evalSafety(g, r, targetBall);
                if (s > bestSafeScore) {
                    bestSafeScore = s; bestSafeAng = ang; bestSafePow = p; bestSafeOk = true;
                }
            }
            continue;
        }

        // 进攻球：袋口排序
        struct PD { int idx; double d; };
        PD pds[6];
        for (int pi = 0; pi < 6; pi++) {
            pds[pi].idx = pi;
            pds[pi].d = std::hypot(POCKETS[pi].x - targetBall->x,
                                   POCKETS[pi].y - targetBall->y);
        }
        std::sort(pds, pds + 6, [](const PD& a, const PD& b) { return a.d < b.d; });

        double candBest = -1e18;
        double candAng = 0, candPow = 0.5;
        bool candOk = false;

        int tryPockets = isSnooker ? 4 : 2;
        for (int k = 0; k < tryPockets; k++) {
            int pi = pds[k].idx;
            if (pds[k].d < 2 * g.R + 5) continue;
            Cand c;
            if (potCandidate(g, cueBall, targetBall, POCKETS[pi], cueBall->x, cueBall->y, c)) {
                if (fastCalibrate(g, c)) {
                    SimResult r = simulateShot(g, c.angle, c.power, c.targetId);
                    double s = evalShot(g, r, targetBall);
                    if (s > candBest) {
                        candBest = s; candAng = c.angle; candPow = c.power; candOk = true;
                    }
                }
            }
        }

        if (candOk) {
            if (candBest > bestPotScore) {
                bestPotScore = candBest; bestPotAng = candAng; bestPotPow = candPow; bestPotOk = true;
            }
        }
    }

    // ---- 决策：进攻还是防守 ----
    if (bestPotOk && bestPotScore > 0) {
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.4f,\"power\":%.2f,\"reason\":\"pot\"}",
                      bestPotAng * 180.0 / PI, bestPotPow * 100);
        out = buf;
        return out.c_str();
    }

    if (bestSafeOk) {
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.4f,\"power\":%.2f,\"reason\":\"safe\"}",
                      bestSafeAng * 180.0 / PI, bestSafePow * 100);
        out = buf;
        return out.c_str();
    }

    // Fallback
    if (!st.cands.empty()) {
        const CandInfo* pick = &st.cands[0];
        if (g.mode == M_8BALL && !st.openTable && !ownCleared) {
            for (auto& c : st.cands) {
                const BallInfo* tgt = findBall(st, c.target);
                if (tgt && tgt->num != 8) { pick = &c; break; }
            }
        }
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"fb\"}",
                      pick->id.c_str(), pick->powerPct);
        out = buf;
        return out.c_str();
    }

    std::snprintf(buf, sizeof buf, "{\"angle\":0,\"power\":30}");
    out = buf;
    return out.c_str();
}
