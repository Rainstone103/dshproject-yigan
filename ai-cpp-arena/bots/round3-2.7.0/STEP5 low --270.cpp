// 一杆清台 C++17 算法：几何候选 + 物理校准 + 走位评估。
#include "player_api.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

using namespace yigan;

namespace {

Mode modeOf(const std::string& s) {
    if (s.find("九球") != std::string::npos) return M_9BALL;
    if (s.find("十球") != std::string::npos) return M_10BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    if (s.find("6") != std::string::npos && s.find("斯诺克") != std::string::npos) return M_SNOOKER6;
    if (s.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

BallType typeOf(char c) {
    switch (c) {
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'Q': return CUE;
        case 'R': return RED;
        case 'C': return COLOR;
        default: return SOLID;
    }
}

int groupOf(const std::string& s) {
    if (s == "-" || s.empty()) return -1;
    if (s.find('S') != std::string::npos || s.find('s') != std::string::npos) return 0;
    if (s.find('T') != std::string::npos || s.find('t') != std::string::npos) return 1;
    return -1;
}

Game makeGame(const State& st, const JVal& root) {
    Game g;
    g.mode = modeOf(st.game);
    g.R = st.R;
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.balls.reserve(st.balls.size());
    for (const auto& b : st.balls) {
        Ball ball = makeBall(b.id, b.num, typeOf(b.type), b.x, b.y,
                             b.type == 'C' ? b.num : 0);
        g.balls.push_back(ball);
    }
    const JVal& ps = root["players"];
    for (int i = 0; i < 2; ++i) {
        g.players[i].name = ps[(size_t)i][0].s();
        g.players[i].score = (int)ps[(size_t)i][1].n();
        g.players[i].group = groupOf(ps[(size_t)i][2].s());
    }
    // JSON 的 players 分组字段在部分局面固定为 "-"，但候选只包含合法目标。
    // 因此 Closed table 下用候选目标反推当前玩家分组。
    if (g.mode == M_8BALL && !g.openTable) {
        int inferred = -1;
        for (const auto& c : st.cands) {
            for (const auto& b : st.balls) {
                if (b.num == c.target && b.num != 8) { inferred = typeOfNum(b.num); break; }
            }
            if (inferred >= 0) break;
        }
        if (inferred < 0) {
            // 候选只剩黑八说明己方组已清完；剩余非黑八球都属于对方。
            for (const auto& b : st.balls) {
                if (b.id != 0 && b.num != 8) { inferred = 1 - typeOfNum(b.num); break; }
            }
        }
        if (inferred >= 0) {
            g.players[g.current].group = inferred;
            g.players[1 - g.current].group = 1 - inferred;
        }
    }
    // 输入 target 与引擎内部 ballOn 使用同一套字符串。
    g.ballOn = st.target;
    if (g.ballOn.empty()) g.ballOn = "red";
    return g;
}

struct ShotEval {
    bool valid = false;
    bool win = false;
    double score = -1e100;
    double angle = 0;
    double power = 0.5;
    int targetId = -1;
};

bool prematureEight(Game& before, Game& after) {
    if (before.mode != M_8BALL || before.breakShot) return false;
    for (int id : after.pottedThisShot) {
        Ball* b = after.findById(id);
        if (b && b->num == 8) {
            int group = before.players[before.current].group;
            if (group >= 0 && countGroup(before, before.current, group) > 0) return true;
            if (before.openTable || group < 0) return true;
        }
    }
    return false;
}

bool cleanPotShot(Game& g, const Cand& c) {
    Game t = g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, c.angle, c.power);
    bool firstLegal = false, targetPotted = false, cuePotted = false;
    if (t.firstContact) {
        auto legal = legalTargets(g);
        for (Ball* b : legal) if (b->id == t.firstContact->id) { firstLegal = true; break; }
    }
    for (int id : t.pottedThisShot) {
        if (id == 0) cuePotted = true;
        if (id == c.targetId) targetPotted = true;
    }
    return firstLegal && targetPotted && !cuePotted && !prematureEight(g, t);
}

// 与 calibrateCandidate 同样的搜索思路，但用固定次数上限替代墙钟。
bool calibrateLimited(Game& g, Cand& c, int maxTrials) {
    if (c.isSafety || c.isBreak) return true;
    if (maxTrials-- <= 0) return false;
    if (cleanPotShot(g, c)) return true;
    const double step = 0.15 * PI / 180.0;
    const double powers[] = {c.power, 0.45, 0.55, 0.65, 0.75, 0.35, 0.85, 0.30, 0.90};
    for (int ring = 1; ring <= 6; ++ring) {
        for (int sign : {-1, 1}) {
            double a = c.angle + sign * ring * step;
            for (double p : powers) {
                if (maxTrials-- <= 0) return false;
                Cand trial = c; trial.angle = a; trial.power = p;
                if (cleanPotShot(g, trial)) {
                    c.angle = a; c.power = p;
                    return true;
                }
            }
        }
    }
    return false;
}

// 已结算局面的下一杆质量；post.current 必须指向下一位击球者。
double positionScore(Game& post) {
    if (post.over) return 10000.0;
    auto next = buildCandidates(post);
    double best = 0;
    int pots = 0;
    for (const auto& c : next) {
        if (!c.isSafety && !c.isBreak) {
            best = std::max(best, c.score);
            ++pots;
        }
    }
    Ball* cue = post.cueBall();
    Ball* nearest = nullptr;
    double nd = 1e100;
    auto legal = legalTargets(post);
    if (cue) {
        for (Ball* b : legal) {
            double d = hypot2(cue->x - b->x, cue->y - b->y);
            if (d < nd) { nd = d; nearest = b; }
        }
    }
    double s = std::min(320.0, best * 0.28) + std::min(80.0, pots * 9.0);
    if (nearest && cue) {
        double center = std::abs(cue->x - 500.0) + std::abs(cue->y - 275.0);
        s -= std::min(70.0, nd * 0.035);
        s -= std::min(35.0, center * 0.025);
        // 白球贴库通常不利于下一杆。
        double margin = std::min({cue->x - TABLE_X, TABLE_X + TABLE_W - cue->x,
                                  cue->y - TABLE_Y, TABLE_Y + TABLE_H - cue->y});
        if (margin < post.R * 2.5) s -= (post.R * 2.5 - margin) * 1.2;
    }
    return s;
}

// 八球中非法球若紧贴白球去路，即使本地整数局面模拟合法，
// 真机未舍入坐标也可能先碰到它。此类杆法直接弃用。
bool riskyEightFirstContact(Game& g, const Cand& c) {
    if (g.mode != M_8BALL) return false;
    Ball* cue = g.cueBall();
    Ball* target = g.findById(c.targetId);
    if (!cue || !target) return false;
    auto legal = legalTargets(g);
    auto isLegal = [&](int id) {
        for (Ball* b : legal) if (b->id == id) return true;
        return false;
    };
    double dx = std::cos(c.angle), dy = std::sin(c.angle);
    double tx = target->x - cue->x, ty = target->y - cue->y;
    double targetAlong = tx * dx + ty * dy;
    const double margin = 2.0 * g.R + 1.0;
    for (Ball& b : g.balls) {
        if (!b.active || b.id == 0 || isLegal(b.id)) continue;
        double rx = b.x - cue->x, ry = b.y - cue->y;
        double along = rx * dx + ry * dy;
        double perp = std::fabs(rx * dy - ry * dx);
        if (along > -g.R && along < targetAlong + 2.0 * g.R && perp < margin)
            return true;
    }
    return false;
}

ShotEval evaluateShot(Game& g, const Cand& c) {
    ShotEval e;
    if (riskyEightFirstContact(g, c)) return e;
    Game t = g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, c.angle, c.power);
    bool firstLegal = false;
    if (t.firstContact) {
        auto legal = legalTargets(g);
        for (Ball* b : legal) if (b->id == t.firstContact->id) { firstLegal = true; break; }
    }
    bool cuePotted = false, targetPotted = false;
    for (int id : t.pottedThisShot) {
        if (id == 0) cuePotted = true;
        if (id == c.targetId) targetPotted = true;
    }
    if (!firstLegal || cuePotted || prematureEight(g, t)) return e;
    if (!targetPotted) return e;

    e.valid = true;
    e.angle = c.angle;
    e.power = c.power;
    e.targetId = c.targetId;
    e.win = false;

    double score = 500.0;
    for (int id : t.pottedThisShot) {
        if (id == 0) continue;
        Ball* b = t.findById(id);
        if (!b) continue;
        if (id == c.targetId) {
            if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6)
                score += 90.0 + (b->type == RED ? 12.0 : b->value * 16.0);
            else score += 20.0;
        } else {
            // 额外进球很有价值，但黑八不能作为“奖励”。
            if (b->num == 8 && g.mode == M_8BALL) score -= 250.0;
            else score += (g.mode == M_SNOOKER || g.mode == M_SNOOKER6)
                              ? (b->type == RED ? 25.0 : b->value * 14.0) : 28.0;
        }
    }
    if ((g.mode == M_9BALL || g.mode == M_10BALL) &&
        c.targetNum == (g.mode == M_9BALL ? 9 : 10)) score += 10000.0;
    if (g.mode == M_ROTATION) score += c.targetNum * 3.0;
    resolveShot(t);
    score += positionScore(t);
    score -= c.power * 8.0; // 同等条件下偏好柔和、走位可控的杆法
    e.score = score;
    return e;
}

std::string angleJson(double angle, double power, const char* reason) {
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  "{\"angle\":%.6f,\"power\":%.3f,\"reason\":\"%s\"}",
                  angle * 180.0 / PI, power * 100.0, reason);
    return buf;
}

} // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    State st = parseState(stateJson);
    JVal root = JParser(stateJson).parse();
    Game g = makeGame(st, root);

    if (st.cands.empty()) {
        double bestD = 1e100, ang = 0;
        if (st.cue.size() == 2) {
            auto legal = legalTargets(g);
            for (Ball* b : legal) {
                double d = hypot2(b->x - st.cue[0], b->y - st.cue[1]);
                if (d < bestD) { bestD = d; ang = std::atan2(b->y - st.cue[1], b->x - st.cue[0]); }
            }
        }
        out = angleJson(ang, 0.55, "fallback");
        return out.c_str();
    }

    // 开球候选由引擎专门生成，保留其方向并稍微降低失误风险。
    if (st.breakShot) {
        char buf[128];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":92}", st.cands[0].id.c_str());
        out = buf;
        return out.c_str();
    }

    auto cands = buildCandidates(g);
    ShotEval best;
    std::vector<Cand> potCands;
    for (const auto& c : cands) if (!c.isSafety && !c.isBreak) potCands.push_back(c);
    const size_t limit = std::min<size_t>(potCands.size(), 4);
    int totalSuccess = 0, powerChecks = 0;

    for (size_t i = 0; i < limit && totalSuccess < 2; ++i) {
        Cand calibrated = potCands[i];
        if (!calibrateLimited(g, calibrated, 35)) continue;
        ShotEval e = evaluateShot(g, calibrated);
        if (!e.valid) continue;
        ++totalSuccess;
        if (e.score > best.score) best = e;

        // 在同一命中角度上比较少量力度，优先选择走位更好的成功杆。
        for (double p : {0.35, 0.45, 0.55, 0.65, 0.75, 0.85}) {
            if (totalSuccess >= 2 || powerChecks >= 3) break;
            if (std::fabs(p - calibrated.power) < 0.03) continue;
            ++powerChecks;
            Cand c = calibrated; c.power = p;
            ShotEval pe = evaluateShot(g, c);
            if (pe.valid) {
                ++totalSuccess;
                if (pe.score > best.score) best = pe;
            }
        }
    }

    if (best.valid) {
        out = angleJson(best.angle, best.power, "calibrated");
        return out.c_str();
    }

    // 没有可靠进球杆：用固定次数的物理模拟挑选合法安全球。
    ShotEval safeBest;
    auto safes = safetyCandidates(g);
    int safetyBudget = 10;
    for (const auto& base : safes) {
        for (double p : {0.32, 0.42, 0.52, 0.62}) {
            if (safetyBudget-- <= 0) break;
            Cand c = base; c.power = p;
            if (riskyEightFirstContact(g, c)) continue;
            Game t = g;
            t.firstContact = nullptr;
            t.pottedThisShot.clear();
            shoot(t, c.angle, c.power);
            bool firstLegal = false, cuePotted = false;
            if (t.firstContact) {
                auto legal = legalTargets(g);
                for (Ball* b : legal) if (b->id == t.firstContact->id) { firstLegal = true; break; }
            }
            for (int id : t.pottedThisShot) if (id == 0) cuePotted = true;
            if (!firstLegal || cuePotted || prematureEight(g, t)) continue;
            resolveShot(t);
            double s;
            if (t.over) s = (t.winner == g.current) ? 10000.0 : -10000.0;
            else if (t.current == g.current) s = 1000.0 + positionScore(t);
            else s = -positionScore(t);
            if (s > safeBest.score) {
                safeBest.valid = true; safeBest.score = s;
                safeBest.angle = c.angle; safeBest.power = c.power;
            }
        }
        if (safetyBudget <= 0) break;
    }
    if (safeBest.valid) {
        out = angleJson(safeBest.angle, safeBest.power, "safety");
        return out.c_str();
    }

    // 极端情况下仍返回一个合法候选，避免非法 id 或空杆。
    char buf[160];
    std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"fallback-cand\"}",
                  st.cands[0].id.c_str(), st.cands[0].powerPct);
    out = buf;
    return out.c_str();
}
