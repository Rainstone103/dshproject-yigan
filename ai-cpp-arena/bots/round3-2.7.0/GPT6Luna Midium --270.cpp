// algo.cpp — calibrated, rule-aware billiards player
// Uses only the local 2.7.0 simulation/API headers. No APK model code is used.
#include "player_api.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

using namespace yigan;

namespace {
using Clock = std::chrono::steady_clock;

struct ShotChoice {
    bool valid = false;
    bool potsTarget = false;
    bool potsAnything = false;
    bool wins = false;
    bool safety = false;
    double angle = 0.0;       // radians
    double power = 0.5;       // 0..1
    double score = -1e100;
    std::string id;
};

int modeFromName(const std::string& name) {
    if (name.find("九球") != std::string::npos) return M_9BALL;
    if (name.find("十球") != std::string::npos) return M_10BALL;
    if (name.find("轮转") != std::string::npos) return M_ROTATION;
    if (name.find("6") != std::string::npos && name.find("斯诺克") != std::string::npos) return M_SNOOKER6;
    if (name.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

int groupFromJson(const JVal& v) {
    if (v.isNum()) {
        int n = (int)v.n(-1);
        return (n == 0 || n == 1) ? n : -1;
    }
    const std::string& s = v.s();
    if (s == "0" || s == "S" || s == "solid" || s == "全色") return 0;
    if (s == "1" || s == "T" || s == "stripe" || s == "花色") return 1;
    return -1;
}

BallType ballType(char t, int num) {
    switch (t) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
        default:
            if (num == 8) return EIGHT;
            if (num == 0) return RED;
            return num < 8 ? SOLID : STRIPE;
    }
}

Game makeGame(const State& st, const JVal& root) {
    Game g;
    g.mode = (Mode)modeFromName(st.game);
    g.R = st.R;
    g.current = std::max(0, std::min(1, st.current));
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.ballOn = st.target.empty() ? "red" : st.target;

    const JVal& players = root["players"];
    for (int i = 0; i < 2; ++i) {
        const JVal& p = players[(size_t)i];
        if (p.isArr()) {
            g.players[i].name = p[0].s();
            g.players[i].score = (int)p[1].n();
            g.players[i].group = groupFromJson(p[2]);
        }
    }

    bool hasCue = false;
    for (const BallInfo& b : st.balls) {
        Ball out;
        out.id = b.id;
        out.num = b.num;
        out.type = ballType(b.type, b.num);
        out.x = b.x;
        out.y = b.y;
        out.active = true;
        out.value = out.type == COLOR ? b.num : 0;
        if (out.id == 0) hasCue = true;
        g.balls.push_back(out);
    }

    if (!hasCue) {
        Ball cue;
        cue.id = 0;
        cue.num = 0;
        cue.type = CUE;
        cue.active = true;
        if (st.cue.size() == 2) {
            cue.x = st.cue[0]; cue.y = st.cue[1];
        } else if (!st.cands.empty() &&
                   st.cands[0].cueX >= TABLE_X && st.cands[0].cueX <= TABLE_X + TABLE_W &&
                   st.cands[0].cueY >= TABLE_Y && st.cands[0].cueY <= TABLE_Y + TABLE_H) {
            cue.x = st.cands[0].cueX; cue.y = st.cands[0].cueY;
        } else {
            cue.x = TABLE_X + TABLE_W * 0.22;
            cue.y = TABLE_Y + TABLE_H * 0.5;
        }
        g.balls.insert(g.balls.begin(), cue);
    } else if (st.cue.size() == 2) {
        Ball* cue = g.cueBall();
        if (cue) { cue->x = st.cue[0]; cue->y = st.cue[1]; }
    }

    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        g.redsLeft = 0;
        for (const Ball& b : g.balls) if (b.active && b.type == RED) ++g.redsLeft;
        if (g.ballOn.empty()) g.ballOn = "red";
    }
    return g;
}

int pocketIndex(const std::string& name) {
    for (int i = 0; i < 6; ++i) {
        if (name == POCKETS[i].name || name == POCKETS[i].id) return i;
    }
    // tolerate short English labels from other protocol-compatible clients
    if (name == "top-left" || name == "left-top") return 0;
    if (name == "top-middle" || name == "top-mid") return 1;
    if (name == "top-right" || name == "right-top") return 2;
    if (name == "bottom-left" || name == "left-bottom") return 3;
    if (name == "bottom-middle" || name == "bottom-mid") return 4;
    if (name == "bottom-right" || name == "right-bottom") return 5;
    return -1;
}

bool validCuePoint(double x, double y) {
    return x >= TABLE_X + 1 && x <= TABLE_X + TABLE_W - 1 &&
           y >= TABLE_Y + 1 && y <= TABLE_Y + TABLE_H - 1;
}

const BallInfo* resolveInfoTarget(const State& st, int value, double cueX, double cueY,
                                  int pocketIdx, double cutDeg, bool breakShot) {
    const bool snooker = st.game.find("斯诺克") != std::string::npos;
    const BallInfo* best = nullptr;
    double bestError = std::numeric_limits<double>::infinity();
    for (const BallInfo& b : st.balls) {
        if (b.id == 0) continue;
        bool valueMatch = b.num == value;
        bool idMatch = b.id == value;
        if (!valueMatch && !idMatch) continue;
        if (snooker) {
            if (st.target == "red" && b.type != 'R') continue;
            if ((st.target == "color" || st.target == "last-color") && b.type != 'C') continue;
            if (!st.target.empty() && st.target != "red" && st.target != "color" && st.target != "last-color") {
                int wanted = std::atoi(st.target.c_str());
                if (b.type != 'C' || b.num != wanted) continue;
            }
        }
        double error = 0.0;
        if (breakShot) {
            error = b.id;
        } else if (pocketIdx >= 0) {
            const Pocket& p = POCKETS[pocketIdx];
            Vec objectDir = normv(p.x - b.x, p.y - b.y);
            double gx = b.x - objectDir.x * 2.0 * st.R;
            double gy = b.y - objectDir.y * 2.0 * st.R;
            Vec cueDir = normv(gx - cueX, gy - cueY);
            double cut = std::acos(clampd(cueDir.x * objectDir.x + cueDir.y * objectDir.y, -1.0, 1.0)) * 180.0 / PI;
            error = std::fabs(cut - cutDeg);
        } else {
            error = hypot2(b.x - cueX, b.y - cueY);
        }
        if (valueMatch && !idMatch) error -= 0.01;
        if (error < bestError) { bestError = error; best = &b; }
    }
    return best;
}

Cand fromInfo(const State& st, const CandInfo& ci) {
    Cand c;
    c.id = ci.id;
    c.pocketIdx = pocketIndex(ci.pocket);
    c.cutDeg = ci.cutDeg;
    c.power = ci.powerPct > 1.0 ? ci.powerPct / 100.0 : ci.powerPct;
    if (c.power < 0.1 || c.power > 1.0) c.power = 0.5;
    c.cueX = ci.cueX; c.cueY = ci.cueY; c.hasCue = validCuePoint(ci.cueX, ci.cueY);
    c.isBreak = st.breakShot;
    c.isSafety = c.pocketIdx < 0;

    double ox = c.hasCue ? c.cueX : (st.cue.size() == 2 ? st.cue[0] : 0.0);
    double oy = c.hasCue ? c.cueY : (st.cue.size() == 2 ? st.cue[1] : 0.0);
    const BallInfo* target = resolveInfoTarget(st, ci.target, ox, oy, c.pocketIdx, c.cutDeg, c.isBreak);
    c.targetId = target ? target->id : -1;
    if (target && ox > 0 && oy > 0) {
        if (c.isBreak || c.isSafety) {
            c.angle = std::atan2(target->y - oy, target->x - ox);
        } else {
            const Pocket& p = POCKETS[c.pocketIdx];
            Vec dir = normv(p.x - target->x, p.y - target->y);
            double gx = target->x - dir.x * 2.0 * st.R;
            double gy = target->y - dir.y * 2.0 * st.R;
            c.angle = std::atan2(gy - oy, gx - ox);
        }
    }
    return c;
}

void putCueAt(Game& g, double x, double y) {
    Ball* cue = g.findById(0);
    if (!cue) {
        Ball b; b.id = 0; b.type = CUE; b.active = true; b.x = x; b.y = y;
        g.balls.insert(g.balls.begin(), b);
        return;
    }
    cue->active = true;
    cue->vx = cue->vy = 0;
    cue->x = x; cue->y = y;
}

bool targetIsEight(const Game& g, int id) {
    const Ball* b = nullptr;
    for (const Ball& x : g.balls) if (x.id == id) { b = &x; break; }
    return b && b->num == 8;
}

int ownBallsLeft(const Game& g) {
    if (g.mode != M_8BALL || g.openTable || g.players[g.current].group < 0) return 0;
    int n = 0;
    for (const Ball& b : g.balls)
        if (b.active && b.id != 0 && b.num != 8 && typeOfNum(b.num) == g.players[g.current].group) ++n;
    return n;
}

// One exact simulator trial, plus a shallow estimate of the next visit.
ShotChoice testShot(const Game& base, const Cand& c, double angle, double power,
                    bool useCandidateCue, int& simulationCount) {
    ShotChoice out;
    out.angle = angle; out.power = power; out.id = c.id; out.safety = c.isSafety;
    if (simulationCount >= 230) return out;
    ++simulationCount;

    Game after = base;
    if (useCandidateCue && c.hasCue) putCueAt(after, c.cueX, c.cueY);
    const int ownBefore = ownBallsLeft(after);
    after.pottedThisShot.clear();
    after.firstContact = nullptr;
    if (!shoot(after, angle, power)) return out;

    bool cuePotted = false, targetPotted = false;
    int objectPots = 0;
    for (int id : after.pottedThisShot) {
        if (id == 0) { cuePotted = true; continue; }
        ++objectPots;
        if (id == c.targetId) targetPotted = true;
    }
    if (!after.firstContact || cuePotted) return out;

    bool firstLegal = false;
    for (Ball* b : legalTargets(const_cast<Game&>(base))) {
        if (b && b->id == after.firstContact->id) { firstLegal = true; break; }
    }
    if (!firstLegal) return out;

    // Never trust a simulation quirk to make an early 8-ball look like a win.
    bool eightPotted = false;
    for (int id : after.pottedThisShot) if (targetIsEight(base, id)) eightPotted = true;
    if (base.mode == M_8BALL && eightPotted && ownBefore > 0) return out;

    ShotResult resolved = resolveShot(after);
    if (resolved.foul) return out;

    out.valid = true;
    out.potsTarget = targetPotted;
    out.potsAnything = objectPots > 0;
    out.wins = resolved.win && resolved.winner == base.current;
    double score = out.wins ? 1000000.0 : 0.0;
    if (targetPotted) score += 10000.0;
    else if (objectPots > 0) score += 7200.0;
    if (objectPots > 1) score += std::min(1800, (objectPots - 1) * 450);
    if (resolved.continueTurn) score += 350.0;
    if (c.isSafety && objectPots == 0) score += 80.0;
    score += (100.0 - std::min(100.0, std::fabs(c.cutDeg))) * 0.6;
    score -= power * 6.0;

    // Evaluate whether the pot leaves a playable next shot; this is geometric only.
    if (!out.wins && resolved.continueTurn && simulationCount < 205) {
        std::vector<Cand> next = buildCandidates(after);
        double bestNext = 0.0;
        for (const Cand& n : next) {
            if (n.isSafety) continue;
            bestNext = std::max(bestNext, n.score);
        }
        const double positionWeight = base.mode == M_ROTATION ? 1.35 : 0.30;
        score += std::min(positionWeight > 0.5 ? 2200.0 : 900.0,
                          std::max(0.0, bestNext) * positionWeight);
    }
    out.score = score;
    return out;
}

void keepBetter(ShotChoice& best, const ShotChoice& candidate) {
    if (candidate.valid && candidate.score > best.score) best = candidate;
}

std::vector<Cand> getCandidates(const State& st, const Game& g) {
    std::vector<Cand> out;
    if (st.inHand && !st.cands.empty()) {
        out.reserve(st.cands.size());
        for (const CandInfo& ci : st.cands) out.push_back(fromInfo(st, ci));
    } else {
        // On ordinary shots, rebuild from the physical table. The wire `target`
        // can be a ball number (all snooker reds are 0), not a unique ball id.
        Game copy = g;
        out = buildCandidates(copy);
    }
    return out;
}

ShotChoice choose(const State& st, Game& g) {
    std::vector<Cand> cands = getCandidates(st, g);
    if (cands.empty()) return ShotChoice{};

    ShotChoice best;
    int simulations = 0;
    const auto started = Clock::now();
    const bool conservativeMode = g.mode == M_SNOOKER || g.mode == M_SNOOKER6;
    const int maxSimulations = conservativeMode ? 150 : 205;
    const auto deadline = started + std::chrono::milliseconds(conservativeMode ? 28 : 39);
    const bool placedCueMode = st.inHand;

    // Retain the validated 2.7 policy for snooker; use broader exploration on
    // pool/rotation modes where the current self-play baseline has headroom.
    const size_t candidateLimit = std::min<size_t>(
        cands.size(), placedCueMode ? (conservativeMode ? 10 : 12) : (conservativeMode ? 9 : 11));
    const std::vector<double> normalPowers = conservativeMode
        ? std::vector<double>{0.52, 0.82}
        : std::vector<double>{0.42, 0.64, 0.86};
    const double handPowers[] = {0.36, 0.48, 0.60, 0.72, 0.84, 0.96};

    for (size_t i = 0; i < candidateLimit; ++i) {
        if (simulations >= maxSimulations || Clock::now() >= deadline) break;
        Cand c = cands[i];
        if (c.targetId < 0) continue;

        // On a break, prioritize a hard, legal rack hit; small angle variation
        // improves spread while keeping the shot in the rack.
        if (st.breakShot) {
            const double offsets[] = {0.0, -1.5, 1.5, -3.0, 3.0};
            const double powers[] = {0.72, 0.84, 0.94, 1.0};
            for (double off : offsets) {
                if (simulations >= maxSimulations || Clock::now() >= deadline) break;
                for (double p : powers) {
                    ShotChoice trial = testShot(g, c, c.angle + off * PI / 180.0, p,
                                                placedCueMode, simulations);
                    keepBetter(best, trial);
                    if (simulations >= maxSimulations || Clock::now() >= deadline) break;
                }
            }
            continue;
        }

        // Ball-in-hand candidates encode the legal cue placement by id. Angle
        // cannot be safely overridden in that protocol, so optimize their power.
        if (placedCueMode) {
            for (double p : handPowers) {
                if (simulations >= maxSimulations || Clock::now() >= deadline) break;
                ShotChoice trial = testShot(g, c, c.angle, p, true, simulations);
                keepBetter(best, trial);
            }
            continue;
        }

        // Jointly scan angle and speed so a candidate needing both corrections
        // is not missed; keep the grid coarse enough to cover several targets.
        const double offsets[] = {0.0, -0.45, 0.45, -0.90, 0.90};
        std::vector<double> powers{c.power};
        for (double p : normalPowers) {
            bool seen = false;
            for (double q : powers) if (std::fabs(q - p) < 0.015) seen = true;
            if (!seen) powers.push_back(p);
        }
        for (double off : offsets) {
            if (simulations >= maxSimulations || Clock::now() >= deadline) break;
            for (double p : powers) {
                if (simulations >= maxSimulations || Clock::now() >= deadline) break;
                ShotChoice trial = testShot(g, c, c.angle + off * PI / 180.0, p,
                                            false, simulations);
                keepBetter(best, trial);
            }
        }
    }

    // Refine the best successful pot locally after the broad target scan.
    if (best.valid && best.potsTarget && !best.safety && !placedCueMode && !st.breakShot) {
        const std::string chosenId = best.id;
        const double centerAngle = best.angle;
        const double centerPower = best.power;
        for (const Cand& c : cands) {
            if (c.id != chosenId) continue;
            const double offsets[] = {0.0, -0.15, 0.15, -0.30, 0.30};
            const double powers[] = {centerPower, 0.48, 0.66, 0.84};
            for (double off : offsets) {
                if (simulations >= maxSimulations || Clock::now() >= deadline) break;
                for (double p : powers) {
                    if (simulations >= maxSimulations || Clock::now() >= deadline) break;
                    ShotChoice trial = testShot(g, c, centerAngle + off * PI / 180.0,
                                                p, false, simulations);
                    keepBetter(best, trial);
                }
            }
            break;
        }
    }

    // If no pot candidate survived validation, construct a rule-legal safety shot.
    // This prevents an unverified nearest-ball fallback from gifting a foul.
    if (!best.valid && !placedCueMode && !st.breakShot) {
        const auto safetyDeadline = started + std::chrono::milliseconds(47);
        Game legalState = g;
        Ball* cue = legalState.cueBall();
        if (cue) {
            std::vector<Ball*> legal = legalTargets(legalState);
            for (Ball* target : legal) {
                if (!target || !target->active) continue;
                double dx = target->x - cue->x, dy = target->y - cue->y;
                double dist = hypot2(dx, dy);
                if (dist < 2.0 * g.R) continue;
                double center = std::atan2(dy, dx);
                double half = std::asin(clampd(2.0 * g.R / dist, 0.0, 0.98));
                const double factors[] = {0.0, -0.55, 0.55, -0.88, 0.88};
                for (double factor : factors) {
                    if (simulations >= 185 || Clock::now() >= safetyDeadline) break;
                    double angle = center + factor * half;
                    double ux = std::cos(angle), uy = std::sin(angle);
                    double nearestEntry = std::numeric_limits<double>::infinity();
                    int firstId = -1;
                    for (const Ball& b : legalState.balls) {
                        if (!b.active || b.id == 0) continue;
                        double rx = b.x - cue->x, ry = b.y - cue->y;
                        double along = rx * ux + ry * uy;
                        if (along <= 0) continue;
                        double perp2 = rx * rx + ry * ry - along * along;
                        double rr = 2.0 * g.R;
                        if (perp2 >= rr * rr) continue;
                        double entry = along - std::sqrt(std::max(0.0, rr * rr - perp2));
                        if (entry < nearestEntry) { nearestEntry = entry; firstId = b.id; }
                    }
                    if (firstId != target->id || !std::isfinite(nearestEntry)) continue;
                    double requiredSpeed = std::sqrt(2.0 * FRICTION * std::max(30.0, nearestEntry));
                    double power = clampd((requiredSpeed - 230.0) / 1270.0 + 0.12, 0.22, 0.90);
                    Cand safety;
                    safety.targetId = target->id;
                    safety.targetNum = target->num;
                    safety.angle = angle;
                    safety.power = power;
                    safety.cutDeg = 0.0;
                    safety.isSafety = true;
                    ShotChoice trial = testShot(g, safety, angle, power, false, simulations);
                    keepBetter(best, trial);
                    if (best.valid) break;
                }
                if (best.valid || Clock::now() >= safetyDeadline || simulations >= 185) break;
            }
        }
    }
    return best;
}

std::string fallback(const State& st, const Game& g) {
    if (st.inHand && !st.cands.empty()) {
        double power = st.cands[0].powerPct > 1.0 ? st.cands[0].powerPct : st.cands[0].powerPct * 100.0;
        power = clampd(power, 10.0, 100.0);
        char buf[160];
        std::snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"power\":%.1f,\"reason\":\"free-ball-fallback\"}",
                      st.cands[0].id.c_str(), power);
        return buf;
    }

    const Ball* cue = nullptr;
    for (const Ball& b : g.balls) if (b.id == 0 && b.active) { cue = &b; break; }
    Game legalState = g;
    std::vector<Ball*> legal = legalTargets(legalState);
    const Ball* nearest = nullptr;
    double bestD = std::numeric_limits<double>::infinity();
    if (cue) {
        for (Ball* b : legal) {
            if (!b || !b->active) continue;
            double d = hypot2(b->x - cue->x, b->y - cue->y);
            if (d < bestD) { bestD = d; nearest = b; }
        }
        if (!nearest) {
            for (const Ball& b : g.balls) {
                if (!b.active || b.id == 0) continue;
                double d = hypot2(b.x - cue->x, b.y - cue->y);
                if (d < bestD) { bestD = d; nearest = &b; }
            }
        }
    }
    double angle = nearest && cue ? std::atan2(nearest->y - cue->y, nearest->x - cue->x) : 0.0;
    char buf[160];
    std::snprintf(buf, sizeof(buf), "{\"angle\":%.3f,\"power\":55,\"reason\":\"legal-fallback\"}", angle * 180.0 / PI);
    return buf;
}
} // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    State st = parseState(stateJson);
    JParser parser(stateJson);
    JVal root = parser.parse();
    Game game = makeGame(st, root);

    ShotChoice best = choose(st, game);
    if (!best.valid) {
        out = fallback(st, game);
        return out.c_str();
    }

    char buf[256];
    if (st.inHand && !st.cands.empty() && !best.id.empty()) {
        // Selecting the candidate id also selects its cue placement.
        std::snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"power\":%.1f,\"reason\":\"free-ball\"}",
                      best.id.c_str(), best.power * 100.0);
    } else {
        std::snprintf(buf, sizeof(buf), "{\"angle\":%.4f,\"power\":%.1f,\"reason\":\"calibrated\"}",
                      best.angle * 180.0 / PI, best.power * 100.0);
    }
    out = buf;
    return out.c_str();
}
