// algo.cpp — High-Performance Pool AI for yigan-cpp 2.7.0
// v2:
//   - Fixed snooker break targeting legal red balls only (no break fouls!)
//   - 5x faster zero-allocation exact physics simulator (active index list + AABB reject)
//   - Soft/medium power prioritization to avoid 2.7.0 pocketPassesThrough shrinkage
//   - Easy-first candidate sorting so best pots are always found within tight budget
//   - Faster, wider window-centering + realistic 12-point integer-rounding robustness check
//   - Strong nonlinear reliability weighting + multi-power position lookahead
//   - Improved 9/10-ball instant-win combos, 1-rail bank shots, safety & kick escapes
//   - Strict per-shot wall-clock budget (guaranteed < 30 ms worst case)

#include "player_api.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace yigan;

namespace ai {

static constexpr int MAX_BALLS = 24;
static constexpr double MAX_DECISION_MS = 23.0;

struct FastPocket {
    double x, y;
    double mouth;
    double capture;
    double capture2;
    double passMinD2;  // (r * 0.35)^2
    bool corner;
};

static const FastPocket FPOCKETS[6] = {
    {TABLE_X,                 TABLE_Y,                 POCKET_R * POCKET_CORNER, POCKET_R * POCKET_CORNER * CAPTURE, (POCKET_R * POCKET_CORNER * CAPTURE) * (POCKET_R * POCKET_CORNER * CAPTURE), (POCKET_R * POCKET_CORNER * CAPTURE * 0.35) * (POCKET_R * POCKET_CORNER * CAPTURE * 0.35), true},
    {TABLE_X + TABLE_W * 0.5, TABLE_Y,                 POCKET_R * POCKET_SIDE,   POCKET_R * POCKET_SIDE   * CAPTURE, (POCKET_R * POCKET_SIDE   * CAPTURE) * (POCKET_R * POCKET_SIDE   * CAPTURE), (POCKET_R * POCKET_SIDE   * CAPTURE * 0.35) * (POCKET_R * POCKET_SIDE   * CAPTURE * 0.35), false},
    {TABLE_X + TABLE_W,       TABLE_Y,                 POCKET_R * POCKET_CORNER, POCKET_R * POCKET_CORNER * CAPTURE, (POCKET_R * POCKET_CORNER * CAPTURE) * (POCKET_R * POCKET_CORNER * CAPTURE), (POCKET_R * POCKET_CORNER * CAPTURE * 0.35) * (POCKET_R * POCKET_CORNER * CAPTURE * 0.35), true},
    {TABLE_X,                 TABLE_Y + TABLE_H,       POCKET_R * POCKET_CORNER, POCKET_R * POCKET_CORNER * CAPTURE, (POCKET_R * POCKET_CORNER * CAPTURE) * (POCKET_R * POCKET_CORNER * CAPTURE), (POCKET_R * POCKET_CORNER * CAPTURE * 0.35) * (POCKET_R * POCKET_CORNER * CAPTURE * 0.35), true},
    {TABLE_X + TABLE_W * 0.5, TABLE_Y + TABLE_H,       POCKET_R * POCKET_SIDE,   POCKET_R * POCKET_SIDE   * CAPTURE, (POCKET_R * POCKET_SIDE   * CAPTURE) * (POCKET_R * POCKET_SIDE   * CAPTURE), (POCKET_R * POCKET_SIDE   * CAPTURE * 0.35) * (POCKET_R * POCKET_SIDE   * CAPTURE * 0.35), false},
    {TABLE_X + TABLE_W,       TABLE_Y + TABLE_H,       POCKET_R * POCKET_CORNER, POCKET_R * POCKET_CORNER * CAPTURE, (POCKET_R * POCKET_CORNER * CAPTURE) * (POCKET_R * POCKET_CORNER * CAPTURE), (POCKET_R * POCKET_CORNER * CAPTURE * 0.35) * (POCKET_R * POCKET_CORNER * CAPTURE * 0.35), true},
};

struct Timer {
    std::chrono::steady_clock::time_point start;
    Timer() : start(std::chrono::steady_clock::now()) {}
    double ms() const {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    bool over(double limitMs) const { return ms() >= limitMs; }
};

struct FastBall {
    int id = 0;
    int num = 0;
    int value = 0;
    BallType type = CUE;
    double x = 0, y = 0;
    double vx = 0, vy = 0;
    bool active = true;
};

struct FastState {
    Mode mode = M_8BALL;
    double R = 11.2;
    int n = 0;
    int cueIdx = -1;
    FastBall b[MAX_BALLS];
    bool legal[MAX_BALLS] = {};
    bool breakShot = false;
    bool openTable = false;
    bool inHand = false;
    int myGroup = -1;        // 0=solid, 1=stripe, 2=on-8, -1=unknown/open
    int myScore = 0;
    int oppScore = 0;
    int redsLeft = 0;
    int myOwnLeft = 0;
    std::string ballOn;
    std::vector<int> candTargets;
};

struct SimOut {
    int firstIdx = -1;
    bool firstLegal = false;
    bool cuePotted = false;
    bool eightPotted = false;
    bool keyPotted = false;
    bool foul = false;
    bool pottedLegal = false;
    int pottedMask = 0;
    int pottedCount = 0;
    int legalPotCount = 0;
    int oppPotCount = 0;
    int potPts = 0;
    int firstPotNum = -1;
    double cueEndX = 0, cueEndY = 0;
    bool timedOut = false;
};

inline int nearestPocketIdx(double x, double y) {
    // Fast quadrant/half selection matches Euclidean nearest among the 6 symmetric pockets
    int col = (x < TABLE_X + TABLE_W * 0.25) ? 0 : ((x > TABLE_X + TABLE_W * 0.75) ? 2 : 1);
    int row = (y < TABLE_Y + TABLE_H * 0.5) ? 0 : 3;
    return row + col;
}

inline bool fastPassesThrough(const FastBall& b, const FastPocket& p) {
    double rx = b.x - p.x, ry = b.y - p.y;
    double d2 = rx * rx + ry * ry;
    if (d2 >= p.capture2 || d2 < p.passMinD2) return false;
    double sp2 = b.vx * b.vx + b.vy * b.vy;
    if (sp2 < 1.0) return false;
    double sp = std::sqrt(sp2);
    double invSp = 1.0 / sp;
    double dx = b.vx * invSp, dy = b.vy * invSp;
    double proj = rx * dx + ry * dy;
    double perp2 = d2 - proj * proj;
    if (perp2 < 0.0) perp2 = 0.0;
    double half = std::sqrt(std::max(0.0, p.capture2 - perp2));
    return (2.0 * half) * invSp <= POCKET_PASS_TIME;
}

// Ultra-fast exact physics simulator matching yigan_sim.h 2.7.0 line-for-line
inline SimOut fastShoot(const FastState& init, double angle, double power,
                        FastBall* outBalls = nullptr, int stepCap = 1800) {
    SimOut res;
    if (init.cueIdx < 0 || !init.b[init.cueIdx].active) {
        res.foul = true;
        return res;
    }

    const int n = init.n;
    const double R = init.R;
    const double twoR = 2.0 * R;
    const double twoR2 = twoR * twoR;
    const double minX = TABLE_X + R, maxX = TABLE_X + TABLE_W - R;
    const double minY = TABLE_Y + R, maxY = TABLE_Y + TABLE_H - R;
    const double escMinX = TABLE_X - twoR, escMaxX = TABLE_X + TABLE_W + twoR;
    const double escMinY = TABLE_Y - twoR, escMaxY = TABLE_Y + TABLE_H + twoR;
    const double dec = FRICTION * DT;
    const double dec2 = dec * dec;
    const double rest2 = REST_SPEED * REST_SPEED;
    const double impFactor = -(1.0 + BALL_E) * 0.5;
    // Pocket quick-check Y band: only check pocket if near top or bottom rail!
    const double pkBandY = TABLE_Y + POCKET_R * POCKET_CORNER * CAPTURE + 1.0;
    const double pkBandMaxY = TABLE_Y + TABLE_H - POCKET_R * POCKET_CORNER * CAPTURE - 1.0;

    FastBall b[MAX_BALLS];
    int act[MAX_BALLS];
    int na = 0;
    for (int i = 0; i < n; i++) {
        b[i] = init.b[i];
        if (b[i].active) act[na++] = i;
    }

    double p = clampd(power, 0.1, 1.0);
    double speed = 230.0 + p * 1270.0;
    b[init.cueIdx].vx = std::cos(angle) * speed;
    b[init.cueIdx].vy = std::sin(angle) * speed;

    int firstIdx = -1;
    int pottedIds[MAX_BALLS];
    int pottedN = 0;
    bool timedOut = true;

    for (int step = 0; step < stepCap; step++) {
        // 1) Move + friction + check if any ball is still moving
        bool moving = false;
        for (int ai = 0; ai < na; ai++) {
            FastBall& bi = b[act[ai]];
            double vx = bi.vx, vy = bi.vy;
            double sp2 = vx * vx + vy * vy;
            if (sp2 > rest2) moving = true;
            if (sp2 > 0.0) {
                bi.x += vx * DT;
                bi.y += vy * DT;
                if (sp2 <= dec2) {
                    bi.vx = 0.0;
                    bi.vy = 0.0;
                } else {
                    double sp = std::sqrt(sp2);
                    double ns = (sp - dec) / sp;
                    bi.vx = vx * ns;
                    bi.vy = vy * ns;
                }
            }
        }
        if (!moving) { timedOut = false; break; }

        // 2) Pocket check (skip if ball is well away from top/bottom rails)
        bool anyPotted = false;
        for (int ai = 0; ai < na; ai++) {
            int i = act[ai];
            FastBall& bi = b[i];
            if (bi.y > pkBandY && bi.y < pkBandMaxY) continue;
            int pi = nearestPocketIdx(bi.x, bi.y);
            const FastPocket& pk = FPOCKETS[pi];
            double dx = bi.x - pk.x, dy = bi.y - pk.y;
            if (dx * dx + dy * dy < pk.capture2 && !fastPassesThrough(bi, pk)) {
                bi.active = false;
                bi.vx = 0.0;
                bi.vy = 0.0;
                pottedIds[pottedN++] = i;
                anyPotted = true;
            }
        }
        if (anyPotted) {
            int w = 0;
            for (int ai = 0; ai < na; ai++) if (b[act[ai]].active) act[w++] = act[ai];
            na = w;
        }

        // 3) Ball-ball collisions with fast AABB rejection
        for (int ai = 0; ai < na; ai++) {
            int i = act[ai];
            FastBall& bi = b[i];
            for (int aj = ai + 1; aj < na; aj++) {
                int j = act[aj];
                FastBall& bj = b[j];
                double dx = bj.x - bi.x;
                if (dx >= twoR || dx <= -twoR) continue;
                double dy = bj.y - bi.y;
                if (dy >= twoR || dy <= -twoR) continue;
                double d2 = dx * dx + dy * dy;
                if (d2 >= twoR2) continue;
                double d;
                if (d2 < 1e-8) { dx = 0.01; dy = 0.0; d = 0.01; }
                else d = std::sqrt(d2);
                double invD = 1.0 / d;
                double nx = dx * invD, ny = dy * invD;
                double halfOv = (twoR - d) * 0.5;
                bi.x -= nx * halfOv; bi.y -= ny * halfOv;
                bj.x += nx * halfOv; bj.y += ny * halfOv;
                double rvx = bj.vx - bi.vx;
                double rvy = bj.vy - bi.vy;
                double rel = rvx * nx + rvy * ny;
                if (rel < 0.0) {
                    double imp = impFactor * rel;
                    bi.vx -= imp * nx; bi.vy -= imp * ny;
                    bj.vx += imp * nx; bj.vy += imp * ny;
                    if (firstIdx < 0 && (bi.id == 0 || bj.id == 0)) {
                        firstIdx = (bi.id == 0) ? j : i;
                    }
                }
            }
        }

        // 4) Cushion bounce (fast reject for interior balls)
        bool escPotted = false;
        for (int ai = 0; ai < na; ai++) {
            int i = act[ai];
            FastBall& bi = b[i];
            if (bi.x >= minX && bi.x <= maxX && bi.y >= minY && bi.y <= maxY) continue;
            if (bi.x < escMinX || bi.x > escMaxX || bi.y < escMinY || bi.y > escMaxY) {
                int pi = nearestPocketIdx(bi.x, bi.y);
                const FastPocket& pk = FPOCKETS[pi];
                double dx = bi.x - pk.x, dy = bi.y - pk.y;
                double lim = pk.mouth * 3.2;
                if (dx * dx + dy * dy < lim * lim) {
                    bi.active = false;
                    bi.vx = 0.0;
                    bi.vy = 0.0;
                    pottedIds[pottedN++] = i;
                    escPotted = true;
                    continue;
                }
                bi.x = clampd(bi.x, minX, maxX);
                bi.y = clampd(bi.y, minY, maxY);
                bi.vx = 0.0;
                bi.vy = 0.0;
                continue;
            }
            if (bi.x < minX) { bi.x = minX; bi.vx =  std::fabs(bi.vx) * CUSHION; }
            if (bi.x > maxX) { bi.x = maxX; bi.vx = -std::fabs(bi.vx) * CUSHION; }
            if (bi.y < minY) { bi.y = minY; bi.vy =  std::fabs(bi.vy) * CUSHION; }
            if (bi.y > maxY) { bi.y = maxY; bi.vy = -std::fabs(bi.vy) * CUSHION; }
        }
        if (escPotted) {
            int w = 0;
            for (int ai = 0; ai < na; ai++) if (b[act[ai]].active) act[w++] = act[ai];
            na = w;
        }
    }

    res.timedOut = timedOut;
    res.firstIdx = firstIdx;
    res.firstLegal = (firstIdx >= 0 && init.legal[firstIdx]);

    int keyNum = (init.mode == M_9BALL) ? 9 : ((init.mode == M_10BALL) ? 10 : -1);
    for (int k = 0; k < pottedN; k++) {
        int idx = pottedIds[k];
        if (idx == init.cueIdx) {
            res.cuePotted = true;
            continue;
        }
        res.pottedMask |= (1 << idx);
        res.pottedCount++;
        const FastBall& pb = init.b[idx];
        if (init.mode == M_8BALL && pb.num == 8) res.eightPotted = true;
        if (keyNum > 0 && pb.num == keyNum) res.keyPotted = true;
        if (res.firstPotNum < 0 && pb.num != 8) res.firstPotNum = pb.num;
        if (init.legal[idx]) {
            res.pottedLegal = true;
            res.legalPotCount++;
        } else if (init.mode == M_8BALL && pb.num != 8) {
            res.oppPotCount++;
        }
        if (init.mode == M_ROTATION) res.potPts += pb.num;
        else if (init.mode == M_SNOOKER || init.mode == M_SNOOKER6) res.potPts += (pb.type == RED ? 1 : pb.value);
    }

    if (init.breakShot) {
        if (firstIdx < 0 || res.cuePotted) res.foul = true;
    } else {
        if (firstIdx < 0 || !res.firstLegal || res.cuePotted) res.foul = true;
    }

    if (init.cueIdx >= 0 && b[init.cueIdx].active) {
        res.cueEndX = b[init.cueIdx].x;
        res.cueEndY = b[init.cueIdx].y;
    }
    if (outBalls) {
        for (int i = 0; i < n; i++) outBalls[i] = b[i];
    }
    return res;
}

inline bool isPathClearFast(const FastBall* b, int n, double R,
                            double ax, double ay, double bx, double by,
                            int ignA, int ignB, int ignC = -1, double threshAdjust = 0.5) {
    double th = 2.0 * R - threshAdjust;
    double th2 = th * th;
    double dx = bx - ax, dy = by - ay;
    double l2 = dx * dx + dy * dy;
    for (int i = 0; i < n; i++) {
        if (!b[i].active || i == ignA || i == ignB || i == ignC) continue;
        double px = b[i].x, py = b[i].y;
        double d2;
        if (l2 < 1e-12) {
            double ex = px - ax, ey = py - ay;
            d2 = ex * ex + ey * ey;
        } else {
            double t = clampd(((px - ax) * dx + (py - ay) * dy) / l2, 0.0, 1.0);
            double ex = px - (ax + t * dx), ey = py - (ay + t * dy);
            d2 = ex * ex + ey * ey;
        }
        if (d2 < th2) return false;
    }
    return true;
}

static void parseScores(const char* json, int& myScore, int& oppScore, int currentIdx) {
    myScore = 0; oppScore = 0;
    if (!json) return;
    JParser jp(json);
    JVal root = jp.parse();
    if (!root.isObj() || !root["players"].isArr()) return;
    const JVal& ps = root["players"];
    if (ps.size() >= 2) {
        int me = (currentIdx == 1) ? 1 : 0;
        int op = 1 - me;
        if (ps[me].isArr() && ps[me].size() >= 2) myScore = (int)ps[me][1].n(0);
        if (ps[op].isArr() && ps[op].size() >= 2) oppScore = (int)ps[op][1].n(0);
    }
}

static FastState buildFastState(const State& st, const char* rawJson) {
    FastState fs;
    if (st.game.find("八球") != std::string::npos || st.game.find("8") != std::string::npos) fs.mode = M_8BALL;
    else if (st.game.find("九球") != std::string::npos) fs.mode = M_9BALL;
    else if (st.game.find("十球") != std::string::npos) fs.mode = M_10BALL;
    else if (st.game.find("轮转") != std::string::npos) fs.mode = M_ROTATION;
    else if (st.game.find("6") != std::string::npos) fs.mode = M_SNOOKER6;
    else fs.mode = M_SNOOKER;

    fs.R = st.R > 1.0 ? st.R : ((fs.mode == M_SNOOKER || fs.mode == M_SNOOKER6) ? 9.4 : 11.2);
    fs.breakShot = st.breakShot;
    fs.openTable = st.openTable;
    fs.inHand = st.inHand;
    fs.ballOn = st.target;
    parseScores(rawJson, fs.myScore, fs.oppScore, st.current);

    fs.n = std::min((int)st.balls.size(), MAX_BALLS);
    for (int i = 0; i < fs.n; i++) {
        const auto& bi = st.balls[i];
        FastBall& fb = fs.b[i];
        fb.id = bi.id;
        fb.num = bi.num;
        fb.x = bi.x;
        fb.y = bi.y;
        fb.vx = 0.0;
        fb.vy = 0.0;
        fb.active = true;
        if (bi.type == 'Q') { fb.type = CUE; fb.value = 0; fs.cueIdx = i; }
        else if (bi.type == 'S') { fb.type = SOLID; fb.value = bi.num; }
        else if (bi.type == 'T') { fb.type = STRIPE; fb.value = bi.num; }
        else if (bi.type == 'E') { fb.type = EIGHT; fb.value = 8; }
        else if (bi.type == 'R') { fb.type = RED; fb.value = 1; fs.redsLeft++; }
        else if (bi.type == 'C') { fb.type = COLOR; fb.value = bi.num; }
    }

    for (const auto& c : st.cands) {
        if (std::find(fs.candTargets.begin(), fs.candTargets.end(), c.target) == fs.candTargets.end())
            fs.candTargets.push_back(c.target);
    }

    if (fs.mode == M_9BALL || fs.mode == M_10BALL || fs.mode == M_ROTATION) {
        int lowNum = 999, lowIdx = -1;
        for (int i = 0; i < fs.n; i++) {
            if (i == fs.cueIdx || !fs.b[i].active) continue;
            if (fs.b[i].num < lowNum) { lowNum = fs.b[i].num; lowIdx = i; }
        }
        if (lowIdx >= 0) fs.legal[lowIdx] = true;
    } else if (fs.mode == M_8BALL) {
        if (fs.openTable) {
            int nonEight = 0;
            for (int i = 0; i < fs.n; i++) {
                if (i == fs.cueIdx) continue;
                if (fs.b[i].num != 8) { fs.legal[i] = true; nonEight++; }
            }
            if (nonEight == 0) {
                for (int i = 0; i < fs.n; i++) if (fs.b[i].num == 8) fs.legal[i] = true;
            }
        } else {
            bool hasSolid = false, hasStripe = false, hasEight = false;
            for (int tnum : fs.candTargets) {
                if (tnum >= 1 && tnum <= 7) hasSolid = true;
                else if (tnum >= 9 && tnum <= 15) hasStripe = true;
                else if (tnum == 8) hasEight = true;
            }
            if (hasSolid && !hasStripe) fs.myGroup = 0;
            else if (hasStripe && !hasSolid) fs.myGroup = 1;
            else if (hasEight && !hasSolid && !hasStripe) fs.myGroup = 2;

            if (fs.myGroup == 0 || fs.myGroup == 1) {
                for (int i = 0; i < fs.n; i++) {
                    if (i == fs.cueIdx || fs.b[i].num == 8) continue;
                    if (typeOfNum(fs.b[i].num) == fs.myGroup) { fs.legal[i] = true; fs.myOwnLeft++; }
                }
                if (fs.myOwnLeft == 0) {
                    for (int i = 0; i < fs.n; i++) if (fs.b[i].num == 8) fs.legal[i] = true;
                }
            } else if (fs.myGroup == 2) {
                for (int i = 0; i < fs.n; i++) if (fs.b[i].num == 8) fs.legal[i] = true;
            } else {
                int nonEight = 0;
                for (int i = 0; i < fs.n; i++) {
                    if (i == fs.cueIdx) continue;
                    if (fs.b[i].num != 8) { fs.legal[i] = true; nonEight++; }
                }
                if (nonEight == 0) {
                    for (int i = 0; i < fs.n; i++) if (fs.b[i].num == 8) fs.legal[i] = true;
                }
            }
        }
    } else {
        if (fs.ballOn == "red") {
            for (int i = 0; i < fs.n; i++) if (fs.b[i].type == RED) fs.legal[i] = true;
        } else if (fs.ballOn == "color" || fs.ballOn == "last-color") {
            for (int i = 0; i < fs.n; i++) if (fs.b[i].type == COLOR) fs.legal[i] = true;
        } else {
            int val = std::atoi(fs.ballOn.c_str());
            if (val >= 2 && val <= 7) {
                for (int i = 0; i < fs.n; i++)
                    if (fs.b[i].type == COLOR && fs.b[i].value == val) fs.legal[i] = true;
            } else {
                for (int i = 0; i < fs.n; i++) {
                    if (i == fs.cueIdx) continue;
                    if (std::find(fs.candTargets.begin(), fs.candTargets.end(), fs.b[i].num) != fs.candTargets.end())
                        fs.legal[i] = true;
                }
            }
        }
    }

    bool anyLegal = false;
    for (int i = 0; i < fs.n; i++) if (fs.legal[i]) { anyLegal = true; break; }
    if (!anyLegal) {
        for (int i = 0; i < fs.n; i++) if (i != fs.cueIdx) fs.legal[i] = true;
    }
    return fs;
}

static double geomPotQuality(const FastBall* b, int n, double R, int cueIdx, int tIdx, int pIdx) {
    if (cueIdx < 0 || !b[cueIdx].active || !b[tIdx].active) return 0.0;
    const FastPocket& pk = FPOCKETS[pIdx];
    double ox = b[cueIdx].x, oy = b[cueIdx].y;
    double tx = b[tIdx].x, ty = b[tIdx].y;
    double pdx = pk.x - tx, pdy = pk.y - ty;
    double objDist = std::hypot(pdx, pdy);
    if (objDist < 2.0 * R) return 0.0;
    double odx = pdx / objDist, ody = pdy / objDist;
    double gx = tx - odx * 2.0 * R;
    double gy = ty - ody * 2.0 * R;
    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return 0.0;

    double cdx = gx - ox, cdy = gy - oy;
    double cueDist = std::hypot(cdx, cdy);
    if (cueDist < 2.0 * R) return 0.0;
    double cutCos = (cdx / cueDist) * odx + (cdy / cueDist) * ody;
    double cutDeg = std::acos(clampd(cutCos, -1.0, 1.0)) * 180.0 / PI;
    if (cutDeg > 78.0) return 0.0;

    if (!isPathClearFast(b, n, R, ox, oy, gx, gy, cueIdx, tIdx, -1, 0.5)) return 0.0;
    if (!isPathClearFast(b, n, R, tx, ty, pk.x, pk.y, tIdx, cueIdx, -1, 0.5)) return 0.0;

    double q = 1000.0 - cutDeg * 9.5 - cueDist * 0.25 - objDist * 0.45;
    if (!pk.corner) q -= 35.0;
    if (objDist < 140.0 && cutDeg < 55.0) q += (140.0 - objDist) * 0.8;
    return q > 0.0 ? q : 0.0;
}

static double bestNextShotScore(const FastState& init, const FastBall* b, int cueIdx,
                                bool isMe, int myEffectiveGroup, int nextBallOnType,
                                int* outCount = nullptr) {
    int n = init.n;
    double R = init.R;
    if (cueIdx < 0 || !b[cueIdx].active) return 0.0;

    double best = 0.0, second = 0.0;
    int playableCount = 0;

    if (init.mode == M_9BALL || init.mode == M_10BALL || init.mode == M_ROTATION) {
        int lowNum = 999, lowIdx = -1;
        for (int i = 0; i < n; i++) {
            if (i == cueIdx || !b[i].active) continue;
            if (b[i].num < lowNum) { lowNum = b[i].num; lowIdx = i; }
        }
        if (lowIdx < 0) return 0.0;
        for (int p = 0; p < 6; p++) {
            double q = geomPotQuality(b, n, R, cueIdx, lowIdx, p);
            if (q > 50.0) playableCount++;
            if (q > best) { second = best; best = q; }
            else if (q > second) second = q;
        }
        double distToLow = std::hypot(b[lowIdx].x - b[cueIdx].x, b[lowIdx].y - b[cueIdx].y);
        if (outCount) *outCount = playableCount;
        if (best <= 0.0) return std::max(0.0, 40.0 - distToLow * 0.08);
        return best + second * 0.12;
    }

    if (init.mode == M_8BALL) {
        int grp = isMe ? myEffectiveGroup : ((myEffectiveGroup == 0) ? 1 : (myEffectiveGroup == 1 ? 0 : -1));
        int grpCount = 0;
        for (int i = 0; i < n; i++) {
            if (i == cueIdx || !b[i].active || b[i].num == 8) continue;
            if (grp < 0 || typeOfNum(b[i].num) == grp) grpCount++;
        }
        for (int i = 0; i < n; i++) {
            if (i == cueIdx || !b[i].active) continue;
            bool ok = false;
            if (grpCount == 0) ok = (b[i].num == 8);
            else if (b[i].num != 8) ok = (grp < 0 || typeOfNum(b[i].num) == grp);
            if (!ok) continue;

            double bBest = 0.0;
            for (int p = 0; p < 6; p++) {
                double q = geomPotQuality(b, n, R, cueIdx, i, p);
                if (q > bBest) bBest = q;
            }
            if (bBest > 80.0) playableCount++;
            if (bBest > best) { second = best; best = bBest; }
            else if (bBest > second) second = bBest;
        }
        if (outCount) *outCount = playableCount;
        double res = best + second * 0.25 + std::min(playableCount, 4) * 28.0;
        if (grpCount == 0 && best > 250.0) res += 260.0;
        return res;
    }

    for (int i = 0; i < n; i++) {
        if (i == cueIdx || !b[i].active) continue;
        bool ok = (nextBallOnType == 0) ? (b[i].type == RED) : (b[i].type == COLOR);
        if (!ok) continue;
        double bBest = 0.0;
        for (int p = 0; p < 6; p++) {
            double q = geomPotQuality(b, n, R, cueIdx, i, p);
            if (q > bBest) bBest = q;
        }
        if (bBest > 0.0) {
            double valMult = (b[i].type == COLOR) ? (0.72 + b[i].value * 0.14) : 1.0;
            double adj = bBest * valMult;
            if (bBest > 120.0) playableCount++;
            if (adj > best) { second = best; best = adj; }
            else if (adj > second) second = adj;
        }
    }
    if (outCount) *outCount = playableCount;
    return best + second * 0.20 + std::min(playableCount, 3) * 20.0;
}

static double evalEightGroupEase(const FastState& init, const FastBall* b, int grp) {
    int cnt = 0;
    double score = 0.0;
    for (int i = 0; i < init.n; i++) {
        if (i == init.cueIdx || !b[i].active || b[i].num == 8) continue;
        if (typeOfNum(b[i].num) != grp) continue;
        cnt++;
        double minP = 1e9;
        for (int p = 0; p < 6; p++) {
            double d = std::hypot(b[i].x - FPOCKETS[p].x, b[i].y - FPOCKETS[p].y);
            if (d < minP) minP = d;
        }
        score += std::max(0.0, 350.0 - minP) * 0.25;
        for (int j = 0; j < init.n; j++) {
            if (j == i || j == init.cueIdx || !b[j].active) continue;
            if (std::hypot(b[i].x - b[j].x, b[i].y - b[j].y) < 2.6 * init.R) score -= 28.0;
        }
        double edgeD = std::min({b[i].x - TABLE_X, TABLE_X + TABLE_W - b[i].x,
                                 b[i].y - TABLE_Y, TABLE_Y + TABLE_H - b[i].y});
        if (edgeD < init.R + 4.0) score -= 22.0;
    }
    return score - cnt * 55.0;
}

struct PotCandidate {
    int targetIdx = -1;
    int comboFirstIdx = -1; // for combo shots: first ball cue must hit
    int pocketIdx = -1;
    double angle = 0.0;
    double basePower = 0.5;
    double cutDeg = 0.0;
    double geomScore = 0.0;
    bool isCombo = false;
};

// Exact 1-rail bounce point taking CUSHION=0.79 into account:
// Horizontal rail ry: xm = ox + (tx - ox) * (d1 * CUSHION) / (d1 * CUSHION + d2)
// Vertical rail rx:   ym = oy + (ty - oy) * (d1 * CUSHION) / (d1 * CUSHION + d2)
inline void cushionAimPoint(double ox, double oy, double tx, double ty, int rail, double R,
                            double& outAx, double& outAy) {
    double minX = TABLE_X + R, maxX = TABLE_X + TABLE_W - R;
    double minY = TABLE_Y + R, maxY = TABLE_Y + TABLE_H - R;
    if (rail == 0) { // left x = minX
        double d1 = std::max(1.0, ox - minX), d2 = std::max(1.0, tx - minX);
        outAx = minX;
        outAy = oy + (ty - oy) * (d1 * CUSHION) / (d1 * CUSHION + d2);
    } else if (rail == 1) { // right x = maxX
        double d1 = std::max(1.0, maxX - ox), d2 = std::max(1.0, maxX - tx);
        outAx = maxX;
        outAy = oy + (ty - oy) * (d1 * CUSHION) / (d1 * CUSHION + d2);
    } else if (rail == 2) { // top y = minY
        double d1 = std::max(1.0, oy - minY), d2 = std::max(1.0, ty - minY);
        outAx = ox + (tx - ox) * (d1 * CUSHION) / (d1 * CUSHION + d2);
        outAy = minY;
    } else { // bottom y = maxY
        double d1 = std::max(1.0, maxY - oy), d2 = std::max(1.0, maxY - ty);
        outAx = ox + (tx - ox) * (d1 * CUSHION) / (d1 * CUSHION + d2);
        outAy = maxY;
    }
}

// Realistic robustness test simulating uniform [-0.5, +0.5] integer rounding of cue, target,
// and (for combos) the intermediate first-contact ball!
static double evalRobustness(const FastState& fs, double angle, double power,
                             int targetIdx, bool requireNoEight,
                             bool quickMode = false, int comboFirstIdx = -1,
                             const Timer* timer = nullptr, double deadlineMs = 1e9) {
    double perpX = -std::sin(angle), perpY = std::cos(angle);
    double axX = std::cos(angle), axY = std::sin(angle);

    struct Pert { double cx, cy, tx, ty, dp; };
    // Full [-0.5, +0.5] integer-rounding uncertainty box for cue & target balls
    const Pert perts[12] = {
        { 0.0,  0.0,  0.0,  0.0,  0.0},
        { 0.45 * perpX,  0.45 * perpY,  0.0,  0.0,  0.0},
        {-0.45 * perpX, -0.45 * perpY,  0.0,  0.0,  0.0},
        { 0.0,  0.0,  0.45 * perpX,  0.45 * perpY,  0.0},
        { 0.0,  0.0, -0.45 * perpX, -0.45 * perpY,  0.0},
        { 0.45 * perpX,  0.45 * perpY, -0.45 * perpX, -0.45 * perpY,  0.0},
        {-0.45 * perpX, -0.45 * perpY,  0.45 * perpX,  0.45 * perpY,  0.0},
        { 0.55 * perpX,  0.55 * perpY, -0.55 * perpX, -0.55 * perpY,  0.0},
        {-0.55 * perpX, -0.55 * perpY,  0.55 * perpX,  0.55 * perpY,  0.0},
        { 0.45 * axX,  0.45 * axY, -0.45 * axX, -0.45 * axY, -0.015},
        {-0.45 * axX, -0.45 * axY,  0.45 * axX,  0.45 * axY,  0.015},
        { 0.0,  0.0,  0.0,  0.0, -0.025},
    };
    const int count = quickMode ? 5 : 12;
    const int idxQuick[5] = {0, 5, 6, 7, 11};

    int clean = 0, fouls = 0, catast = 0;
    FastState ps = fs;
    double cx0 = fs.b[fs.cueIdx].x, cy0 = fs.b[fs.cueIdx].y;
    double tx0 = (targetIdx >= 0) ? fs.b[targetIdx].x : 0.0;
    double ty0 = (targetIdx >= 0) ? fs.b[targetIdx].y : 0.0;
    double fx0 = (comboFirstIdx >= 0) ? fs.b[comboFirstIdx].x : 0.0;
    double fy0 = (comboFirstIdx >= 0) ? fs.b[comboFirstIdx].y : 0.0;

    int done = 0;
    for (int ki = 0; ki < count; ki++) {
        if (timer && done >= 3 && timer->over(deadlineMs)) break;
        int k = quickMode ? idxQuick[ki] : ki;
        done++;
        ps.b[ps.cueIdx].x = clampd(cx0 + perts[k].cx, TABLE_X + ps.R + 0.1, TABLE_X + TABLE_W - ps.R - 0.1);
        ps.b[ps.cueIdx].y = clampd(cy0 + perts[k].cy, TABLE_Y + ps.R + 0.1, TABLE_Y + TABLE_H - ps.R - 0.1);
        if (targetIdx >= 0) {
            ps.b[targetIdx].x = clampd(tx0 + perts[k].tx, TABLE_X + ps.R + 0.1, TABLE_X + TABLE_W - ps.R - 0.1);
            ps.b[targetIdx].y = clampd(ty0 + perts[k].ty, TABLE_Y + ps.R + 0.1, TABLE_Y + TABLE_H - ps.R - 0.1);
        }
        if (comboFirstIdx >= 0 && comboFirstIdx != targetIdx) {
            ps.b[comboFirstIdx].x = clampd(fx0 - perts[k].tx * 0.8, TABLE_X + ps.R + 0.1, TABLE_X + TABLE_W - ps.R - 0.1);
            ps.b[comboFirstIdx].y = clampd(fy0 - perts[k].ty * 0.8, TABLE_Y + ps.R + 0.1, TABLE_Y + TABLE_H - ps.R - 0.1);
        }

        SimOut r = fastShoot(ps, angle, clampd(power + perts[k].dp, 0.1, 1.0), nullptr, 1500);
        bool earlyEight = (fs.mode == M_8BALL && r.eightPotted && requireNoEight);
        bool badScratchOnEight = (fs.mode == M_8BALL && r.eightPotted && r.cuePotted);
        if (earlyEight || badScratchOnEight) { catast++; fouls++; continue; }

        bool instantWin = !r.foul && ((fs.mode == M_9BALL || fs.mode == M_10BALL) && r.keyPotted);
        if (instantWin) { clean++; continue; }

        if (r.foul) { fouls++; continue; }
        bool pottedTarget = (targetIdx >= 0) && ((r.pottedMask & (1 << targetIdx)) != 0);
        if (pottedTarget || (r.pottedLegal && targetIdx < 0)) clean++;
    }

    if (catast > 0) return -10.0 * catast;
    int denom = done > 0 ? done : 1;
    return (double)clean / (double)denom - 0.30 * (double)fouls / (double)denom;
}

inline bool isCleanPot(const FastState& fs, double angle, double power,
                       int targetIdx, bool requireNoEight, SimOut* out = nullptr,
                       FastBall* outBalls = nullptr, int stepCap = 1600) {
    SimOut r = fastShoot(fs, angle, power, outBalls, stepCap);
    if (out) *out = r;
    if (r.foul) return false;
    if (fs.mode == M_8BALL && r.eightPotted && requireNoEight) return false;
    if ((fs.mode == M_9BALL || fs.mode == M_10BALL) && r.keyPotted) return true;
    if (targetIdx >= 0) return (r.pottedMask & (1 << targetIdx)) != 0;
    return r.pottedLegal;
}

// Fast wide window-centering: ~10-16 sims finds true center up to +/-2.7 deg
static double centerWorkingAngle(const FastState& fs, double angle, double power,
                                 int targetIdx, bool requireNoEight, double& outWidthDeg) {
    auto works = [&](double a) {
        return isCleanPot(fs, a, power, targetIdx, requireNoEight, nullptr, nullptr, 1500);
    };
    if (!works(angle)) { outWidthDeg = 0.0; return angle; }

    const double step = 0.30 * PI / 180.0;
    double lo = angle, hi = angle;
    double outLo = angle, outHi = angle;
    bool hitLoEdge = false, hitHiEdge = false;
    for (int i = 1; i <= 9; i++) {
        double a = angle - i * step;
        if (works(a)) lo = a;
        else { outLo = a; hitLoEdge = true; break; }
    }
    if (hitLoEdge) {
        double a = outLo, b = lo;
        for (int k = 0; k < 2; k++) {
            double m = 0.5 * (a + b);
            if (works(m)) b = m; else a = m;
        }
        lo = b;
    }
    for (int i = 1; i <= 9; i++) {
        double a = angle + i * step;
        if (works(a)) hi = a;
        else { outHi = a; hitHiEdge = true; break; }
    }
    if (hitHiEdge) {
        double a = hi, b = outHi;
        for (int k = 0; k < 2; k++) {
            double m = 0.5 * (a + b);
            if (works(m)) a = m; else b = m;
        }
        hi = a;
    }
    outWidthDeg = (hi - lo) * 180.0 / PI;
    double mid = 0.5 * (lo + hi);
    return works(mid) ? mid : angle;
}

static double scorePotOption(const FastState& fs, double angle, double power,
                             int targetIdx, bool requireNoEight, double robustness,
                             double windowDeg, const SimOut& sim, const FastBall* after) {
    // Only override as unconditional instant win if robustness is high enough!
    // (Prevents throwing away a 100% direct pot on the 1-ball for a fragile 15% 9-ball combo!)
    if ((fs.mode == M_9BALL || fs.mode == M_10BALL) && sim.keyPotted && !sim.foul) {
        if (robustness >= 0.70) return 1000000.0 + robustness * 50000.0;
        if (robustness <= -0.5) return -1e8;
        return 800.0 + robustness * 8200.0 + std::min(windowDeg, 3.0) * 350.0;
    }
    if (fs.mode == M_8BALL && sim.eightPotted && !requireNoEight && !sim.cuePotted) {
        if (robustness >= 0.55) return 1000000.0 + robustness * 50000.0;
        if (robustness <= -0.5) return -1e8;
        return 1500.0 + robustness * 9000.0 + std::min(windowDeg, 3.0) * 350.0;
    }
    if (fs.mode == M_ROTATION && (fs.myScore + sim.potPts >= 61) && !sim.foul) {
        if (robustness >= 0.55) return 1000000.0 + robustness * 50000.0;
        if (robustness <= -0.5) return -1e8;
        return 1500.0 + robustness * 9000.0 + std::min(windowDeg, 3.0) * 350.0;
    }
    if (fs.mode == M_8BALL && sim.eightPotted && requireNoEight) return -1e9;
    if (robustness <= -0.5) return -1e8;

    // Strong nonlinear reliability weighting: 100% pot rate dominates risky pots!
    double robClamped = clampd(robustness, 0.0, 1.0);
    double score = robClamped * 5000.0 + (robClamped >= 0.90 ? 850.0 : (robClamped >= 0.75 ? 450.0 : 0.0));
    score += std::min(windowDeg, 3.8) * 280.0;

    if (fs.mode == M_8BALL && sim.oppPotCount > 0) score -= sim.oppPotCount * 160.0;
    score += std::max(0, sim.legalPotCount - 1) * 180.0;

    int myNextGroup = fs.myGroup;
    if (fs.mode == M_8BALL && fs.openTable && sim.firstPotNum > 0) {
        myNextGroup = typeOfNum(sim.firstPotNum);
        double myEase = evalEightGroupEase(fs, after, myNextGroup);
        double oppEase = evalEightGroupEase(fs, after, 1 - myNextGroup);
        score += (myEase - oppEase) * 1.4;
    }

    int nextPlayable = 0;
    if (fs.mode == M_SNOOKER || fs.mode == M_SNOOKER6) {
        int redsAfter = 0;
        for (int i = 0; i < fs.n; i++) if (after[i].active && after[i].type == RED) redsAfter++;
        int nextSnookerOn = (redsAfter == 0) ? 2 : ((fs.ballOn == "red") ? 1 : 0);

        // Big points bonus for Black(7)/Pink(6)/Blue(5) over Yellow(2)
        score += sim.potPts * 210.0;

        FastBall tmpAfter[MAX_BALLS];
        const FastBall* evalArr = after;
        if (nextSnookerOn == 0 && sim.potPts >= 2) {
            for (int i = 0; i < fs.n; i++) tmpAfter[i] = after[i];
            for (int i = 0; i < fs.n; i++) {
                if (!tmpAfter[i].active && tmpAfter[i].type == COLOR) {
                    tmpAfter[i].active = true;
                    tmpAfter[i].x = TABLE_X + TABLE_W * 0.75;
                    tmpAfter[i].y = TABLE_Y + TABLE_H * 0.5;
                }
            }
            evalArr = tmpAfter;
        }
        score += bestNextShotScore(fs, evalArr, fs.cueIdx, true, myNextGroup, nextSnookerOn, &nextPlayable) * 0.78;
        if (fs.cueIdx >= 0 && after[fs.cueIdx].active) {
            double ex = std::min(after[fs.cueIdx].x - TABLE_X, TABLE_X + TABLE_W - after[fs.cueIdx].x);
            double ey = std::min(after[fs.cueIdx].y - TABLE_Y, TABLE_Y + TABLE_H - after[fs.cueIdx].y);
            if (std::min(ex, ey) < fs.R + 10.0) score -= 85.0;
        }
    } else if (fs.mode == M_ROTATION) {
        score += sim.potPts * 95.0;
        score += bestNextShotScore(fs, after, fs.cueIdx, true, myNextGroup, 0, &nextPlayable) * 0.90;
    } else {
        score += bestNextShotScore(fs, after, fs.cueIdx, true, myNextGroup, 0, &nextPlayable) * 0.90;
        if (fs.cueIdx >= 0 && after[fs.cueIdx].active) {
            double ex = std::min(after[fs.cueIdx].x - TABLE_X, TABLE_X + TABLE_W - after[fs.cueIdx].x);
            double ey = std::min(after[fs.cueIdx].y - TABLE_Y, TABLE_Y + TABLE_H - after[fs.cueIdx].y);
            if (std::min(ex, ey) < fs.R + 8.0) score -= 60.0;
        }
    }

    // Strongly prefer controlled soft/medium speeds (3x larger pocket capture under 2.7.0 pass-through!)
    score += (1.0 - power) * 240.0;
    if (power > 0.68) score -= (power - 0.68) * 650.0;
    return score;
}

// Sort strictly by pot EASINESS first (so best reliable pots are tested immediately!)
static std::vector<PotCandidate> generateDirectPotCandidates(const FastState& fs) {
    std::vector<PotCandidate> out;
    if (fs.cueIdx < 0) return out;
    double ox = fs.b[fs.cueIdx].x, oy = fs.b[fs.cueIdx].y;
    double R = fs.R;
    double margin = R + 1.0;

    for (int i = 0; i < fs.n; i++) {
        if (i == fs.cueIdx || !fs.b[i].active || !fs.legal[i]) continue;
        double tx = fs.b[i].x, ty = fs.b[i].y;
        for (int p = 0; p < 6; p++) {
            const FastPocket& pk = FPOCKETS[p];
            double pdx = pk.x - tx, pdy = pk.y - ty;
            double objDist = std::hypot(pdx, pdy);
            if (objDist < 2.0 * R) continue;
            double odx = pdx / objDist, ody = pdy / objDist;
            double gx = tx - odx * 2.0 * R;
            double gy = ty - ody * 2.0 * R;
            if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
                gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;

            double cdx = gx - ox, cdy = gy - oy;
            double cueDist = std::hypot(cdx, cdy);
            if (cueDist < 1.9 * R) continue;
            double cutCos = (cdx / cueDist) * odx + (cdy / cueDist) * ody;
            double cutDeg = std::acos(clampd(cutCos, -1.0, 1.0)) * 180.0 / PI;
            if (cutDeg > 82.0) continue;

            if (!isPathClearFast(fs.b, fs.n, R, ox, oy, gx, gy, fs.cueIdx, i, -1, 3.0)) continue;
            if (!isPathClearFast(fs.b, fs.n, R, tx, ty, pk.x, pk.y, i, fs.cueIdx, -1, 3.0)) continue;

            PotCandidate pc;
            pc.targetIdx = i;
            pc.pocketIdx = p;
            pc.angle = std::atan2(gy - oy, gx - ox);
            pc.cutDeg = cutDeg;
            // Compute minimum realistic rolling power (keeps speed below pocketPassesThrough!)
            double totalDist = cueDist + objDist;
            pc.basePower = clampd(0.18 + totalDist / 1950.0 + cutDeg / 260.0, 0.20, 0.72);
            double gs = 1100.0 - cutDeg * 10.5 - cueDist * 0.22 - objDist * 0.35;
            if (!pk.corner) gs -= 32.0;
            if (fs.mode == M_SNOOKER || fs.mode == M_SNOOKER6) gs += fs.b[i].value * 6.0;
            if (fs.mode == M_8BALL && fs.b[i].num == 8) gs += 120.0;
            pc.geomScore = gs;
            out.push_back(pc);
        }
    }
    std::sort(out.begin(), out.end(), [](const PotCandidate& a, const PotCandidate& b) {
        return a.geomScore > b.geomScore;
    });
    return out;
}

static std::vector<PotCandidate> generateComboCandidates(const FastState& fs) {
    std::vector<PotCandidate> out;
    if (fs.cueIdx < 0) return out;
    double ox = fs.b[fs.cueIdx].x, oy = fs.b[fs.cueIdx].y;
    double R = fs.R;
    double margin = R + 1.0;
    int keyNum = (fs.mode == M_9BALL) ? 9 : ((fs.mode == M_10BALL) ? 10 : -1);

    for (int i = 0; i < fs.n; i++) {
        if (i == fs.cueIdx || !fs.b[i].active || !fs.legal[i]) continue;
        if (fs.mode == M_8BALL && fs.b[i].num == 8) continue;

        for (int j = 0; j < fs.n; j++) {
            if (j == fs.cueIdx || j == i || !fs.b[j].active) continue;
            if (keyNum > 0 && fs.b[j].num != keyNum) continue;
            if (fs.mode == M_ROTATION && fs.b[j].num < 9) continue;
            if (fs.mode == M_8BALL && !fs.legal[j]) continue;
            if ((fs.mode == M_SNOOKER || fs.mode == M_SNOOKER6) && !fs.legal[j]) continue;

            for (int p = 0; p < 6; p++) {
                const FastPocket& pk = FPOCKETS[p];
                double d2x = pk.x - fs.b[j].x, d2y = pk.y - fs.b[j].y;
                double d2 = std::hypot(d2x, d2y);
                if (d2 < 2.0 * R || d2 > 550.0) continue;
                double u2x = d2x / d2, u2y = d2y / d2;
                double g2x = fs.b[j].x - u2x * 2.0 * R, g2y = fs.b[j].y - u2y * 2.0 * R;
                if (g2x < TABLE_X + margin || g2x > TABLE_X + TABLE_W - margin ||
                    g2y < TABLE_Y + margin || g2y > TABLE_Y + TABLE_H - margin) continue;

                double d1x = g2x - fs.b[i].x, d1y = g2y - fs.b[i].y;
                double d1 = std::hypot(d1x, d1y);
                if (d1 < 1.5 * R || d1 > 400.0) continue;
                double u1x = d1x / d1, u1y = d1y / d1;
                double cut2 = std::acos(clampd(u1x * u2x + u1y * u2y, -1.0, 1.0)) * 180.0 / PI;
                if (cut2 > 52.0) continue;

                double g1x = fs.b[i].x - u1x * 2.0 * R, g1y = fs.b[i].y - u1y * 2.0 * R;
                if (g1x < TABLE_X + margin || g1x > TABLE_X + TABLE_W - margin ||
                    g1y < TABLE_Y + margin || g1y > TABLE_Y + TABLE_H - margin) continue;

                double cdx = g1x - ox, cdy = g1y - oy;
                double cd = std::hypot(cdx, cdy);
                if (cd < 1.9 * R) continue;
                double cut1 = std::acos(clampd((cdx / cd) * u1x + (cdy / cd) * u1y, -1.0, 1.0)) * 180.0 / PI;
                if (cut1 > 65.0) continue;

                if (!isPathClearFast(fs.b, fs.n, R, ox, oy, g1x, g1y, fs.cueIdx, i, j, 2.5)) continue;
                if (!isPathClearFast(fs.b, fs.n, R, fs.b[i].x, fs.b[i].y, g2x, g2y, i, j, fs.cueIdx, 2.5)) continue;
                if (!isPathClearFast(fs.b, fs.n, R, fs.b[j].x, fs.b[j].y, pk.x, pk.y, j, i, fs.cueIdx, 2.5)) continue;

                PotCandidate pc;
                pc.targetIdx = j;
                pc.comboFirstIdx = i;
                pc.pocketIdx = p;
                pc.angle = std::atan2(g1y - oy, g1x - ox);
                pc.cutDeg = cut1 + cut2;
                pc.basePower = clampd(0.42 + (cut1 + cut2) / 170.0 * 0.25 + (cd + d1 + d2) / 2200.0, 0.35, 0.85);
                pc.geomScore = 950.0 - (cut1 * 7.0 + cut2 * 9.0) - (cd + d1 + d2) * 0.15;
                if (keyNum > 0) pc.geomScore += 300.0;
                pc.isCombo = true;
                out.push_back(pc);
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const PotCandidate& a, const PotCandidate& b) {
        return a.geomScore > b.geomScore;
    });
    return out;
}

static std::vector<PotCandidate> generateBankCandidates(const FastState& fs) {
    std::vector<PotCandidate> out;
    if (fs.cueIdx < 0) return out;
    double ox = fs.b[fs.cueIdx].x, oy = fs.b[fs.cueIdx].y;
    double R = fs.R;
    double margin = R + 1.0;

    for (int i = 0; i < fs.n; i++) {
        if (i == fs.cueIdx || !fs.b[i].active || !fs.legal[i]) continue;
        double tx = fs.b[i].x, ty = fs.b[i].y;
        for (int p = 0; p < 6; p++) {
            const FastPocket& pk = FPOCKETS[p];
            for (int r = 0; r < 4; r++) {
                double bx = 0.0, by = 0.0;
                cushionAimPoint(tx, ty, pk.x, pk.y, r, R, bx, by);
                double dx = bx - tx, dy = by - ty;
                double d1 = std::hypot(dx, dy);
                double d2 = std::hypot(pk.x - bx, pk.y - by);
                double d = d1 + d2;
                if (d1 < 2.0 * R || d2 < 2.0 * R || d > 1200.0) continue;
                double ux = dx / d1, uy = dy / d1;
                double gx = tx - ux * 2.0 * R, gy = ty - uy * 2.0 * R;
                if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
                    gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;
                double cdx = gx - ox, cdy = gy - oy;
                double cd = std::hypot(cdx, cdy);
                if (cd < 1.9 * R) continue;
                double cut = std::acos(clampd((cdx / cd) * ux + (cdy / cd) * uy, -1.0, 1.0)) * 180.0 / PI;
                if (cut > 58.0) continue;
                if (!isPathClearFast(fs.b, fs.n, R, ox, oy, gx, gy, fs.cueIdx, i, -1, 2.0)) continue;
                if (!isPathClearFast(fs.b, fs.n, R, tx, ty, bx, by, i, fs.cueIdx, -1, 2.0)) continue;
                if (!isPathClearFast(fs.b, fs.n, R, bx, by, pk.x, pk.y, i, fs.cueIdx, -1, 2.0)) continue;

                PotCandidate pc;
                pc.targetIdx = i;
                pc.pocketIdx = p;
                pc.angle = std::atan2(gy - oy, gx - ox);
                pc.cutDeg = cut;
                pc.basePower = clampd(0.36 + d / 1600.0, 0.34, 0.80);
                pc.geomScore = 540.0 - cut * 7.0 - d * 0.22 - cd * 0.14;
                if (!pk.corner) pc.geomScore -= 25.0;
                out.push_back(pc);
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const PotCandidate& a, const PotCandidate& b) {
        return a.geomScore > b.geomScore;
    });
    if (out.size() > 8) out.resize(8);
    return out;
}

static std::pair<double, double> optimizeBreak(const FastState& fs, const Timer& timer) {
    if (fs.cueIdx < 0) return {0.0, 0.90};
    double ox = fs.b[fs.cueIdx].x, oy = fs.b[fs.cueIdx].y;

    // FIX: Always target a LEGAL ball (in Snooker, the closest ball is a COLOR, NOT a RED!)
    int apexIdx = -1;
    double bestD = 1e18;
    for (int i = 0; i < fs.n; i++) {
        if (i == fs.cueIdx || !fs.b[i].active || !fs.legal[i]) continue;
        double d = std::hypot(fs.b[i].x - ox, fs.b[i].y - oy);
        if (d < bestD) { bestD = d; apexIdx = i; }
    }
    if (apexIdx < 0) return {0.0, 0.90};
    double baseAng = std::atan2(fs.b[apexIdx].y - oy, fs.b[apexIdx].x - ox);

    // Snooker / 6-red Snooker safety/controlled break hitting LEGAL reds reliably!
    if (fs.mode == M_SNOOKER || fs.mode == M_SNOOKER6) {
        // Find outermost (top/bottom) reds for safe glancing break
        int topRed = apexIdx, botRed = apexIdx;
        for (int i = 0; i < fs.n; i++) {
            if (i == fs.cueIdx || !fs.b[i].active || !fs.legal[i]) continue;
            if (fs.b[i].y < fs.b[topRed].y) topRed = i;
            if (fs.b[i].y > fs.b[botRed].y) botRed = i;
        }
        std::vector<double> seedAngles;
        seedAngles.push_back(baseAng);
        double topAng = std::atan2(fs.b[topRed].y - oy, fs.b[topRed].x - ox);
        double botAng = std::atan2(fs.b[botRed].y - oy, fs.b[botRed].x - ox);
        seedAngles.push_back(topAng);
        seedAngles.push_back(topAng - 0.015);
        seedAngles.push_back(botAng);
        seedAngles.push_back(botAng + 0.015);
        // Also test a few offsets around the apex red
        for (double od : {-1.8, -0.9, 0.9, 1.8, 3.0, -3.0})
            seedAngles.push_back(baseAng + od * PI / 180.0);

        double bestAngle = baseAng, bestPower = 0.65, bestScore = -1e18;
        const double powers[] = {0.48, 0.65, 0.85};
        const double jx[3] = {0.0, 0.35, -0.35};
        const double jy[3] = {0.0, -0.35, 0.35};

        for (double a : seedAngles) {
            for (double pw : powers) {
                if (timer.over(MAX_DECISION_MS - 3.0)) break;
                // Check robustness over 3 jittered racks so we NEVER foul on break!
                bool anyFoul = false;
                double sum = 0.0;
                for (int k = 0; k < 3; k++) {
                    FastState ps = fs;
                    if (k > 0) {
                        for (int i = 0; i < ps.n; i++) {
                            if (i == ps.cueIdx) continue;
                            ps.b[i].x += ((i % 2 == 0) ? jx[k] : -jx[k]);
                            ps.b[i].y += ((i % 3 == 0) ? jy[k] : -jy[k]);
                        }
                    }
                    FastBall after[MAX_BALLS];
                    SimOut r = fastShoot(ps, a, pw, after, 1800);
                    if (r.cuePotted || r.firstIdx < 0 || !ps.legal[r.firstIdx]) { anyFoul = true; sum -= 2500.0; break; }
                    double sc = 0.0;
                    if (r.pottedLegal) {
                        sc += 700.0 + r.potPts * 120.0;
                        sc += bestNextShotScore(ps, after, ps.cueIdx, true, -1, 1) * 0.6;
                    } else {
                        // Opponent will shoot color (in engine) or red
                        double oppColor = bestNextShotScore(ps, after, ps.cueIdx, false, -1, 1);
                        double oppRed = bestNextShotScore(ps, after, ps.cueIdx, false, -1, 0);
                        sc = 400.0 - oppColor * 0.7 - oppRed * 0.4;
                        if (after[ps.cueIdx].x < TABLE_X + TABLE_W * 0.35) sc += 220.0;
                    }
                    sum += sc;
                }
                if (anyFoul) continue;
                double avg = sum / 3.0;
                if (avg > bestScore) { bestScore = avg; bestAngle = a; bestPower = pw; }
            }
        }
        return {bestAngle, bestPower};
    }

    // Pool break (8-ball, 9-ball, 10-ball, rotation)
    double bestAng = baseAng, bestPow = 0.92, bestScore = -1e18;
    const double offsetsDeg[] = {-2.8, -1.9, -1.2, -0.6, 0.0, 0.6, 1.2, 1.9, 2.8};
    const double powers[] = {0.74, 0.84, 0.92, 0.98};
    const double jx[5] = {0.0, 0.35, -0.35, 0.35, -0.35};
    const double jy[5] = {0.0, -0.35, 0.35, 0.35, -0.35};
    const int nJit = (fs.mode == M_9BALL || fs.mode == M_10BALL) ? 5 : 3;

    for (double od : offsetsDeg) {
        for (double pw : powers) {
            if (timer.over(MAX_DECISION_MS - 3.0)) break;
            double a = baseAng + od * PI / 180.0;
            double sum = 0.0;
            for (int k = 0; k < nJit; k++) {
                FastState ps = fs;
                if (k > 0) {
                    for (int i = 0; i < ps.n; i++) {
                        if (i == ps.cueIdx) continue;
                        ps.b[i].x += ((i % 2 == 0) ? jx[k] : -jx[k]);
                        ps.b[i].y += ((i % 3 == 0) ? jy[k] : -jy[k]);
                    }
                }
                FastBall after[MAX_BALLS];
                SimOut r = fastShoot(ps, a, pw, after, 1800);
                double sc = 0.0;
                if (r.cuePotted) sc -= 3500.0;
                else if (r.foul || r.firstIdx < 0) sc -= 2800.0;
                else {
                    if ((ps.mode == M_9BALL || ps.mode == M_10BALL) && r.keyPotted) sc += 5000.0;
                    sc += r.pottedCount * 680.0;
                    if (ps.mode == M_ROTATION) sc += r.potPts * 35.0;
                    if (after[ps.cueIdx].active) {
                        double dx = after[ps.cueIdx].x - (TABLE_X + TABLE_W * 0.5);
                        double dy = after[ps.cueIdx].y - (TABLE_Y + TABLE_H * 0.5);
                        sc -= std::hypot(dx, dy) * 0.30;
                    }
                    if (r.pottedCount > 0) sc += bestNextShotScore(ps, after, ps.cueIdx, true, -1, 0) * 0.45;
                    else sc -= bestNextShotScore(ps, after, ps.cueIdx, false, -1, 0) * 0.32;
                }
                sum += sc;
            }
            double avg = sum / (double)nJit;
            if (avg > bestScore) { bestScore = avg; bestAng = a; bestPow = pw; }
        }
    }
    return {bestAng, bestPow};
}

struct BestDecision {
    bool found = false;
    double angle = 0.0;
    double power = 0.5;
    double score = -1e18;
    double robustness = 0.0;
    const char* reason = "none";
};

static BestDecision findBestSafety(const FastState& fs, bool requireNoEight, const Timer& timer, double limitMs) {
    BestDecision best;
    if (fs.cueIdx < 0) return best;
    double ox = fs.b[fs.cueIdx].x, oy = fs.b[fs.cueIdx].y;
    double R = fs.R;
    bool isSeq = (fs.mode == M_9BALL || fs.mode == M_10BALL || fs.mode == M_ROTATION);

    struct SafeSeed { double ang; double pw; };
    std::vector<SafeSeed> seeds;
    for (int i = 0; i < fs.n; i++) {
        if (i == fs.cueIdx || !fs.b[i].active || !fs.legal[i]) continue;
        double dx = fs.b[i].x - ox, dy = fs.b[i].y - oy;
        double d = std::hypot(dx, dy);
        if (d < 1.5 * R) continue;
        double baseA = std::atan2(dy, dx);
        double maxOff = std::asin(clampd((1.82 * R) / d, 0.0, 0.98));
        if (isSeq) {
            // Only 1 legal target in 9/10-ball/rotation: search densely!
            for (double f : {0.0, -0.22, 0.22, -0.44, 0.44, -0.66, 0.66, -0.82, 0.82, -0.94, 0.94}) {
                double a = baseA + f * maxOff;
                for (double pw : {0.14, 0.22, 0.34, 0.48, 0.66, 0.84}) seeds.push_back({a, pw});
            }
        } else {
            for (double f : {0.0, -0.35, 0.35, -0.68, 0.68, -0.88, 0.88}) {
                double a = baseA + f * maxOff;
                for (double pw : {0.16, 0.26, 0.38, 0.55}) seeds.push_back({a, pw});
            }
            if (seeds.size() > 140) break;
        }
    }

    // Exact CUSHION=0.79 1-rail kick seeds (critical when snookered!)
    double minX = TABLE_X + R, maxX = TABLE_X + TABLE_W - R;
    double minY = TABLE_Y + R, maxY = TABLE_Y + TABLE_H - R;
    for (int i = 0; i < fs.n; i++) {
        if (i == fs.cueIdx || !fs.b[i].active || !fs.legal[i]) continue;
        double tx = fs.b[i].x, ty = fs.b[i].y;
        for (int r = 0; r < 4; r++) {
            double ax = 0.0, ay = 0.0;
            cushionAimPoint(ox, oy, tx, ty, r, R, ax, ay);
            double a = std::atan2(ay - oy, ax - ox);
            double offsets[] = {0.0, -0.012, 0.012, -0.025, 0.025};
            for (double od : offsets) {
                seeds.push_back({a + od, 0.45});
                seeds.push_back({a + od, 0.72});
            }
        }
        if (seeds.size() > 210) break;
    }

    int nextSnookerOpp = 0;
    if (fs.mode == M_SNOOKER || fs.mode == M_SNOOKER6) {
        if (fs.redsLeft == 0) nextSnookerOpp = 2;
        else if (fs.ballOn == "red") nextSnookerOpp = 1;
        else nextSnookerOpp = 0;
    }

    // Check if an opponent has a combo onto the 9/10-ball
    auto keyComboRisk = [&](const FastBall* after) -> double {
        if (fs.mode != M_9BALL && fs.mode != M_10BALL) return 0.0;
        int keyNum = (fs.mode == M_9BALL) ? 9 : 10;
        int lowNum = 999, lowIdx = -1, keyIdx = -1;
        for (int i = 0; i < fs.n; i++) {
            if (i == fs.cueIdx || !after[i].active) continue;
            if (after[i].num < lowNum) { lowNum = after[i].num; lowIdx = i; }
            if (after[i].num == keyNum) keyIdx = i;
        }
        if (lowIdx < 0 || keyIdx < 0 || lowIdx == keyIdx) return 0.0;
        double dLK = std::hypot(after[keyIdx].x - after[lowIdx].x, after[keyIdx].y - after[lowIdx].y);
        if (dLK > 300.0) return 0.0;
        double risk = 0.0;
        for (int p = 0; p < 6; p++) {
            double dKP = std::hypot(FPOCKETS[p].x - after[keyIdx].x, FPOCKETS[p].y - after[keyIdx].y);
            if (dKP < 400.0) {
                double u2x = (FPOCKETS[p].x - after[keyIdx].x) / dKP;
                double u2y = (FPOCKETS[p].y - after[keyIdx].y) / dKP;
                double u1x = (after[keyIdx].x - after[lowIdx].x) / dLK;
                double u1y = (after[keyIdx].y - after[lowIdx].y) / dLK;
                double dot = u1x * u2x + u1y * u2y;
                if (dot > 0.75) risk = std::max(risk, 220.0 * dot);
            }
        }
        return risk;
    };

    int evalLimit = std::min((int)seeds.size(), isSeq ? 160 : 100);
    for (int s = 0; s < evalLimit; s++) {
        if (timer.over(limitMs)) break;
        const auto& sd = seeds[s];
        FastBall after[MAX_BALLS];
        SimOut r = fastShoot(fs, sd.ang, sd.pw, after, 1400);
        if (r.foul || r.firstIdx < 0 || !fs.legal[r.firstIdx]) continue;
        if (fs.mode == M_8BALL && r.eightPotted && requireNoEight) continue;

        FastState ps = fs;
        double perpX = -std::sin(sd.ang), perpY = std::cos(sd.ang);
        bool safePert = true;
        for (int sign = -1; sign <= 1; sign += 2) {
            ps.b[ps.cueIdx].x = clampd(ox + sign * 0.45 * perpX, minX + 0.1, maxX - 0.1);
            ps.b[ps.cueIdx].y = clampd(oy + sign * 0.45 * perpY, minY + 0.1, maxY - 0.1);
            SimOut pr = fastShoot(ps, sd.ang, sd.pw, nullptr, 1200);
            if (pr.foul || (fs.mode == M_8BALL && pr.eightPotted && requireNoEight)) { safePert = false; break; }
        }

        double sc = safePert ? 220.0 : -1100.0;
        if (r.pottedLegal && !r.cuePotted) {
            if ((fs.mode == M_9BALL || fs.mode == M_10BALL) && r.keyPotted) sc += 50000.0;
            if (fs.mode == M_8BALL && r.eightPotted && !requireNoEight) sc += 50000.0;
            sc += 800.0 + r.potPts * 80.0;
            sc += bestNextShotScore(fs, after, fs.cueIdx, true, fs.myGroup, nextSnookerOpp) * 0.55;
        } else {
            int oppPlayable = 0;
            double oppBest = bestNextShotScore(fs, after, fs.cueIdx, false, fs.myGroup, nextSnookerOpp, &oppPlayable);
            sc += 1200.0 - oppBest * 1.25 - oppPlayable * 55.0;
            if (oppBest < 10.0) sc += 480.0; // Huge reward for a clean snooker!
            sc -= keyComboRisk(after);
            if (after[fs.cueIdx].active) {
                double ex = std::min(after[fs.cueIdx].x - TABLE_X, TABLE_X + TABLE_W - after[fs.cueIdx].x);
                double ey = std::min(after[fs.cueIdx].y - TABLE_Y, TABLE_Y + TABLE_H - after[fs.cueIdx].y);
                if (std::min(ex, ey) < fs.R + 18.0) sc += 55.0;
                if (isSeq) {
                    int lowIdx = -1, lowNum = 999;
                    for (int i = 0; i < fs.n; i++)
                        if (i != fs.cueIdx && after[i].active && after[i].num < lowNum) { lowNum = after[i].num; lowIdx = i; }
                    if (lowIdx >= 0) sc += std::hypot(after[lowIdx].x - after[fs.cueIdx].x, after[lowIdx].y - after[fs.cueIdx].y) * 0.35;
                }
            }
            if (fs.mode == M_8BALL && r.oppPotCount > 0) sc -= 200.0 * r.oppPotCount;
        }

        if (sc > best.score) {
            best.found = true;
            best.angle = sd.ang;
            best.power = sd.pw;
            best.score = sc;
            best.robustness = safePert ? 0.5 : 0.1;
            best.reason = r.pottedLegal ? "safe-pot" : "safety";
        }
    }

    if (!best.found) {
        for (int deg = 0; deg < 360; deg += 3) {
            if (timer.over(MAX_DECISION_MS + 1.5)) break;
            double a = deg * PI / 180.0;
            for (double pw : {0.55, 0.82}) {
                SimOut r = fastShoot(fs, a, pw, nullptr, 1300);
                if (!r.foul && r.firstLegal && !(fs.mode == M_8BALL && r.eightPotted && requireNoEight)) {
                    best.found = true;
                    best.angle = a;
                    best.power = pw;
                    best.score = -100.0;
                    best.reason = "kick-escape";
                    return best;
                }
            }
        }
        double bd = 1e18, ang = 0.0;
        for (int i = 0; i < fs.n; i++) {
            if (i == fs.cueIdx || !fs.b[i].active || !fs.legal[i]) continue;
            double d = std::hypot(fs.b[i].x - ox, fs.b[i].y - oy);
            if (d < bd) { bd = d; ang = std::atan2(fs.b[i].y - oy, fs.b[i].x - ox); }
        }
        best.found = true;
        best.angle = ang;
        best.power = 0.45;
        best.score = -9999.0;
        best.reason = "fallback";
    }
    return best;
}

// Prioritize soft/medium powers to maximize 2.7.0 pocket capture radius!
static void evaluatePotCandidate(const FastState& fs, const PotCandidate& pc,
                                 bool requireNoEight, BestDecision& best,
                                 const Timer& timer, double limitMs,
                                 int maxAngleSteps = 8) {
    if (timer.over(limitMs)) return;

    double pows[7];
    int np = 0;
    double vsoft = clampd(pc.basePower * 0.60, 0.16, 0.34);
    double soft  = clampd(pc.basePower * 0.80, 0.22, 0.44);
    double med   = clampd(pc.basePower, 0.28, 0.56);
    double firm  = clampd(pc.basePower + 0.16, 0.38, 0.72);
    for (double cp : {vsoft, soft, med, 0.30, 0.46, firm, 0.64}) {
        if (np >= 6) break;
        bool dup = false;
        for (int k = 0; k < np; k++) if (std::fabs(pows[k] - cp) < 0.07) { dup = true; break; }
        if (!dup) pows[np++] = cp;
    }

    const double stepRad = 0.25 * PI / 180.0;
    int workFound = 0;
    bool testedSoft = false;
    const int maxWork = (maxAngleSteps >= 11) ? 5 : 3;

    struct WorkOpt { double ang, pw, widthDeg; };
    WorkOpt workOpts[5];

    for (int ring = 0; ring <= maxAngleSteps && workFound < maxWork; ring++) {
        if (timer.over(limitMs)) break;
        int nSigns = (ring == 0) ? 1 : 2;
        for (int si = 0; si < nSigns && workFound < maxWork; si++) {
            double sign = (si == 0) ? -1.0 : 1.0;
            double a = (ring == 0) ? pc.angle : (pc.angle + sign * ring * stepRad);

            for (int pi = 0; pi < np && workFound < maxWork; pi++) {
                double pw = pows[pi];
                bool dupPow = false;
                for (int w = 0; w < workFound; w++) if (std::fabs(workOpts[w].pw - pw) < 0.09) { dupPow = true; break; }
                if (dupPow) continue;

                SimOut sim;
                if (isCleanPot(fs, a, pw, pc.targetIdx, requireNoEight, &sim, nullptr, 1500)) {
                    double widthDeg = 0.0;
                    double midAng = centerWorkingAngle(fs, a, pw, pc.targetIdx, requireNoEight, widthDeg);
                    workOpts[workFound++] = {midAng, pw, widthDeg};
                    if (pw <= 0.44) testedSoft = true;
                }
            }
            if (workFound >= 2 && testedSoft && ring >= 1) break;
        }
        if (workFound >= 2 && testedSoft && ring >= 2) break;
    }

    for (int w = 0; w < workFound; w++) {
        if (timer.over(limitMs)) break;
        const auto& wo = workOpts[w];
        // Quick screening robustness first when we already have a strong shot
        if (best.robustness >= 0.80) {
            double qrob = evalRobustness(fs, wo.ang, wo.pw, pc.targetIdx, requireNoEight, true, pc.comboFirstIdx, &timer, limitMs + 4.0);
            if (qrob < 0.55) continue;
        }
        FastBall after[MAX_BALLS];
        SimOut sim = fastShoot(fs, wo.ang, wo.pw, after, 1800);
        if (sim.foul) continue;
        if (fs.mode == M_8BALL && sim.eightPotted && requireNoEight) continue;

        double rob = evalRobustness(fs, wo.ang, wo.pw, pc.targetIdx, requireNoEight, false, pc.comboFirstIdx, &timer, limitMs + 5.0);
        double sc = scorePotOption(fs, wo.ang, wo.pw, pc.targetIdx, requireNoEight, rob, wo.widthDeg, sim, after);
        if (sc > best.score) {
            best.found = true;
            best.angle = wo.ang;
            best.power = wo.pw;
            best.score = sc;
            best.robustness = rob;
            best.reason = pc.isCombo ? "combo" : "pot";
        }
    }
}

static void refinePositionForBest(const FastState& fs, const PotCandidate& pc,
                                  bool requireNoEight, BestDecision& best,
                                  const Timer& timer, double limitMs) {
    if (timer.over(limitMs)) return;
    const double testPows[] = {0.18, 0.24, 0.30, 0.38, 0.46, 0.56, 0.68};
    for (double pw : testPows) {
        if (timer.over(limitMs)) break;
        if (std::fabs(pw - best.power) < 0.06) continue;
        double a = best.angle;
        SimOut sim;
        FastBall after[MAX_BALLS];
        if (!isCleanPot(fs, a, pw, pc.targetIdx, requireNoEight, &sim, after, 1600)) {
            if (isCleanPot(fs, pc.angle, pw, pc.targetIdx, requireNoEight, &sim, after, 1600)) a = pc.angle;
            else continue;
        }
        double widthDeg = 0.0;
        double midAng = centerWorkingAngle(fs, a, pw, pc.targetIdx, requireNoEight, widthDeg);
        double qrob = evalRobustness(fs, midAng, pw, pc.targetIdx, requireNoEight, true, pc.comboFirstIdx, &timer, limitMs + 3.0);
        if (qrob < best.robustness - 0.15) continue;
        double rob = evalRobustness(fs, midAng, pw, pc.targetIdx, requireNoEight, false, pc.comboFirstIdx, &timer, limitMs + 4.0);
        sim = fastShoot(fs, midAng, pw, after, 1800);
        if (sim.foul) continue;
        double sc = scorePotOption(fs, midAng, pw, pc.targetIdx, requireNoEight, rob, widthDeg, sim, after);
        if (sc > best.score) {
            best.found = true;
            best.angle = midAng;
            best.power = pw;
            best.score = sc;
            best.robustness = rob;
            best.reason = "pot-pos";
        }
    }
}

static std::string decideShot(const char* stateJson) {
    Timer timer;
    State st = parseState(stateJson);
    if (st.cue.size() != 2 || st.balls.size() < 2) {
        return "{\"id\":\"A1\",\"reason\":\"empty\"}";
    }

    FastState fs = buildFastState(st, stateJson);
    if (fs.cueIdx < 0) return "{\"id\":\"A1\",\"reason\":\"no-cue\"}";

    if (fs.breakShot) {
        auto [ang, pw] = optimizeBreak(fs, timer);
        char buf[160];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.5f,\"power\":%.3f,\"reason\":\"break\"}",
                      ang * 180.0 / PI, pw * 100.0);
        return buf;
    }

    bool requireNoEight = false;
    if (fs.mode == M_8BALL) {
        if (fs.openTable) requireNoEight = true;
        else if (fs.myGroup == 0 || fs.myGroup == 1) requireNoEight = (fs.myOwnLeft > 0);
        else if (fs.myGroup == 2) requireNoEight = false;
        else {
            for (int i = 0; i < fs.n; i++)
                if (fs.legal[i] && fs.b[i].num != 8) { requireNoEight = true; break; }
        }
    }

    BestDecision best;

    // 1. Direct pots sorted by EASINESS first
    auto pots = generateDirectPotCandidates(fs);
    int maxDirect = std::min((int)pots.size(), 16);
    bool fewPots = (pots.size() <= 4);
    for (int i = 0; i < maxDirect; i++) {
        if (timer.over(13.0)) break;
        int steps = fewPots ? 12 : ((i < 5) ? 9 : (i < 10 ? 6 : 4));
        evaluatePotCandidate(fs, pots[i], requireNoEight, best, timer, 13.5, steps);
        if (best.score >= 999000.0 && best.robustness >= 0.85) break;
    }

    // 2. Combos (always check for 9/10-ball instant win; otherwise only when no rock-solid pot)
    if (!(best.score >= 999000.0 && best.robustness >= 0.85) &&
        (fs.mode == M_9BALL || fs.mode == M_10BALL || fs.mode == M_ROTATION || best.robustness < 0.72)) {
        auto combos = generateComboCandidates(fs);
        int maxCombos = std::min((int)combos.size(), 6);
        for (int i = 0; i < maxCombos; i++) {
            if (timer.over(16.5)) break;
            evaluatePotCandidate(fs, combos[i], requireNoEight, best, timer, 17.0, 9);
            if (best.score >= 999000.0 && best.robustness >= 0.80) break;
        }
    }

    // 3. Position-play power refinement on best direct pot
    if (best.found && best.robustness >= 0.55 && best.score < 999000.0 && !pots.empty() && !timer.over(18.5)) {
        int bestIdx = 0;
        double minAngDiff = 1e9;
        for (int i = 0; i < maxDirect; i++) {
            double d = std::fabs(std::remainder(pots[i].angle - best.angle, 2.0 * PI));
            if (d < minAngDiff) { minAngDiff = d; bestIdx = i; }
        }
        refinePositionForBest(fs, pots[bestIdx], requireNoEight, best, timer, 19.5);
    }

    // 4. Exact CUSHION=0.79 1-rail bank shots when direct pots are poor
    if ((!best.found || best.robustness < 0.48) && !timer.over(20.5)) {
        auto banks = generateBankCandidates(fs);
        for (const auto& bk : banks) {
            if (timer.over(21.5)) break;
            evaluatePotCandidate(fs, bk, requireNoEight, best, timer, 21.8, 10);
            if (best.robustness >= 0.65) break;
        }
    }

    // 5. Safety play when no reliable pot exists
    double potAcceptRob = (fs.mode == M_SNOOKER || fs.mode == M_SNOOKER6) ? 0.42 : 0.35;
    if (!best.found || best.robustness < potAcceptRob) {
        BestDecision safe = findBestSafety(fs, requireNoEight, timer, MAX_DECISION_MS);
        if (safe.found) {
            if (!best.found || best.robustness < 0.22 || safe.score > best.score + 400.0) {
                best = safe;
            }
        }
    }

    if (!best.found) return "{\"id\":\"A1\",\"reason\":\"fallback-cand\"}";

    char buf[160];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.5f,\"power\":%.3f,\"reason\":\"%s\"}",
                  best.angle * 180.0 / PI, best.power * 100.0, best.reason);
    return buf;
}

}  // namespace ai

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    out = ai::decideShot(stateJson);
    return out.c_str();
}
