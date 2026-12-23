// algo.cpp — 高速高精度物理模拟 + 走位规划 + 安全球防守 台球 AI
#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <algorithm>

using namespace yigan;

namespace {

inline Mode parseMode(const std::string& name) {
    if (name.find("八球") != std::string::npos) return M_8BALL;
    if (name.find("九球") != std::string::npos) return M_9BALL;
    if (name.find("十球") != std::string::npos) return M_10BALL;
    if (name.find("轮转") != std::string::npos) return M_ROTATION;
    if (name.find("6") != std::string::npos && name.find("斯诺克") != std::string::npos) return M_SNOOKER6;
    if (name.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

inline BallType parseBallType(char c) {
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

inline Game buildGameFromState(const State& st) {
    Game g;
    g.mode = parseMode(st.game);
    g.R = st.R > 1.0 ? st.R : ((g.mode == M_SNOOKER || g.mode == M_SNOOKER6) ? 9.4 : 11.2);
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.current = 0;
    g.over = false;
    g.winner = -1;

    for (const auto& bi : st.balls) {
        Ball b;
        b.id = bi.id;
        b.num = bi.num;
        b.type = parseBallType(bi.type);
        b.x = bi.x;
        b.y = bi.y;
        b.vx = 0;
        b.vy = 0;
        b.active = true;
        b.value = (b.type == COLOR) ? bi.num : (b.type == RED ? 1 : 0);
        g.balls.push_back(b);
    }

    if (g.mode == M_8BALL && !g.openTable) {
        int inferredGroup = -1;
        bool hasEightCand = false;
        for (const auto& c : st.cands) {
            const BallInfo* tb = findBall(st, c.target);
            if (tb) {
                if (tb->num == 8) hasEightCand = true;
                else if (tb->num > 0) {
                    inferredGroup = typeOfNum(tb->num);
                    break;
                }
            }
        }
        if (inferredGroup >= 0) {
            g.players[0].group = inferredGroup;
            g.players[1].group = 1 - inferredGroup;
        } else if (hasEightCand) {
            // 只剩黑八可打：找一个台面上没有的组别，让 legalTargets(g) 返回黑八
            int c0 = 0, c1 = 0;
            for (const auto& b : g.balls) {
                if (b.active && b.id != 0 && b.num != 8) {
                    if (typeOfNum(b.num) == 0) c0++; else c1++;
                }
            }
            g.players[0].group = (c0 == 0) ? 0 : 1;
            g.players[1].group = 1 - g.players[0].group;
        }
    }

    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        if (!st.target.empty()) {
            g.ballOn = st.target;
        } else {
            g.ballOn = "red";
            for (const auto& c : st.cands) {
                const BallInfo* tb = findBall(st, c.target);
                if (tb) {
                    g.ballOn = (tb->type == 'R') ? "red" : "color";
                    break;
                }
            }
        }
        int reds = 0;
        for (const auto& b : g.balls) if (b.type == RED) reds++;
        g.redsLeft = reds;
    }

    return g;
}

inline double evalNextPosition(Game& gNext) {
    Ball* cue = gNext.cueBall();
    if (!cue) return -1000.0;
    auto targets = legalTargets(gNext);
    if (targets.empty()) return 500.0;

    double bestScore = -100.0;
    int goodCount = 0;
    for (auto* t : targets) {
        for (const auto& p : POCKETS) {
            if (hypot2(p.x - t->x, p.y - t->y) < 2 * gNext.R) continue;
            Cand c;
            if (potCandidate(gNext, cue, t, p, cue->x, cue->y, c)) {
                goodCount++;
                if (c.score > bestScore) bestScore = c.score;
            }
        }
    }
    if (goodCount == 0) return -50.0;
    return bestScore + std::min(goodCount, 4) * 35.0;
}

struct EvaluatedShot {
    bool valid = false;
    bool potted = false;
    bool targetPotted = false;
    bool instantWin = false;
    double angle = 0;
    double power = 0.5;
    double totalScore = -1e9;
    std::string candId;
    std::string reason;
};

inline EvaluatedShot evaluateExactShot(const Game& gOrig, double angle, double power, int targetId, const std::string& candId) {
    EvaluatedShot res;
    res.angle = angle;
    res.power = power;
    res.candId = candId;

    Game t = gOrig;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);

    bool cuePotted = false;
    int pottedCount = 0;
    bool eightPotted = false;
    int keyBall = (gOrig.mode == M_9BALL) ? 9 : ((gOrig.mode == M_10BALL) ? 10 : -1);
    bool keyPotted = false;
    int rotPoints = 0;

    for (int id : t.pottedThisShot) {
        if (id == 0) { cuePotted = true; continue; }
        Ball* b = t.findById(id);
        if (!b) continue;
        pottedCount++;
        if (id == targetId) res.targetPotted = true;
        if (b->num == 8) eightPotted = true;
        if (b->num == keyBall) keyPotted = true;
        rotPoints += (gOrig.mode == M_SNOOKER || gOrig.mode == M_SNOOKER6) ? (b->type == RED ? 1 : b->value) : b->num;
    }

    if (cuePotted) return res;
    if (!t.firstContact) return res;

    Game gCheck = gOrig;
    auto legal = legalTargets(gCheck);
    bool firstLegal = false;
    for (auto* lt : legal) {
        if (lt->id == t.firstContact->id) { firstLegal = true; break; }
    }
    if (!firstLegal) return res;

    if (gOrig.mode == M_8BALL && eightPotted) {
        if (gOrig.openTable) return res;
        int grp = gOrig.players[0].group;
        if (grp >= 0) {
            int ownLeftBefore = 0;
            for (const auto& b : gOrig.balls) {
                if (b.active && b.id != 0 && b.num != 8 && typeOfNum(b.num) == grp) ownLeftBefore++;
            }
            if (ownLeftBefore > 0) return res;
        }
        res.valid = true;
        res.potted = true;
        res.instantWin = true;
        res.totalScore = 1e6;
        res.reason = "win-8ball";
        return res;
    }

    if ((gOrig.mode == M_9BALL || gOrig.mode == M_10BALL) && keyPotted) {
        res.valid = true;
        res.potted = true;
        res.instantWin = true;
        res.totalScore = 1e6;
        res.reason = "win-key";
        return res;
    }

    res.valid = true;
    res.potted = (pottedCount > 0);

    if (res.potted) {
        if (gOrig.mode == M_8BALL && t.openTable) {
            for (int id : t.pottedThisShot) {
                if (id == 0) continue;
                Ball* b = t.findById(id);
                if (b && b->num != 8) {
                    t.players[0].group = typeOfNum(b->num);
                    t.openTable = false;
                    break;
                }
            }
        }
        if (gOrig.mode == M_SNOOKER || gOrig.mode == M_SNOOKER6) {
            t.ballOn = (gOrig.ballOn == "red") ? "color" : "red";
            int reds = 0;
            for (const auto& b : t.balls) if (b.active && b.type == RED) reds++;
            if (reds == 0) t.ballOn = "last-color";
        }
        double nextPos = evalNextPosition(t);
        double score = 2000.0 + pottedCount * 200.0 + nextPos * 0.6;
        if (gOrig.mode == M_ROTATION || gOrig.mode == M_SNOOKER || gOrig.mode == M_SNOOKER6) {
            score += rotPoints * 25.0;
        }
        if (res.targetPotted) score += 100.0;
        res.totalScore = score;
        res.reason = "pot+pos";
    } else {
        double oppPos = evalNextPosition(t);
        res.totalScore = 500.0 - oppPos;
        res.reason = "safety";
    }

    return res;
}

// 极速精准校准：先用原始力度搜角度，不行再用中力搜；单目标模式（9/10/轮转）可搜更细
inline EvaluatedShot fastCalibrate(const Game& g, const Cand& c, bool deepMode) {
    EvaluatedShot best = evaluateExactShot(g, c.angle, c.power, c.targetId, c.id);
    if (best.instantWin || (best.valid && best.targetPotted)) return best;

    const double step1 = 0.20 * PI / 180.0;
    int maxRing1 = (c.cutDeg > 60.0) ? 2 : (deepMode ? 5 : 3);
    for (int ring = 1; ring <= maxRing1; ring++) {
        for (int sign = -1; sign <= 1; sign += 2) {
            double a = c.angle + sign * ring * step1;
            EvaluatedShot es = evaluateExactShot(g, a, c.power, c.targetId, c.id);
            if (es.instantWin || (es.valid && es.targetPotted)) return es;
            if (es.valid && es.potted && es.totalScore > best.totalScore) best = es;
        }
    }

    double altPows[2] = { (c.power > 0.6) ? 0.45 : 0.68, 0.36 };
    int numAlt = (c.cutDeg > 60.0) ? 1 : (deepMode ? 2 : 1);
    const double step2 = 0.28 * PI / 180.0;
    for (int pi = 0; pi < numAlt; pi++) {
        for (int ring = 1; ring <= 2; ring++) {
            for (int sign = -1; sign <= 1; sign += 2) {
                double a = c.angle + sign * ring * step2;
                EvaluatedShot es = evaluateExactShot(g, a, altPows[pi], c.targetId, c.id);
                if (es.instantWin || (es.valid && es.targetPotted)) return es;
                if (es.valid && es.potted && es.totalScore > best.totalScore) best = es;
            }
        }
    }
    return best;
}

// 一库解球：当直打会被挡住时，计算目标球关于4条库边的镜像点，寻找合法解球路线
inline EvaluatedShot findKickSafety(Game& g) {
    EvaluatedShot best;
    Ball* cue = g.cueBall();
    if (!cue) return best;
    auto targets = legalTargets(g);
    if (targets.empty()) return best;

    Ball* t = targets[0];
    double R = g.R;
    double minX = TABLE_X + R, maxX = TABLE_X + TABLE_W - R;
    double minY = TABLE_Y + R, maxY = TABLE_Y + TABLE_H - R;

    double mirrorX[4] = { 2 * minX - t->x, 2 * maxX - t->x, t->x, t->x };
    double mirrorY[4] = { t->y, t->y, 2 * minY - t->y, 2 * maxY - t->y };

    for (int i = 0; i < 4; i++) {
        double ang = std::atan2(mirrorY[i] - cue->y, mirrorX[i] - cue->x);
        EvaluatedShot es = evaluateExactShot(g, ang, 0.55, t->id, "kick");
        if (es.valid && es.totalScore > best.totalScore) {
            best = es;
            if (best.potted) return best;
        }
    }
    return best;
}

} // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    auto tStart = std::chrono::steady_clock::now();
    auto elapsedMs = [&]() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tStart).count();
    };

    State st = parseState(stateJson);
    Game g = buildGameFromState(st);

    // 1. 开球处理
    if (st.breakShot && !st.cands.empty()) {
        const CandInfo& c0 = st.cands[0];
        if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
            char buf[192];
            std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":38,\"reason\":\"snooker-break\"}", c0.id.c_str());
            out = buf;
            return out.c_str();
        }
        char buf[192];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":96,\"reason\":\"power-break\"}", c0.id.c_str());
        out = buf;
        return out.c_str();
    }

    // 自由球（当白球未放置时，寻找最佳直球摆位）
    bool placedFreeCue = false;
    double freeCueX = 0, freeCueY = 0;
    if (st.inHand && !g.cueBall()) {
        auto targets = legalTargets(g);
        double bestScore = -1e9;
        for (auto* t : targets) {
            for (const auto& p : POCKETS) {
                Vec dir = normv(p.x - t->x, p.y - t->y);
                double cx = t->x - dir.x * (4.5 * g.R);
                double cy = t->y - dir.y * (4.5 * g.R);
                if (cx < TABLE_X + g.R + 2 || cx > TABLE_X + TABLE_W - g.R - 2 ||
                    cy < TABLE_Y + g.R + 2 || cy > TABLE_Y + TABLE_H - g.R - 2) continue;
                bool overlap = false;
                for (const auto& b : g.balls) {
                    if (b.active && hypot2(b.x - cx, b.y - cy) < 2 * g.R + 1.0) { overlap = true; break; }
                }
                if (overlap) continue;
                double sc = 1000.0 - hypot2(p.x - t->x, p.y - t->y);
                if (sc > bestScore) { bestScore = sc; freeCueX = cx; freeCueY = cy; placedFreeCue = true; }
            }
        }
        if (!placedFreeCue) {
            freeCueX = TABLE_X + TABLE_W * 0.25;
            freeCueY = TABLE_Y + TABLE_H * 0.5;
            placedFreeCue = true;
        }
        g.balls.push_back(makeBall(0, 0, CUE, freeCueX, freeCueY));
    }

    // 2. 生成并校准进攻候选
    Ball* cue = g.cueBall();
    EvaluatedShot bestPot;
    EvaluatedShot bestSafe;
    bool deepMode = (g.mode == M_9BALL || g.mode == M_10BALL || g.mode == M_ROTATION);

    if (cue) {
        std::vector<Cand> engineCands = buildCandidates(g);
        int potFound = 0;
        int potTried = 0;
        const double posPows[] = {0.42, 0.62, 0.78};

        for (auto& c : engineCands) {
            if (elapsedMs() > 16.0) break;
            if (c.isSafety) {
                EvaluatedShot es = evaluateExactShot(g, c.angle, c.power, c.targetId, c.id);
                if (es.valid && es.totalScore > bestSafe.totalScore) bestSafe = es;
                continue;
            }
            if (potTried >= 6 || potFound >= 2) continue;
            potTried++;

            EvaluatedShot es = fastCalibrate(g, c, deepMode);
            if (es.instantWin) {
                bestPot = es;
                break;
            }
            if (es.valid && es.potted) {
                potFound++;
                if (es.totalScore > bestPot.totalScore) bestPot = es;

                for (double pw : posPows) {
                    if (elapsedMs() > 12.0) break;
                    if (std::fabs(pw - es.power) < 0.12) continue;
                    EvaluatedShot esPw = evaluateExactShot(g, es.angle, pw, c.targetId, c.id);
                    if (esPw.valid && esPw.potted && esPw.totalScore > bestPot.totalScore) {
                        bestPot = esPw;
                    }
                }
            }
        }

        // 如果没有找到能进的球，且常规安全球也无效（被做斯诺克），尝试一库解球
        if (!bestPot.potted && !bestSafe.valid && elapsedMs() < 18.0) {
            bestSafe = findKickSafety(g);
        }
    }

    auto formatOut = [&](double angDeg, double powPct, const char* reason) {
        char buf[256];
        if (placedFreeCue) {
            std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.1f,\"cueX\":%.2f,\"cueY\":%.2f,\"reason\":\"%s\"}",
                          angDeg, powPct, freeCueX, freeCueY, reason);
        } else {
            std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.1f,\"reason\":\"%s\"}",
                          angDeg, powPct, reason);
        }
        out = buf;
        return out.c_str();
    };

    if (bestPot.valid && bestPot.potted) {
        return formatOut(bestPot.angle * 180.0 / PI, bestPot.power * 100.0, bestPot.reason.c_str());
    }

    if (bestSafe.valid) {
        return formatOut(bestSafe.angle * 180.0 / PI, bestSafe.power * 100.0,
                         bestSafe.potted ? "kick-pot" : "safety");
    }

    if (!st.cands.empty()) {
        const CandInfo& c = st.cands[0];
        char buf[192];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"fallback\"}",
                      c.id.c_str(), c.powerPct);
        out = buf;
        return out.c_str();
    }

    double ang = 0;
    if (cue) {
        auto legal = legalTargets(g);
        double bestD = 1e18;
        for (auto* b : legal) {
            double d = hypot2(b->x - cue->x, b->y - cue->y);
            if (d < bestD) { bestD = d; ang = std::atan2(b->y - cue->y, b->x - cue->x) * 180.0 / PI; }
        }
    }
    char buf[128];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":40,\"reason\":\"no-cands\"}", ang);
    out = buf;
    return out.c_str();
}
