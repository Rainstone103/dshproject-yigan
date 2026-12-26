// algo.cpp — 从零重写
// 候选 JSON 只有切球角，没有击球方向。必须自己算幽灵球角度再校准。
// 输出力度用 0-1，避免裁判再除一次 100。

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstring>

using namespace yigan;

static constexpr double DEG = PI / 180.0;

struct ShotPlan {
    bool ok = false;
    bool byId = false;
    std::string id;
    double angleDeg = 0;   // 度
    double power = 0.5;    // 0..1
    double score = -1e18;
};

static BallType typeOf(char t) {
    switch (t) {
        case 'Q': return CUE;
        case 'R': return RED;
        case 'C': return COLOR;
        case 'E': return EIGHT;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        default:  return SOLID;
    }
}

static int colorValue(int num) {
    switch (num) {
        case 2: return 2;
        case 3: return 3;
        case 4: return 4;
        case 5: return 5;
        case 6: return 6;
        case 7: return 7;
        default: return 0;
    }
}

static Game buildGame(const State& st) {
    Game g;
    g.mode = M_8BALL;
    if (st.game.find("九球") != std::string::npos) g.mode = M_9BALL;
    else if (st.game.find("十球") != std::string::npos) g.mode = M_10BALL;
    else if (st.game.find("轮转") != std::string::npos) g.mode = M_ROTATION;
    else if (st.game.find("6") != std::string::npos) g.mode = M_SNOOKER6;
    else if (st.game.find("斯诺克") != std::string::npos) g.mode = M_SNOOKER;

    g.R = st.R > 1 ? st.R : 11.2;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.current = 0;
    g.players[0].group = -1;
    g.players[1].group = -1;

    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        bool anyRed = false;
        for (const auto& b : st.balls) if (b.type == 'R') { anyRed = true; break; }
        if (!anyRed) {
            g.ballOn = "last-color";
        } else if (st.target == "red" || st.target.find("红") != std::string::npos || st.target.empty()) {
            g.ballOn = "red";
        } else {
            g.ballOn = "color";
        }
    }

    // 八球分组：候选只含合法目标。非开放桌面上，候选里的非黑八球就是己方组。
    // 不能用已进袋数量反推——那是双方合计，而且多的一方往往是对手。
    if (g.mode == M_8BALL && !st.openTable && !st.breakShot) {
        int solids = 0, stripes = 0;
        for (const auto& c : st.cands) {
            const BallInfo* t = nullptr;
            for (const auto& b : st.balls) if (b.id == c.target) { t = &b; break; }
            if (!t || t->num == 8) continue;
            if (t->num >= 1 && t->num <= 7) solids++;
            else if (t->num >= 9 && t->num <= 15) stripes++;
        }
        if (solids > 0 && stripes == 0) {
            g.players[0].group = 0;
            g.players[1].group = 1;
        } else if (stripes > 0 && solids == 0) {
            g.players[0].group = 1;
            g.players[1].group = 0;
        }
    }

    for (const auto& b : st.balls) {
        Ball ball;
        ball.id = b.id;
        ball.num = b.num;
        ball.type = typeOf(b.type);
        ball.x = b.x;
        ball.y = b.y;
        ball.active = true;
        if (ball.type == COLOR) ball.value = colorValue(b.num);
        if (ball.type == RED) ball.value = 1;
        g.balls.push_back(ball);
    }
    return g;
}

static int pocketIndex(const std::string& name) {
    if (name.find("左上") != std::string::npos) return 0;
    if (name.find("上中") != std::string::npos || name == "tm") return 1;
    if (name.find("右上") != std::string::npos) return 2;
    if (name.find("左下") != std::string::npos) return 3;
    if (name.find("下中") != std::string::npos || name == "bm") return 4;
    if (name.find("右下") != std::string::npos) return 5;
    return -1;
}

static const BallInfo* ballById(const State& st, int id) {
    for (const auto& b : st.balls) if (b.id == id) return &b;
    return nullptr;
}

// 从候选几何还原真正的击球角（弧度）。失败返回 false。
static bool aimOf(const State& st, const CandInfo& c, double ox, double oy,
                  double& angle, double& power, double& cutDeg, int& pocketIdx) {
    const BallInfo* t = ballById(st, c.target);
    pocketIdx = pocketIndex(c.pocket);
    cutDeg = std::abs(c.cutDeg);
    if (!t || pocketIdx < 0) {
        // 安全球 / 开球：直接朝目标
        if (!t) return false;
        angle = std::atan2(t->y - oy, t->x - ox);
        power = 0.42;
        return true;
    }
    const Pocket& p = POCKETS[pocketIdx];
    double R = st.R > 1 ? st.R : 11.2;
    Vec obj = normv(p.x - t->x, p.y - t->y);
    double gx = t->x - obj.x * 2 * R;
    double gy = t->y - obj.y * 2 * R;
    angle = std::atan2(gy - oy, gx - ox);
    double cueDist = hypot2(gx - ox, gy - oy);
    double objDist = hypot2(p.x - t->x, p.y - t->y);
    power = clampd(0.34 + cutDeg / 90.0 * 0.26 + (cueDist + objDist) / 1400.0, 0.28, 0.92);
    return true;
}

static bool blocked(const Game& g, double ax, double ay, double bx, double by,
                    int ignoreA, int ignoreB, double thr) {
    for (const auto& b : g.balls) {
        if (!b.active) continue;
        if (b.id == ignoreA || b.id == ignoreB) continue;
        if (segDist(ax, ay, bx, by, b.x, b.y) < thr) return true;
    }
    return false;
}

// 自由球：在台面上找一个能打进目标的白球位置。
static bool findInHand(Game& g, const BallInfo* target, int pocketIdx,
                        double& ox, double& oy, double& angle, double& power) {
    if (!target || pocketIdx < 0 || pocketIdx > 5) return false;
    const Pocket& p = POCKETS[pocketIdx];
    double R = g.R;
    Vec obj = normv(p.x - target->x, p.y - target->y);
    double gx = target->x - obj.x * 2 * R;
    double gy = target->y - obj.y * 2 * R;

    double margin = R + 2.0;
    auto inside = [&](double x, double y) {
        return x > TABLE_X + margin && x < TABLE_X + TABLE_W - margin &&
               y > TABLE_Y + margin && y < TABLE_Y + TABLE_H - margin;
    };
    auto clash = [&](double x, double y) {
        for (const auto& b : g.balls) {
            if (!b.active || b.id == 0) continue;
            if (hypot2(b.x - x, b.y - y) < 2 * R + 1.2) return true;
        }
        return false;
    };

    // 沿幽灵球反方向由近到远试几个点，近的更容易校准成功
    const double dists[] = {46, 70, 100, 140, 190, 250, 320};
    const double laterals[] = {0, 14, -14, 28, -28};
    for (double dist : dists) {
        for (double lat : laterals) {
            double x = gx - obj.x * dist - obj.y * lat;
            double y = gy - obj.y * dist + obj.x * lat;
            if (!inside(x, y) || clash(x, y)) continue;
            if (blocked(g, x, y, gx, gy, 0, target->id, 2 * R - 0.5)) continue;
            if (blocked(g, target->x, target->y, p.x, p.y, target->id, 0, 2 * R - 0.5)) continue;
            ox = x; oy = y;
            angle = std::atan2(gy - y, gx - x);
            double objDist = hypot2(p.x - target->x, p.y - target->y);
            power = clampd(0.36 + (dist + objDist) / 1600.0, 0.32, 0.85);
            return true;
        }
    }
    return false;
}

static double leaveScore(const State& st, const SimResult& r, int pottedId) {
    // 白球停在台心、离下一颗目标不太远、不贴库
    double cx = TABLE_X + TABLE_W * 0.5;
    double cy = TABLE_Y + TABLE_H * 0.5;
    double edge = std::min(std::min(r.cueEndX - TABLE_X, TABLE_X + TABLE_W - r.cueEndX),
                            std::min(r.cueEndY - TABLE_Y, TABLE_Y + TABLE_H - r.cueEndY));
    double s = 0;
    if (edge < 30) s -= (30 - edge) * 1.4;
    s -= std::hypot(r.cueEndX - cx, r.cueEndY - cy) * 0.03;

    double best = 1e18;
    for (const auto& b : st.balls) {
        if (b.id == 0 || b.id == pottedId) continue;
        double d = std::hypot(r.cueEndX - b.x, r.cueEndY - b.y);
        if (d < best) best = d;
    }
    if (best < 1e17) {
        if (best < 2 * st.R + 4) s -= 40;          // 贴球难打
        else s -= std::min(best, 420.0) * 0.04;
    }
    return s;
}

static ShotPlan decideShot(const State& st) {
    ShotPlan plan;
    if (st.cue.size() != 2 && !st.inHand) return plan;

    Game g = buildGame(st);
    double ox = st.cue.size() == 2 ? st.cue[0] : TABLE_X + TABLE_W * 0.22;
    double oy = st.cue.size() == 2 ? st.cue[1] : TABLE_Y + TABLE_H * 0.5;

    // 开球：大力朝三角顶点。自由球开球把白球放在开球线中点。
    if (st.breakShot) {
        const BallInfo* apex = nullptr;
        double bestX = -1e18;
        for (const auto& b : st.balls) {
            if (b.id == 0) continue;
            if (b.x > bestX) { bestX = b.x; apex = &b; }
        }
        if (apex) {
            if (st.inHand) {
                ox = TABLE_X + TABLE_W * 0.25;
                oy = TABLE_Y + TABLE_H * 0.5;
            }
            plan.ok = true;
            plan.angleDeg = std::atan2(apex->y - oy, apex->x - ox) * 180.0 / PI;
            plan.power = 0.96;
            plan.score = 1e6;
            if (st.inHand) {
                // 角度输出无法同时改白球位置，自由球开球仍走候选 id
                for (const auto& c : st.cands) {
                    plan.byId = true;
                    plan.id = c.id;
                    plan.power = 0.96;
                    return plan;
                }
            }
            return plan;
        }
    }

    struct Item {
        int idx;
        int target;
        int pocket;
        double angle;
        double power;
        double cut;
        double rank;
        bool safety;
        bool inhand;
        double hx, hy;
    };
    std::vector<Item> items;
    items.reserve(st.cands.size());

    int limit = st.inHand ? 8 : 6;
    int seen = 0;
    for (int i = 0; i < (int)st.cands.size() && seen < limit; i++) {
        const CandInfo& c = st.cands[i];
        bool safety = c.pocket.empty();
        double ang = 0, pow = 0.5, cut = std::abs(c.cutDeg);
        int pk = -1;
        double cx = c.cueX, cy = c.cueY;
        bool inhand = false;

        if (g.mode == M_8BALL && !st.openTable && !st.breakShot) {
            const BallInfo* tb0 = ballById(st, c.target);
            if (tb0 && tb0->num == 8 && g.players[0].group >= 0) {
                int own = 0;
                for (const auto& b : st.balls) {
                    if (b.id == 0 || b.num == 8) continue;
                    if (typeOfNum(b.num) == g.players[0].group) own++;
                }
                if (own > 0) continue;   // 自己的球没清完，打黑八直接判负
            }
        }

        if (st.inHand) {
            const BallInfo* t = ballById(st, c.target);
            pk = pocketIndex(c.pocket);
            if (t && pk >= 0 && findInHand(g, t, pk, cx, cy, ang, pow)) {
                inhand = true;
                cut = cut;
            } else if (!safety) {
                continue;
            } else {
                continue;
            }
        } else {
            if (!aimOf(st, c, ox, oy, ang, pow, cut, pk)) continue;
        }

        Item it;
        it.idx = i;
        it.target = c.target;
        it.pocket = pk;
        it.angle = ang;
        it.power = pow;
        it.cut = cut;
        it.safety = safety || pk < 0;
        it.inhand = inhand;
        it.hx = cx;
        it.hy = cy;
        // 候选已按评分排序，靠前的优先；薄切降权
        it.rank = 1000.0 - i * 40.0 - cut * 3.0 - (it.safety ? 500.0 : 0.0);
        items.push_back(it);
        seen++;
    }

    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        return a.rank > b.rank;
    });

    int calibrated = 0;
    const int calCap = st.inHand ? 4 : 3;
    for (auto& it : items) {
        if (it.safety) continue;
        if (calibrated >= calCap) break;
        calibrated++;

        Game trial = g;
        if (it.inhand) {
            Ball* cue = trial.cueBall();
            if (!cue) continue;
            cue->x = it.hx;
            cue->y = it.hy;
            cue->vx = cue->vy = 0;
            cue->active = true;
        }

        Cand cand;
        cand.id = st.cands[it.idx].id;
        cand.targetId = it.target;
        cand.pocketIdx = it.pocket;
        cand.angle = it.angle;
        cand.power = it.power;
        cand.cutDeg = it.cut;
        cand.hasCue = true;
        cand.cueX = it.inhand ? it.hx : ox;
        cand.cueY = it.inhand ? it.hy : oy;

        // 中心角必须先能碰到目标，否则这个几何角是错的，不要在它周围浪费搜索。
        bool ok = false;
        {
            SimResult center = simulateShot(trial, cand.angle, cand.power, cand.targetId);
            if (center.targetPotted && !center.cuePotted && !center.foul) ok = true;
            else if (center.firstLegal) {
                const double step = 0.3 * DEG;
                const double powers[] = {cand.power, 0.40, 0.55, 0.70, 0.85};
                for (int ring = 1; ring <= 8 && !ok; ring++) {
                    for (int sign = -1; sign <= 1 && !ok; sign += 2) {
                        double a = cand.angle + sign * ring * step;
                        for (double pw : powers) {
                            SimResult tr = simulateShot(trial, a, pw, it.target);
                            if (tr.targetPotted && !tr.cuePotted && !tr.foul) {
                                cand.angle = a;
                                cand.power = pw;
                                ok = true;
                                break;
                            }
                        }
                    }
                }
            }
        }
        if (!ok) continue;

        SimResult r = simulateShot(trial, cand.angle, cand.power, cand.targetId);
        if (!r.targetPotted || r.cuePotted || r.foul) continue;

        double score = 400.0 - it.cut * 1.2 - it.idx * 8.0;
        score += leaveScore(st, r, it.target);
        // 九球/十球：打进关键球直接赢
        const BallInfo* tb = ballById(st, it.target);
        if (tb) {
            if ((g.mode == M_9BALL && tb->num == 9) || (g.mode == M_10BALL && tb->num == 10))
                score += 800;
            if (g.mode == M_8BALL && tb->num == 8) score += 600;
            if (tb->type == 'C') score += tb->num * 4;
        }
        if (score > plan.score) {
            plan.score = score;
            plan.ok = true;
            plan.power = cand.power;
            if (it.inhand) {
                // 自由球必须用候选 id，引擎才会采用该候选的 cueX/cueY
                plan.byId = true;
                plan.id = st.cands[it.idx].id;
            } else {
                plan.byId = false;
                plan.angleDeg = cand.angle * 180.0 / PI;
            }
        }
    }

    if (plan.ok) return plan;

    // 没验证成功就原样交候选。不要改角度，也不要改力度：
    // 候选自带的角度/力度是引擎算的，覆盖后薄切会先碰到别的球。
    for (const auto& c : st.cands) {
        if (c.pocket.empty()) continue;
        if (g.mode == M_8BALL && !st.openTable && !st.breakShot && g.players[0].group >= 0) {
            const BallInfo* tb = ballById(st, c.target);
            if (tb && tb->num == 8) {
                int own = 0;
                for (const auto& b : st.balls)
                    if (b.id != 0 && b.num != 8 && typeOfNum(b.num) == g.players[0].group) own++;
                if (own > 0) continue;
            }
        }
        plan.ok = true;
        plan.byId = true;
        plan.id = c.id;
        plan.power = -1;   // 不覆盖力度
        return plan;
    }

    // 安全球：朝最近合法目标轻推，避免空杆
    if (st.cue.size() == 2) {
        const BallInfo* near = nullptr;
        double best = 1e18;
        for (const auto& c : st.cands) {
            const BallInfo* t = ballById(st, c.target);
            if (!t) continue;
            double d = std::hypot(t->x - ox, t->y - oy);
            if (d < best) { best = d; near = t; }
        }
        if (!near) {
            for (const auto& b : st.balls) {
                if (b.id == 0) continue;
                double d = std::hypot(b.x - ox, b.y - oy);
                if (d < best) { best = d; near = &b; }
            }
        }
        if (near) {
            plan.ok = true;
            plan.byId = false;
            plan.angleDeg = std::atan2(near->y - oy, near->x - ox) * 180.0 / PI;
            plan.power = 0.38;
            return plan;
        }
    }

    if (!st.cands.empty()) {
        plan.ok = true;
        plan.byId = true;
        plan.id = st.cands[0].id;
        plan.power = clampd(st.cands[0].powerPct > 1.5 ? st.cands[0].powerPct / 100.0
                                                        : st.cands[0].powerPct, 0.3, 0.9);
    }
    return plan;
}

static std::string emit(const ShotPlan& p) {
    char buf[192];
    if (!p.ok) {
        std::snprintf(buf, sizeof buf, "{\"angle\":0,\"power\":0.4}");
        return buf;
    }
    if (p.byId) {
        if (p.power < 0) {
            std::snprintf(buf, sizeof buf, "{\"id\":\"%s\"}", p.id.c_str());
        } else {
            std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.3f}",
                          p.id.c_str(), clampd(p.power, 0.22, 0.98));
        }
    } else {
        std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":%.3f}",
                      p.angleDeg, clampd(p.power, 0.22, 0.98));
    }
    return buf;
}

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    State st = parseState(stateJson);
    out = emit(decideShot(st));
    return out.c_str();
}
