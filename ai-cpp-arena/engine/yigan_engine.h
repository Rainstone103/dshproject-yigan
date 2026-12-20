// yigan_engine.h — 候选生成 + 判罚 + 对局驱动（依赖 yigan_sim.h）
//
// 这一层对应 game.js 的 buildCandidates / legalTargets / resolve* 系列，
// 让算法作者能拿到和真机一样的候选列表，并能把一整局打完看结果。
#pragma once

#include "yigan_sim.h"
#include <string>
#include <vector>
#include <algorithm>

namespace yigan {

// ---------------------------------------------------------------- 球型工具
inline int typeOfNum(int num) {          // 0=全色 1=花色
    return num < 8 ? 0 : 1;
}
inline const char* typeShort(BallType t) {
    switch (t) {
        case SOLID: return "S";
        case STRIPE: return "T";
        case EIGHT: return "E";
        case CUE: return "Q";
        case RED: return "R";
        case COLOR: return "C";
    }
    return "?";
}

// ---------------------------------------------------------------- 合法目标
inline std::vector<Ball*> legalTargets(Game& g) {
    std::vector<Ball*> balls;
    for (auto& b : g.balls) if (b.active && b.id != 0) balls.push_back(&b);
    std::vector<Ball*> out;

    if (g.mode == M_9BALL || g.mode == M_10BALL || g.mode == M_ROTATION) {
        Ball* low = nullptr;
        for (auto* b : balls) if (!low || b->num < low->num) low = b;
        if (low) out.push_back(low);
        return out;
    }

    if (g.mode == M_8BALL) {
        Player& p = g.players[g.current];
        if (g.openTable || p.group < 0) {
            for (auto* b : balls) if (b->num != 8) out.push_back(b);
            if (out.empty()) for (auto* b : balls) if (b->num == 8) out.push_back(b);
            return out;
        }
        for (auto* b : balls) if (typeOfNum(b->num) == p.group) out.push_back(b);
        if (out.empty()) for (auto* b : balls) if (b->num == 8) out.push_back(b);
        return out;
    }

    // 斯诺克
    if (g.ballOn == "red") {
        for (auto* b : balls) if (b->type == RED) out.push_back(b);
    } else if (g.ballOn == "color" || g.ballOn == "last-color") {
        for (auto* b : balls) if (b->type == COLOR) out.push_back(b);
    } else {
        int v = std::atoi(g.ballOn.c_str());
        for (auto* b : balls) if (b->type == COLOR && b->value == v) out.push_back(b);
    }
    return out;
}

// ---------------------------------------------------------------- 路径检测
inline bool pathClear(Game& g, double ax, double ay, double bx, double by,
                      Ball* ignoreA, Ball* ignoreB, double threshold) {
    for (auto& b : g.balls) {
        if (!b.active || &b == ignoreA || &b == ignoreB) continue;
        if (segDist(ax, ay, bx, by, b.x, b.y) < threshold) return false;
    }
    return true;
}

// ---------------------------------------------------------------- 候选杆
struct Cand {
    std::string id;      // A1, A2, ...
    int targetId = -1;
    int targetNum = 0;
    int pocketIdx = -1;
    double cutDeg = 0;
    double power = 0.5;
    double angle = 0;
    double score = 0;
    double cueX = 0, cueY = 0;   // 自由球时的白球位置
    bool hasCue = false;
    bool isSafety = false;
    bool isBreak = false;
};

// 与 game.js potCandidate 一致：直线/切球几何 + 路径遮挡 + 切角上限 80°
inline bool potCandidate(Game& g, Ball* cue, Ball* target, const Pocket& pocket,
                         double ox, double oy, Cand& out) {
    double R = g.R;
    Vec objDir = normv(pocket.x - target->x, pocket.y - target->y);
    double gx = target->x - objDir.x * 2 * R;
    double gy = target->y - objDir.y * 2 * R;

    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return false;

    Vec cueDir = normv(gx - ox, gy - oy);
    double cueDist = hypot2(gx - ox, gy - oy);
    if (cueDist < 2 * R) return false;

    double cutCos = cueDir.x * objDir.x + cueDir.y * objDir.y;
    double cut = std::acos(clampd(cutCos, -1, 1));
    if (cut > (80 * PI) / 180) return false;

    if (!pathClear(g, ox, oy, gx, gy, cue, target, 2 * R - 0.5)) return false;
    if (!pathClear(g, target->x, target->y, pocket.x, pocket.y, target, cue, 2 * R - 0.5)) return false;

    double objDist = hypot2(pocket.x - target->x, pocket.y - target->y);
    double cutDeg = cut * 180 / PI;

    double score = 1100 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
    if (!pocket.corner) score -= 14;
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) score += (target->value ? target->value : 1) * 11;
    if (g.mode == M_8BALL && target->num == 8) score += 220;

    out.targetId = target->id;
    out.targetNum = target->num;
    out.pocketIdx = (int)(&pocket - POCKETS);
    out.cutDeg = cutDeg;
    out.angle = std::atan2(gy - oy, gx - ox);
    out.score = score;
    out.cueX = ox; out.cueY = oy; out.hasCue = true;

    // 力度：切角越大、距离越远，需要越大力度
    double p = 0.34 + cutDeg / 90.0 * 0.26 + (cueDist + objDist) / 1400.0;
    out.power = clampd(p, 0.28, 0.92);
    return true;
}

// 安全球：朝目标球打，不追求进球
inline std::vector<Cand> safetyCandidates(Game& g) {
    std::vector<Cand> v;
    Ball* cue = g.cueBall();
    if (!cue) return v;
    auto targets = legalTargets(g);
    for (auto* t : targets) {
        Cand c;
        c.targetId = t->id;
        c.targetNum = t->num;
        c.angle = std::atan2(t->y - cue->y, t->x - cue->x);
        c.power = 0.42;
        c.score = 120 - hypot2(t->x - cue->x, t->y - cue->y) * 0.05;
        c.isSafety = true;
        v.push_back(c);
    }
    std::sort(v.begin(), v.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
    return v;
}

// 与 game.js buildCandidates 一致
inline std::vector<Cand> buildCandidates(Game& g) {
    std::vector<Cand> out;
    Ball* cue = g.cueBall();
    if (!cue) return out;

    // 开球：直接朝顶点球打
    if (g.breakShot) {
        Ball* apex = nullptr;
        for (auto& b : g.balls) if (b.id != 0 && b.active) { apex = &b; break; }
        if (apex) {
            Cand c;
            c.id = "A1";
            c.targetId = apex->id;
            c.targetNum = apex->num;
            c.angle = std::atan2(apex->y - cue->y, apex->x - cue->x);
            c.power = 0.95;
            c.score = 2000;
            c.isBreak = true;
            c.hasCue = true; c.cueX = cue->x; c.cueY = cue->y;
            out.push_back(c);
            return out;
        }
    }

    auto targets = legalTargets(g);
    for (auto* t : targets) {
        for (auto& p : POCKETS) {
            if (hypot2(p.x - t->x, p.y - t->y) < 2 * g.R) continue;
            Cand c;
            if (potCandidate(g, cue, t, p, cue->x, cue->y, c)) out.push_back(c);
        }
    }
    auto safe = safetyCandidates(g);
    if (out.empty()) out = safe;
    else for (size_t i = 0; i < safe.size() && i < 2; i++) out.push_back(safe[i]);

    std::sort(out.begin(), out.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
    for (size_t i = 0; i < out.size(); i++) out[i].id = "A" + std::to_string(i + 1);
    return out;
}

// 物理校验：把候选真的打一遍，看目标球是否进袋。
// 纯几何候选在薄切/长距离下命中率很低，校验后只留真正能进的，
// 这样算法作者拿到的候选就是可信的（与真机行为一致）。
// 试打一杆，判断是否「干净进球」：目标球进、首触合法、白球不落袋
inline bool trialShot(Game& g, double angle, double power, int targetId, bool checkFirst) {
    Game t = g;
    shoot(t, angle, power);
    Ball* tb = t.findById(targetId);
    if (!tb || tb->active) return false;                 // 目标球没进
    if (checkFirst) {
        Ball* first = t.firstContact;
        if (!first) return false;
        auto legal = legalTargets(g);
        bool ok = false;
        for (auto* lt : legal) if (lt->id == first->id) { ok = true; break; }
        if (!ok) return false;
    }
    Ball* cueAfter = t.findById(0);
    if (!cueAfter || !cueAfter->active) return false;     // 白球落袋
    return true;
}


// 模拟一杆，返回目标球是否进袋 / 是否犯规。
// 这是给算法用的「沙盒」：真机里对应 "try":true，有次数限制；
// 本地工作区不限次数，方便你把算法调好。
struct SimResult {
    bool targetPotted = false;
    bool cuePotted = false;
    bool foul = false;
    std::string foulReason;
    int pottedCount = 0;
    std::vector<int> pottedNums;
    bool firstLegal = false;
    int firstNum = -1;
    double cueEndX = 0, cueEndY = 0;
};

inline SimResult simulateShot(Game& g, double angle, double power, int targetId = -1) {
    SimResult r;
    Game t = g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);

    r.pottedCount = (int)t.pottedThisShot.size();
    for (int id : t.pottedThisShot) {
        if (id == 0) { r.cuePotted = true; continue; }
        Ball* b = t.findById(id);
        if (b) { r.pottedNums.push_back(b->num); if (targetId >= 0 && id == targetId) r.targetPotted = true; }
    }
    if (t.firstContact) {
        r.firstNum = t.firstContact->num;
        auto legal = legalTargets(g);
        for (auto* lt : legal) if (lt->id == t.firstContact->id) { r.firstLegal = true; break; }
    } else {
        r.foul = true;
        r.foulReason = "空杆";
    }
    if (!r.firstLegal && t.firstContact) {
        r.foul = true;
        r.foulReason = "首触非法";
    }
    if (r.cuePotted) {
        r.foul = true;
        r.foulReason = r.foulReason.empty() ? "白球落袋" : r.foulReason + "、白球落袋";
    }
    Ball* cueAfter = t.findById(0);
    if (cueAfter && cueAfter->active) { r.cueEndX = cueAfter->x; r.cueEndY = cueAfter->y; }
    return r;
}

// 判断某个候选杆是否真的能把目标球打进（内部用 simulateShot）
inline bool candidateWorks(Game& g, const Cand& c) {
    SimResult r = simulateShot(g, c.angle, c.power, c.targetId);
    return r.targetPotted && !r.cuePotted;
}

// 校准一个候选：数值搜索出真正能进的 angle/power。
// 纯几何候选命中率只有 15~30%，调这个函数可以显著提高进球率。
// 注意：搜索会跑很多次物理模拟，注意时间预算。
inline bool calibrateCandidate(Game& g, Cand& c, double angRangeDeg = 0.9, double angStepDeg = 0.15) {
    if (c.isSafety || c.isBreak) return true;
    if (candidateWorks(g, c)) return true;

    const double step = angStepDeg * PI / 180.0;
    const int steps = (int)(angRangeDeg / angStepDeg);
    const double powCands[] = {c.power, 0.45, 0.55, 0.65, 0.75, 0.35, 0.85, 0.30, 0.90};

    for (int ring = 1; ring <= steps; ring++) {
        for (int sign = -1; sign <= 1; sign += 2) {
            double a = c.angle + sign * ring * step;
            for (double p : powCands) {
                if (candidateWorks(g, {c.id, c.targetId, c.targetNum, c.pocketIdx, c.cutDeg, p, a, c.score, c.cueX, c.cueY, c.hasCue, c.isSafety, c.isBreak})) {
                    c.angle = a; c.power = p;
                    return true;
                }
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------- 判罚
inline int countGroup(Game& g, int player, int group) {
    int n = 0;
    for (auto& b : g.balls)
        if (b.active && b.id != 0 && typeOfNum(b.num) == group) n++;
    return n;
}

inline void respot(Game& g, Ball* b) {
    // 简化：放回开球点附近（真机按规则找空位，这里够用）
    b->active = true;
    b->vx = b->vy = 0;
    double cy = TABLE_Y + TABLE_H / 2;
    b->x = TABLE_X + TABLE_W * 0.75;
    b->y = cy;
    // 找一个不重叠的位置
    for (int tries = 0; tries < 40; tries++) {
        bool clash = false;
        for (auto& o : g.balls) {
            if (&o == b || !o.active) continue;
            if (hypot2(o.x - b->x, o.y - b->y) < 2 * g.R + 0.5) { clash = true; break; }
        }
        if (!clash) break;
        b->x -= 2 * g.R + 1;
        if (b->x < TABLE_X + g.R * 2) { b->x = TABLE_X + TABLE_W * 0.75; b->y += 2 * g.R + 1; }
    }
}

struct ShotResult {
    bool foul = false;
    std::string foulReason;
    bool continueTurn = false;
    bool ballInHand = false;
    bool win = false;
    int winner = -1;
    std::string message;
    int pottedCount = 0;
};

// 结算一杆（对应 resolveShot 的分模式判罚）
inline ShotResult resolveShot(Game& g) {
    ShotResult r;
    std::vector<Ball*> potted;
    bool cuePotted = false;
    for (int id : g.pottedThisShot) {
        Ball* b = g.findById(id);
        if (!b) continue;
        if (id == 0) { cuePotted = true; continue; }
        potted.push_back(b);
    }
    r.pottedCount = (int)potted.size();
    Ball* first = g.firstContact;
    int shooter = g.current;
    int opp = 1 - shooter;

    auto foulOut = [&](const std::string& why) {
        r.foul = true; r.foulReason = why; r.continueTurn = false; r.ballInHand = true;
        g.current = opp;
        if (cuePotted) { Ball* c = g.findById(0); if (c) { c->active = true; c->vx = c->vy = 0; } }
        return r;
    };

    // ---------------- 八球
    if (g.mode == M_8BALL) {
        Ball* eight = nullptr;
        for (auto* b : potted) if (b->num == 8) eight = b;
        std::vector<Ball*> obj;
        for (auto* b : potted) if (b->num != 8) obj.push_back(b);

        if (g.breakShot) {
            g.breakShot = false;
            if (eight) { respot(g, eight); r.message = "开球黑八回摆"; }
            if (!first) return foulOut("空杆");
            if (cuePotted) return foulOut("白球落袋");
            r.continueTurn = !obj.empty();
            g.openTable = true;
            if (r.continueTurn) r.message = "开球成功";
            return r;
        }

        Player& p = g.players[shooter];
        int ownLeft = p.group >= 0 ? countGroup(g, shooter, p.group) : 0;
        bool cleared = p.group >= 0 && ownLeft == 0;

        if (eight) {
            // 清台成功：自己组的球已清完，且白球没落袋
            if (cleared && !cuePotted) {
                r.win = true; r.winner = shooter; r.message = "黑八入袋，清台成功";
                g.over = true; g.winner = shooter;
                return r;
            }
            r.win = true; r.winner = opp; r.message = "黑八提前入袋";
            g.over = true; g.winner = opp;
            return r;
        }

        if (!first) return foulOut("空杆");
        if (g.openTable && first->num == 8) return foulOut("开放球桌先碰黑八");
        if (p.group >= 0) {
            int ownBefore = ownLeft + (int)obj.size();
            if (ownBefore > 0) {
                if (typeOfNum(first->num) != p.group) return foulOut("先碰对方球");
            } else if (first->num != 8) return foulOut("应先碰黑八");
        }
        if (cuePotted) return foulOut("白球落袋");

        // 分组判定
        if (g.openTable && !obj.empty()) {
            int g0 = typeOfNum(obj[0]->num);
            p.group = g0;
            g.players[opp].group = 1 - g0;
            g.openTable = false;
        }
        r.continueTurn = !obj.empty();
        if (!r.continueTurn) g.current = opp;
        return r;
    }

    // ---------------- 九球 / 十球
    if (g.mode == M_9BALL || g.mode == M_10BALL) {
        int key = (g.mode == M_10BALL) ? 10 : 9;
        Ball* keyBall = nullptr;
        for (auto* b : potted) if (b->num == key) keyBall = b;
        // 必须先算「击球前」的最低号球：台面剩余 + 本杆入袋的
        int lowBefore = 99;
        for (auto& b : g.balls) if (b.active && b.id != 0 && b.num < lowBefore) lowBefore = b.num;
        for (auto* b : potted) if (b->num < lowBefore) lowBefore = b->num;
        g.breakShot = false;

        if (!first) return foulOut("空杆");
        if (first->num != lowBefore) return foulOut("应先碰 " + std::to_string(lowBefore) + " 号球");
        if (cuePotted) return foulOut("白球落袋");

        if (keyBall) {
            r.win = true; r.winner = shooter; r.message = std::to_string(key) + " 号球入袋";
            g.over = true; g.winner = shooter;
            return r;
        }
        r.continueTurn = !potted.empty();
        if (!r.continueTurn) g.current = opp;
        return r;
    }

    // ---------------- 轮转追分
    if (g.mode == M_ROTATION) {
        // 必须先算「击球前」的最低号球：台面剩余 + 本杆入袋的
        int lowBefore = 99;
        for (auto& b : g.balls) if (b.active && b.id != 0 && b.num < lowBefore) lowBefore = b.num;
        for (auto* b : potted) if (b->num < lowBefore) lowBefore = b->num;
        g.breakShot = false;

        if (!first) return foulOut("空杆");
        if (first->num != lowBefore) return foulOut("应先碰 " + std::to_string(lowBefore) + " 号球");
        if (cuePotted) return foulOut("白球落袋");

        int pts = 0;
        for (auto* b : potted) pts += b->num;
        g.players[shooter].score += pts;
        if (g.players[shooter].score >= 61) {
            r.win = true; r.winner = shooter; r.message = "达到 61 分";
            g.over = true; g.winner = shooter;
            return r;
        }
        r.continueTurn = pts > 0;
        if (!r.continueTurn) g.current = opp;
        return r;
    }

    // ---------------- 斯诺克（简化版：红球/彩球交替）
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        g.breakShot = false;
        bool wasRed = (g.ballOn == "red");
        int pts = 0;
        for (auto* b : potted) pts += (b->type == RED ? 1 : b->value);

        if (!first) return foulOut("空杆");
        if (wasRed) {
            if (first->type != RED) return foulOut("应先碰红球");
        } else if (first->type != COLOR) {
            return foulOut("应先碰彩球");
        }
        if (cuePotted) return foulOut("白球落袋");

        g.players[shooter].score += pts;
        for (auto* b : potted) if (b->type == COLOR) respot(g, b);

        if (wasRed) {
            g.ballOn = potted.empty() ? "color" : "color";
            // 进了红球则下一杆打彩球；没进红球也换打彩球（简化）
        } else {
            g.ballOn = "red";
        }
        int reds = 0;
        for (auto& b : g.balls) if (b.active && b.type == RED) reds++;
        g.redsLeft = reds;
        if (reds == 0) g.ballOn = (g.ballOn == "red") ? "last-color" : "last-color";

        // 结束判定：红球与彩球都清完，或一方领先且台面分数不够
        int colorsLeft = 0;
        for (auto& b : g.balls) if (b.active && b.type == COLOR) colorsLeft++;
        if (reds == 0 && colorsLeft == 0) {
            int s0 = g.players[0].score, s1 = g.players[1].score;
            r.win = true;
            r.winner = (s0 >= s1) ? 0 : 1;
            r.message = "彩球清完，按比分判定";
            g.over = true;
            g.winner = r.winner;
            return r;
        }
        // 一方认输式结束：分差超过剩余可得分
        {
            int remainPts = reds * 8 + colorsLeft * 7;
            int s0 = g.players[0].score, s1 = g.players[1].score;
            int lead = std::abs(s0 - s1);
            if (reds == 0 && lead > remainPts + 7) {
                r.win = true;
                r.winner = (s0 > s1) ? 0 : 1;
                r.message = "分差已定";
                g.over = true;
                g.winner = r.winner;
                return r;
            }
        }
        r.continueTurn = !potted.empty();
        if (!r.continueTurn) g.current = opp;
        return r;
    }

    return r;
}

// ---------------------------------------------------------------- 对局驱动
// 自动摆球（白球落袋后）
inline void respotCue(Game& g) {
    Ball* c = g.findById(0);
    if (!c) return;
    c->active = true;
    c->vx = c->vy = 0;
    c->x = TABLE_X + TABLE_W * 0.22;
    c->y = TABLE_Y + TABLE_H / 2;
    for (int tries = 0; tries < 40; tries++) {
        bool clash = false;
        for (auto& o : g.balls) {
            if (&o == c || !o.active) continue;
            if (hypot2(o.x - c->x, o.y - c->y) < 2 * g.R + 0.5) { clash = true; break; }
        }
        if (!clash) break;
        c->x -= 2 * g.R + 1;
    }
}

// 执行一杆并结算
inline ShotResult playShot(Game& g, double angle, double power) {
    g.pottedThisShot.clear();
    g.firstContact = nullptr;
    shoot(g, angle, power);
    ShotResult r = resolveShot(g);
    if (!g.findById(0) || !g.findById(0)->active) respotCue(g);
    return r;
}

}  // namespace yigan
