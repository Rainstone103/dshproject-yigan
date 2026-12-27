// Fused offline C++17 player. Official headers are read-only.
// Retains the independent search core and selectively imports verified
// placement handling, opponent-reply evaluation and ten-ball probability rank.
#include "player_api.h"
#include <array>
#include <chrono>
#include <limits>
#include <utility>

namespace independent {
using namespace yigan;
using Clock = std::chrono::steady_clock;
constexpr double DEG = PI / 180.0;
constexpr bool USE_OPPONENT_REPLY = true;
constexpr bool USE_TENBALL_FUSION = true;

// The same integration, collision order and pocket rules as the supplied
// simulator, with stack pointer lists instead of repeated vector allocations.
inline void fastShoot(Game& g, double angle, double power) {
    Ball* cue = g.cueBall();
    g.firstContact = nullptr;
    g.pottedThisShot.clear();
    if (!cue) return;
    double speed = 230.0 + clampd(power, .1, 1.0) * 1270.0;
    cue->vx = std::cos(angle) * speed;
    cue->vy = std::sin(angle) * speed;
    Ball* list[64];
    const double diameter = 2.0 * g.R;
    const double diameter2 = diameter * diameter;
    for (int step = 0; step < STEP_CAP; ++step) {
        int n = 0;
        bool moving = false;
        for (auto& b : g.balls) if (b.active) {
            list[n++] = &b;
            if (b.vx * b.vx + b.vy * b.vy > REST_SPEED * REST_SPEED) moving = true;
        }
        if (!moving) return;
        for (int i = 0; i < n; ++i) {
            Ball& b = *list[i];
            b.x += b.vx * DT;
            b.y += b.vy * DT;
            double sp = hypot2(b.vx, b.vy);
            if (sp > 0) {
                constexpr double dec = FRICTION * DT;
                if (sp <= dec) b.vx = b.vy = 0;
                else { double factor = (sp - dec) / sp; b.vx *= factor; b.vy *= factor; }
            }
        }
        for (int i = 0; i < n; ++i) {
            Ball& b = *list[i];
            // Cartesian pocket grid: exact nearest pocket, ties prefer the
            // earlier index just as the official six-pocket scan does.
            int pk = (b.y > 275.0 ? 3 : 0) + (b.x > 725.0 ? 2 : b.x > 275.0 ? 1 : 0);
            double dx = b.x - POCKETS[pk].x, dy = b.y - POCKETS[pk].y;
            double bd = dx * dx + dy * dy;
            double radius = pocketCapture(POCKETS[pk]);
            if (bd < radius * radius && !pocketPassesThrough(b, POCKETS[pk])) pocketBall(g, &b, POCKETS[pk]);
        }
        n = 0;
        for (auto& b : g.balls) if (b.active) list[n++] = &b;
        for (int i = 0; i < n; ++i) {
            Ball& a = *list[i];
            for (int j = i + 1; j < n; ++j) {
                Ball& b = *list[j];
                double dx = b.x - a.x, dy = b.y - a.y;
                double d2 = dx * dx + dy * dy;
                if (d2 >= diameter2) continue;
                double d = std::sqrt(d2);
                if (d < .0001) { dx = .01; dy = 0; d = .01; }
                double nx = dx / d, ny = dy / d;
                double overlap = diameter - d;
                a.x -= nx * overlap * .5; a.y -= ny * overlap * .5;
                b.x += nx * overlap * .5; b.y += ny * overlap * .5;
                double rel = (b.vx - a.vx) * nx + (b.vy - a.vy) * ny;
                if (rel < 0) {
                    double imp = -(1 + BALL_E) * rel * .5;
                    a.vx -= imp * nx; a.vy -= imp * ny;
                    b.vx += imp * nx; b.vy += imp * ny;
                    if (!g.firstContact && (a.id == 0 || b.id == 0)) g.firstContact = (a.id == 0 ? &b : &a);
                }
            }
        }
        for (int i = 0; i < n; ++i) {
            Ball& b = *list[i];
            if (b.x < TABLE_X - diameter || b.x > TABLE_X + TABLE_W + diameter ||
                b.y < TABLE_Y - diameter || b.y > TABLE_Y + TABLE_H + diameter) {
                Pocket p = nearestPocket(b.x, b.y);
                if (hypot2(b.x - p.x, b.y - p.y) < pocketMouth(p) * 3.2) { pocketBall(g, &b, p); continue; }
                b.x = clampd(b.x, TABLE_X + g.R, TABLE_X + TABLE_W - g.R);
                b.y = clampd(b.y, TABLE_Y + g.R, TABLE_Y + TABLE_H - g.R);
                b.vx = b.vy = 0;
                continue;
            }
            if (b.x < TABLE_X + g.R) { b.x = TABLE_X + g.R; b.vx = std::fabs(b.vx) * CUSHION; }
            if (b.x > TABLE_X + TABLE_W - g.R) { b.x = TABLE_X + TABLE_W - g.R; b.vx = -std::fabs(b.vx) * CUSHION; }
            if (b.y < TABLE_Y + g.R) { b.y = TABLE_Y + g.R; b.vy = std::fabs(b.vy) * CUSHION; }
            if (b.y > TABLE_Y + TABLE_H - g.R) { b.y = TABLE_Y + TABLE_H - g.R; b.vy = -std::fabs(b.vy) * CUSHION; }
        }
    }
    for (auto& b : g.balls) if (b.active) b.vx = b.vy = 0;
}

inline BallType ballType(char c) {
    switch (c) { case 'S': return SOLID; case 'T': return STRIPE; case 'E': return EIGHT;
        case 'R': return RED; case 'C': return COLOR; default: return CUE; }
}
inline int groupFrom(const JVal& v) {
    if (v.isNum()) { int n = (int)v.n(-1); return n == 0 || n == 1 ? n : -1; }
    std::string s = v.s();
    if (s == "0" || s == "S" || s == "solid" || s == "solids" || s == "全色" || s == "全色球") return 0;
    if (s == "1" || s == "T" || s == "stripe" || s == "stripes" || s == "花色" || s == "花色球") return 1;
    return -1;
}
inline Game reconstruct(const State& st) {
    Game g;
    g.mode = M_8BALL;
    for (int i = 0; i < 6; ++i) if (st.game == modeName((Mode)i)) g.mode = (Mode)i;
    if (st.game == "9ball") g.mode = M_9BALL;
    else if (st.game == "10ball") g.mode = M_10BALL;
    else if (st.game == "rotation") g.mode = M_ROTATION;
    else if (st.game == "snooker") g.mode = M_SNOOKER;
    else if (st.game == "snooker6") g.mode = M_SNOOKER6;
    if (st.R < 10 && g.mode == M_8BALL) g.mode = M_SNOOKER;
    g.R = st.R;
    g.current = st.current == 1 ? 1 : 0;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.ballOn = st.target.empty() ? "red" : st.target;
    for (auto& bi : st.balls) {
        Ball b = makeBall(bi.id, bi.num, ballType(bi.type), bi.x, bi.y, bi.type == 'C' ? bi.num : 0);
        g.balls.push_back(b);
        if (b.type == RED) ++g.redsLeft;
    }
    if (!g.findById(0)) {
        double x = TABLE_X + TABLE_W * .22, y = TABLE_Y + TABLE_H * .5;
        if (st.cue.size() == 2) { x = st.cue[0]; y = st.cue[1]; }
        else if (!st.cands.empty()) { x = st.cands[0].cueX; y = st.cands[0].cueY; }
        g.balls.insert(g.balls.begin(), makeBall(0, 0, CUE, x, y));
    }
    if (st.cue.size() == 2) { g.findById(0)->x = st.cue[0]; g.findById(0)->y = st.cue[1]; }
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        if (g.ballOn != "red" && g.ballOn != "color" && g.ballOn != "last-color" && std::atoi(g.ballOn.c_str()) == 0) {
            g.ballOn = "red";
            if (!st.cands.empty()) for (auto& b : g.balls)
                if (b.id == st.cands[0].target && b.type == COLOR) g.ballOn = "color";
        }
    }
    JVal root = JParser(st.raw.c_str()).parse();
    for (int i = 0; i < 2; ++i) {
        g.players[i].score = (int)root["players"][(size_t)i][1].n();
        g.players[i].group = groupFrom(root["players"][(size_t)i][2]);
    }
    // Pool candidate targets carry numbers, not necessarily engine Ball.id.
    if (g.mode == M_8BALL && !g.openTable && g.players[g.current].group < 0) {
        int votes[2] = {0, 0};
        for (auto& c : st.cands) for (auto& b : g.balls)
            if (b.num == c.target && b.id != 0 && b.num != 8) ++votes[b.num < 8 ? 0 : 1];
        int group = -1;
        if (votes[0] || votes[1]) group = votes[1] > votes[0] ? 1 : 0;
        else if (st.target == "S" || st.target.find("全") != std::string::npos) group = 0;
        else if (st.target == "T" || st.target.find("花") != std::string::npos) group = 1;
        else {
            int left[2] = {0, 0};
            for (auto& b : g.balls) if (b.id && b.num != 8) ++left[b.num < 8 ? 0 : 1];
            if (!left[0]) group = 0;
            else if (!left[1]) group = 1;
        }
        if (group >= 0) { g.players[g.current].group = group; g.players[1 - g.current].group = 1 - group; }
    }
    return g;
}

inline std::vector<Ball*> targets(Game& g) {
    auto t = legalTargets(g);
    if (g.mode == M_8BALL) {
        int group = g.players[g.current].group;
        bool own = false;
        for (auto* b : t) if (b->num != 8) own = true;
        if (group >= 0 && !g.openTable) {
            own = false;
            for (auto& b : g.balls) if (b.active && b.id && b.num != 8 && (b.num < 8 ? 0 : 1) == group) own = true;
            t.clear();
            for (auto& b : g.balls) if (b.active && b.id && (own ? b.num != 8 && (b.num < 8 ? 0 : 1) == group : b.num == 8)) t.push_back(&b);
        } else if (own) {
            t.erase(std::remove_if(t.begin(), t.end(), [](Ball* b) { return b->num == 8; }), t.end());
        }
    }
    return t;
}

// Permit ghost-ball centers up to the actual cushion bound. The stock
// geometric generator adds 1.5 pixels of padding, excluding some rail pots.
inline bool geometricPot(Game& g, Ball* cue, Ball* target, const Pocket& pk, Cand& c) {
    if (potCandidate(g, cue, target, pk, cue->x, cue->y, c)) return true;
    Vec u = normv(pk.x - target->x, pk.y - target->y);
    double gx = target->x - 2 * g.R * u.x, gy = target->y - 2 * g.R * u.y;
    if (gx < TABLE_X + g.R - .05 || gx > TABLE_X + TABLE_W - g.R + .05 ||
        gy < TABLE_Y + g.R - .05 || gy > TABLE_Y + TABLE_H - g.R + .05) return false;
    double dc = hypot2(gx - cue->x, gy - cue->y);
    if (dc < 2 * g.R) return false;
    Vec v = normv(gx - cue->x, gy - cue->y);
    double cut = std::acos(clampd(v.x * u.x + v.y * u.y, -1, 1)) / DEG;
    if (cut > 80) return false;
    if (!pathClear(g, cue->x, cue->y, gx, gy, cue, target, 2 * g.R - .5) ||
        !pathClear(g, target->x, target->y, pk.x, pk.y, target, cue, 2 * g.R - .5)) return false;
    double od = hypot2(pk.x - target->x, pk.y - target->y);
    c.targetId = target->id; c.targetNum = target->num; c.pocketIdx = (int)(&pk - POCKETS);
    c.angle = std::atan2(gy - cue->y, gx - cue->x); c.cutDeg = cut;
    c.power = clampd(.34 + cut / 90 * .26 + (dc + od) / 1400, .28, .92);
    c.score = 1100 - cut * 8.5 - dc * .18 - od * .3 - (pk.corner ? 0 : 14);
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) c.score += std::max(1, target->value) * 11;
    if (g.mode == M_8BALL && target->num == 8) c.score += 220;
    c.hasCue = true; c.cueX = cue->x; c.cueY = cue->y;
    return true;
}
// Geometry is used for ordering and leave evaluation; all final shots are
// physically simulated and resolved through the supplied rules engine.
inline double opportunities(Game& g, bool offense) {
    Ball* cue = g.cueBall();
    if (!cue) return 0;
    auto legal = targets(g);
    double best = 0, second = 0;
    for (auto* b : legal) for (auto& pk : POCKETS) {
        Cand c;
        if (!geometricPot(g, cue, b, pk, c)) continue;
        double d = hypot2(b->x - cue->x, b->y - cue->y);
        double od = hypot2(b->x - pk.x, b->y - pk.y);
        double co = std::max(.08, std::cos(c.cutDeg * DEG));
        double v = co * co * std::exp(-d / 1300.0 - od / 1600.0);
        if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) v *= .55 + .075 * std::max(1, b->value);
        if (v > best) { second = best; best = v; }
        else second = std::max(second, v);
    }
    if (offense) return std::min(1.0, best + .12 * second);
    return best;
}

struct Choice {
    double angle = 0, power = .5, score = -1e100;
    int target = -1;
    bool pot = false;
    int placement = -1;
    double cueX = 0, cueY = 0;
};
struct Search {
    Game base;
    Clock::time_point start;
    int calls = 0;
    int shooter;
    int placement = -1;
    Choice best;
    std::vector<Choice> finalists;
    explicit Search(Game g, Clock::time_point began) : base(std::move(g)), start(began), shooter(base.current) {}
    double elapsed() const { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }
    bool time(double maxms = 29.0) const { return elapsed() >= maxms || calls >= 1400; }
    double evaluate(double angle, double power, bool& pot, const Game* noisy = nullptr, bool geometry = true) {
        ++calls;
        Game q = noisy ? *noisy : base;
        fastShoot(q, angle, power);
        int firstId = q.firstContact ? q.firstContact->id : -1;
        bool firstOK = false;
        Game& original = noisy ? const_cast<Game&>(*noisy) : base;
        for (auto* b : targets(original)) if (b->id == firstId) firstOK = true;
        bool scratch = !q.cueBall();
        int points = 0, ownPots = 0, otherPots = 0;
        int group = base.players[shooter].group;
        for (int id : q.pottedThisShot) if (id) {
            Ball* b = q.findById(id);
            if (!b) continue;
            if (base.mode == M_SNOOKER || base.mode == M_SNOOKER6) points += b->type == RED ? 1 : b->value;
            else if (base.mode == M_ROTATION) points += b->num;
            else points += 1;
            if (base.mode != M_8BALL || group < 0 || b->num == 8 || (b->num < 8 ? 0 : 1) == group) ++ownPots;
            else ++otherPots;
        }
        ShotResult r = resolveShot(q);
        pot = !r.foul && !scratch && (r.continueTurn || (r.win && r.winner == shooter));
        if (r.win) {
            if (base.mode == M_9BALL) return r.winner == shooter ? 10000.0 : -12000.0;
            return r.winner == shooter ? 1200.0 : -1600.0;
        }
        if (r.foul || scratch || !firstOK) return -600.0 - (scratch ? 80.0 : 0.0) + points;
        double score = 0;
        if (pot) {
            score = 160 + 38 * ownPots - 18 * otherPots;
            if (USE_TENBALL_FUSION && base.mode == M_10BALL) score = 180 + 95 * points;
            if (base.mode == M_SNOOKER || base.mode == M_SNOOKER6) score += 22 * points;
            if (base.mode == M_ROTATION) score += 10 * points;
            if (geometry) { q.current = shooter; score += 120 * opportunities(q, true); }
        } else {
            score = -15;
            if (geometry) {
                q.current = 1 - shooter;
                score -= 160 * opportunities(q, false);
                Ball* c = q.cueBall();
                if (c) {
                    auto lt = targets(q);
                    double dist = 1e9;
                    bool visible = false;
                    for (auto* b : lt) {
                        double d = hypot2(b->x - c->x, b->y - c->y);
                        dist = std::min(dist, d);
                        if (pathClear(q, c->x, c->y, b->x, b->y, c, b, 2 * q.R - .8)) visible = true;
                    }
                    if (!visible) score += 75;
                    score += std::min(35.0, dist * .055);
                }
            }
        }
        return score;
    }
    Choice test(double angle, double power, int target = -1, bool retain = true) {
        Choice c;
        c.angle = angle; c.power = clampd(power, .1, 1.0); c.target = target;
        c.placement = placement;
        if (Ball* q = base.cueBall()) { c.cueX = q->x; c.cueY = q->y; }
        c.score = evaluate(c.angle, c.power, c.pot);
        if (c.score > best.score) best = c;
        if (retain && c.score > -250) {
            bool duplicate = false;
            for (auto& x : finalists) if (x.placement == c.placement && std::fabs(x.angle - c.angle) < .04 * DEG && std::fabs(x.power - c.power) < .012) {
                if (c.score > x.score) x = c;
                duplicate = true; break;
            }
            if (!duplicate) finalists.push_back(c);
            if (finalists.size() > 28) {
                std::sort(finalists.begin(), finalists.end(), [](const Choice& a, const Choice& b) { return a.score > b.score; });
                if (base.mode == M_9BALL) { finalists.resize(20); return c; }
                std::vector<Choice> diverse;
                int wins = 0, pots = 0, safes = 0;
                for (auto& x : finalists) {
                    if (x.score > 1000) { if (wins++ >= 6) continue; }
                    else if (x.pot) { if (pots++ >= 14) continue; }
                    else { if (safes++ >= 6) continue; }
                    diverse.push_back(x);
                }
                finalists.swap(diverse);
            }
        }
        return c;
    }
};

inline double neededPower(Game& g, const Cand& c, double terminal = 100) {
    Ball* cue = g.cueBall(); Ball* obj = g.findById(c.targetId);
    if (!cue || !obj || c.pocketIdx < 0) return c.power;
    const Pocket& pk = POCKETS[c.pocketIdx];
    Vec u = normv(pk.x - obj->x, pk.y - obj->y);
    double d = hypot2(obj->x - u.x * 2 * g.R - cue->x, obj->y - u.y * 2 * g.R - cue->y);
    double od = hypot2(pk.x - obj->x, pk.y - obj->y);
    double co = std::max(.13, std::cos(c.cutDeg * DEG)) * (1 + BALL_E) * .5;
    if (USE_TENBALL_FUSION && g.mode == M_10BALL) {
        double dc = std::max(0.0, hypot2(obj->x - cue->x, obj->y - cue->y) - 2 * g.R);
        double cs = std::max(.22, std::cos(c.cutDeg * DEG) * .9725);
        return clampd((std::sqrt(2 * FRICTION * (dc + std::max(0.0, od - 15) / (cs * cs))) - 230) / 1270 + .025, .1, 1);
    }
    double speed = std::sqrt(2 * FRICTION * d + (2 * FRICTION * od + terminal * terminal) / (co * co));
    return clampd((speed - 230) / 1270, .1, .98);
}

// Compensate for the finite time step at the first ball-ball contact.
inline double discreteAim(Game& g, const Cand& c, double power) {
    Ball* cue = g.cueBall(); Ball* obj = g.findById(c.targetId);
    if (!cue || !obj || c.pocketIdx < 0) return c.angle;
    Vec u = normv(POCKETS[c.pocketIdx].x - obj->x, POCKETS[c.pocketIdx].y - obj->y);
    double dx = obj->x - cue->x, dy = obj->y - cue->y;
    double ghostD = hypot2(dx - 2 * g.R * u.x, dy - 2 * g.R * u.y);
    double v = 230 + clampd(power, .1, 1.0) * 1270;
    double d = 0, previous = 0;
    for (int k = 0; k < 1000 && d < ghostD && v > 0; ++k) { previous = d; d += v * DT; v = std::max(0.0, v - FRICTION * DT); }
    double proj = dx * u.x + dy * u.y;
    double perp2 = dx * dx + dy * dy - proj * proj;
    double root = d * d - perp2;
    if (root <= 0 || d < ghostD) return c.angle;
    double r = proj - std::sqrt(root);
    if (r < g.R * .5 || r > 2 * g.R) return c.angle;
    if (USE_TENBALL_FUSION && g.mode == M_10BALL) {
        double ax = dx - r * u.x, ay = dy - r * u.y;
        double ratio = previous / d;
        double rx = dx - ax * ratio, ry = dy - ay * ratio;
        if (rx * rx + ry * ry < 4 * g.R * g.R - 1e-7) return c.angle;
    }
    return std::atan2(dy - r * u.y, dx - r * u.x);
}

inline std::vector<Cand> attackSeeds(Game& g) {
    std::vector<Cand> result;
    Ball* cue = g.cueBall();
    if (!cue) return result;
    for (auto* b : targets(g)) for (auto& pk : POCKETS) {
        Cand c;
        if (geometricPot(g, cue, b, pk, c)) result.push_back(c);
    }
    std::sort(result.begin(), result.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
    return result;
}

inline void attacks(Search& s) {
    auto seeds = attackSeeds(s.base);
    if (seeds.size() > 32) seeds.resize(32);
    std::vector<bool> succeeded(seeds.size(), false);
    // First spread the budget across all targets instead of exhausting it on
    // one geometrically attractive but physically impossible candidate.
    for (size_t i = 0; i < seeds.size(); ++i) {
        if (s.time(17)) break;
        auto& c = seeds[i];
        double p0 = neededPower(s.base, c);
        for (double p : {p0, p0 + .045}) {
            if (s.time(17)) break;
            p = clampd(p, .1, 1);
            double a = discreteAim(s.base, c, p);
            Choice trial = s.test(a, p, c.targetId);
            if (trial.pot) succeeded[i] = true;
            if (!trial.pot && std::fabs(a - c.angle) > .03 * DEG && !s.time(17)) {
                trial = s.test(c.angle, p, c.targetId);
                if (trial.pot) succeeded[i] = true;
            }
        }
    }
    for (size_t i = 0; i < seeds.size(); ++i) {
        if (s.time(23)) break;
        auto& c = seeds[i];
        double p0 = neededPower(s.base, c);
        double ps[] = {p0 + .11, c.power, p0 - .025, p0};
        for (double p : ps) {
            if (s.time(23)) break;
            p = clampd(p, .1, 1);
            double a = discreteAim(s.base, c, p);
            Choice trial = s.test(a, p, c.targetId);
            if (trial.pot) { succeeded[i] = true; break; }
            if (!succeeded[i]) for (double off : {-.12, .12, -.3, .3, -.6, .6, -.9, .9}) {
                if (s.time(23)) break;
                Choice adjusted = s.test(a + off * DEG, p, c.targetId);
                if (adjusted.pot) { succeeded[i] = true; break; }
            }
            if (succeeded[i]) break;
        }
    }
    auto good = s.finalists;
    std::sort(good.begin(), good.end(), [](const Choice& a, const Choice& b) { return a.score > b.score; });
    int count = 0;
    for (auto& c : good) {
        if (!c.pot || s.time(27) || count++ >= 6) break;
        for (double dp : {-.03, .03, .08}) {
            if (s.time(27)) break;
            s.test(c.angle, c.power + dp, c.target);
        }
        for (double da : {-.08, .08}) {
            if (s.time(27)) break;
            s.test(c.angle + da * DEG, c.power, c.target);
        }
    }
}

inline bool clearThree(Game& g, double ax, double ay, double bx, double by, int i, int j, int k) {
    for (auto& b : g.balls) if (b.active && b.id != i && b.id != j && b.id != k)
        if (segDist(ax, ay, bx, by, b.x, b.y) < 2 * g.R - .45) return false;
    return true;
}
inline double vectorAim(Game& g, Ball* obj, Vec u, double power) {
    Ball* cue = g.cueBall();
    double dx = obj->x - cue->x, dy = obj->y - cue->y;
    double ghostD = hypot2(dx - 2 * g.R * u.x, dy - 2 * g.R * u.y);
    double v = 230 + clampd(power, .1, 1.0) * 1270, d = 0;
    for (int n = 0; n < 1000 && d < ghostD && v > 0; ++n) { d += v * DT; v = std::max(0.0, v - FRICTION * DT); }
    double proj = dx * u.x + dy * u.y, perp2 = dx * dx + dy * dy - proj * proj;
    if (d * d > perp2 && d >= ghostD) {
        double r = proj - std::sqrt(d * d - perp2);
        if (r > .5 * g.R && r <= 2 * g.R) return std::atan2(dy - r * u.y, dx - r * u.x);
    }
    return std::atan2(dy - 2 * g.R * u.y, dx - 2 * g.R * u.x);
}
inline void combinations(Search& s) {
    if (s.base.mode != M_9BALL && s.base.mode != M_10BALL && s.base.mode != M_ROTATION) return;
    Ball* cue = s.base.cueBall();
    if (!cue) return;
    auto legal = targets(s.base);
    struct Seed { Ball* obj; Vec dir; double power; double score; };
    std::vector<Seed> seeds;
    int key = s.base.mode == M_9BALL ? 9 : 10;
    for (auto* first : legal) for (auto& second : s.base.balls) {
        if (!second.active || !second.id || second.id == first->id) continue;
        if (s.base.mode != M_ROTATION && second.num != key) continue;
        for (auto& pk : POCKETS) {
            Vec u2 = normv(pk.x - second.x, pk.y - second.y);
            double gx2 = second.x - 2 * s.base.R * u2.x, gy2 = second.y - 2 * s.base.R * u2.y;
            Vec u1 = normv(gx2 - first->x, gy2 - first->y);
            double gx1 = first->x - 2 * s.base.R * u1.x, gy1 = first->y - 2 * s.base.R * u1.y;
            if (gx1 < TABLE_X + s.base.R || gx1 > TABLE_X + TABLE_W - s.base.R ||
                gy1 < TABLE_Y + s.base.R || gy1 > TABLE_Y + TABLE_H - s.base.R) continue;
            Vec uc = normv(gx1 - cue->x, gy1 - cue->y);
            double co1 = (uc.x * u1.x + uc.y * u1.y) * (1 + BALL_E) * .5;
            double co2 = (u1.x * u2.x + u1.y * u2.y) * (1 + BALL_E) * .5;
            if (co1 < .23 || co2 < .4) continue;
            if (!clearThree(s.base, cue->x, cue->y, gx1, gy1, 0, first->id, -1) ||
                !clearThree(s.base, first->x, first->y, gx2, gy2, 0, first->id, second.id) ||
                !clearThree(s.base, second.x, second.y, pk.x, pk.y, 0, first->id, second.id)) continue;
            double dc = hypot2(gx1 - cue->x, gy1 - cue->y);
            double d1 = hypot2(gx2 - first->x, gy2 - first->y), d2 = hypot2(pk.x - second.x, pk.y - second.y);
            double speed2 = 2 * FRICTION * dc + (2 * FRICTION * d1 + (2 * FRICTION * d2 + 9000) / (co2 * co2)) / (co1 * co1);
            double p = (std::sqrt(speed2) - 230) / 1270;
            if (p > 1.05) continue;
            seeds.push_back({first, u1, clampd(p, .1, 1), co1 * co2 * 1000 - .15 * (dc + d1 + d2) + second.num * 2});
        }
    }
    std::sort(seeds.begin(), seeds.end(), [](const Seed& a, const Seed& b) { return a.score > b.score; });
    if (seeds.size() > 12) seeds.resize(12);
    for (auto& c : seeds) {
        if (s.time(7)) break;
        for (double dp : {0.0, .04, .1}) {
            if (s.time(7)) break;
            double p = clampd(c.power + dp, .1, 1), a = vectorAim(s.base, c.obj, c.dir, p);
            for (double da : {0.0, -.1, .1, -.25, .25}) {
                if (s.time(7)) break;
                Choice trial = s.test(a + da * DEG, p, c.obj->id);
                if (trial.score > 1000) break;
            }
        }
    }
}
inline void bankPots(Search& s) {
    Ball* cue = s.base.cueBall();
    if (!cue) return;
    struct Seed { Ball* obj; Vec dir; double power; double score; };
    std::vector<Seed> seeds;
    for (auto* b : targets(s.base)) for (auto& pk : POCKETS) for (int rail = 0; rail < 4; ++rail) {
        double bound = rail == 0 ? TABLE_X + s.base.R : rail == 1 ? TABLE_X + TABLE_W - s.base.R :
            rail == 2 ? TABLE_Y + s.base.R : TABLE_Y + TABLE_H - s.base.R;
        double x = pk.x, y = pk.y;
        if (rail < 2) x = bound + (bound - pk.x) / CUSHION;
        else y = bound + (bound - pk.y) / CUSHION;
        double den = rail < 2 ? x - b->x : y - b->y;
        if (std::fabs(den) < 1e-6) continue;
        double t = (bound - (rail < 2 ? b->x : b->y)) / den;
        if (t <= .01 || t >= .99) continue;
        double rx = b->x + (x - b->x) * t, ry = b->y + (y - b->y) * t;
        if (rail < 2 && (ry < TABLE_Y + 42 || ry > TABLE_Y + TABLE_H - 42)) continue;
        if (rail >= 2 && (rx < TABLE_X + 42 || rx > TABLE_X + TABLE_W - 42 || std::fabs(rx - 500) < 36)) continue;
        Vec u = normv(x - b->x, y - b->y);
        double gx = b->x - 2 * s.base.R * u.x, gy = b->y - 2 * s.base.R * u.y;
        if (gx < TABLE_X + s.base.R || gx > TABLE_X + TABLE_W - s.base.R || gy < TABLE_Y + s.base.R || gy > TABLE_Y + TABLE_H - s.base.R) continue;
        Vec uc = normv(gx - cue->x, gy - cue->y);
        double co = (u.x * uc.x + u.y * uc.y) * (1 + BALL_E) * .5;
        if (co < .27) continue;
        if (!clearThree(s.base, cue->x, cue->y, gx, gy, 0, b->id, -1) ||
            !clearThree(s.base, b->x, b->y, rx, ry, 0, b->id, -1) ||
            !clearThree(s.base, rx, ry, pk.x, pk.y, 0, b->id, -1)) continue;
        double retained = rail < 2 ? CUSHION * CUSHION * u.x * u.x + u.y * u.y : u.x * u.x + CUSHION * CUSHION * u.y * u.y;
        double dc = hypot2(gx - cue->x, gy - cue->y), d1 = hypot2(rx - b->x, ry - b->y), d2 = hypot2(pk.x - rx, pk.y - ry);
        double v2 = 2 * FRICTION * dc + (2 * FRICTION * d1 + (2 * FRICTION * d2 + 9000) / retained) / (co * co);
        double p = (std::sqrt(v2) - 230) / 1270;
        if (p > 1.03) continue;
        seeds.push_back({b, u, clampd(p, .1, 1), co * 900 - (dc + d1 + d2) * .2});
    }
    std::sort(seeds.begin(), seeds.end(), [](const Seed& a, const Seed& b) { return a.score > b.score; });
    if (seeds.size() > 12) seeds.resize(12);
    for (auto& c : seeds) {
        if (s.time(25)) break;
        for (double dp : {0.0, .055, .12}) {
            double p = clampd(c.power + dp, .1, 1), a = vectorAim(s.base, c.obj, c.dir, p);
            for (double da : {0.0, -.15, .15, -.4, .4, -.8, .8}) {
                if (s.time(25)) return;
                Choice trial = s.test(a + da * DEG, p, c.obj->id);
                if (trial.pot) break;
            }
        }
    }
}

inline void safeties(Search& s) {
    Ball* cue = s.base.cueBall();
    if (!cue) return;
    auto legal = targets(s.base);
    std::sort(legal.begin(), legal.end(), [cue](Ball* a, Ball* b) {
        return hypot2(a->x - cue->x, a->y - cue->y) < hypot2(b->x - cue->x, b->y - cue->y);
    });
    for (auto* b : legal) {
        if (s.time(29)) break;
        double d = hypot2(b->x - cue->x, b->y - cue->y);
        double a = std::atan2(b->y - cue->y, b->x - cue->x);
        double half = std::asin(std::min(.98, 2 * s.base.R / std::max(d, 2 * s.base.R)));
        double slow = (std::sqrt(2 * FRICTION * std::max(1.0, d - 2 * s.base.R + 35)) - 230) / 1270;
        for (double fraction : {0.0, -.5, .5, -.82, .82, -.25, .25}) {
            for (double p : {slow, slow + .09, slow + .22, .6}) {
                if (s.time(29)) break;
                s.test(a + fraction * half, p, b->id);
            }
            if (s.time(29)) break;
        }
    }
    // One-cushion escapes when the direct legal targets are hidden.
    for (auto* b : legal) for (int rail = 0; rail < 4; ++rail) {
        if (s.time(30)) return;
        double x = b->x, y = b->y;
        if (rail == 0) x = TABLE_X + s.base.R + (TABLE_X + s.base.R - x) / CUSHION;
        if (rail == 1) x = TABLE_X + TABLE_W - s.base.R + (TABLE_X + TABLE_W - s.base.R - x) / CUSHION;
        if (rail == 2) y = TABLE_Y + s.base.R + (TABLE_Y + s.base.R - y) / CUSHION;
        if (rail == 3) y = TABLE_Y + TABLE_H - s.base.R + (TABLE_Y + TABLE_H - s.base.R - y) / CUSHION;
        double a = std::atan2(y - cue->y, x - cue->x);
        double d = hypot2(x - cue->x, y - cue->y);
        double p = (std::sqrt(2 * FRICTION * d / (CUSHION * CUSHION) + 180 * 180) - 230) / 1270;
        for (double off : {0.0, -.35, .35, -.8, .8}) {
            if (s.time(30)) return;
            s.test(a + off * DEG, p, b->id);
        }
    }
}

inline void quickSafeties(Search& s) {
    Ball* cue = s.base.cueBall();
    if (!cue) return;
    auto legal = targets(s.base);
    if (legal.size() > 3) legal.resize(3);
    for (auto* b : legal) {
        double d = hypot2(b->x - cue->x, b->y - cue->y);
        double a = std::atan2(b->y - cue->y, b->x - cue->x);
        double half = std::asin(std::min(.98, 2 * s.base.R / std::max(d, 2 * s.base.R)));
        double slow = (std::sqrt(2 * FRICTION * std::max(1.0, d - 2 * s.base.R + 35)) - 230) / 1270;
        for (double f : {0.0, -.55, .55, -.82, .82}) for (double dp : {0.0, .08}) {
            if (s.time(29)) return;
            s.test(a + f * half, slow + dp, b->id);
        }
    }
}
inline Game perturbed(const Game& g, int sample) {
    Game q = g;
    unsigned x = 0x9e3779b9u ^ (unsigned)(sample * 27183 + 73);
    for (auto& b : q.balls) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        b.x += ((x & 65535) / 65535.0 - .5) * .96;
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        b.y += ((x & 65535) / 65535.0 - .5) * .96;
    }
    return q;
}
inline double nextPot(Search& s, const Choice& c) {
    if (!c.pot || c.score > 1000 || s.time(37)) return 0;
    Game q = s.base;
    fastShoot(q, c.angle, c.power);
    ShotResult r = resolveShot(q);
    if (r.foul || !r.continueTurn) return 0;
    q.current = s.shooter;
    auto seeds = attackSeeds(q);
    if (seeds.size() > 5) seeds.resize(5);
    double value = 0;
    for (auto& seed : seeds) {
        if (s.time(38)) break;
        double p0 = neededPower(q, seed);
        for (double dp : {0.0, .05}) {
            if (s.time(38)) break;
            double p = clampd(p0 + dp, .1, 1), a = discreteAim(q, seed, p);
            Game t = q;
            ++s.calls;
            fastShoot(t, a, p);
            ShotResult nr = resolveShot(t);
            if (nr.win && nr.winner == s.shooter) return 1.5;
            if (!nr.foul && nr.continueTurn) {
                t.current = s.shooter;
                double v = .75 + .35 * opportunities(t, true);
                if (q.mode == M_SNOOKER || q.mode == M_SNOOKER6) {
                    Ball* obj = q.findById(seed.targetId);
                    if (obj && obj->type == COLOR) v += .025 * obj->value;
                }
                value = std::max(value, v);
            }
        }
        if (value > .8) break;
    }
    return value;
}
// Imported idea: compare actual opponent replies, rather than relying only
// on geometric visibility. A no-pot shot that permits an easy run-out is bad.
inline double replyPenalty(Search& s, const Choice& c) {
    // Point modes already win reliably; keep their original search unchanged.
    if (!USE_OPPONENT_REPLY || s.base.mode > M_10BALL) return 0;
    if (c.pot || c.score < -250 || s.time(38)) return 0;
    Game q = s.base;
    ++s.calls;
    fastShoot(q, c.angle, c.power);
    ShotResult r = resolveShot(q);
    if (r.foul || r.win) return 0;
    q.current = 1 - s.shooter;
    auto seeds = attackSeeds(q);
    if (seeds.empty()) return -25;
    if (seeds.size() > 3) seeds.resize(3);
    double penalty = 0;
    for (auto& seed : seeds) {
        double p0 = neededPower(q, seed);
        for (double dp : {0.0, .055}) for (double da : {0.0, -.15, .15}) {
            if (s.time(38)) return penalty;
            double p = clampd(p0 + dp, .1, 1), a = discreteAim(q, seed, p) + da * DEG;
            Game t = q;
            ++s.calls;
            fastShoot(t, a, p);
            ShotResult nr = resolveShot(t);
            if (nr.win && nr.winner != s.shooter) return 700;
            if (!nr.foul && nr.continueTurn) {
                t.current = q.current;
                penalty = std::max(penalty, 100 + 40 * opportunities(t, true));
            }
        }
    }
    return penalty;
}
inline void robustSelect(Search& s) {
    if (USE_TENBALL_FUSION && s.base.mode == M_10BALL) {
        auto candidates = s.finalists;
        std::sort(candidates.begin(), candidates.end(), [](const Choice& a, const Choice& b) { return a.score > b.score; });
        if (candidates.size() > 6) candidates.resize(6);
        double best = -1e100;
        Choice chosen = s.best;
        for (auto c : candidates) {
            if (s.time(40)) break;
            if (c.placement >= 0) { s.base.cueBall()->x = c.cueX; s.base.cueBall()->y = c.cueY; }
            int good = 0, bad = 0, n = 0;
            for (int sample = 0; sample < 6; ++sample) {
                if (s.time(40)) break;
                Game q = s.base;
                for (auto& b : q.balls) {
                    b.x += (((b.id * 17 + sample * 13) % 23) / 22.0 - .5) * .98;
                    b.y += (((b.id * 11 + sample * 7) % 19) / 18.0 - .5) * .98;
                }
                bool pot;
                double v = s.evaluate(c.angle, c.power, pot, &q, false);
                ++n; good += pot; bad += v < -250;
            }
            if (n < 6) break;
            double hit = (good + 1.0) / (n + 1.0), foul = bad / (n + 1.0);
            double value = c.pot ? std::min(1500.0, c.score) * hit - 80 * (1 - hit) - 420 * foul
                                 : c.score - 420 * foul;
            value += 140 * nextPot(s, c) * hit - replyPenalty(s, c);
            if (value > best) { best = value; chosen = c; }
        }
        s.best = chosen;
        return;
    }
    if (s.base.mode == M_9BALL) {
        auto candidates = s.finalists;
        std::sort(candidates.begin(), candidates.end(), [](const Choice& a, const Choice& b) { return a.score > b.score; });
        if (candidates.size() > 10) candidates.resize(10);
        double best = -1e100;
        Choice chosen = s.best;
        for (auto c : candidates) {
            if (s.time(41)) break;
            if (c.placement >= 0) { s.base.cueBall()->x = c.cueX; s.base.cueBall()->y = c.cueY; }
            double sum = c.score, worst = c.score;
            int n = 1;
            for (int sample = 0; sample < 4; ++sample) {
                if (s.time(41)) break;
                Game q = perturbed(s.base, sample);
                bool pot;
                double value = s.evaluate(c.angle, c.power, pot, &q);
                sum += value; worst = std::min(worst, value); ++n;
            }
            if (n < 5) break;
            double value = sum / n * .82 + worst * .18 + 70 * nextPot(s, c) - replyPenalty(s, c);
            if (value > best) { best = value; chosen = c; }
        }
        s.best = chosen;
        return;
    }
    auto all = s.finalists;
    std::sort(all.begin(), all.end(), [](const Choice& a, const Choice& b) { return a.score > b.score; });
    std::vector<Choice> candidates;
    int wins = 0, pots = 0, safes = 0;
    for (auto& c : all) {
        if (c.score > 1000) { if (wins++ >= 4) continue; }
        else if (c.pot) { if (pots++ >= 6) continue; }
        else { if (safes++ >= 2) continue; }
        candidates.push_back(c);
    }
    if (candidates.empty()) return;
    double best = -1e100;
    Choice chosen = s.best;
    int samples = s.base.balls.size() > 18 ? 6 : s.base.balls.size() > 14 ? 8 : 12;
    for (auto c : candidates) {
        if (s.time(41)) break;
        if (c.placement >= 0) { s.base.cueBall()->x = c.cueX; s.base.cueBall()->y = c.cueY; }
        double sum = 0, worst = c.score;
        int n = 0, successes = 0;
        for (int sample = 0; sample < samples; ++sample) {
            if (s.time(41)) break;
            Game q = perturbed(s.base, sample);
            bool pot;
            double score = s.evaluate(c.angle, c.power, pot, &q);
            sum += score; worst = std::min(worst, score); ++n;
            successes += pot;
        }
        if (n < samples) break;
        double value = sum / n * .85 + worst * .15;
        value += 70 * nextPot(s, c) * successes / n;
        value -= replyPenalty(s, c);
        if (value > best) { best = value; chosen = c; }
    }
    s.best = chosen;
}

inline void breakSearch(Search& s) {
    Ball* cue = s.base.cueBall();
    auto legal = targets(s.base);
    if (!cue || legal.empty()) return;
    Ball* apex = legal[0];
    for (auto* b : legal) if (b->x < apex->x) apex = b;
    double a = std::atan2(apex->y - cue->y, apex->x - cue->x);
    for (double p : {.95, .8, 1.0, .65, .9}) for (double off : {0.0, -.6, .6, -1.2, 1.2, -.3, .3, -1.8, 1.8}) {
        if (s.time(29)) return;
        s.test(a + off * DEG, p, apex->id);
    }
}

inline Choice placementDecision(const State& st, Game g, Clock::time_point start) {
    Search s(std::move(g), start);
    const bool pool = s.base.mode <= M_ROTATION;
    auto legal = targets(s.base);
    int searched = 0;
    for (size_t i = 0; i < st.cands.size() && searched < 16; ++i) {
        if (s.time(27)) break;
        const CandInfo& in = st.cands[i];
        Ball* target = nullptr;
        for (auto* b : legal) if ((pool ? b->num : b->id) == in.target) { target = b; break; }
        if (!target) continue;
        int pocket = -1;
        for (int k = 0; k < 6; ++k) if (in.pocket == POCKETS[k].name || in.pocket == POCKETS[k].id) pocket = k;
        if (pocket < 0 || !std::isfinite(in.cueX) || !std::isfinite(in.cueY)) continue;
        if (in.cueX < TABLE_X + s.base.R || in.cueX > TABLE_X + TABLE_W - s.base.R ||
            in.cueY < TABLE_Y + s.base.R || in.cueY > TABLE_Y + TABLE_H - s.base.R) continue;
        bool clear = true;
        for (auto& b : s.base.balls) if (b.active && b.id && hypot2(b.x - in.cueX, b.y - in.cueY) < 2 * s.base.R + .1) clear = false;
        if (!clear) continue;
        Ball* cue = s.base.cueBall();
        cue->x = in.cueX; cue->y = in.cueY;
        s.placement = (int)i;
        Cand c;
        if (!geometricPot(s.base, cue, target, POCKETS[pocket], c)) continue;
        ++searched;
        double p0 = neededPower(s.base, c);
        for (double p : {p0, p0 + .045, c.power, p0 - .03}) {
            if (s.time(27)) break;
            double a = discreteAim(s.base, c, p);
            Choice trial = s.test(a, p, target->id);
            if (!trial.pot) for (double da : {-.15, .15, -.3, .3}) {
                if (s.time(27)) break;
                trial = s.test(a + da * DEG, p, target->id);
                if (trial.pot) break;
            }
        }
    }
    if (s.finalists.empty()) {
        Choice c;
        if (!st.cands.empty()) { c.placement = 0; c.cueX = st.cands[0].cueX; c.cueY = st.cands[0].cueY; c.power = st.cands[0].powerPct / 100; }
        return c;
    }
    robustSelect(s);
    return s.best;
}
inline Choice decide(Game g, Clock::time_point start) {
    Search s(std::move(g), start);
    if (s.base.balls.size() > 60) return s.best;
    if (s.base.breakShot && s.base.mode != M_SNOOKER && s.base.mode != M_SNOOKER6) breakSearch(s);
    else {
        combinations(s);
        attacks(s);
        if (!s.best.pot && !s.time(24)) bankPots(s);
        if (!s.time(28)) {
            if (s.best.pot) { if (s.base.mode != M_9BALL) quickSafeties(s); }
            else safeties(s);
        }
    }
    if (s.best.score < -1e90) {
        Ball* cue = s.base.cueBall();
        auto legal = targets(s.base);
        if (cue && !legal.empty()) {
            s.best.angle = std::atan2(legal[0]->y - cue->y, legal[0]->x - cue->x);
            s.best.power = .55;
        } else { s.best.angle = 0; s.best.power = .35; }
    }
    robustSelect(s);
    return s.best;
}
} // namespace independent

#if defined(_WIN32)
#define YIGAN_EXPORT __declspec(dllexport)
#else
#define YIGAN_EXPORT __attribute__((visibility("default")))
#endif
extern "C" YIGAN_EXPORT const char* yigan_decide(const char* stateJson) {
    static thread_local std::string result;
    auto began = independent::Clock::now();
    try {
        yigan::State st = yigan::parseState(stateJson);
        yigan::Game g = independent::reconstruct(st);
        bool placement = st.cue.empty() && !st.cands.empty();
        if (st.inHand) for (auto& in : st.cands) {
            yigan::Ball* cue = g.cueBall();
            if (cue && (std::fabs(cue->x - in.cueX) > .05 || std::fabs(cue->y - in.cueY) > .05)) placement = true;
        }
        independent::Choice c = placement ? independent::placementDecision(st, std::move(g), began)
                                           : independent::decide(std::move(g), began);
        char buf[384];
        double angle = std::fmod(c.angle * 180.0 / yigan::PI + 720.0, 360.0);
        if (c.placement >= 0 && c.placement < (int)st.cands.size()) {
            const auto& in = st.cands[c.placement];
            if (c.score < -1e90)
                std::snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"power\":%.6f}", in.id.c_str(), in.powerPct);
            else
                std::snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"angle\":%.8f,\"power\":%.6f,\"cue\":[%.6f,%.6f]}",
                              in.id.c_str(), angle, c.power * 100.0, c.cueX, c.cueY);
        } else std::snprintf(buf, sizeof(buf), "{\"angle\":%.8f,\"power\":%.6f}", angle, c.power * 100.0);
        result = buf;
    } catch (...) { result = "{\"angle\":0,\"power\":35}"; }
    return result.c_str();
}
