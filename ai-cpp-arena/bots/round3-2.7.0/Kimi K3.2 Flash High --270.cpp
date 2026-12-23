#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <algorithm>
#include <cstdint>

using namespace yigan;

namespace {

constexpr int MAXB = 40;

struct FastBall {
    double x = 0, y = 0, vx = 0, vy = 0;
    bool active = true;
    int id = 0, num = 0, value = 0;
    BallType type = CUE;
};

struct FState {
    FastBall b[MAXB];
    int n = 0;
    double R = 11.2;
    double friction = FRICTION, cushion = CUSHION, ballE = BALL_E, capture = CAPTURE;
    int firstIdx = -1;
    int potted[MAXB];
    int pottedN = 0;

    void fromGame(const Game& g) {
        n = (int)std::min((size_t)MAXB, g.balls.size());
        R = g.R;
        for (int i = 0; i < n; i++) {
            const Ball& gb = g.balls[i];
            b[i] = {gb.x, gb.y, gb.vx, gb.vy, gb.active, gb.id, gb.num, gb.value, gb.type};
        }
        firstIdx = -1; pottedN = 0;
    }

    void writeToGame(Game& g) const {
        if ((int)g.balls.size() != n) g.balls.resize(n);
        for (int i = 0; i < n; i++) {
            g.balls[i].x = b[i].x; g.balls[i].y = b[i].y;
            g.balls[i].vx = 0; g.balls[i].vy = 0;
            g.balls[i].active = b[i].active;
            g.balls[i].id = b[i].id; g.balls[i].num = b[i].num;
            g.balls[i].type = b[i].type; g.balls[i].value = b[i].value;
        }
        g.firstContact = (firstIdx >= 0) ? &g.balls[firstIdx] : nullptr;
        g.pottedThisShot.clear();
        for (int k = 0; k < pottedN; k++) g.pottedThisShot.push_back(b[potted[k]].id);
    }

    inline void pocketBallFast(int i) {
        b[i].active = false; b[i].vx = 0; b[i].vy = 0;
        potted[pottedN++] = i;
    }

    inline bool passesThrough(int i, const Pocket& p) const {
        const double r = POCKET_R * (p.corner ? POCKET_CORNER : POCKET_SIDE) * capture;
        const FastBall& fb = b[i];
        double dx = fb.x - p.x, dy = fb.y - p.y;
        double d = std::sqrt(dx * dx + dy * dy);
        if (d >= r || d < r * 0.35) return false;
        double sp = std::sqrt(fb.vx * fb.vx + fb.vy * fb.vy);
        if (sp < 1.0) return false;
        double nx = fb.vx / sp, ny = fb.vy / sp;
        double proj = dx * nx + dy * ny;
        double perp2 = d * d - proj * proj;
        if (perp2 < 0) perp2 = 0;
        double half = std::sqrt(std::max(0.0, r * r - perp2));
        return (2.0 * half) / sp <= POCKET_PASS_TIME;
    }

    inline void step() {
        const double dt = DT;
        const double dec = friction * dt;
        const double diam = 2.0 * R;
        for (int i = 0; i < n; i++) {
            FastBall& fb = b[i];
            if (!fb.active) continue;
            fb.x += fb.vx * dt; fb.y += fb.vy * dt;
            double sp = std::sqrt(fb.vx * fb.vx + fb.vy * fb.vy);
            if (sp > 0) {
                if (sp <= dec) { fb.vx = 0; fb.vy = 0; }
                else { double ns = (sp - dec) / sp; fb.vx *= ns; fb.vy *= ns; }
            }
        }
        for (int i = 0; i < n; i++) {
            FastBall& fb = b[i];
            if (!fb.active) continue;
            int bp = 0; double bd = 1e18;
            for (int k = 0; k < 6; k++) {
                double dx = fb.x - POCKETS[k].x, dy = fb.y - POCKETS[k].y;
                double d2 = dx * dx + dy * dy;
                if (d2 < bd) { bd = d2; bp = k; }
            }
            const Pocket& p = POCKETS[bp];
            double dx = fb.x - p.x, dy = fb.y - p.y;
            double rcap = POCKET_R * (p.corner ? POCKET_CORNER : POCKET_SIDE) * capture;
            if (dx * dx + dy * dy < rcap * rcap && !passesThrough(i, p)) pocketBallFast(i);
        }
        for (int i = 0; i < n; i++) {
            FastBall& a = b[i];
            if (!a.active) continue;
            for (int j = i + 1; j < n; j++) {
                FastBall& c = b[j];
                if (!c.active) continue;
                double dx = c.x - a.x, dy = c.y - a.y;
                double d = std::sqrt(dx * dx + dy * dy);
                if (d >= diam) continue;
                if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
                double nx = dx / d, ny = dy / d;
                double overlap = diam - d;
                a.x -= nx * overlap * 0.5; a.y -= ny * overlap * 0.5;
                c.x += nx * overlap * 0.5; c.y += ny * overlap * 0.5;
                double rvx = c.vx - a.vx, rvy = c.vy - a.vy;
                double rel = rvx * nx + rvy * ny;
                if (rel < 0) {
                    double imp = -(1 + ballE) * rel * 0.5;
                    a.vx -= imp * nx; a.vy -= imp * ny;
                    c.vx += imp * nx; c.vy += imp * ny;
                    if (firstIdx < 0 && (a.id == 0 || c.id == 0))
                        firstIdx = (a.id == 0 ? j : i);
                }
            }
        }
        const double minX = TABLE_X + R, maxX = TABLE_X + TABLE_W - R;
        const double minY = TABLE_Y + R, maxY = TABLE_Y + TABLE_H - R;
        const double escX1 = TABLE_X - R * 2, escX2 = TABLE_X + TABLE_W + R * 2;
        const double escY1 = TABLE_Y - R * 2, escY2 = TABLE_Y + TABLE_H + R * 2;
        for (int i = 0; i < n; i++) {
            FastBall& fb = b[i];
            if (!fb.active) continue;
            if (fb.x < escX1 || fb.x > escX2 || fb.y < escY1 || fb.y > escY2) {
                int bp = 0; double bd = 1e18;
                for (int k = 0; k < 6; k++) {
                    double dx = fb.x - POCKETS[k].x, dy = fb.y - POCKETS[k].y;
                    double d2 = dx * dx + dy * dy;
                    if (d2 < bd) { bd = d2; bp = k; }
                }
                double mouth = POCKET_R * (POCKETS[bp].corner ? POCKET_CORNER : POCKET_SIDE);
                double dx = fb.x - POCKETS[bp].x, dy = fb.y - POCKETS[bp].y;
                if (dx * dx + dy * dy < (mouth * 3.2) * (mouth * 3.2)) { pocketBallFast(i); continue; }
                fb.x = clampd(fb.x, minX, maxX); fb.y = clampd(fb.y, minY, maxY);
                fb.vx = fb.vy = 0;
                continue;
            }
            if (fb.x < minX) { fb.x = minX; fb.vx = std::fabs(fb.vx) * cushion; }
            if (fb.x > maxX) { fb.x = maxX; fb.vx = -std::fabs(fb.vx) * cushion; }
            if (fb.y < minY) { fb.y = minY; fb.vy = std::fabs(fb.vy) * cushion; }
            if (fb.y > maxY) { fb.y = maxY; fb.vy = -std::fabs(fb.vy) * cushion; }
        }
    }

    // Early-exit pot check: true if target potted within maxSteps while cue not potted yet.
    bool potQuick(int ti, double angleRad, double power, int maxSteps = 950) {
        if (ti < 0 || ti >= n || !b[ti].active) return false;
        int cueIdx = -1;
        for (int i = 0; i < n; i++) {
            if (b[i].id == 0) { cueIdx = i; if (b[i].active) {
                double pw = clampd(power, 0.1, 1.0);
                double speed = 230 + pw * 1270;
                b[i].vx = std::cos(angleRad) * speed;
                b[i].vy = std::sin(angleRad) * speed;
            } else return false; break; }
        }
        if (cueIdx < 0) return false;
        firstIdx = -1; pottedN = 0;
        for (int s = 0; s < maxSteps; s++) {
            bool moving = false;
            for (int i = 0; i < n; i++) {
                const FastBall& fb = b[i];
                if (fb.active && (fb.vx * fb.vx + fb.vy * fb.vy > REST_SPEED * REST_SPEED)) { moving = true; break; }
            }
            if (!moving) return false;
            step();
            if (!b[cueIdx].active) return false;
            if (!b[ti].active) return true;
        }
        return false;
    }

    // Fast probe: run physics until target ball acquires launch velocity (or pots), returning its direction.
    bool probeLaunch(int ti, double angleRad, double power, double& launchPhi, bool& pottedEarly) {
        pottedEarly = false; launchPhi = 0;
        if (ti < 0 || ti >= n || !b[ti].active) return false;
        for (int i = 0; i < n; i++) {
            if (b[i].id == 0 && b[i].active) {
                double pw = clampd(power, 0.1, 1.0);
                double speed = 230 + pw * 1270;
                b[i].vx = std::cos(angleRad) * speed;
                b[i].vy = std::sin(angleRad) * speed;
                break;
            }
        }
        firstIdx = -1; pottedN = 0;
        for (int s = 0; s < 1400; s++) {
            bool moving = false;
            for (int i = 0; i < n; i++) {
                const FastBall& fb = b[i];
                if (fb.active && (fb.vx * fb.vx + fb.vy * fb.vy > REST_SPEED * REST_SPEED)) { moving = true; break; }
            }
            if (!moving) return false;
            step();
            if (!b[ti].active) { pottedEarly = true; return true; }
            double vx = b[ti].vx, vy = b[ti].vy;
            if (firstIdx >= 0 && vx * vx + vy * vy > 30.0 * 30.0) {
                launchPhi = std::atan2(vy, vx);
                return true;
            }
        }
        return false;
    }

    inline void shoot(double angleRad, double power, int maxSteps = STEP_CAP) {
        for (int i = 0; i < n; i++) {
            if (b[i].id == 0 && b[i].active) {
                double pw = clampd(power, 0.1, 1.0);
                double speed = 230 + pw * 1270;
                b[i].vx = std::cos(angleRad) * speed;
                b[i].vy = std::sin(angleRad) * speed;
                break;
            }
        }
        firstIdx = -1; pottedN = 0;
        for (int s = 0; s < maxSteps; s++) {
            bool moving = false;
            for (int i = 0; i < n; i++) {
                const FastBall& fb = b[i];
                if (fb.active && (fb.vx * fb.vx + fb.vy * fb.vy > REST_SPEED * REST_SPEED)) { moving = true; break; }
            }
            if (!moving) return;
            step();
        }
        for (int i = 0; i < n; i++) { b[i].vx = 0; b[i].vy = 0; }
    }
};

enum GMode { GM_8, GM_9, GM_10, GM_ROT, GM_SNOOK, GM_SNOOK6, GM_OTHER };

GMode detectMode(const State& st) {
    const std::string& s = st.game;
    if (s.find("八球") != std::string::npos || s.find("8") == 0) return GM_8;
    if (s.find("九球") != std::string::npos) return GM_9;
    if (s.find("十球") != std::string::npos) return GM_10;
    if (s.find("轮转") != std::string::npos) return GM_ROT;
    if (s.find("6") != std::string::npos && s.find("斯诺克") != std::string::npos) return GM_SNOOK6;
    if (s.find("斯诺克") != std::string::npos) return GM_SNOOK;
    return GM_OTHER;
}

Game baseGame(const State& st, const JVal& root, GMode gm, const JVal& phys) {
    Game g;
    switch (gm) {
        case GM_8: g.mode = M_8BALL; break;
        case GM_9: g.mode = M_9BALL; break;
        case GM_10: g.mode = M_10BALL; break;
        case GM_ROT: g.mode = M_ROTATION; break;
        case GM_SNOOK: g.mode = M_SNOOKER; break;
        case GM_SNOOK6: g.mode = M_SNOOKER6; break;
        default: g.mode = M_9BALL; break;
    }
    g.R = st.R;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.ballOn = st.target.empty() ? "red" : st.target;
    g.current = st.current;
    for (size_t i = 0; i < st.balls.size() && i < MAXB; i++) {
        const auto& bi = st.balls[i];
        Ball b;
        b.id = bi.id; b.num = bi.num; b.x = bi.x; b.y = bi.y;
        switch (bi.type) {
            case 'Q': b.type = CUE; break;
            case 'S': b.type = SOLID; b.value = 1; break;
            case 'T': b.type = STRIPE; b.value = 1; break;
            case 'E': b.type = EIGHT; b.value = 8; break;
            case 'R': b.type = RED; b.value = 1; break;
            case 'C': b.type = COLOR; b.value = (bi.num >= 2 && bi.num <= 7) ? bi.num : 2; break;
            default: b.type = SOLID; break;
        }
        g.balls.push_back(b);
    }
    for (int i = 0; i < 2; i++) {
        const JVal& p = root["players"][(size_t)i];
        if (p.isArr() && p.size() >= 2) {
            g.players[i].name = p[0].s();
            g.players[i].score = (int)p[1].n();
        }
    }
    (void)phys;
    return g;
}

int countGroupActive(const Game& g, int grp) {
    int n = 0;
    for (const auto& b : g.balls)
        if (b.active && b.id != 0 && b.num != 8 && b.type != EIGHT && (b.num < 8 ? 0 : 1) == grp) n++;
    return n;
}

int inferGroup8(const State& st, const Game& g, bool& onlyEight) {
    onlyEight = false;
    if (st.openTable) return -1;
    int sCnt = 0, tCnt = 0, eCnt = 0;
    auto countCands = [&](bool safetyPass) {
        for (const auto& ci : st.cands) {
            bool safety = ci.pocket.empty();
            if (safety != safetyPass) continue;
            bool matched = false;
            for (const auto& b : g.balls) {
                if (b.active && b.num == ci.target) {
                    if (b.type == EIGHT || b.num == 8) { eCnt++; matched = true; }
                    else if (b.type == SOLID) { sCnt++; matched = true; }
                    else if (b.type == STRIPE) { tCnt++; matched = true; }
                    break;
                }
            }
            (void)matched;
        }
    };
    countCands(false);
    if (sCnt == 0 && tCnt == 0) {
        sCnt = tCnt = 0;
        countCands(true);
    }
    if (sCnt > 0 && sCnt >= tCnt) return 0;
    if (tCnt > 0 && tCnt > sCnt) return 1;
    // No non-8 candidates at all on a closed table: our group is cleared -> black 8 is our only target.
    // Choose whichever group has 0 active balls remaining so resolveShot sees cleared == true.
    int sLeft = countGroupActive(g, 0), tLeft = countGroupActive(g, 1);
    if (sLeft == 0 && tLeft >= 0) { onlyEight = true; return 0; }
    if (tLeft == 0) { onlyEight = true; return 1; }
    (void)eCnt;
    return -1;
}

bool pathClearC(const Game& g, double ax, double ay, double bx, double by,
                int ignoreIdA, int ignoreIdB, double threshold) {
    for (const auto& b : g.balls) {
        if (!b.active || b.id == ignoreIdA || b.id == ignoreIdB) continue;
        if (segDist(ax, ay, bx, by, b.x, b.y) < threshold) return false;
    }
    return true;
}

struct Geom {
    int targetId = -1;
    int targetNum = 0;
    BallType targetType = SOLID;
    int value = 0;
    double tx = 0, ty = 0;
    double aimX = 0, aimY = 0;
    bool hasAim = false;
    int pocketIdx = -1;
    double angle = 0;
    double cutDeg = 0;
    double cueDist = 0, objDist = 0;
    double power = 0.5;
    double geomScore = 0;
};

std::vector<Geom> buildGeoms(const Game& g, const std::vector<Ball*>& targets,
                             double cx, double cy, double maxCutDeg = 80.0) {
    std::vector<Geom> out;
    double R = g.R;
    for (const Ball* t : targets) {
        if (!t || !t->active) continue;
        for (int k = 0; k < 6; k++) {
            const Pocket& p = POCKETS[k];
            double objDx = p.x - t->x, objDy = p.y - t->y;
            double objDist = std::sqrt(objDx * objDx + objDy * objDy);
            if (objDist < 2.0 * R * 0.8) continue;
            double odx = objDx / objDist, ody = objDy / objDist;
            double gx = t->x - odx * 2 * R, gy = t->y - ody * 2 * R;
            double margin = R + 0.2;
            if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
                gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;
            double cdx = gx - cx, cdy = gy - cy;
            double cueDist = std::sqrt(cdx * cdx + cdy * cdy);
            if (cueDist < 2.0 * R * 0.85) continue;
            double cutCos = (cdx / cueDist) * odx + (cdy / cueDist) * ody;
            double cutDeg = std::acos(clampd(cutCos, -1, 1)) * 180.0 / PI;
            if (cutDeg > maxCutDeg) continue;
            if (!pathClearC(g, cx, cy, gx, gy, 0, t->id, 2 * R - 0.6)) continue;
            if (!pathClearC(g, t->x, t->y, p.x, p.y, t->id, 0, 2 * R - 0.6)) continue;

            Geom gm;
            gm.targetId = t->id; gm.targetNum = t->num; gm.targetType = t->type;
            gm.value = t->value ? t->value : 1;
            gm.tx = t->x; gm.ty = t->y;
            gm.pocketIdx = k;
            gm.angle = std::atan2(gy - cy, gx - cx);
            gm.cutDeg = cutDeg; gm.cueDist = cueDist; gm.objDist = objDist;
            double power = 0.30 + cutDeg / 90.0 * 0.20 + (cueDist * 0.7 + objDist) / 2000.0;
            gm.power = clampd(power, 0.28, 0.78);
            double sc = 1100 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.28;
            if (!p.corner) sc -= 20;
            out.push_back(gm);
        }
    }
    std::sort(out.begin(), out.end(), [](const Geom& a, const Geom& b) { return a.geomScore > b.geomScore; });
    return out;
}

struct TurnEval {
    double val = 0;
    double bestPotScore = -1;
    double bestAngle = 0, bestPower = 0.5;
    int bestTargetId = -1;
    int canHit = 0;
};

// Quality for the player currently at g.current (uses g's openTable/group/ballOn).
TurnEval evalCurrentTurn(const Game& g, GMode gm) {
    TurnEval te;
    Game tmp = g;
    auto targets = legalTargets(tmp);
    const Ball* cue = tmp.cueBall();
    if (!cue || targets.empty()) { te.val = -200; return te; }
    double R = g.R;
    double bestQ = -1e9, bestCut = 90, bestCueD = 0;
    double bestA = 0, bestP = 0.5; int bestTid = -1;
    int easyCount = 0;
    for (const Ball* t : targets) {
        if (!t || !t->active) continue;
        double dcx = t->x - cue->x, dcy = t->y - cue->y;
        if (pathClearC(g, cue->x, cue->y, t->x, t->y, cue->id, t->id, 2 * R - 0.4)) te.canHit++;
        for (int k = 0; k < 6; k++) {
            const Pocket& p = POCKETS[k];
            double odx = p.x - t->x, ody = p.y - t->y;
            double objD = std::sqrt(odx * odx + ody * ody);
            if (objD < 1.0) continue;
            odx /= objD; ody /= objD;
            double gx = t->x - odx * 2 * R, gy = t->y - ody * 2 * R;
            double margin = R + 0.5;
            if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
                gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;
            double cdx = gx - cue->x, cdy = gy - cue->y;
            double cueD = std::sqrt(cdx * cdx + cdy * cdy);
            if (cueD < 2.0 * R * 0.9) continue;
            double cutDeg = std::acos(clampd((cdx / cueD) * odx + (cdy / cueD) * ody, -1, 1)) * 180.0 / PI;
            if (cutDeg > 78) continue;
            if (!pathClearC(g, cue->x, cue->y, gx, gy, cue->id, t->id, 2 * R - 0.6)) continue;
            if (!pathClearC(g, t->x, t->y, p.x, p.y, t->id, cue->id, 2 * R - 0.6)) continue;
            double q = 1000 - cutDeg * 10.0 - cueD * 0.22 - objD * 0.32 + (p.corner ? 30 : 0);
            if (gm == GM_SNOOK || gm == GM_SNOOK6) q += (t->value ? t->value : 1) * 40;
            if (gm == GM_ROT) q += t->num * 12;
            if (q > bestQ) {
                bestQ = q; bestCut = cutDeg; bestCueD = cueD;
                bestA = std::atan2(gy - cue->y, gx - cue->x);
                bestP = clampd(0.30 + cutDeg / 90.0 * 0.2 + (cueD + objD) / 2100.0, 0.28, 0.78);
                bestTid = t->id;
            }
            if (cutDeg < 32 && cueD < 480 && objD < 420) easyCount++;
        }
    }
    te.bestPotScore = bestQ;
    te.bestAngle = bestA; te.bestPower = bestP; te.bestTargetId = bestTid;
    double minTD = 1e9;
    for (const Ball* t : targets) {
        if (!t || !t->active) continue;
        double d = std::hypot(t->x - cue->x, t->y - cue->y);
        if (d < minTD) minTD = d;
    }
    if (minTD > 1e8) minTD = 500;
    double v = bestQ > -1e8 ? (bestQ - 250.0) * 1.5 + std::min(easyCount, 6) * 90.0 : (-900.0 - minTD * 1.2);
    if (te.canHit == 0) v -= (1100.0 + minTD * 0.6);
    v -= std::min(minTD, 600.0) * (bestQ > -1e8 ? 0.25 : 0.0);
    // cue near pocket risk
    for (int k = 0; k < 6; k++) {
        double d = std::hypot(cue->x - POCKETS[k].x, cue->y - POCKETS[k].y);
        if (d < POCKET_R * 1.5 * 1.05) { v -= 220.0; break; }
    }
    te.val = v;
    (void)bestCut; (void)bestCueD;
    return te;
}

bool idInList(int id, const std::vector<int>& ids) {
    for (int v : ids) if (v == id) return true;
    return false;
}

struct SearchCtx {
    Game base;
    GMode gm = GM_8;
    int myIdx = 0;
    double friction = FRICTION, cushion = CUSHION, ballE = BALL_E, capture = CAPTURE;
    std::chrono::steady_clock::time_point t0;
    double budgetMs = 24.0;
    FState fsTemplate;
    double bestScore = -1e18, bestAngle = 0, bestPower = 0.5;
    double bestCueX = -1, bestCueY = -1;
    long sims = 0;

    double elapsedMs() const {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
};

double rawScoreAfter(const Game& before, Game after, const ShotResult& sr,
                     int myIdx, GMode gm) {
    if (sr.win) return (sr.winner == myIdx) ? 1e8 : -1e8;
    if (sr.foul) return -1e6 + sr.pottedCount * 20.0;
    int oppIdx = 1 - myIdx;
    double potPts = 0;
    if (gm == GM_8) {
        int grp = after.players[myIdx].group;
        if (grp >= 0) {
            int myDelta = countGroupActive(before, grp) - countGroupActive(after, grp);
            int oppDelta = countGroupActive(before, 1 - grp) - countGroupActive(after, 1 - grp);
            potPts += myDelta * 650.0 - oppDelta * (sr.continueTurn ? 40.0 : 320.0);
        } else {
            potPts += sr.pottedCount * 200.0;
        }
        if (sr.continueTurn && after.openTable == false && grp < 0) potPts += 100;
    } else if (gm == GM_9 || gm == GM_10 || gm == GM_OTHER) {
        int lowB = 99;
        for (const auto& b : before.balls) if (b.active && b.id != 0 && b.num < lowB) lowB = b.num;
        int lowAfter = 99;
        for (const auto& b : after.balls) if (b.active && b.id != 0 && b.num < lowAfter) lowAfter = b.num;
        if (lowB < 99 && lowAfter > lowB) potPts += 450.0;
        potPts += sr.pottedCount * 110.0;
    } else if (gm == GM_ROT) {
        potPts += (after.players[myIdx].score - before.players[myIdx].score) * 140.0;
    } else {
        potPts += (after.players[myIdx].score - before.players[myIdx].score) * 140.0;
    }

    if (sr.continueTurn) {
        after.current = myIdx;
        TurnEval te = evalCurrentTurn(after, gm);
        double baseCont = (gm == GM_ROT) ? 3400.0 : 2400.0;
        double v = baseCont + potPts + te.val * 2.0;
        if ((gm == GM_9 || gm == GM_10) && te.bestPotScore > 500) {
            // check if key ball can be directly potted now
            v += 800.0;
        }
        return v;
    }
    after.current = oppIdx;
    TurnEval ote = evalCurrentTurn(after, gm);
    return 120.0 + potPts - ote.val * 1.55;
}

void considerSim(SearchCtx& ctx, FState& fs, double angleRad, double power,
                 const std::vector<int>& legalIds, double cueX, double cueY, bool placed, double extraScore = 0.0) {
    // quick foul reject
    if (fs.firstIdx < 0 || fs.firstIdx >= fs.n) return;
    const FastBall& firstB = fs.b[fs.firstIdx];
    if (!idInList(firstB.id, legalIds)) return;
    // cue must remain active (index of cue id 0)
    for (int i = 0; i < fs.n; i++) {
        if (fs.b[i].id == 0 && !fs.b[i].active) return;
    }
    Game before = ctx.base;
    if (placed) {
        for (auto& b : before.balls) if (b.id == 0) { b.x = cueX; b.y = cueY; b.active = true; }
    }
    Game after = before;
    fs.writeToGame(after);
    after.ballInHand = false;
    ShotResult sr = resolveShot(after);
    double v = rawScoreAfter(before, after, sr, ctx.myIdx, ctx.gm) + extraScore;
    if (placed) v -= 5.0;
    if (v > ctx.bestScore) {
        ctx.bestScore = v;
        ctx.bestAngle = angleRad;
        ctx.bestPower = power;
        ctx.bestCueX = placed ? cueX : -1;
        ctx.bestCueY = placed ? cueY : -1;
    }
}

inline double wrapPi(double d) {
    while (d > PI) d -= 2.0 * PI;
    while (d < -PI) d += 2.0 * PI;
    return d;
}

struct LaunchErr {
    bool ok = false;
    double err = 0;
    bool potted = false;
};

LaunchErr launchError(const FState& fsBase, int ti, double phi0, double a, double p, SearchCtx& ctx) {
    LaunchErr r;
    FState fs = fsBase;
    double phi = 0; bool pot = false;
    bool ok = fs.probeLaunch(ti, a, p, phi, pot);
    ctx.sims++;
    if (!ok) return r;
    r.ok = true; r.potted = pot;
    r.err = pot ? 0.0 : wrapPi(phi - phi0);
    return r;
}

bool calibrateLaunch(const FState& fsBase, int ti, double phi0, double baseA, double p,
                     double& outA, SearchCtx& ctx) {
    LaunchErr r0 = launchError(fsBase, ti, phi0, baseA, p, ctx);
    if (!r0.ok) return false;
    if (std::fabs(r0.err) < 0.002) { outA = baseA; return true; }
    double d = 0.32 * PI / 180.0;
    double a0 = baseA, e0 = r0.err;
    double a1 = baseA + d;
    LaunchErr r1 = launchError(fsBase, ti, phi0, a1, p, ctx);
    if (!r1.ok || std::fabs(r1.err) > 1.2) {
        a1 = baseA - d;
        r1 = launchError(fsBase, ti, phi0, a1, p, ctx);
        if (!r1.ok || std::fabs(r1.err) > 1.5) return false;
    }
    e0 = wrapPi(phi0 + r0.err - phi0); // keep r0 err
    e0 = r0.err;
    double e1 = r1.err;
    // normalize e1 relative to e0 branch
    if (std::fabs(e1 - e0) > PI) e1 = (e1 > e0) ? e1 - 2 * PI : e1 + 2 * PI;
    double bestA = a1, bestAbsE = std::fabs(e1);
    for (int it = 0; it < 6; it++) {
        double denom = e1 - e0;
        if (std::fabs(denom) < 1e-6) break;
        double a2 = a1 - e1 * (a1 - a0) / denom;
        if (a2 < baseA - 2.4 * PI / 180.0) a2 = baseA - 2.4 * PI / 180.0;
        if (a2 > baseA + 2.4 * PI / 180.0) a2 = baseA + 2.4 * PI / 180.0;
        double maxStep = 1.2 * PI / 180.0;
        if (a2 > a1 + maxStep) a2 = a1 + maxStep;
        if (a2 < a1 - maxStep) a2 = a1 - maxStep;
        LaunchErr r2 = launchError(fsBase, ti, phi0, a2, p, ctx);
        if (!r2.ok) break;
        double e2 = r2.err;
        if (std::fabs(e2 - e1) > PI) e2 = (e2 > e1) ? e2 - 2 * PI : e2 + 2 * PI;
        a0 = a1; e0 = e1; a1 = a2; e1 = e2;
        if (std::fabs(e1) < bestAbsE) { bestAbsE = std::fabs(e1); bestA = a1; }
        if (bestAbsE < 0.0008) break;
    }
    outA = bestA;
    return bestAbsE < 0.03;
}

// Find a point and angular half/full width of the potting basin around seedA using early-exit sims.
double findBasinCenter(const FState& fsBase, int ti, double seedA, double power, double& widthDeg) {
    widthDeg = 0;
    FState f0 = fsBase;
    if (!f0.potQuick(ti, seedA, power)) return seedA;
    const double stepDeg = 0.055;
    double l = seedA, r = seedA;
    int kL = 0, kR = 0;
    for (int k = 1; k <= 10; k++) {
        FState f = fsBase;
        double a = seedA - k * stepDeg * PI / 180.0;
        if (f.potQuick(ti, a, power)) { l = a; kL = k; } else break;
    }
    for (int k = 1; k <= 10; k++) {
        FState f = fsBase;
        double a = seedA + k * stepDeg * PI / 180.0;
        if (f.potQuick(ti, a, power)) { r = a; kR = k; } else break;
    }
    widthDeg = (kL + kR) * stepDeg;
    return (l + r) * 0.5;
}

std::vector<Geom> buildComboGeoms(const Game& g, GMode gm, double cx, double cy) {
    std::vector<Geom> out;
    if (gm != GM_9 && gm != GM_10 && gm != GM_ROT) return out;
    const Ball* L = nullptr;
    for (const auto& b : g.balls)
        if (b.active && b.id != 0 && (!L || b.num < L->num)) L = &b;
    if (!L) return out;
    const double R = g.R;
    std::vector<const Ball*> targets;
    if (gm == GM_9 || gm == GM_10) {
        int key = (gm == GM_10) ? 10 : 9;
        for (const auto& b : g.balls) if (b.active && b.num == key) targets.push_back(&b);
    } else {
        std::vector<const Ball*> sorted;
        for (const auto& b : g.balls) if (b.active && b.id != 0 && b.num != L->num) sorted.push_back(&b);
        std::sort(sorted.begin(), sorted.end(), [](const Ball* a, const Ball* b) { return a->num > b->num; });
        for (int i = 0; i < 3 && i < (int)sorted.size(); i++) targets.push_back(sorted[i]);
    }
    for (const Ball* H : targets) {
        if (H->num == L->num) continue;
        for (int k = 0; k < 6; k++) {
            const Pocket& pk = POCKETS[k];
            double hdx = pk.x - H->x, hdy = pk.y - H->y;
            double hd = std::sqrt(hdx * hdx + hdy * hdy);
            if (hd < 2 * R || hd > 520) continue;
            double odx = hdx / hd, ody = hdy / hd;
            // contact point for L to drive H along od
            double clx = H->x - odx * 2 * R, cly = H->y - ody * 2 * R;
            double ldx = clx - L->x, ldy = cly - L->y;
            double ld = std::sqrt(ldx * ldx + ldy * ldy);
            if (ld < 2 * R) continue;
            ldx /= ld; ldy /= ld;
            double gx = L->x - ldx * 2 * R, gy = L->y - ldy * 2 * R;
            double cdx = gx - cx, cdy = gy - cy;
            double cd = std::sqrt(cdx * cdx + cdy * cdy);
            if (cd < 2 * R) continue;
            double cutDeg = std::acos(clampd((cdx / cd) * ldx + (cdy / cd) * ldy, -1, 1)) * 180.0 / PI;
            if (cutDeg > 68.0) continue;
            if (!pathClearC(g, cx, cy, gx, gy, 0, L->id, 2 * R - 0.6)) continue;
            if (!pathClearC(g, L->x, L->y, clx, cly, L->id, H->id, 2 * R - 0.5)) continue;
            if (!pathClearC(g, H->x, H->y, pk.x, pk.y, H->id, L->id, 2 * R - 0.5)) continue;
            Geom m;
            m.targetId = L->id; m.targetNum = L->num; m.targetType = L->type; m.value = 1;
            m.tx = L->x; m.ty = L->y;
            m.aimX = L->x + ldx * 100.0; m.aimY = L->y + ldy * 100.0; m.hasAim = true;
            m.pocketIdx = k; m.cutDeg = cutDeg;
            m.angle = std::atan2(gy - cy, gx - cx);
            m.cueDist = cd; m.objDist = ld;
            m.power = clampd(0.48 + cutDeg / 90.0 * 0.15 + (cd + ld) / 2200.0, 0.42, 0.85);
            m.geomScore = 780.0 - cutDeg * 4.0 - cd * 0.1;
            out.push_back(m);
        }
    }
    return out;
}

void runPotSearchAt(SearchCtx& ctx, FState& fsBase, const Game& posGame,
                    double cx, double cy, double tEndMs, bool placed, int maxGeoms = 40) {
    Game tmp = posGame;
    auto targets = legalTargets(tmp);
    if (targets.empty()) return;
    std::vector<int> legalIds;
    for (auto* t : targets) if (t) legalIds.push_back(t->id);

    struct CalShot { double a, p, geomScore, cutDeg; int targetId, pocketIdx; };
    std::vector<CalShot> cals;

    // Build geoms for all legal targets; for rotation also add combo-friendly wide geoms if few.
    auto geoms = buildGeoms(posGame, targets, cx, cy, 79.0);
    if (!placed) {
        auto combos = buildComboGeoms(posGame, ctx.gm, cx, cy);
        int addC = std::min((int)combos.size(), 12);
        for (int i = 0; i < addC; i++) geoms.push_back(combos[i]);
    }
    double calEndMs = tEndMs - 2.5; // reserve some time for full-sim evaluation
    for (size_t gi = 0; gi < geoms.size() && gi < (size_t)maxGeoms; gi++) {
        if (ctx.elapsedMs() > calEndMs) break;
        const Geom& gm = geoms[gi];
        int ti = -1;
        for (int i = 0; i < fsBase.n; i++) if (fsBase.b[i].id == gm.targetId) { ti = i; break; }
        if (ti < 0) continue;
        const Pocket& pk = POCKETS[gm.pocketIdx];
        double phi0 = gm.hasAim ? std::atan2(gm.aimY - gm.ty, gm.aimX - gm.tx)
                                : std::atan2(pk.y - gm.ty, pk.x - gm.tx);
        double pw[3] = {
            clampd(gm.power, 0.28, 0.86),
            clampd(gm.power * 0.80, 0.26, 0.80),
            clampd(gm.power * 1.16 + 0.03, 0.34, 0.93)
        };
        for (int pi = 0; pi < 3; pi++) {
            if (ctx.elapsedMs() > calEndMs) break;
            double a = 0;
            if (calibrateLaunch(fsBase, ti, phi0, gm.angle, pw[pi], a, ctx)) {
                // dedup very close params already in list
                bool dup = false;
                for (const auto& c : cals) {
                    if (std::fabs(c.a - a) < 0.012 * PI / 180.0 && std::fabs(c.p - pw[pi]) < 0.035) { dup = true; break; }
                }
                if (!dup) cals.push_back({a, pw[pi], gm.geomScore, gm.cutDeg, gm.targetId, gm.pocketIdx});
            }
        }
    }

    // Evaluate calibrated shots via exact full simulation, best geometries first.
    std::sort(cals.begin(), cals.end(), [](const CalShot& x, const CalShot& y) {
        return x.geomScore > y.geomScore;
    });
    // interleave by power/index so early budget covers diverse targets, not just one target's 3 powers
    int nFull = 0;
    for (size_t i = 0; i < cals.size(); i++) {
        if (ctx.elapsedMs() > tEndMs) break;
        int ti = -1;
        for (int k = 0; k < fsBase.n; k++) if (fsBase.b[k].id == cals[i].targetId) { ti = k; break; }
        double widthDeg = 0;
        double centerA = cals[i].a;
        if (ti >= 0) centerA = findBasinCenter(fsBase, ti, cals[i].a, cals[i].p, widthDeg);
        // penalize narrow basins heavily (sensitive to integer-rounded input positions)
        double robust = (widthDeg < 0.11) ? -600.0 : (std::min(widthDeg, 1.5) * 520.0);
        FState fs = fsBase;
        fs.shoot(centerA, cals[i].p, 2600);
        ctx.sims++;
        if (fs.pottedN == 0) robust *= 0.2;
        considerSim(ctx, fs, centerA, cals[i].p, legalIds, cx, cy, placed, robust);
        nFull++;
    }
    (void)nFull;
}

void runSafetySearchAt(SearchCtx& ctx, FState& fsBase, const Game& posGame,
                       double cx, double cy, double tEndMs, bool placed) {
    Game tmp = posGame;
    auto targets = legalTargets(tmp);
    if (targets.empty()) return;
    std::vector<int> legalIds;
    for (auto* t : targets) if (t) legalIds.push_back(t->id);
    // sort targets by distance from cue ascending
    std::vector<Ball*> ts = targets;
    std::sort(ts.begin(), ts.end(), [&](Ball* a, Ball* b) {
        double da = std::hypot(a->x - cx, a->y - cy), db = std::hypot(b->x - cx, b->y - cy);
        return da < db;
    });
    const double offDeg[] = {-14.0, -8.0, -4.0, 0.0, 4.0, 8.0, 14.0};
    const double pows[] = {0.28, 0.38, 0.50};
    const double R = posGame.R;
    int tUsed = 0;
    for (Ball* t : ts) {
        if (!t || !t->active) continue;
        if (tUsed++ >= 6 || ctx.elapsedMs() > tEndMs) break;
        double baseA = std::atan2(t->y - cy, t->x - cx);
        for (double od : offDeg) {
            for (double p : pows) {
                double a = baseA + od * PI / 180.0;
                FState fs = fsBase;
                fs.shoot(a, p, 2000);
                ctx.sims++;
                considerSim(ctx, fs, a, p, legalIds, cx, cy, placed);
                if (ctx.elapsedMs() > tEndMs) break;
            }
            if (ctx.elapsedMs() > tEndMs) break;
        }
        // bank kick attempts on this target
        const double reflX1 = 2 * (TABLE_X + R) - t->x;
        const double reflX2 = 2 * (TABLE_X + TABLE_W - R) - t->x;
        const double reflY1 = 2 * (TABLE_Y + R) - t->y;
        const double reflY2 = 2 * (TABLE_Y + TABLE_H - R) - t->y;
        const double mxs[4] = {reflX1, reflX2, t->x, t->x};
        const double mys[4] = {t->y, t->y, reflY1, reflY2};
        for (int k = 0; k < 4; k++) {
            if (ctx.elapsedMs() > tEndMs) break;
            double ka = std::atan2(mys[k] - cy, mxs[k] - cx);
            for (double od = -2.0; od <= 2.01; od += 1.0) {
                for (double p : {0.46, 0.62}) {
                    double a = ka + od * PI / 180.0;
                    FState fs = fsBase;
                    fs.shoot(a, p, 2200);
                    ctx.sims++;
                    considerSim(ctx, fs, a, p, legalIds, cx, cy, placed);
                }
            }
        }
    }
    // wide fallback sweep if still no clean shot found
    if (ctx.bestScore < -5e5 && ctx.elapsedMs() < tEndMs + 10.0) {
        for (int k = 0; k < 90; k++) {
            if (ctx.elapsedMs() > tEndMs + 15.0) break;
            double a = (k * 4.0) * PI / 180.0;
            for (double p : {0.35, 0.52}) {
                FState fs = fsBase;
                fs.shoot(a, p, 2000);
                ctx.sims++;
                considerSim(ctx, fs, a, p, legalIds, cx, cy, placed);
            }
        }
    }
}

bool isPlacementValid(const Game& g, double x, double y) {
    const double R = g.R;
    if (x < TABLE_X + R + 1 || x > TABLE_X + TABLE_W - R - 1 ||
        y < TABLE_Y + R + 1 || y > TABLE_Y + TABLE_H - R - 1) return false;
    for (const auto& b : g.balls) {
        if (!b.active || b.id == 0) continue;
        if (std::hypot(b.x - x, b.y - y) < 2 * R + 1.0) return false;
    }
    for (int k = 0; k < 6; k++) {
        double pm = POCKET_R * (POCKETS[k].corner ? POCKET_CORNER : POCKET_SIDE);
        if (std::hypot(POCKETS[k].x - x, POCKETS[k].y - y) < pm * 1.05) return false;
    }
    return true;
}

void moveCueInGame(Game& g, double x, double y) {
    for (auto& b : g.balls) {
        if (b.id == 0) { b.x = x; b.y = y; b.vx = b.vy = 0; b.active = true; return; }
    }
    Ball b; b.id = 0; b.num = 0; b.type = CUE; b.x = x; b.y = y; b.active = true;
    g.balls.push_back(b);
}

} // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static thread_local std::string out;
    SearchCtx ctx;
    ctx.t0 = std::chrono::steady_clock::now();
    ctx.budgetMs = 26.0;

    State st = parseState(stateJson);
    JParser jp(stateJson);
    JVal root = jp.parse();
    GMode gm = detectMode(st);
    ctx.gm = gm;
    ctx.myIdx = st.current;

    Game base = baseGame(st, root, gm, root["physics"]);
    if (base.cueBall() == nullptr) {
        double cx = st.cue.size() == 2 ? st.cue[0] : TABLE_X + TABLE_W * 0.22;
        double cy = st.cue.size() == 2 ? st.cue[1] : TABLE_Y + TABLE_H * 0.5;
        moveCueInGame(base, cx, cy);
    } else if (!st.inHand && st.cue.size() == 2) {
        moveCueInGame(base, st.cue[0], st.cue[1]);
    }

    if (gm == GM_8) {
        bool onlyEight = false;
        int myGroup = inferGroup8(st, base, onlyEight);
        if (myGroup >= 0) {
            base.players[ctx.myIdx].group = myGroup;
            base.players[1 - ctx.myIdx].group = 1 - myGroup;
        } else {
            // fallback: group with fewer active balls (or from players array strings)
            int sLeft = countGroupActive(base, 0), tLeft = countGroupActive(base, 1);
            if (!st.openTable && sLeft != tLeft && sLeft == 0) {
                base.players[ctx.myIdx].group = 0; base.players[1 - ctx.myIdx].group = 1;
            } else if (!st.openTable && tLeft == 0 && sLeft > 0) {
                base.players[ctx.myIdx].group = 1; base.players[1 - ctx.myIdx].group = 0;
            }
        }
    }
    ctx.base = base;
    ctx.fsTemplate.fromGame(base);
    ctx.fsTemplate.friction = root["physics"]["friction"].n(FRICTION);
    ctx.fsTemplate.cushion = root["physics"]["cushion"].n(CUSHION);
    ctx.fsTemplate.ballE = root["physics"]["ballE"].n(BALL_E);
    ctx.fsTemplate.capture = root["physics"]["capture"].n(CAPTURE);

    bool inHand = st.inHand || st.phase == "place" || st.phase == "inhand";

    if (inHand) {
        std::vector<std::pair<double, double>> positions;
        for (const auto& ci : st.cands) {
            if (ci.cueX != 0 || ci.cueY != 0) {
                if (isPlacementValid(base, ci.cueX, ci.cueY))
                    positions.push_back({ci.cueX, ci.cueY});
            }
        }
        std::vector<std::pair<double, double>> scored;
        std::vector<double> scores;
        double R = base.R;
        for (double x = TABLE_X + R + 8; x <= TABLE_X + TABLE_W - R - 8; x += 68.0) {
            for (double y = TABLE_Y + R + 8; y <= TABLE_Y + TABLE_H - R - 8; y += 62.0) {
                if (isPlacementValid(base, x, y)) scored.push_back({x, y});
            }
        }
        for (auto& p : positions) { scored.push_back(p); }
        std::vector<std::pair<double, int>> ranked;
        for (size_t i = 0; i < scored.size(); i++) {
            Game tg = base;
            moveCueInGame(tg, scored[i].first, scored[i].second);
            TurnEval te = evalCurrentTurn(tg, gm);
            ranked.push_back({te.val, (int)i});
        }
        std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        int maxPlace = std::min((int)ranked.size(), 14);
        if (maxPlace > 0) {
            for (int pi = 0; pi < maxPlace; pi++) {
                double subEnd = 24.0 * (pi + 1.0) / maxPlace * 0.92;
                auto p = scored[ranked[pi].second];
                Game posG = base;
                moveCueInGame(posG, p.first, p.second);
                FState fsP = ctx.fsTemplate;
                for (int i = 0; i < fsP.n; i++) if (fsP.b[i].id == 0) { fsP.b[i].x = p.first; fsP.b[i].y = p.second; fsP.b[i].active = true; }
                runPotSearchAt(ctx, fsP, posG, p.first, p.second, subEnd, true, 20);
            }
            if (ctx.bestScore < 1000) {
                for (int pi = 0; pi < std::min(maxPlace, 5); pi++) {
                    auto p = scored[ranked[pi].second];
                    Game posG = base;
                    moveCueInGame(posG, p.first, p.second);
                    FState fsP = ctx.fsTemplate;
                    for (int i = 0; i < fsP.n; i++) if (fsP.b[i].id == 0) { fsP.b[i].x = p.first; fsP.b[i].y = p.second; fsP.b[i].active = true; }
                    runSafetySearchAt(ctx, fsP, posG, p.first, p.second, ctx.budgetMs * 0.95, true);
                    if (ctx.bestScore > -5e5) break;
                }
            }
        }
    } else {
        double cx = base.cueBall() ? base.cueBall()->x : st.cue[0];
        double cy = base.cueBall() ? base.cueBall()->y : st.cue[1];
        if (st.breakShot) {
            const Ball* apex = nullptr;
            for (const auto& b : base.balls)
                if (b.active && b.id != 0 && b.x > TABLE_X + TABLE_W * 0.5) { apex = &b; break; }
            double baseA = apex ? std::atan2(apex->y - cy, apex->x - cx) : 0.0;
            const double offs[] = {-2.2, -1.4, -0.8, -0.35, 0.0, 0.35, 0.8, 1.4, 2.2};
            const double pows[] = {0.82, 0.90, 0.96, 1.0};
            Game tmp = base;
            std::vector<int> legalIds;
            for (auto* t : legalTargets(tmp)) if (t) legalIds.push_back(t->id);
            // for break, any non-8 (or lowest) first contact; legalIds from legalTargets on break returns all non-8 for 8ball
            if (gm == GM_8 && !legalIds.empty()) {}
            for (double od : offs) {
                for (double p : pows) {
                    if (ctx.elapsedMs() > ctx.budgetMs * 0.85) break;
                    double a = baseA + od * PI / 180.0;
                    FState fs = ctx.fsTemplate;
                    fs.shoot(a, p, 2800);
                    ctx.sims++;
                    considerSim(ctx, fs, a, p, legalIds, cx, cy, false);
                }
            }
        } else {
            runPotSearchAt(ctx, ctx.fsTemplate, base, cx, cy, ctx.budgetMs * 0.74, false, 40);
            // refine around best pot angle/power if we found a scoring shot
            if (ctx.bestScore > 1000 && ctx.elapsedMs() < ctx.budgetMs * 0.80) {
                Game tmp = base;
                std::vector<int> legalIds;
                for (auto* t : legalTargets(tmp)) if (t) legalIds.push_back(t->id);
                double ba = ctx.bestAngle, bp = ctx.bestPower;
                const double ao[] = {-0.18, -0.08, 0.08, 0.18};
                for (double d : ao) {
                    for (double dp : {-0.05, 0.05}) {
                        if (ctx.elapsedMs() > ctx.budgetMs * 0.82) break;
                        double a = ba + d * PI / 180.0, p = clampd(bp + dp, 0.2, 0.95);
                        FState fs = ctx.fsTemplate;
                        fs.shoot(a, p, 2400);
                        ctx.sims++;
                        considerSim(ctx, fs, a, p, legalIds, cx, cy, false);
                    }
                }
            }
            runSafetySearchAt(ctx, ctx.fsTemplate, base, cx, cy, ctx.budgetMs * 0.95, false);
        }
    }

#ifdef YG_DEBUG
    {
        Game gcheck = ctx.base;
        FState fs = ctx.fsTemplate;
        fs.shoot(ctx.bestAngle, ctx.bestPower, 2600);
        Game after = ctx.base;
        fs.writeToGame(after);
        ShotResult sr = resolveShot(after);
        FILE* f = fopen("pred_log.txt", "ab");
        if (f) {
            fprintf(f, "%s ang=%.4f pow=%.2f predPot=%d predCuePot=%d predFoul=%d(%s) score=%.1f sims=%ld\n",
                    st.game.c_str(), ctx.bestAngle * 180.0 / PI, ctx.bestPower * 100.0,
                    sr.pottedCount, (int)sr.foul, (int)sr.foul, sr.foulReason.c_str(), ctx.bestScore, ctx.sims);
            fclose(f);
        }
    }
#endif
    double deg = ctx.bestAngle * 180.0 / PI;
    double pct = ctx.bestPower * 100.0;
    char buf[256];
    if (ctx.bestCueX >= 0) {
        snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.2f,\"cueX\":%.2f,\"cueY\":%.2f,\"reason\":\"free\"}",
                 deg, pct, ctx.bestCueX, ctx.bestCueY);
    } else if (ctx.bestScore < -1e17) {
        if (!st.cands.empty()) {
            snprintf(buf, sizeof buf, "{\"id\":\"%s\"}", st.cands[0].id.c_str());
        } else {
            snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":40}", deg);
        }
    } else {
        snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.2f,\"reason\":\"sim\"}", deg, pct);
    }
    out = buf;
    return out.c_str();
}
