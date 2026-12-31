// algo.cpp — independent, simulation-verified billiards decision maker.
// C++17, no dependencies beyond the supplied read-only headers.
#include "player_api.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

using namespace yigan;

namespace {

constexpr double PI_C = 3.14159265358979323846;
constexpr double BAD = -1.0e100;

struct ModeInfo {
    enum Kind { EIGHT, NINE, TEN, THREE, SIX, ROTATION, SNOOKER } kind;
    bool snooker = false;
    bool numberedRace = false;
    int keyBall = 0;
};

struct SearchBudget {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    double limitMs = 22.0;
    int sims = 0;
    int maxSims = 420;
    bool expired() const {
        return sims >= maxSims || std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count() > limitMs;
    }
};

thread_local SearchBudget* g_budget = nullptr;

SimResult runSim(Game& g, double angle, double power, int targetId = -1) {
    if (g_budget) ++g_budget->sims;
    return simulateShot(g, angle, power, targetId);
}

struct Info {
    ModeInfo mode;
    std::string group;
    std::string ballOn;
    bool nativeFreePlacement = false;
    bool placementOnly = false;
    bool officialPhysics = true;
    double friction = 470.0, cushion = 0.79, ballE = 0.945;
    double capture = 0.82, contain = 0.90;
};

struct Shot {
    bool valid = false;
    std::string id;
    int target = -1;
    int pocket = -1;
    bool safety = false;
    bool breakShot = false;
    double angle = 0.0;       // radians internally
    double power = 0.55;      // 0..1
    double prior = 0.0;
    double cueX = 0.0, cueY = 0.0;
    bool hasCue = false;
    double cut = 0.0;
    double geometry = 0.0;
    double value = BAD;
    bool verified = false;
    bool robust = false;
    SimResult sim;
};

Info inspect(const State& st) {
    Info in;
    const std::string& g = st.game;
    if (g.find("三球") != std::string::npos) {
        in.mode = {ModeInfo::THREE, false, true, 3};
    } else if (g.find("六球") != std::string::npos) {
        in.mode = {ModeInfo::SIX, false, true, 6};
    } else if (g.find("十球") != std::string::npos) {
        in.mode = {ModeInfo::TEN, false, true, 10};
    } else if (g.find("九球") != std::string::npos) {
        in.mode = {ModeInfo::NINE, false, true, 9};
    } else if (g.find("轮转") != std::string::npos) {
        in.mode = {ModeInfo::ROTATION, false, false, 0};
    } else if (g.find("6") != std::string::npos || g.find("六红") != std::string::npos) {
        in.mode = {ModeInfo::SNOOKER, true, false, 0};
    } else if (g.find("斯诺克") != std::string::npos) {
        in.mode = {ModeInfo::SNOOKER, true, false, 0};
    } else {
        in.mode = {ModeInfo::EIGHT, false, false, 8};
    }

    JParser parser(st.raw.c_str());
    JVal root = parser.parse();
    in.group = root["group"].s();
    in.ballOn = root["target"].s();
    if (in.ballOn.empty()) in.ballOn = root["snooker"][0].s();
    if (in.ballOn.empty()) in.ballOn = root["snooker"][0].isNum()
        ? std::to_string((int)root["snooker"][0].n()) : std::string();
    const JVal& freeInfo = root["freeBall"];
    in.nativeFreePlacement = st.inHand && st.cue.empty();
    in.placementOnly = in.nativeFreePlacement ||
        (st.inHand && st.cands.empty()) ||
        (freeInfo.isObj() && !freeInfo["cuePlaced"].b && st.cands.empty());

    const JVal& ph = root["physics"];
    if (ph.isObj()) {
        in.friction = ph["friction"].n(470);
        in.cushion = ph["cushion"].n(0.79);
        in.ballE = ph["ballE"].n(0.945);
        in.capture = ph["capture"].n(0.82);
        in.contain = ph["contain"].n(0.90);
        // This build's public simulator exposes fixed physical constants.  If a
        // future host changes them, use geometry/conservative decisions rather
        // than silently claiming the old simulation is exact.
        in.officialPhysics = std::fabs(in.friction - 470) < 0.01 &&
                             std::fabs(in.cushion - 0.79) < 0.001 &&
                             std::fabs(in.ballE - 0.945) < 0.001 &&
                             std::fabs(in.capture - 0.82) < 0.001;
    }
    return in;
}

BallType typeFor(const BallInfo& b) {
    switch (b.type) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
        default:
            if (b.num == 0) return CUE;
            if (b.num == 8) return EIGHT;
            if (b.num < 8) return SOLID;
            return STRIPE;
    }
}

Game rebuild(const State& st, const Info& in, double cueX, double cueY, bool haveCue) {
    Game g;
    switch (in.mode.kind) {
        case ModeInfo::NINE: g.mode = M_9BALL; break;
        case ModeInfo::TEN: g.mode = M_10BALL; break;
        case ModeInfo::THREE:
        case ModeInfo::SIX: g.mode = M_9BALL; break; // same lowest-ball rule; key ball only affects scoring
        case ModeInfo::ROTATION: g.mode = M_ROTATION; break;
        case ModeInfo::SNOOKER: g.mode = st.game.find("6") != std::string::npos ? M_SNOOKER6 : M_SNOOKER; break;
        default: g.mode = M_8BALL; break;
    }
    g.R = st.R > 1 ? st.R : (in.mode.snooker ? 9.4 : 11.2);
    g.current = 0;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable || in.group == "开放";
    g.ballInHand = st.inHand;
    if (in.mode.snooker) {
        g.ballOn = in.ballOn.empty() ? "red" : in.ballOn;
        if (in.ballOn == "yellow" || in.ballOn == "黄") g.ballOn = "2";
        else if (in.ballOn == "green" || in.ballOn == "绿") g.ballOn = "3";
        else if (in.ballOn == "brown" || in.ballOn == "棕") g.ballOn = "4";
        else if (in.ballOn == "blue" || in.ballOn == "蓝") g.ballOn = "5";
        else if (in.ballOn == "pink" || in.ballOn == "粉") g.ballOn = "6";
        else if (in.ballOn == "black" || in.ballOn == "黑") g.ballOn = "7";
        else if (in.ballOn == "2" || in.ballOn.find("2 ") == 0) g.ballOn = "2";
        else if (in.ballOn == "3" || in.ballOn.find("3 ") == 0) g.ballOn = "3";
        else if (in.ballOn == "4" || in.ballOn.find("4 ") == 0) g.ballOn = "4";
        else if (in.ballOn == "5" || in.ballOn.find("5 ") == 0) g.ballOn = "5";
        else if (in.ballOn == "6" || in.ballOn.find("6 ") == 0) g.ballOn = "6";
        else if (in.ballOn == "7" || in.ballOn.find("7 ") == 0) g.ballOn = "7";
    }

    int idFallback = 1;
    for (const auto& bi : st.balls) {
        if (bi.id == 0 && !haveCue && st.cue.empty()) continue;
        Ball b = makeBall(bi.id, bi.num, typeFor(bi), bi.x, bi.y);
        if (b.type == COLOR) {
            static const int vals[6] = {2,3,4,5,6,7};
            b.value = bi.num >= 2 && bi.num <= 7 ? bi.num : vals[(bi.id) % 6];
            if (bi.num >= 2 && bi.num <= 7) b.value = bi.num;
            if (in.ballOn == "2" || in.ballOn == "3" || in.ballOn == "4" ||
                in.ballOn == "5" || in.ballOn == "6" || in.ballOn == "7") {
                // num is already the value in modern states; id fallback above is
                // only for old states where colored-ball num may be zero.
            }
        }
        if (b.type == RED) b.value = 1;
        b.active = true;
        g.balls.push_back(b);
        ++idFallback;
    }
    bool hasCueBall = false;
    for (const auto& b : g.balls) if (b.id == 0) { hasCueBall = true; break; }
    if (haveCue || !st.cue.empty() || !hasCueBall) {
        double x = haveCue ? cueX : (st.cue.size() == 2 ? st.cue[0] : TABLE_X + TABLE_W * 0.25);
        double y = haveCue ? cueY : (st.cue.size() == 2 ? st.cue[1] : TABLE_Y + TABLE_H * 0.5);
        if (!hasCueBall) g.balls.insert(g.balls.begin(), makeBall(0, 0, CUE, x, y));
        else for (auto& b : g.balls) if (b.id == 0) { b.x = x; b.y = y; b.active = true; }
    }

    if (in.mode.kind == ModeInfo::EIGHT && !in.group.empty()) {
        if (in.group == "全色") { g.players[0].group = 0; g.openTable = false; }
        else if (in.group == "花色") { g.players[0].group = 1; g.openTable = false; }
        else { g.players[0].group = -1; g.openTable = true; }
    } else if (in.mode.kind == ModeInfo::EIGHT && !st.openTable) {
        // The 2.7 referee leaves players[][2] as "-" even after assigning
        // groups.  Use a real top-level group when available; otherwise infer
        // the current group from the host's legal candidates.  This is vital
        // after the group is cleared, when only the eight remains legal.
        JParser p(st.raw.c_str());
        JVal root = p.parse();
        int cur = std::max(0, std::min(1, st.current));
        std::string grp = root["players"][cur][2].s();
        bool explicitGroup = false;
        if (grp == "全色" || grp == "solid" || grp == "S") {
            g.players[0].group = 0; g.openTable = false; explicitGroup = true;
        } else if (grp == "花色" || grp == "stripe" || grp == "T") {
            g.players[0].group = 1; g.openTable = false; explicitGroup = true;
        }
        if (!explicitGroup) {
            int inferred = -1;
            bool eightOnly = !st.cands.empty();
            for (const auto& c : st.cands) {
                const BallInfo* b = findBall(st, c.target);
                if (!b || b->id == 0) continue;
                if (b->num != 8) {
                    eightOnly = false;
                    int cg = typeOfNum(b->num);
                    if (inferred < 0) inferred = cg;
                    else if (inferred != cg) { inferred = -1; break; }
                }
            }
            if (eightOnly) inferred = 0; // only the eight matters; either group gives the same legal set
            if (inferred >= 0) {
                g.players[0].group = inferred;
                g.openTable = false;
            } else {
                g.players[0].group = -1;
                g.openTable = true;
            }
        }
    }
    if (in.mode.snooker && (in.ballOn.empty() || in.ballOn == "red") && !st.cands.empty()) {
        // The corrected host sends red/color/last-color.  Old 2.7 states may
        // keep target="red" even after switching to a color, so the actual
        // legal candidate set is the strongest available rule evidence.
        bool sawRed = false, sawColor = false;
        int onlyValue = -1;
        for (const auto& c : st.cands) {
            const BallInfo* bi = findBall(st, c.target);
            if (!bi || (bi->type != 'R' && bi->type != 'C')) {
                for (const auto& b : st.balls) {
                    if (b.id != 0 && b.num == c.target && (b.type == 'R' || b.type == 'C')) { bi = &b; break; }
                }
            }
            if (!bi) continue;
            if (bi->type == 'R') sawRed = true;
            if (bi->type == 'C') {
                sawColor = true;
                int v = bi->num >= 2 && bi->num <= 7 ? bi->num : -1;
                if (v > 0) onlyValue = onlyValue < 0 ? v : (onlyValue == v ? onlyValue : 0);
            }
        }
        if (sawRed && !sawColor) g.ballOn = "red";
        else if (sawColor && !sawRed) g.ballOn = onlyValue > 0 ? std::to_string(onlyValue) : "color";
    }
    if (in.mode.snooker) {
        int reds = 0;
        for (auto& b : g.balls) if (b.active && b.type == RED) ++reds;
        g.redsLeft = reds;
    }
    (void)idFallback;
    return g;
}

std::vector<int> legalIds(Game& g) {
    std::vector<int> ids;
    for (Ball* b : legalTargets(g)) if (b) ids.push_back(b->id);
    return ids;
}

bool isLegalId(Game& g, int id) {
    for (int x : legalIds(g)) if (x == id) return true;
    return false;
}

double dist(double x1, double y1, double x2, double y2) {
    return std::hypot(x2 - x1, y2 - y1);
}

bool insideTable(double x, double y, double margin = 0) {
    return x >= TABLE_X + margin && x <= TABLE_X + TABLE_W - margin &&
           y >= TABLE_Y + margin && y <= TABLE_Y + TABLE_H - margin;
}

double pocketDistance(int idx, double x, double y) {
    if (idx < 0 || idx >= 6) return 1e9;
    return dist(x, y, POCKETS[idx].x, POCKETS[idx].y);
}

double nearestPocketDistance(double x, double y, int* idx = nullptr) {
    double best = 1e9;
    int bi = -1;
    for (int i = 0; i < 6; ++i) {
        double d = pocketDistance(i, x, y);
        if (d < best) { best = d; bi = i; }
    }
    if (idx) *idx = bi;
    return best;
}

bool pathClearFor(const Game& g, double ax, double ay, double bx, double by,
                  int ignoreA, int ignoreB, double threshold) {
    for (const auto& b : g.balls) {
        if (!b.active || b.id == ignoreA || b.id == ignoreB) continue;
        if (segDist(ax, ay, bx, by, b.x, b.y) < threshold) return false;
    }
    return true;
}

double cutOf(double ax, double ay, double gx, double gy, double dx, double dy) {
    double vx = gx - ax, vy = gy - ay;
    double l = std::hypot(vx, vy);
    if (l < 1e-6) return 0;
    double dot = std::max(-1.0, std::min(1.0, (vx * dx + vy * dy) / l));
    return std::acos(dot);
}

bool makePot(Game& g, int targetId, int pocketIdx, double cueX, double cueY,
             Shot& s, bool strictPath = true) {
    Ball* t = g.findById(targetId);
    if (!t || !t->active || targetId == 0 || pocketIdx < 0 || pocketIdx >= 6) return false;
    if (!isLegalId(g, targetId)) return false;
    const Pocket& p = POCKETS[pocketIdx];
    if (dist(t->x, t->y, p.x, p.y) < 2 * g.R) return false;
    double dx = p.x - t->x, dy = p.y - t->y;
    double dl = std::hypot(dx, dy);
    if (dl < 1e-6) return false;
    dx /= dl; dy /= dl;
    double gx = t->x - dx * 2 * g.R;
    double gy = t->y - dy * 2 * g.R;
    double margin = g.R + 1.5;
    if (!insideTable(gx, gy, margin)) return false;
    double cd = dist(cueX, cueY, gx, gy);
    if (cd < 2 * g.R + 0.5) return false;
    double angle = std::atan2(gy - cueY, gx - cueX);
    double cut = cutOf(cueX, cueY, gx, gy, dx, dy);
    if (cut > 79.0 * PI_C / 180.0) return false;
    if (strictPath) {
        if (!pathClearFor(g, cueX, cueY, gx, gy, 0, targetId, 2 * g.R - 0.7)) return false;
        if (!pathClearFor(g, t->x, t->y, p.x, p.y, targetId, 0, 2 * g.R - 0.7)) return false;
    }
    double od = dist(t->x, t->y, p.x, p.y);
    s.valid = true;
    s.target = targetId;
    s.pocket = pocketIdx;
    s.safety = false;
    s.angle = angle;
    s.cut = cut * 180.0 / PI_C;
    s.cueX = cueX; s.cueY = cueY; s.hasCue = true;
    s.power = clampd(0.38 + s.cut / 90.0 * 0.22 + (cd + od * 0.72) / 2300.0, 0.34, 0.88);
    s.geometry = 1100 - s.cut * 8.5 - cd * 0.18 - od * 0.3;
    if (!p.corner) s.geometry -= 14;
    if (g.mode == M_8BALL && t->num == 8) s.geometry += 220;
    return true;
}

int resolveCandidateTarget(const State& st, Game& g, const CandInfo& c,
                           double cueX, double cueY, int pocketIdx, bool isSafety) {
    std::vector<int> legal = legalIds(g);
    // Both protocols use the same numeric range, and an official ball number
    // can coincide with another local ball's id.  For pot candidates the
    // published cut angle to the published pocket disambiguates reliably.
    if (!isSafety && pocketIdx >= 0) {
        int best = -1;
        double bestErr = 1e100;
        for (int id : legal) {
            Shot q;
            if (!makePot(g, id, pocketIdx, cueX, cueY, q, false)) continue;
            double err = std::fabs(q.cut - std::fabs(c.cutDeg));
            if (err < bestErr) { bestErr = err; best = id; }
        }
        if (best >= 0 && bestErr < 12.0) return best;
    }
    if (g.findById(c.target) && isLegalId(g, c.target)) return c.target;
    std::vector<int> numbered;
    for (int id : legal) {
        Ball* b = g.findById(id);
        if (b && b->num == c.target) numbered.push_back(id);
    }
    if (numbered.size() == 1) return numbered[0];
    if (!numbered.empty()) {
        int best = numbered[0];
        double bd = 1e100;
        for (int id : numbered) {
            Ball* b = g.findById(id);
            double d = b ? dist(cueX, cueY, b->x, b->y) : 1e9;
            if (d < bd) { bd = d; best = id; }
        }
        return best;
    }
    // Snooker reds share num=0 in the old protocol.  Match the published cut
    // angle against each legal red rather than guessing from array order.
    if (legal.size() > 1) {
        int best = -1;
        double bd = 1e100;
        for (int id : legal) {
            Ball* b = g.findById(id);
            if (!b) continue;
            double base = std::atan2(b->y - cueY, b->x - cueX) * 180 / PI_C;
            double delta = std::fabs(std::remainder(base - c.cutDeg, 360.0));
            double d = delta + dist(cueX, cueY, b->x, b->y) * 0.002;
            if (d < bd) { bd = d; best = id; }
        }
        return best;
    }
    return legal.empty() ? c.target : legal[0];
}

Shot fromCandidate(const State& st, const Info& in, Game& g, const CandInfo& c) {
    Shot s;
    s.id = c.id;
    s.cut = std::fabs(c.cutDeg);
    s.power = c.powerPct > 1.5 ? c.powerPct / 100.0 : c.powerPct;
    s.power = clampd(s.power, 0.25, 0.96);
    s.prior = c.powerPct;
    s.cueX = c.cueX; s.cueY = c.cueY;
    s.hasCue = c.cueX != 0 || c.cueY != 0;
    s.safety = c.pocket.empty() || c.pocket == "-";
    if (st.breakShot) s.breakShot = true;

    for (int i = 0; i < 6; ++i) {
        if (c.pocket == POCKETS[i].name || c.pocket == POCKETS[i].id ||
            c.pocket == POCKETS[i].id + std::string("") ||
            (c.pocket.find(POCKETS[i].name) != std::string::npos)) {
            s.pocket = i;
            break;
        }
    }
    // Chinese names in player_api are full names; match by coordinates when a
    // future host only supplies a localized abbreviated pocket label.
    if (s.pocket < 0 && !s.safety) {
        JParser p(st.raw.c_str());
        JVal root = p.parse();
        for (size_t i = 0; i < root["cands"].size() && i < st.cands.size(); ++i) {
            const JVal& cv = root["cands"][i];
            if (cv[0].s() != c.id) continue;
            std::string pk = cv[2].s();
            for (int k = 0; k < 6; ++k) {
                if (pk == POCKETS[k].name || pk == POCKETS[k].id) s.pocket = k;
            }
            // Unknown localized labels are not guessed from candidate order;
            // independent geometric pocket generation covers those shots.
        }
    }

    double x = st.cue.size() == 2 ? st.cue[0] : c.cueX;
    double y = st.cue.size() == 2 ? st.cue[1] : c.cueY;
    if ((st.inHand && s.hasCue) || st.cue.empty()) { x = c.cueX; y = c.cueY; }
    s.target = resolveCandidateTarget(st, g, c, x, y, s.pocket, s.safety);
    if (s.breakShot) {
        Ball* t = g.findById(s.target);
        Ball* cue = g.cueBall();
        if (t && cue) {
            s.angle = std::atan2(t->y - cue->y, t->x - cue->x);
            s.power = in.mode.snooker ? 0.58 : 0.96;
        }
        s.valid = t && cue;
        s.safety = false;
        return s;
    }

    Ball* t = g.findById(s.target);
    if (!t) { s.valid = false; return s; }
    if (!isLegalId(g, s.target)) { s.valid = false; return s; }

    if (!s.safety && s.pocket >= 0) {
        Shot geom;
        if (makePot(g, s.target, s.pocket, x, y, geom, false)) {
            s.angle = geom.angle;
            s.cut = geom.cut;
            s.geometry = geom.geometry;
            s.valid = true;
            return s;
        }
    }
    // Safety, unknown pocket labels, and blocked geometry still have a useful
    // aim line.  Reconstruct it from the actual cue and target, not a fake API.
    double gx = t->x, gy = t->y;
    if (!s.safety && s.pocket >= 0) {
        const Pocket& p = POCKETS[s.pocket];
        double dx = p.x - t->x, dy = p.y - t->y;
        double l = std::hypot(dx, dy);
        if (l > 1e-6) {
            gx = t->x - dx / l * 2 * g.R;
            gy = t->y - dy / l * 2 * g.R;
        }
    }
    s.angle = std::atan2(gy - y, gx - x);
    s.valid = dist(x, y, t->x, t->y) > 2 * g.R;
    s.power = clampd(c.powerPct / (c.powerPct > 1.5 ? 100.0 : 1.0), 0.24, 0.92);
    return s;
}

struct Eval {
    bool works = false;
    bool clean = false;
    bool legalFirst = false;
    bool cueSafe = false;
    int potted = 0;
    double cueX = 0, cueY = 0;
    double score = BAD;
};

double nextBallDifficulty(Game& g, const Info& in, int excludedId, double x, double y) {
    std::vector<int> ids;
    Game copy = g;
    for (Ball* b : legalTargets(copy)) if (b && b->id != excludedId) ids.push_back(b->id);
    if (ids.empty()) {
        // After potting a legal ball the game may switch to another phase/group.
        for (auto& b : g.balls) if (b.active && b.id != 0 && b.id != excludedId) {
            if (in.mode.kind == ModeInfo::EIGHT) {
                if (b.num == 8) continue;
                if (g.players[0].group >= 0 && typeOfNum(b.num) != g.players[0].group) continue;
            }
            ids.push_back(b.id);
        }
        if (ids.empty()) for (auto& b : g.balls) if (b.active && b.id == 8) ids.push_back(8);
    }
    if (ids.empty()) return 0;

    double best = BAD;
    for (int id : ids) {
        Ball* t = g.findById(id);
        if (!t || !t->active) continue;
        for (int p = 0; p < 6; ++p) {
            Shot s;
            if (!makePot(g, id, p, x, y, s, false)) continue;
            double d = pocketDistance(p, t->x, t->y);
            double leave = dist(x, y, t->x, t->y);
            double q = 850 - s.cut * 7.0 - d * 0.22 - leave * 0.10;
            if (!POCKETS[p].corner) q -= 12;
            best = std::max(best, q);
        }
    }
    if (best < -1e50) {
        // No geometric pot: prefer a straight, reachable first legal target.
        for (int id : ids) {
            Ball* t = g.findById(id);
            if (!t || !t->active) continue;
            double d = dist(x, y, t->x, t->y);
            best = std::max(best, 160 - d * 0.08);
        }
    }
    return best;
}

Eval evaluateShot(Game& g, const Info& in, const Shot& s, bool detailed) {
    Eval e;
    if (!s.valid) return e;
    SimResult r = runSim(g, s.angle, s.power, s.target);
    e.works = r.targetPotted;
    e.cueSafe = !r.cuePotted;
    e.legalFirst = r.firstLegal;
    e.clean = r.targetPotted && r.firstLegal && !r.cuePotted;
    e.potted = r.pottedCount;
    e.cueX = r.cueEndX; e.cueY = r.cueEndY;
    if (!e.clean) return e;

    int otherPotted = std::max(0, r.pottedCount - 1);
    double pd = nearestPocketDistance(e.cueX, e.cueY);
    double edge = std::min(e.cueX - TABLE_X, TABLE_X + TABLE_W - e.cueX);
    edge = std::min(edge, std::min(e.cueY - TABLE_Y, TABLE_Y + TABLE_H - e.cueY));
    Game nextGame = g;
    if (r.targetPotted) {
        Ball* gone = nextGame.findById(s.target);
        if (gone && (!in.mode.snooker || gone->type == RED)) gone->active = false;
        if (in.mode.snooker && gone) {
            if (gone->type == RED) nextGame.ballOn = "color";
            else {
                int reds = 0;
                for (auto& b : nextGame.balls) if (b.active && b.type == RED) ++reds;
                nextGame.ballOn = reds > 0 ? "red" : "last-color";
            }
        }
    }
    double next = nextBallDifficulty(nextGame, in, s.target, e.cueX, e.cueY);

    double score = 10000 + s.geometry * 0.7 + next * 0.9;
    score -= otherPotted * (in.mode.kind == ModeInfo::EIGHT ? 120 : 22);
    if (in.mode.kind == ModeInfo::EIGHT) {
        Ball* eight = nullptr;
        for (auto& b : g.balls) if (b.num == 8) eight = &b;
        for (int num : r.pottedNums) {
            if (num == 8) {
                bool cleared = true;
                int grp = g.players[0].group;
                if (grp >= 0) {
                    for (auto& b : g.balls)
                        if (b.active && b.id != 0 && b.num != 8 && typeOfNum(b.num) == grp) cleared = false;
                }
                score += cleared ? 30000 : -500000;
            }
        }
        // Do not reward dropping the eight early through a combination.
        if (eight && !eight->active) {
            bool wasTarget = s.target == eight->id;
            if (!wasTarget) score -= 400000;
        }
    }
    if (in.mode.kind == ModeInfo::THREE || in.mode.kind == ModeInfo::SIX ||
        in.mode.kind == ModeInfo::NINE || in.mode.kind == ModeInfo::TEN) {
        for (int num : r.pottedNums) if (num == in.mode.keyBall) score += 50000;
    }
    if (in.mode.kind == ModeInfo::ROTATION) {
        for (int num : r.pottedNums) score += num * 12;
    }
    if (in.mode.snooker) {
        Ball* target = g.findById(s.target);
        int val = target ? (target->type == RED ? 1 : target->value) : 1;
        score += val * 35;
    }
    score -= std::max(0.0, 150 - pd) * 2.4;
    if (pd < 55) score -= 450;
    if (edge < g.R * 2.2) score -= 85;
    score -= s.cut * 0.9;
    if (!detailed) score *= 1.0;
    e.score = score;
    return e;
}

double safetyScore(Game& g, const Info& in, const Shot& s, const Eval& e) {
    if (!s.valid) return BAD;
    SimResult r = runSim(g, s.angle, s.power, s.target);
    if (!r.firstLegal || r.cuePotted) return -200000;
    double x = r.cueEndX, y = r.cueEndY;
    double nearest = 1e9;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0) continue;
        nearest = std::min(nearest, dist(x, y, b.x, b.y));
    }
    double pd = nearestPocketDistance(x, y);
    double edge = std::min({x - TABLE_X, TABLE_X + TABLE_W - x,
                            y - TABLE_Y, TABLE_Y + TABLE_H - y});
    double score = 1600 + std::min(nearest, 350.0) * 2.0;
    score += std::min(pd, 300.0) * 1.4;
    score += std::max(0.0, edge) * 0.8;
    score -= r.pottedCount * 20; // without continuation planning, extra pots can disturb safety
    if (s.safety) score += 180 + s.geometry * 0.05;
    if (in.mode.kind == ModeInfo::EIGHT && g.openTable) score -= r.pottedCount * 40;
    return score;
}

std::vector<Shot> generateGeometric(Game& g, const Info& in, double cueX, double cueY,
                                    int maxTargets = 8, int maxPockets = 6) {
    std::vector<Shot> out;
    auto ids = legalIds(g);
    if ((int)ids.size() > maxTargets) {
        std::sort(ids.begin(), ids.end(), [&](int a, int b) {
            Ball* ba = g.findById(a); Ball* bb = g.findById(b);
            return ba && bb && ba->num < bb->num;
        });
        ids.resize(maxTargets);
    }
    for (int id : ids) {
        for (int p = 0; p < maxPockets; ++p) {
            Shot s;
            if (makePot(g, id, p, cueX, cueY, s, true)) out.push_back(s);
        }
    }
    return out;
}

double rayBallT(double ox, double oy, double dx, double dy,
                double bx, double by, double radius) {
    double lx = bx - ox, ly = by - oy;
    double proj = lx * dx + ly * dy;
    if (proj <= 0) return 1e100;
    double perp2 = lx * lx + ly * ly - proj * proj;
    double r2 = radius * radius;
    if (perp2 > r2) return 1e100;
    double back = std::sqrt(std::max(0.0, r2 - perp2));
    double t = proj - back;
    return t > 0.1 ? t : (proj + back > 0.1 ? proj + back : 1e100);
}

struct RayHit { bool hit = false; int id = -1; };

RayHit traceLegalRay(Game& g, double ox, double oy, double angle, int bounces) {
    double dx = std::cos(angle), dy = std::sin(angle);
    double minX = TABLE_X + g.R, maxX = TABLE_X + TABLE_W - g.R;
    double minY = TABLE_Y + g.R, maxY = TABLE_Y + TABLE_H - g.R;
    for (int bounce = 0; bounce <= bounces; ++bounce) {
        double wallT = 1e100;
        if (dx > 1e-8) wallT = std::min(wallT, (maxX - ox) / dx);
        else if (dx < -1e-8) wallT = std::min(wallT, (minX - ox) / dx);
        if (dy > 1e-8) wallT = std::min(wallT, (maxY - oy) / dy);
        else if (dy < -1e-8) wallT = std::min(wallT, (minY - oy) / dy);
        double bestT = wallT;
        int bestId = -1;
        for (auto& b : g.balls) {
            if (!b.active || b.id == 0) continue;
            double t = rayBallT(ox, oy, dx, dy, b.x, b.y, 2 * g.R - 0.2);
            if (t < bestT) { bestT = t; bestId = b.id; }
        }
        if (bestId >= 0) return {true, bestId};
        if (bounce >= bounces || wallT > 1e9 || wallT <= 0) break;
        ox += dx * (wallT + 0.3);
        oy += dy * (wallT + 0.3);
        if (std::fabs(ox - maxX) < 2 || std::fabs(ox - minX) < 2) dx = -dx;
        if (std::fabs(oy - maxY) < 2 || std::fabs(oy - minY) < 2) dy = -dy;
    }
    return {};
}

std::vector<Shot> generateKicks(Game& g, const Info& in, double cueX, double cueY) {
    std::vector<Shot> out;
    auto legal = legalIds(g);
    std::vector<std::pair<double, int>> found;
    for (int i = 0; i < 180; ++i) {
        double a = i * 2.0 * PI_C / 180.0;
        RayHit h = traceLegalRay(g, cueX, cueY, a, 1);
        if (!h.hit || !isLegalId(g, h.id)) continue;
        bool near = false;
        for (auto& f : found) if (std::fabs(std::remainder(a - f.first, 2 * PI_C)) < 0.05) near = true;
        if (!near) found.push_back({a, h.id});
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return std::fabs(std::remainder(a.first, PI_C)) < std::fabs(std::remainder(b.first, PI_C));
    });
    for (size_t i = 0; i < found.size() && out.size() < 8; ++i) {
        Shot s;
        s.valid = true; s.safety = true; s.target = found[i].second;
        s.angle = found[i].first; s.power = 0.52;
        s.cueX = cueX; s.cueY = cueY; s.hasCue = true;
        out.push_back(s);
    }
    (void)in; (void)legal;
    return out;
}

void refineShot(Game& g, Shot& s, int angleRing = 5, int powerPasses = 2) {
    if (!s.valid || s.safety || s.breakShot) return;
    const double baseA = s.angle;
    const double baseP = s.power;
    double bestAdj = 0, bestPow = baseP;
    bool found = false;
    double bestMargin = -1;
    static const double powers[5] = {1.0, 0.88, 1.12, 0.74, 1.28};
    // Coarse-to-fine angular scan.  Many geometric candidates miss by more
    // than 0.4 degrees on thin cuts; testing only tiny neighborhoods turns
    // them into harmless safety shots.
    const double steps[] = {0.0, 0.18, -0.18, 0.36, -0.36, 0.60, -0.60, 0.85, -0.85, 1.15, -1.15};
    int maxStep = std::min<int>(11, 3 + angleRing);
    for (int ai = 0; ai < maxStep; ++ai) {
        if (g_budget && g_budget->expired()) break;
        double da = steps[ai] * PI_C / 180.0;
        int np = ai == 0 ? 5 : 3;
        for (int pi = 0; pi < np; ++pi) {
            if (g_budget && g_budget->expired()) break;
            double pw = clampd(baseP * powers[pi], 0.24, 0.98);
            SimResult r = runSim(g, baseA + da, pw, s.target);
            if (!r.targetPotted || !r.firstLegal || r.cuePotted) continue;
            double pd = nearestPocketDistance(r.cueEndX, r.cueEndY);
            double margin = 100 - ai * 2 - std::fabs(std::log(pw / baseP)) * 14;
            margin += std::min(pd, 150.0) * 0.08;
            if (!found || margin > bestMargin) {
                found = true; bestMargin = margin; bestAdj = da; bestPow = pw;
            }
        }
        if (found && ai >= 2) break;
    }
    if (found) { s.angle += bestAdj; s.power = bestPow; s.verified = true; }
    (void)powerPasses;
}

double robustness(Game& g, const Shot& s) {
    if (!s.verified || s.safety) return 0;
    int good = 0, total = 0;
    for (int da = -2; da <= 2; ++da) {
        if (da == 0) continue;
        for (int dp = -1; dp <= 1; ++dp) {
            double a = s.angle + da * 0.075 * PI_C / 180.0;
            double p = clampd(s.power + dp * 0.025, 0.2, 1);
            SimResult r = runSim(g, a, p, s.target);
            ++total;
            if (r.targetPotted && r.firstLegal && !r.cuePotted) ++good;
        }
    }
    return total ? (double)good / total : 0;
}

struct Decision {
    double angle = 0;
    double power = 0.55;
    std::string id;
    bool useId = false;
    double cueX = 0, cueY = 0;
    bool useCue = false;
    std::string reason = "fallback";
};

Decision placementDecision(const State& st, const Info& in, Game& original) {
    Decision d;
    std::vector<Shot> placements;

    // First trust only geometry from actual balls.  Candidate placements are
    // useful seeds, but duplicates and invalid coordinates are discarded.
    for (const auto& c : st.cands) {
        if (c.cueX <= 0 && c.cueY <= 0) continue;
        Shot s;
        s.cueX = c.cueX; s.cueY = c.cueY; s.hasCue = true;
        s.id = c.id;
        s.target = c.target;
        placements.push_back(s);
    }

    auto addPlacement = [&](double x, double y, const std::string& id = "") {
        if (!insideTable(x, y, original.R + 2)) return;
        for (auto& b : original.balls) {
            if (!b.active || b.id == 0) continue;
            if (dist(x, y, b.x, b.y) < 2 * original.R + 2.2) return;
        }
        for (int p = 0; p < 6; ++p) {
            if (dist(x, y, POCKETS[p].x, POCKETS[p].y) < pocketMouth(POCKETS[p]) + original.R + 2) return;
        }
        for (auto& q : placements) if (dist(x, y, q.cueX, q.cueY) < 1.0) {
            if (!id.empty() && q.id.empty()) q.id = id;
            return;
        }
        Shot s; s.cueX = x; s.cueY = y; s.hasCue = true; s.id = id;
        placements.push_back(s);
    };

    // Exact straight-in locations at several pull-back distances, plus slight
    // angle offsets.  These do not depend on any other model's placement code.
    auto ids = legalIds(original);
    for (int id : ids) {
        Ball* t = original.findById(id);
        if (!t) continue;
        for (int p = 0; p < 6; ++p) {
            if (dist(t->x, t->y, POCKETS[p].x, POCKETS[p].y) < 2 * original.R) continue;
            double dx = (POCKETS[p].x - t->x), dy = (POCKETS[p].y - t->y);
            double l = std::hypot(dx, dy); dx /= l; dy /= l;
            for (double back : {55.0, 85.0, 120.0, 165.0, 220.0, 285.0}) {
                for (double off : {0.0, -10.0, 10.0, -20.0, 20.0}) {
                    double a = off * PI_C / 180.0;
                    double ux = dx * std::cos(a) - dy * std::sin(a);
                    double uy = dx * std::sin(a) + dy * std::cos(a);
                    addPlacement(t->x - dx * 2 * original.R - ux * back,
                                 t->y - dy * 2 * original.R - uy * back);
                }
            }
        }
    }
    // Whole-table coarse grid as a last resort and for safety-oriented leaves.
    if (placements.size() < 24) {
        for (double y = TABLE_Y + 40; y <= TABLE_Y + TABLE_H - 35; y += 52)
            for (double x = TABLE_X + 45; x <= TABLE_X + TABLE_W - 40; x += 58)
                addPlacement(x, y);
    }

    struct PScore { double score = BAD; double x = 0, y = 0; std::string id; Shot best; };
    std::vector<PScore> ranked;
    int budget = st.cue.empty() ? 16 : 12;
    for (const auto& p : placements) {
        if (--budget < 0 || (g_budget && g_budget->expired())) break;
        Game g = original;
        Ball* cue = g.findById(0);
        if (!cue) continue;
        cue->active = true; cue->x = p.cueX; cue->y = p.cueY; cue->vx = cue->vy = 0;
        std::vector<Shot> shots = generateGeometric(g, in, p.cueX, p.cueY, 3, 6);
        if (shots.empty()) {
            for (int id : legalIds(g)) {
                Ball* t = g.findById(id);
                if (!t) continue;
                Shot s; s.valid = true; s.target = id; s.safety = true;
                s.angle = std::atan2(t->y - p.cueY, t->x - p.cueX);
                s.power = 0.42; s.cueX = p.cueX; s.cueY = p.cueY;
                shots.push_back(s);
            }
        }
        double best = BAD;
        Shot bestShot;
        int examined = 0;
        for (Shot& s : shots) {
            if (++examined > 6 || (g_budget && g_budget->expired())) break;
            Eval initial = evaluateShot(g, in, s, false);
            if (!initial.clean && !s.safety) refineShot(g, s, 1, 1);
            Eval e = evaluateShot(g, in, s, false);
            double q = BAD;
            if (e.clean) {
                double rob = (ranked.size() < 3 && !(g_budget && g_budget->expired())) ? robustness(g, s) : 0.4;
                q = e.score + rob * 1800 + (s.verified ? 900 : 0);
            } else {
                q = safetyScore(g, in, s, e) - 2500;
            }
            if (q > best) { best = q; bestShot = s; }
        }
        if (best > BAD / 2) {
            ranked.push_back({best, p.cueX, p.cueY, p.id, bestShot});
        }
    }
    std::sort(ranked.begin(), ranked.end(), [](const PScore& a, const PScore& b) { return a.score > b.score; });

    if (in.placementOnly || st.cue.empty()) {
        if (!ranked.empty()) {
            const PScore& best = ranked[0];
            // The native placement hook accepts either explicit coordinates or
            // a candidate ID.  Prefer ID because the host validates that exact
            // point and then rebuilds ordinary shot candidates.
            if (!best.id.empty()) {
                d.useId = true; d.id = best.id;
            } else {
                d.useCue = true; d.cueX = best.x; d.cueY = best.y;
            }
            d.angle = best.best.angle; d.power = best.best.power;
            d.reason = "free-place-verified";
            return d;
        }
        for (auto& b : original.balls) if (b.id != 0) {
            for (double x = TABLE_X + 40; x < TABLE_X + 250; x += 20)
                for (double y = TABLE_Y + 40; y < TABLE_Y + TABLE_H - 30; y += 20) {
                    bool ok = true;
                    for (auto& o : original.balls) if (o.active && o.id != 0 && dist(x,y,o.x,o.y) < 2*original.R+3) ok = false;
                    if (ok) { d.useCue = true; d.cueX = x; d.cueY = y; d.reason = "free-place-safe"; return d; }
                }
        }
        return d;
    }

    (void)ranked;
    return d;
}

Decision chooseSuppliedInHand(const State& st, const Info& in, Game& original) {
    Decision best;
    double bestQ = BAD;
    int tested = 0;
    for (const auto& c : st.cands) {
        if (g_budget && g_budget->expired()) break;
        if ((c.cueX <= 0 && c.cueY <= 0) || ++tested > 8) continue;
        Game g = original;
        Ball* cue = g.findById(0);
        if (!cue) continue;
        cue->active = true;
        cue->x = c.cueX; cue->y = c.cueY; cue->vx = cue->vy = 0;
        Shot s = fromCandidate(st, in, g, c);
        if (!s.valid) continue;
        s.power = clampd(c.powerPct / (c.powerPct > 1.5 ? 100.0 : 1.0), 0.18, 0.95);

        double localBest = BAD;
        double localPower = s.power;
        const double factors[] = {1.0, 0.86, 1.14, 0.72, 1.28};
        int np = c.pocket.empty() || c.pocket == "-" ? 1 : 5;
        for (int k = 0; k < np; ++k) {
            if (k && g_budget && g_budget->expired()) break;
            s.power = clampd(localPower * factors[k], 0.18, 0.98);
            Eval e = evaluateShot(g, in, s, false);
            double q;
            if (e.clean) q = e.score + 1000;
            else q = safetyScore(g, in, s, e) - 600;
            if (q > localBest) { localBest = q; localPower = s.power; }
        }
        if (localBest > bestQ) {
            bestQ = localBest;
            best.useId = true; best.id = c.id; best.power = localPower;
            best.reason = "inhand-verified";
        }
    }
    if (!best.useId && !st.cands.empty()) {
        best.useId = true; best.id = st.cands[0].id;
        best.power = clampd(st.cands[0].powerPct / (st.cands[0].powerPct > 1.5 ? 100.0 : 1.0), 0.18, 0.95);
        best.reason = "inhand-fallback";
    }
    return best;
}

Decision decide(const State& st, const Info& in) {
    SearchBudget budget;
    budget.limitMs = (st.inHand || st.cue.empty()) ? 34.0 : 30.0;
    budget.maxSims = (st.inHand || st.cue.empty()) ? 600 : 480;
    g_budget = &budget;
    Decision out;
    Game g = rebuild(st, in, 0, 0, false);
    if (!g.cueBall()) {
        Game hand = rebuild(st, in, TABLE_X + TABLE_W * 0.25, TABLE_Y + TABLE_H * 0.5, true);
        g = hand;
    }

    if (in.placementOnly) {
        Decision p = placementDecision(st, in, g);
        if (p.useCue || p.useId) return p;
    }
    if (st.inHand && !st.cands.empty()) {
        return chooseSuppliedInHand(st, in, g);
    }

    std::vector<Shot> shots;
    for (const auto& c : st.cands) {
        Shot s = fromCandidate(st, in, g, c);
        if (s.valid) shots.push_back(s);
    }

    // Add independent geometric routes omitted by a truncated six-candidate
    // host list.  Never add shots at illegal targets.
    if (!st.breakShot) {
        double cx = g.cueBall() ? g.cueBall()->x : 0;
        double cy = g.cueBall() ? g.cueBall()->y : 0;
        auto extra = generateGeometric(g, in, cx, cy, 8, 6);
        for (Shot& s : extra) {
            bool duplicate = false;
            for (const Shot& old : shots)
                if (old.target == s.target && old.pocket == s.pocket &&
                    std::fabs(old.angle - s.angle) < 0.03) { duplicate = true; break; }
            if (!duplicate) shots.push_back(s);
        }
    }

    if (shots.empty()) {
        auto ids = legalIds(g);
        if (!ids.empty() && g.cueBall()) {
            Ball* t = g.findById(ids[0]);
            if (t) {
                Shot s; s.valid = true; s.target = t->id; s.safety = true;
                s.angle = std::atan2(t->y - g.cueBall()->y, t->x - g.cueBall()->x);
                s.power = 0.48;
                shots.push_back(s);
            }
        }
    }
    if (shots.empty()) return out;

    if (st.breakShot) {
        for (Shot& s : shots) {
            if (s.breakShot) {
                out.angle = s.angle * 180 / PI_C;
                out.power = s.power;
                out.reason = "break";
                out.useId = !s.id.empty(); out.id = s.id;
                return out;
            }
        }
    }

    // If every supplied route is blocked, candidate generation often contains
    // only illegal direct "safe" aim lines.  Add one-cushion legal first-hit
    // routes before scoring; actual physics still rejects wrong first contact.
    bool anyLegalRoute = false;
    for (const Shot& s : shots) {
        SimResult r = runSim(g, s.angle, s.power, s.target);
        if (r.firstLegal) { anyLegalRoute = true; break; }
    }
    if (!anyLegalRoute && g.cueBall() && !(g_budget && g_budget->expired())) {
        auto kicks = generateKicks(g, in, g.cueBall()->x, g.cueBall()->y);
        for (const Shot& k : kicks) shots.push_back(k);
    }

    struct Ranked { Shot* shot; Eval eval; double q; double rob; };
    std::vector<Ranked> ranked;
    bool suppliedInHand = st.inHand && !st.cands.empty();
    int limit = std::min<int>(shots.size(), st.cands.empty() ? 14 : 12);
    for (int i = 0; i < limit; ++i) {
        Shot& s = shots[i];
        if (g_budget && g_budget->expired()) break;
        Eval initial = evaluateShot(g, in, s, true);
        if (!suppliedInHand && !initial.clean && !s.safety && !(g_budget && g_budget->expired())) {
            refineShot(g, s, i < 5 ? 3 : 1, 1);
        } else if (!suppliedInHand && initial.clean && i < 3 && !(g_budget && g_budget->expired())) {
            // Small power/angle neighborhood can improve position, but avoid
            // refining every already-working shot.
            refineShot(g, s, 1, 1);
        }
        Eval e = evaluateShot(g, in, s, true);
        double q = BAD;
        if (e.clean) {
            double rob = (i < 4 && !(g_budget && g_budget->expired())) ? robustness(g, s) : 0.35;
            q = e.score + rob * 2600 + (s.verified ? 1200 : 0);
            if (!s.verified) q -= 500;
        } else {
            q = safetyScore(g, in, s, e);
            if (q > BAD / 2) q -= 1200;
        }
        ranked.push_back({&s, e, q, e.clean ? 0.0 : 0.0});
    }
    std::sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) { return a.q > b.q; });
    if (ranked.empty()) return out;

    Shot* best = ranked[0].shot;
    // A verified pot must be materially better than merely "target went in"
    // before accepting extra early-black or scratch risks (already scored).
    if (ranked[0].q <= BAD / 2) return out;

    // Prefer a supplied ID only when its angle/power exactly correspond to the
    // selected candidate.  For refined shots direct angle is required.
    out.angle = best->angle * 180 / PI_C;
    out.power = best->power;
    out.reason = best->safety ? "safe-legal" : (best->verified ? "verified-pot" : "geometry-safe");
    if (suppliedInHand && !best->id.empty()) {
        // An in-hand candidate ID carries both cue placement and its original
        // aim.  Returning a refined angle with that ID would discard the angle;
        // keep the complete original proposal instead.
        const CandInfo* original = findCand(st, best->id);
        if (original) out.power = clampd(original->powerPct / (original->powerPct > 1.5 ? 100.0 : 1.0), 0.18, 1.0);
        out.useId = true; out.id = best->id;
        out.reason = "inhand-candidate";
    } else if (!best->id.empty() && !best->verified &&
               (best->safety || std::fabs(best->power - (best->prior > 1.5 ? best->prior/100 : best->prior)) < 0.005)) {
        out.useId = true; out.id = best->id;
    }
    return out;
}

std::string jsonDecision(const Decision& d) {
    char buf[512];
    if (d.useCue) {
        std::snprintf(buf, sizeof buf,
                      "{\"cue\":[%.2f,%.2f],\"cueX\":%.2f,\"cueY\":%.2f,\"reason\":\"%s\"}",
                      d.cueX, d.cueY, d.cueX, d.cueY, d.reason.c_str());
    } else if (d.useId) {
        std::snprintf(buf, sizeof buf,
                      "{\"id\":\"%s\",\"power\":%.1f,\"reason\":\"%s\"}",
                      d.id.c_str(), clampd(d.power * 100, 5, 100), d.reason.c_str());
    } else {
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.5f,\"power\":%.1f,\"reason\":\"%s\"}",
                      d.angle, clampd(d.power * 100, 5, 100), d.reason.c_str());
    }
    return buf;
}

Decision emergency(const State& st) {
    Decision d;
    double x = st.cue.size() == 2 ? st.cue[0] : 500;
    double y = st.cue.size() == 2 ? st.cue[1] : 275;
    double bd = 1e10;
    const BallInfo* best = nullptr;
    for (const auto& b : st.balls) {
        if (b.id == 0) continue;
        double dd = dist(x, y, b.x, b.y);
        if (dd < bd) { bd = dd; best = &b; }
    }
    if (best) d.angle = angleDeg(x, y, best->x, best->y);
    else d.angle = 0;
    d.power = 0.55;
    d.reason = "emergency";
    if (!st.cands.empty()) { d.useId = true; d.id = st.cands[0].id; }
    return d;
}

} // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string output;
    State st = parseState(stateJson);
    Info in = inspect(st);
    Decision d;
    try {
        d = decide(st, in);
        if ((!d.useId && !d.useCue && d.reason == "fallback") ||
            (d.useId && d.id.empty()) || (d.useCue && !std::isfinite(d.cueX + d.cueY))) {
            d = emergency(st);
        }
    } catch (...) {
        d = emergency(st);
    }
    output = jsonDecision(d);
    g_budget = nullptr;
    return output.c_str();
}
