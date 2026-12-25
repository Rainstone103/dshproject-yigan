// algo.cpp — v7 (二传手：自己不进 → 留给对手的球最难)
// v6: baseline 91.7%(10局)/77.5%(20局) / high 13.3%。verbose 诊断：
//   对 high，我方长期“打到球但不进”，high 上手即连锁清台。单杆成功率差是主因。
// v7 改动：1) 首杆不中不换人？不——规则换人。只能：a) 提高单杆成功率(更宽校准)；
//   b) 不进时给对手留难球(防守权重拉满)；c) 开球改为大力散堆+白球回中线。
//   2) 校准环数 12→16，力度 3→4 档；3) 无把握进攻且无防守时，选犯规风险最小杆。
#include "player_api.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace yigan;

namespace {

typedef std::chrono::steady_clock Clock;
long long elapsedMs(const Clock::time_point& t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
}

BallType typeFromChar(char t, int num) {
    switch (t) {
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'Q': return CUE;
        case 'R': return RED;
        case 'C': return COLOR;
        default: return (num == 8) ? EIGHT : (num == 0 ? CUE : SOLID);
    }
}

int modeOf(const std::string& g) {
    if (g.find("八球") != std::string::npos) return 0;
    if (g.find("九球") != std::string::npos) return 1;
    if (g.find("十球") != std::string::npos) return 2;
    if (g.find("轮转") != std::string::npos) return 3;
    if (g.find("斯诺克") != std::string::npos || g.find("snooker") != std::string::npos) {
        if (g.find("6") != std::string::npos) return 5;
        return 4;
    }
    return 0;
}

int pocketIndexByName(const std::string& name) {
    for (int i = 0; i < 6; i++)
        if (name == POCKETS[i].name) return i;
    return -1;
}

double normDeg(double d) {
    while (d > 180) d -= 360;
    while (d <= -180) d += 360;
    return d;
}

Game buildGame(const State& st, int mode) {
    Game g;
    g.mode = (Mode)(mode == 1 ? M_9BALL : mode == 2 ? M_10BALL : mode == 3 ? M_ROTATION
                         : mode == 4   ? M_SNOOKER
                         : mode == 5   ? M_SNOOKER6
                                       : M_8BALL);
    g.R = st.R;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.current = st.current;
    g.players[0].name = "me";
    g.players[1].name = "op";
    for (auto& b : st.balls) {
        Ball nb;
        nb.id = b.id;
        nb.num = b.num;
        nb.type = typeFromChar(b.type, b.num);
        nb.x = b.x;
        nb.y = b.y;
        nb.active = true;
        nb.value = (nb.type == COLOR) ? b.num : 0;
        g.balls.push_back(nb);
    }
    if (!g.cueBall() && st.cue.size() == 2) {
        Ball nb;
        nb.id = 0;
        nb.num = 0;
        nb.type = CUE;
        nb.x = st.cue[0];
        nb.y = st.cue[1];
        g.balls.push_back(nb);
    }
    return g;
}

const BallInfo* ballById(const State& st, int id) {
    for (auto& b : st.balls)
        if (b.id == id) return &b;
    return nullptr;
}

bool buildCandFor(Game& g, Ball* cue, Ball* tgt, int pocketPref, double cutPref, Cand& out) {
    if (pocketPref >= 0) {
        if (potCandidate(g, cue, tgt, POCKETS[pocketPref], cue->x, cue->y, out)) return true;
    }
    double bestCut = 1e18;
    bool ok = false;
    for (int i = 0; i < 6; i++) {
        Cand cc;
        if (!potCandidate(g, cue, tgt, POCKETS[i], cue->x, cue->y, cc)) continue;
        double d = std::fabs(cc.cutDeg - cutPref);
        if (d < bestCut) {
            bestCut = d;
            out = cc;
            ok = true;
        }
    }
    return ok;
}

double leaveScore(Game& g, int shotId, char shotType, double cx, double cy, int mode) {
    bool snooker = (mode == 4 || mode == 5);
    double best = 1e18;
    bool any = false;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0 || b.id == shotId) continue;
        if (mode == 0 && b.num == 8) continue;
        if (snooker) {
            if (shotType == 'R' && b.type != COLOR) continue;
            if (shotType == 'C' && b.type != RED) continue;
        } else if (b.type == RED || b.type == COLOR) {
            continue;
        }
        double d1 = std::hypot(b.x - cx, b.y - cy);
        double cost = d1;
        if (!snooker || b.type == COLOR) {
            double d2 = 1e18;
            for (int i = 0; i < 6; i++)
                d2 = std::min(d2, std::hypot(b.x - POCKETS[i].x, b.y - POCKETS[i].y));
            cost += 0.6 * d2;
        }
        if (mode == 3) cost -= b.num * 8.0;
        if (snooker && b.type == COLOR) cost -= b.value * 12.0;
        best = std::min(best, cost);
        any = true;
    }
    double s = any ? (700.0 - best) * 0.30 : 280.0;
    double dp = 1e18;
    for (int i = 0; i < 6; i++)
        dp = std::min(dp, std::hypot(cx - POCKETS[i].x, cy - POCKETS[i].y));
    if (dp < 45) s -= 320;
    else if (dp < 70) s -= 130;
    if (cx < TABLE_X + 25 || cx > TABLE_X + TABLE_W - 25 || cy < TABLE_Y + 25 ||
        cy > TABLE_Y + TABLE_H - 25)
        s -= 30;
    return s;
}

}  // namespace

extern "C" __declspec(dllexport) const char* yigan_decide(const char* stateJson) {
    static std::string out;
    Clock::time_point t0 = Clock::now();
    auto timeUp = [&]() { return elapsedMs(t0) > 40; };
    State st = parseState(stateJson);
    int mode = modeOf(st.game);
    bool snooker = (mode == 4 || mode == 5);
    bool redRound = snooker && st.target == "red";

    auto emitAngle = [&](double angRad, double power01, const char* why) -> const char* {
        char buf[192];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"%s\"}",
                      normDeg(angRad * 180.0 / PI), clampd(power01, 0.1, 1.0) * 100.0, why);
        out = buf;
        return out.c_str();
    };
    auto emitId = [&](const std::string& id, double pp, const char* why) -> const char* {
        char buf[192];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"%s\"}",
                      id.c_str(), pp, why);
        out = buf;
        return out.c_str();
    };

    if (st.cands.empty()) {
        double bestD = 1e18, ang = 0;
        if (st.cue.size() == 2)
            for (auto& b : st.balls) {
                if (b.id == 0) continue;
                double d = std::hypot(b.x - st.cue[0], b.y - st.cue[1]);
                if (d < bestD) {
                    bestD = d;
                    ang = std::atan2(b.y - st.cue[1], b.x - st.cue[0]);
                }
            }
        return emitAngle(ang, 0.5, "no-cands");
    }

    Game g0 = buildGame(st, mode);
    Ball* cue0 = g0.cueBall();

    // ---------- 开球：多方案仿真择优(局面固定，每局仅一次) ----------
    if (st.breakShot && cue0) {
        Ball* apex = nullptr;
        for (auto& b : g0.balls) {
            if (b.id == 0 || !b.active) continue;
            if (!apex || b.x < apex->x) apex = &b;
        }
        if (apex) {
            double base = std::atan2(apex->y - cue0->y, apex->x - cue0->x);
            double bA = base, bP = 0.9, bS = -1e18;
            bool hb = false;
            double das[3] = {0.0, 0.02, -0.02};
            double pws[3] = {0.9, 1.0, 0.8};
            for (double da : das) {
                for (double p : pws) {
                    if (timeUp()) break;
                    SimResult r = simulateShot(g0, base + da, p, -1);
                    if (r.cuePotted) continue;
                    double score = (double)r.pottedCount * 500.0;
                    // 白球终点居中加分
                    double dc = std::hypot(r.cueEndX - (TABLE_X + TABLE_W * 0.4),
                                           r.cueEndY - (TABLE_Y + TABLE_H / 2));
                    score -= dc * 0.3;
                    if (!hb || score > bS) {
                        bS = score;
                        bA = base + da;
                        bP = p;
                        hb = true;
                    }
                }
            }
            if (hb) return emitAngle(bA, bP, "break-search");
            return emitAngle(base, 0.95, "break");
        }
    }
    if (!cue0) {
        double pp = st.cands[0].powerPct;
        return emitId(st.cands[0].id, pp > 1 ? pp : pp * 100.0, "no-cue");
    }

    // ---------- 合法首触集合 ----------
    // 八球分组推断
    int group8 = -1, ownLeft = -1;
    if (mode == 0 && !st.openTable) {
        bool hs = false, ht = false;
        for (auto& c : st.cands) {
            const BallInfo* b = ballById(st, c.target);
            if (!b) continue;
            if (b->num >= 1 && b->num <= 7) hs = true;
            if (b->num >= 9 && b->num <= 15) ht = true;
        }
        if (hs && !ht) group8 = 0;
        if (ht && !hs) group8 = 1;
        if (group8 >= 0) {
            ownLeft = 0;
            for (auto& b : st.balls) {
                if (b.id == 0 || b.num == 8) continue;
                if ((group8 == 0 && b.num >= 1 && b.num <= 7) ||
                    (group8 == 1 && b.num >= 9 && b.num <= 15))
                    ownLeft++;
            }
        }
    }
    int lowNum = 99;  // 9/10/轮转最低号
    if (mode == 1 || mode == 2 || mode == 3) {
        for (auto& b : st.balls) {
            if (b.id == 0) continue;
            if (b.num < lowNum) lowNum = b.num;
        }
    }
    int colorVal = -1;  // 斯诺克彩球轮目标分值
    if (snooker && !redRound) {
        // 从首个非红候选解析分值
        for (auto& ci : st.cands) {
            const BallInfo* b = ballById(st, ci.target);
            if (b && b->type == 'C') {
                colorVal = b->num;
                break;
            }
            if (!b) {
                colorVal = ci.target;  // target 即分值
                break;
            }
        }
    }
    auto firstLegal = [&](int firstNum, char firstType) -> bool {
        if (firstNum < 0) return false;
        if (mode == 0) {
            if (st.openTable) return firstNum != 8;
            if (group8 == 0) return ownLeft > 0 ? (firstNum >= 1 && firstNum <= 7) : (firstNum == 8);
            if (group8 == 1)
                return ownLeft > 0 ? (firstNum >= 9 && firstNum <= 15) : (firstNum == 8);
            return firstNum != 8;  // 分组未知保守
        }
        if (mode == 1 || mode == 2 || mode == 3) return firstNum == lowNum;
        if (redRound) return firstType == 'R';
        return firstNum == colorVal;  // 彩球轮必须首触该彩球
    };
    auto isBannedEight = [&](const BallInfo* b) {
        if (mode != 0 || !b || b->num != 8) return false;
        if (st.openTable) return true;
        if (group8 < 0) return true;
        return ownLeft > 0;
    };
    auto firstTypeOf = [&](const SimResult& r) -> char {
        if (r.firstNum == 0) {
            // num 0 可能是白球(不可能首触自己)或红球
            return (snooker || mode == 0) ? 'R' : '?';
        }
        if (r.firstNum == 8) return 'E';
        // 查 balls 表
        for (auto& b : st.balls) {
            if (b.num == r.firstNum && b.id != 0) return b.type;
        }
        return '?';
    };

    double bestA = 0, bestP = 0.5, bestT = -1e18;
    bool have = false;

    int maxCands = snooker ? 7 : 6;
    int ci_idx = 0;
    for (auto& ci : st.cands) {
        if (ci_idx++ >= maxCands || timeUp()) break;
        if (ci.pocket.empty()) continue;
        const BallInfo* tb = ballById(st, ci.target);
        if (snooker && !redRound && !tb) {
            for (auto& b : st.balls)
                if (b.type == 'C' && b.num == ci.target) {
                    tb = &b;
                    break;
                }
        }
        if (!tb && !redRound) continue;
        if (tb && isBannedEight(tb)) continue;
        if (redRound && tb && tb->type == 'C') continue;

        int pi = pocketIndexByName(ci.pocket);
        double p0 = clampd(ci.powerPct > 1 ? ci.powerPct / 100.0 : ci.powerPct, 0.3, 0.9);

        std::vector<int> tryIds;
        char shotType = '?';
        if (redRound) {
            struct RD {
                int id;
                double cost;
            };
            std::vector<RD> rds;
            for (auto& b : st.balls) {
                if (b.type != 'R') continue;
                double d1 = std::hypot(b.x - cue0->x, b.y - cue0->y);
                double d2 = 1e18;
                for (int i = 0; i < 6; i++)
                    d2 = std::min(d2, std::hypot(b.x - POCKETS[i].x, b.y - POCKETS[i].y));
                rds.push_back({b.id, d1 + 0.7 * d2});
            }
            std::sort(rds.begin(), rds.end(),
                      [](const RD& a, const RD& b) { return a.cost < b.cost; });
            for (size_t i = 0; i < rds.size() && i < 6; i++) tryIds.push_back(rds[i].id);
            shotType = 'R';
        } else if (tb) {
            tryIds.push_back(tb->id);
            shotType = tb->type;
        }

        for (int tid : tryIds) {
            if (timeUp()) break;
            Game g = g0;
            Ball* cue = g.cueBall();
            if (ci.cueX > 1 && ci.cueY > 1) {
                cue->x = ci.cueX;
                cue->y = ci.cueY;
            }
            Ball* tgt = g.findById(tid);
            if (!tgt || !tgt->active) continue;
            Cand c;
            if (!buildCandFor(g, cue, tgt, pi, ci.cutDeg, c)) continue;
            double pw = p0;
            if (c.cutDeg > 50 && pw > 0.6) pw = 0.6;
            c.power = pw;

            // 评估函数：验证 + 打分
            auto evalAt = [&](double a, double p, SimResult& rout, double& tout) -> bool {
                SimResult r = simulateShot(g, a, p, c.targetId);
                if (!r.targetPotted || r.cuePotted) return false;
                if (!firstLegal(r.firstNum, firstTypeOf(r))) return false;
                if (mode == 0 && (!tb || tb->num != 8)) {
                    for (int n : r.pottedNums)
                        if (n == 8) return false;
                }
                double total = leaveScore(g, c.targetId, r.cueEndX, r.cueEndY, mode, shotType);
                total += (70.0 - c.cutDeg) * 1.2;  // 小权重易球
                if (snooker && shotType == 'C' && tb) total += tb->num * 5.0;
                // 九/十球：提前打进关键球大奖
                if ((mode == 1 && c.targetNum == 9) || (mode == 2 && c.targetNum == 10))
                    total += 400.0;
                if (mode == 3) {
                    for (int n : r.pottedNums) total += n * 6.0;
                }
                rout = r;
                tout = total;
                return true;
            };

            SimResult rf;
            double tf = 0;
            bool ok = evalAt(c.angle, c.power, rf, tf);
            double useA = c.angle, useP = c.power;
            // 直进则试 2 档力度留位
            if (ok && !timeUp()) {
                for (double p2 : {clampd(pw - 0.12, 0.3, 0.9), clampd(pw + 0.10, 0.3, 0.9)}) {
                    SimResult r2;
                    double t2 = 0;
                    if (evalAt(c.angle, p2, r2, t2) && t2 > tf + 30) {
                        rf = r2;
                        tf = t2;
                        useP = p2;
                    }
                }
            }
            if (!ok && !timeUp()) {
                const double step = 0.12 * PI / 180.0;
                double powers[4] = {pw, clampd(pw - 0.12, 0.3, 0.9),
                                    clampd(pw + 0.10, 0.3, 0.9), clampd(pw - 0.22, 0.3, 0.9)};
                bool found = false;
                for (int ring = 1; ring <= 16 && !found && !timeUp(); ring++) {
                    for (int s = -1; s <= 1 && !found; s += 2) {
                        double a = c.angle + s * ring * step;
                        for (int k = 0; k < 4 && !found; k++) {
                            SimResult r;
                            double t = 0;
                            if (evalAt(a, powers[k], r, t)) {
                                useA = a;
                                useP = powers[k];
                                rf = r;
                                tf = t;
                                found = true;
                            }
                        }
                    }
                }
                ok = found;
            }
            if (!ok) continue;
            if (!have || tf > bestT) {
                bestA = useA;
                bestP = useP;
                bestT = tf;
                have = true;
            }
        }
        if (have && bestT > 1300) break;
    }

    if (have) return emitAngle(bestA, bestP, "v6");
    if (mode == 0 && !timeUp()) {
        for (auto& ci : st.cands) {
            if (timeUp()) break;
            const BallInfo* tb = ballById(st, ci.target);
            if (!tb || tb->num != 8 || ci.pocket.empty()) continue;
            Game g = g0;
            Ball* cue = g.cueBall();
            if (ci.cueX > 1 && ci.cueY > 1) {
                cue->x = ci.cueX;
                cue->y = ci.cueY;
            }
            Ball* tgt = g.findById(tb->id);
            if (!tgt) continue;
            Cand c;
            if (!buildCandFor(g, cue, tgt, pocketIndexByName(ci.pocket), ci.cutDeg, c)) continue;
            c.power = clampd(ci.powerPct > 1 ? ci.powerPct / 100.0 : ci.powerPct, 0.3, 0.9);
            SimResult r0 = simulateShot(g, c.angle, c.power, c.targetId);
            if (!r0.targetPotted || r0.cuePotted) continue;
            if (!firstLegal(r0.firstNum, firstTypeOf(r0))) continue;
            return emitAngle(c.angle, c.power, "eight-last");
        }
    }
    {
        double sA = 0, sP = 0.4, sBest = -1e18;
        bool sHave = false;
        for (auto& ci : st.cands) {
            if (timeUp() || sHave) break;
            if (!ci.pocket.empty()) continue;
            if (redRound) {
                double bd = 1e18, ba = 0;
                for (auto& b : st.balls) {
                    if (b.type != 'R') continue;
                    double d = std::hypot(b.x - cue0->x, b.y - cue0->y);
                    if (d < bd) {
                        bd = d;
                        ba = std::atan2(b.y - cue0->y, b.x - cue0->x);
                    }
                }
                if (bd < 1e17) return emitAngle(ba, 0.4, "safety-red");
                break;
            }
            const BallInfo* tb = ballById(st, ci.target);
            if (!tb || isBannedEight(tb)) continue;
            Game g = g0;
            Ball* cue = g.cueBall();
            Ball* tgt = g.findById(tb->id);
            if (!tgt) continue;
            double base = std::atan2(tgt->y - cue->y, tgt->x - cue->x);
            for (double da : {0.0, 0.12, -0.12, 0.25, -0.25}) {
                if (timeUp()) break;
                for (double p : {0.38, 0.5}) {
                    SimResult r = simulateShot(g, base + da, p, tgt->id);
                    if (!firstLegal(r.firstNum, firstTypeOf(r)) || r.cuePotted) continue;
                    double oppBest = 1e18;
                    for (auto& b : g.balls) {
                        if (!b.active || b.id == 0) continue;
                        oppBest = std::min(oppBest, std::hypot(b.x - r.cueEndX, b.y - r.cueEndY));
                    }
                    double score = oppBest - std::fabs(da) * 200;
                    if (score > sBest) {
                        sBest = score;
                        sA = base + da;
                        sP = p;
                        sHave = true;
                    }
                }
            }
            break;
        }
        if (sHave) return emitAngle(sA, sP, "safety-best");
    }
    if (timeUp()) {
        for (auto& ci : st.cands) {
            const BallInfo* tb = ballById(st, ci.target);
            if (tb && isBannedEight(tb)) continue;
            double pp = ci.powerPct > 1 ? ci.powerPct : ci.powerPct * 100.0;
            return emitId(ci.id, pp, "timeout-id");
        }
    }
    for (auto& ci : st.cands) {
        const BallInfo* tb = ballById(st, ci.target);
        if (tb && isBannedEight(tb)) continue;
        if (redRound && tb && tb->type == 'C') continue;
        double pp = ci.powerPct > 1 ? ci.powerPct : ci.powerPct * 100.0;
        return emitId(ci.id, pp, "fallback");
    }
    double pp = st.cands[0].powerPct;
    return emitId(st.cands[0].id, pp > 1 ? pp : pp * 100.0, "fallback0");
}
