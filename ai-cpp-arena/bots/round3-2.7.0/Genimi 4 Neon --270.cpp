// algo.cpp — High-Performance C++17 Billiards AI (v3)
// Architecture:
//   1) Ultra-fast exact 1:1 physics simulator (1/240s, pocketPassesThrough, corner/side pockets)
//      with moving-ball tracking & pair-skipping (zero heap allocation, exact bit-for-bit order).
//   2) Full-spectrum attack generation:
//      - Direct pots (all legal targets × 6 pockets, adaptive soft-to-firm speeds for 2.7.0 pocketPassesThrough)
//      - Combo / Plant shots (9/10-ball instant wins, Rotation high-point combos, 8-ball/Snooker plants)
//      - Carom / Cannon shots (9/10-ball & Rotation)
//      - 1-Cushion Bank shots (exact 0.79 cushion restitution math)
//      - 1-Cushion Kick-Pots (exact 0.79 cushion math)
//      - Full-face target sweep in single-target modes (discovers kisses, thin cuts, multi-rail banks, combos)
//   3) Exact potting window centering + ±0.45px coordinate-quantization robustness check
//      (prevents misses caused by integer JSON coordinate rounding).
//   4) Mode-specific next-turn & 2-step positional lookahead + intelligent 8-ball group selection
//      + Snooker high-value color maximization with exact color-respot simulation.
//   5) Opponent-aware safety / snooker defense (minimizes opponent's best attack + 360° escape)
//      and break-shot optimizer (golden-break & stable pot-break search).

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
#ifdef _MSC_VER
#include <intrin.h>
#endif

using namespace yigan;

namespace {

constexpr double DEG2RAD = PI / 180.0;
constexpr double RAD2DEG = 180.0 / PI;
constexpr double REST_SPEED2 = REST_SPEED * REST_SPEED;

// Precomputed pocket constants
constexpr double CAP_CORNER  = POCKET_R * POCKET_CORNER * CAPTURE;
constexpr double CAP_SIDE    = POCKET_R * POCKET_SIDE   * CAPTURE;
constexpr double CAP2_CORNER = CAP_CORNER * CAP_CORNER;
constexpr double CAP2_SIDE   = CAP_SIDE   * CAP_SIDE;
constexpr double MOUTH32_CORNER2 = (POCKET_R * POCKET_CORNER * 3.2) * (POCKET_R * POCKET_CORNER * 3.2);
constexpr double MOUTH32_SIDE2   = (POCKET_R * POCKET_SIDE   * 3.2) * (POCKET_R * POCKET_SIDE   * 3.2);

inline double pocketCaptureByIdx(int idx) {
    return POCKETS[idx].corner ? CAP_CORNER : CAP_SIDE;
}
inline double pocketCapture2ByIdx(int idx) {
    return POCKETS[idx].corner ? CAP2_CORNER : CAP2_SIDE;
}
inline double pocketMouth32_2ByIdx(int idx) {
    return POCKETS[idx].corner ? MOUTH32_CORNER2 : MOUTH32_SIDE2;
}

// ============================================================================
//  Ultra-Fast Exact Zero-Allocation Physics Simulator (1:1 with yigan_sim.h)
// ============================================================================
struct FastBall {
    int id = 0;
    int num = 0;
    int value = 0;
    BallType type = CUE;
    double x = 0, y = 0, vx = 0, vy = 0;
    bool active = false;
};

struct FastState {
    Mode mode = M_8BALL;
    double R = 11.2;
    int n = 0;
    int cueIdx = -1;
    FastBall b[24];

    int firstContactIdx = -1;
    int pottedCount = 0;
    int pottedIdx[24];
};

inline int fastNearestPocketIdx(double x, double y, double& outD2) {
    int best = 0;
    double dx0 = x - POCKETS[0].x, dy0 = y - POCKETS[0].y;
    double bd2 = dx0 * dx0 + dy0 * dy0;
    for (int i = 1; i < 6; i++) {
        double dx = x - POCKETS[i].x, dy = y - POCKETS[i].y;
        double d2 = dx * dx + dy * dy;
        if (d2 < bd2) {
            bd2 = d2;
            best = i;
        }
    }
    outD2 = bd2;
    return best;
}

inline bool fastPocketPassesThrough(const FastBall& b, int pi, double d2) {
    double r = pocketCaptureByIdx(pi);
    double d = std::sqrt(d2);
    if (d >= r || d < r * 0.35) return false;
    double sp2 = b.vx * b.vx + b.vy * b.vy;
    if (sp2 < 1.0) return false;
    double sp = std::sqrt(sp2);
    double dx = b.vx / sp, dy = b.vy / sp;
    double rx = b.x - POCKETS[pi].x, ry = b.y - POCKETS[pi].y;
    double proj = rx * dx + ry * dy;
    double perp2 = d2 - proj * proj;
    if (perp2 < 0.0) perp2 = 0.0;
    double rem = r * r - perp2;
    double half = rem > 0.0 ? std::sqrt(rem) : 0.0;
    return (2.0 * half) / sp <= POCKET_PASS_TIME;
}

// Single step returning whether any ball still has speed > REST_SPEED
inline bool fastSimulateStep(FastState& fs, uint32_t& movingMask, bool& checkInitialOverlap) {
    const double R = fs.R;
    const double twoR = 2.0 * R;
    const double twoR2 = twoR * twoR;
    const double dec = FRICTION * DT;
    const double dec2 = dec * dec;
    const int n = fs.n;

    uint32_t nextMoveMask = 0;

    // 1) Displacement + linear friction (only balls that are moving!)
    uint32_t m = movingMask;
    while (m) {
        int i = 0;
#ifdef _MSC_VER
        unsigned long idx;
        _BitScanForward(&idx, m);
        i = (int)idx;
#else
        i = __builtin_ctz(m);
#endif
        m &= (m - 1);
        FastBall& b = fs.b[i];
        if (!b.active) continue;
        b.x += b.vx * DT;
        b.y += b.vy * DT;
        double sp2 = b.vx * b.vx + b.vy * b.vy;
        if (sp2 > 0.0) {
            if (sp2 <= dec2) {
                b.vx = 0.0;
                b.vy = 0.0;
            } else {
                double sp = std::sqrt(sp2);
                double ns = (sp - dec) / sp;
                b.vx *= ns;
                b.vy *= ns;
                nextMoveMask |= (1u << i);
            }
        }
    }

    // 2) Pocket detection (check moving balls or all on step 0)
    uint32_t pm = checkInitialOverlap ? ((1u << n) - 1u) : movingMask;
    while (pm) {
        int i = 0;
#ifdef _MSC_VER
        unsigned long idx;
        _BitScanForward(&idx, pm);
        i = (int)idx;
#else
        i = __builtin_ctz(pm);
#endif
        pm &= (pm - 1);
        FastBall& b = fs.b[i];
        if (!b.active) continue;
        if (b.y > TABLE_Y + 42.0 && b.y < TABLE_Y + TABLE_H - 42.0) continue;
        double d2 = 0.0;
        int pi = fastNearestPocketIdx(b.x, b.y, d2);
        if (d2 < pocketCapture2ByIdx(pi) && !fastPocketPassesThrough(b, pi, d2)) {
            b.active = false;
            b.vx = 0.0;
            b.vy = 0.0;
            nextMoveMask &= ~(1u << i);
            fs.pottedIdx[fs.pottedCount++] = i;
        }
    }

    // 3) Ball-ball collisions: preserve exact (i < j) loop order, skip pairs where NEITHER ball moved!
    uint32_t activeMove = movingMask | nextMoveMask;
    for (int i = 0; i < n; i++) {
        FastBall& a = fs.b[i];
        if (!a.active) continue;
        bool aMoved = checkInitialOverlap || ((activeMove & (1u << i)) != 0);
        for (int j = i + 1; j < n; j++) {
            if (!aMoved && !(activeMove & (1u << j))) continue;
            FastBall& b = fs.b[j];
            if (!b.active) continue;
            double dx = b.x - a.x;
            if (dx >= twoR || dx <= -twoR) continue;
            double dy = b.y - a.y;
            if (dy >= twoR || dy <= -twoR) continue;
            double d2 = dx * dx + dy * dy;
            if (d2 >= twoR2) continue;
            double d = std::sqrt(d2);
            if (d < 0.0001) {
                dx = 0.01;
                dy = 0.0;
                d = 0.01;
            }
            double nx = dx / d, ny = dy / d;
            double overlap = (twoR - d) * 0.5;
            a.x -= nx * overlap;
            a.y -= ny * overlap;
            b.x += nx * overlap;
            b.y += ny * overlap;
            // Overlap separation moves both balls slightly -> mark both in activeMove for cushions/subsequent collisions
            activeMove |= (1u << i) | (1u << j);
            double rvx = b.vx - a.vx, rvy = b.vy - a.vy;
            double rel = rvx * nx + rvy * ny;
            if (rel < 0.0) {
                double imp = -(1.0 + BALL_E) * rel * 0.5;
                a.vx -= imp * nx;
                a.vy -= imp * ny;
                b.vx += imp * nx;
                b.vy += imp * ny;
                if (a.vx * a.vx + a.vy * a.vy > 0.0) nextMoveMask |= (1u << i);
                if (b.vx * b.vx + b.vy * b.vy > 0.0) nextMoveMask |= (1u << j);
                if (fs.firstContactIdx < 0 && (a.id == 0 || b.id == 0)) {
                    fs.firstContactIdx = (a.id == 0 ? j : i);
                }
            }
        }
    }

    // 4) Cushion bounce (only balls that moved or were nudged by collision)
    const double minX = TABLE_X + R, maxX = TABLE_X + TABLE_W - R;
    const double minY = TABLE_Y + R, maxY = TABLE_Y + TABLE_H - R;
    const double escMinX = TABLE_X - twoR, escMaxX = TABLE_X + TABLE_W + twoR;
    const double escMinY = TABLE_Y - twoR, escMaxY = TABLE_Y + TABLE_H + twoR;

    uint32_t cm = checkInitialOverlap ? ((1u << n) - 1u) : activeMove;
    while (cm) {
        int i = 0;
#ifdef _MSC_VER
        unsigned long idx;
        _BitScanForward(&idx, cm);
        i = (int)idx;
#else
        i = __builtin_ctz(cm);
#endif
        cm &= (cm - 1);
        FastBall& b = fs.b[i];
        if (!b.active) continue;
        if (b.x >= minX && b.x <= maxX && b.y >= minY && b.y <= maxY) continue;
        if (b.x < escMinX || b.x > escMaxX || b.y < escMinY || b.y > escMaxY) {
            double d2 = 0.0;
            int pi = fastNearestPocketIdx(b.x, b.y, d2);
            if (d2 < pocketMouth32_2ByIdx(pi)) {
                b.active = false;
                b.vx = 0.0;
                b.vy = 0.0;
                nextMoveMask &= ~(1u << i);
                fs.pottedIdx[fs.pottedCount++] = i;
                continue;
            }
            b.x = clampd(b.x, minX, maxX);
            b.y = clampd(b.y, minY, maxY);
            b.vx = 0.0;
            b.vy = 0.0;
            nextMoveMask &= ~(1u << i);
            continue;
        }
        if (b.x < minX) { b.x = minX; b.vx =  std::fabs(b.vx) * CUSHION; }
        if (b.x > maxX) { b.x = maxX; b.vx = -std::fabs(b.vx) * CUSHION; }
        if (b.y < minY) { b.y = minY; b.vy =  std::fabs(b.vy) * CUSHION; }
        if (b.y > maxY) { b.y = maxY; b.vy = -std::fabs(b.vy) * CUSHION; }
    }

    checkInitialOverlap = false;
    movingMask = nextMoveMask;

    // Check if any moving ball is above REST_SPEED
    uint32_t chk = nextMoveMask;
    while (chk) {
        int i = 0;
#ifdef _MSC_VER
        unsigned long idx;
        _BitScanForward(&idx, chk);
        i = (int)idx;
#else
        i = __builtin_ctz(chk);
#endif
        chk &= (chk - 1);
        const FastBall& b = fs.b[i];
        if (b.active && (b.vx * b.vx + b.vy * b.vy > REST_SPEED2)) return true;
    }
    return false;
}

inline bool fastShoot(FastState& fs, double angleRad, double power,
                      uint32_t legalMask = 0, bool abortOnFoul = false, int forbidBallIdx = -1) {
    if (fs.cueIdx < 0 || !fs.b[fs.cueIdx].active) return false;
    fs.firstContactIdx = -1;
    fs.pottedCount = 0;
    power = clampd(power, 0.1, 1.0);
    double speed = 230.0 + power * 1270.0;
    fs.b[fs.cueIdx].vx = std::cos(angleRad) * speed;
    fs.b[fs.cueIdx].vy = std::sin(angleRad) * speed;

    uint32_t movingMask = (1u << fs.cueIdx);
    bool checkInitialOverlap = true;
    bool moving = true;

    for (int steps = 0; steps < STEP_CAP; steps++) {
        if (!moving) return true;
        moving = fastSimulateStep(fs, movingMask, checkInitialOverlap);
        if (abortOnFoul) {
            if (!fs.b[fs.cueIdx].active) return false;
            if (fs.firstContactIdx >= 0 && legalMask != 0 && !(legalMask & (1u << fs.firstContactIdx))) {
                return false;
            }
            if (forbidBallIdx >= 0 && !fs.b[forbidBallIdx].active) return false;
        }
    }
    for (int i = 0; i < fs.n; i++) {
        if (fs.b[i].active) {
            fs.b[i].vx = 0.0;
            fs.b[i].vy = 0.0;
        }
    }
    return false;
}

inline void fastRespot(FastState& fs, int idx) {
    FastBall& b = fs.b[idx];
    b.active = true;
    b.vx = 0.0;
    b.vy = 0.0;
    double cy = TABLE_Y + TABLE_H * 0.5;
    b.x = TABLE_X + TABLE_W * 0.75;
    b.y = cy;
    double minSep = 2.0 * fs.R + 0.5;
    double minSep2 = minSep * minSep;
    for (int tries = 0; tries < 40; tries++) {
        bool clash = false;
        for (int i = 0; i < fs.n; i++) {
            if (i == idx || !fs.b[i].active) continue;
            double dx = fs.b[i].x - b.x, dy = fs.b[i].y - b.y;
            if (dx * dx + dy * dy < minSep2) { clash = true; break; }
        }
        if (!clash) break;
        b.x -= 2.0 * fs.R + 1.0;
        if (b.x < TABLE_X + fs.R * 2.0) {
            b.x = TABLE_X + TABLE_W * 0.75;
            b.y += 2.0 * fs.R + 1.0;
        }
    }
}

// ============================================================================
//  Mode & Rules Context
// ============================================================================
struct Context {
    FastState fs;
    Mode mode = M_8BALL;
    bool breakShot = false;
    bool openTable = false;
    bool inHand = false;
    int myGroup = -1; // 8-ball: -1 open, 0 solid, 1 stripe, 2 on-8
    std::string ballOn = "red";
    uint32_t legalMask = 0;
    std::vector<int> legalIdx;
    int eightIdx = -1;
    int forbidIdx = -1; // Early-8 ball index when forbidden
    int keyIdx = -1;
    int redsLeft = 0;
    int myOwnCount = 0;
    int oppOwnCount = 0;
};

inline Mode detectMode(const std::string& g) {
    if (g.find("八球") != std::string::npos) return M_8BALL;
    if (g.find("九球") != std::string::npos) return M_9BALL;
    if (g.find("十球") != std::string::npos) return M_10BALL;
    if (g.find("轮转") != std::string::npos) return M_ROTATION;
    if (g.find("6") != std::string::npos && g.find("斯诺克") != std::string::npos) return M_SNOOKER6;
    if (g.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

inline Context buildContext(const State& st) {
    Context ctx;
    ctx.mode = detectMode(st.game);
    ctx.fs.mode = ctx.mode;
    ctx.fs.R = st.R;
    ctx.breakShot = st.breakShot;
    ctx.openTable = st.openTable;
    ctx.inHand = st.inHand;
    ctx.ballOn = st.target.empty() ? "red" : st.target;

    ctx.fs.n = 0;
    ctx.fs.cueIdx = -1;
    for (const auto& bi : st.balls) {
        if (ctx.fs.n >= 24) break;
        int idx = ctx.fs.n++;
        FastBall& b = ctx.fs.b[idx];
        b.id = bi.id;
        b.num = bi.num;
        b.x = bi.x;
        b.y = bi.y;
        b.vx = 0.0;
        b.vy = 0.0;
        b.active = true;
        if (bi.type == 'Q' || bi.id == 0) {
            b.type = CUE;
            ctx.fs.cueIdx = idx;
        } else if (bi.type == 'S') {
            b.type = SOLID;
        } else if (bi.type == 'T') {
            b.type = STRIPE;
        } else if (bi.type == 'E') {
            b.type = EIGHT;
        } else if (bi.type == 'R') {
            b.type = RED;
            b.value = 1;
            ctx.redsLeft++;
        } else if (bi.type == 'C') {
            b.type = COLOR;
            b.value = bi.num;
        } else {
            b.type = SOLID;
        }
        if (ctx.mode == M_8BALL && b.num == 8 && b.id != 0) ctx.eightIdx = idx;
        if (ctx.mode == M_9BALL && b.num == 9 && b.id != 0) ctx.keyIdx = idx;
        if (ctx.mode == M_10BALL && b.num == 10 && b.id != 0) ctx.keyIdx = idx;
    }

    if (ctx.mode == M_8BALL) {
        if (ctx.openTable || ctx.breakShot) {
            ctx.myGroup = -1;
        } else {
            int inferred = -1;
            bool saw8 = false;
            for (const auto& c : st.cands) {
                if (c.target >= 1 && c.target <= 7) { inferred = 0; break; }
                if (c.target >= 9 && c.target <= 15) { inferred = 1; break; }
                if (c.target == 8) saw8 = true;
            }
            if (inferred >= 0) {
                ctx.myGroup = inferred;
            } else if (saw8) {
                ctx.myGroup = 2;
            } else {
                int sCnt = 0, tCnt = 0;
                for (int i = 0; i < ctx.fs.n; i++) {
                    if (ctx.fs.b[i].type == SOLID) sCnt++;
                    else if (ctx.fs.b[i].type == STRIPE) tCnt++;
                }
                if ((sCnt == 0 && tCnt > 0) || (tCnt == 0 && sCnt > 0)) ctx.myGroup = 2;
                else ctx.myGroup = -1;
            }
        }
    }

    ctx.legalMask = 0;
    ctx.legalIdx.clear();
    if (ctx.mode == M_9BALL || ctx.mode == M_10BALL || ctx.mode == M_ROTATION) {
        int bestIdx = -1, bestNum = 999;
        for (int i = 0; i < ctx.fs.n; i++) {
            if (i == ctx.fs.cueIdx || !ctx.fs.b[i].active) continue;
            if (ctx.fs.b[i].num < bestNum) {
                bestNum = ctx.fs.b[i].num;
                bestIdx = i;
            }
        }
        if (bestIdx >= 0) {
            ctx.legalIdx.push_back(bestIdx);
            ctx.legalMask |= (1u << bestIdx);
        }
    } else if (ctx.mode == M_8BALL) {
        if (ctx.myGroup == -1) {
            for (int i = 0; i < ctx.fs.n; i++) {
                if (i == ctx.fs.cueIdx || !ctx.fs.b[i].active) continue;
                if (ctx.fs.b[i].num != 8) {
                    ctx.legalIdx.push_back(i);
                    ctx.legalMask |= (1u << i);
                }
            }
            if (ctx.legalIdx.empty() && ctx.eightIdx >= 0) {
                ctx.legalIdx.push_back(ctx.eightIdx);
                ctx.legalMask |= (1u << ctx.eightIdx);
                ctx.myGroup = 2;
            }
        } else if (ctx.myGroup == 0 || ctx.myGroup == 1) {
            for (int i = 0; i < ctx.fs.n; i++) {
                if (i == ctx.fs.cueIdx || !ctx.fs.b[i].active) continue;
                if (ctx.fs.b[i].num != 8) {
                    if (typeOfNum(ctx.fs.b[i].num) == ctx.myGroup) {
                        ctx.legalIdx.push_back(i);
                        ctx.legalMask |= (1u << i);
                        ctx.myOwnCount++;
                    } else {
                        ctx.oppOwnCount++;
                    }
                }
            }
            if (ctx.legalIdx.empty() && ctx.eightIdx >= 0) {
                ctx.legalIdx.push_back(ctx.eightIdx);
                ctx.legalMask |= (1u << ctx.eightIdx);
                ctx.myGroup = 2;
            }
        } else {
            if (ctx.eightIdx >= 0 && ctx.fs.b[ctx.eightIdx].active) {
                ctx.legalIdx.push_back(ctx.eightIdx);
                ctx.legalMask |= (1u << ctx.eightIdx);
            }
            for (int i = 0; i < ctx.fs.n; i++) {
                if (i != ctx.fs.cueIdx && i != ctx.eightIdx && ctx.fs.b[i].active) ctx.oppOwnCount++;
            }
        }
        if (!ctx.breakShot && ctx.myGroup != 2) {
            ctx.forbidIdx = ctx.eightIdx;
        }
    } else {
        if (ctx.ballOn == "red") {
            for (int i = 0; i < ctx.fs.n; i++) {
                if (ctx.fs.b[i].active && ctx.fs.b[i].type == RED) {
                    ctx.legalIdx.push_back(i);
                    ctx.legalMask |= (1u << i);
                }
            }
        } else if (ctx.ballOn == "color" || ctx.ballOn == "last-color") {
            for (int i = 0; i < ctx.fs.n; i++) {
                if (ctx.fs.b[i].active && ctx.fs.b[i].type == COLOR) {
                    ctx.legalIdx.push_back(i);
                    ctx.legalMask |= (1u << i);
                }
            }
        } else {
            int val = std::atoi(ctx.ballOn.c_str());
            for (int i = 0; i < ctx.fs.n; i++) {
                if (ctx.fs.b[i].active && ctx.fs.b[i].type == COLOR && ctx.fs.b[i].value == val) {
                    ctx.legalIdx.push_back(i);
                    ctx.legalMask |= (1u << i);
                }
            }
            if (ctx.legalIdx.empty()) {
                for (int i = 0; i < ctx.fs.n; i++) {
                    if (ctx.fs.b[i].active && ctx.fs.b[i].type == COLOR) {
                        ctx.legalIdx.push_back(i);
                        ctx.legalMask |= (1u << i);
                    }
                }
            }
        }
    }

    return ctx;
}

// ============================================================================
//  Outcome Classification
// ============================================================================
struct ShotOutcome {
    bool foul = false;
    bool instantWin = false;
    bool instantLoss = false;
    bool continueTurn = false;
    bool wrongTypePotted = false;
    int pottedObjCount = 0;
    int ownPotted = 0;
    int oppPotted = 0;
    int points = 0;
    int chosenGroup = -1;
};

inline ShotOutcome classifyShot(const Context& ctx, const FastState& after) {
    ShotOutcome o;
    bool cuePotted = (after.cueIdx < 0 || !after.b[after.cueIdx].active);

    bool eightPotted = false;
    bool keyPotted = false;
    int firstObjIdx = -1;
    int solidPotted = 0, stripePotted = 0;

    for (int k = 0; k < after.pottedCount; k++) {
        int idx = after.pottedIdx[k];
        if (idx == after.cueIdx) continue;
        o.pottedObjCount++;
        if (firstObjIdx < 0) firstObjIdx = idx;
        const FastBall& b = after.b[idx];
        if (ctx.mode == M_8BALL) {
            if (b.num == 8) eightPotted = true;
            else if (b.num < 8) solidPotted++;
            else stripePotted++;
        } else if (ctx.mode == M_9BALL && b.num == 9) {
            keyPotted = true;
        } else if (ctx.mode == M_10BALL && b.num == 10) {
            keyPotted = true;
        } else if (ctx.mode == M_ROTATION) {
            o.points += b.num;
        } else {
            int v = (b.type == RED) ? 1 : b.value;
            o.points += v;
            if (ctx.ballOn == "red" && b.type != RED) o.wrongTypePotted = true;
            if (ctx.ballOn != "red" && b.type == RED) o.wrongTypePotted = true;
        }
    }

    bool firstLegal = (after.firstContactIdx >= 0) && ((ctx.legalMask & (1u << after.firstContactIdx)) != 0);
    if (ctx.mode == M_8BALL && ctx.breakShot) {
        firstLegal = (after.firstContactIdx >= 0);
    }

    if (ctx.mode == M_8BALL) {
        if (ctx.breakShot) {
            if (!firstLegal || cuePotted) { o.foul = true; return o; }
            int non8 = o.pottedObjCount - (eightPotted ? 1 : 0);
            o.continueTurn = (non8 > 0);
            o.ownPotted = non8;
            return o;
        }
        if (eightPotted) {
            if (ctx.myGroup == 2 && firstLegal && !cuePotted) { o.instantWin = true; return o; }
            o.instantLoss = true;
            o.foul = true;
            return o;
        }
        if (!firstLegal || cuePotted) { o.foul = true; return o; }
        if (ctx.openTable || ctx.myGroup == -1) {
            if (o.pottedObjCount > 0) {
                int g0 = typeOfNum(after.b[firstObjIdx].num);
                o.chosenGroup = g0;
                o.ownPotted = (g0 == 0) ? solidPotted : stripePotted;
                o.oppPotted = (g0 == 0) ? stripePotted : solidPotted;
                o.continueTurn = true;
            }
        } else if (ctx.myGroup == 0 || ctx.myGroup == 1) {
            o.chosenGroup = ctx.myGroup;
            o.ownPotted = (ctx.myGroup == 0) ? solidPotted : stripePotted;
            o.oppPotted = (ctx.myGroup == 0) ? stripePotted : solidPotted;
            o.continueTurn = (o.pottedObjCount > 0);
        }
        return o;
    }

    if (ctx.mode == M_9BALL || ctx.mode == M_10BALL) {
        if (!firstLegal || cuePotted) { o.foul = true; return o; }
        if (keyPotted) { o.instantWin = true; return o; }
        o.continueTurn = (o.pottedObjCount > 0);
        o.ownPotted = o.pottedObjCount;
        return o;
    }

    if (ctx.mode == M_ROTATION) {
        if (!firstLegal || cuePotted) { o.foul = true; return o; }
        o.continueTurn = (o.points > 0);
        o.ownPotted = o.pottedObjCount;
        return o;
    }

    // Snooker / 6-Red
    if (!firstLegal || cuePotted) { o.foul = true; return o; }
    o.continueTurn = (o.pottedObjCount > 0);
    o.ownPotted = o.pottedObjCount;
    return o;
}

// ============================================================================
//  Fast Geometric Path & Position Evaluation
// ============================================================================
inline double fastSegDist2(double ax, double ay, double bx, double by, double px, double py) {
    double dx = bx - ax, dy = by - ay;
    double l2 = dx * dx + dy * dy;
    if (l2 < 1e-12) {
        double ex = px - ax, ey = py - ay;
        return ex * ex + ey * ey;
    }
    double t = ((px - ax) * dx + (py - ay) * dy) / l2;
    if (t < 0.0) t = 0.0;
    else if (t > 1.0) t = 1.0;
    double ex = px - (ax + t * dx), ey = py - (ay + t * dy);
    return ex * ex + ey * ey;
}

inline bool fastPathClear(const FastState& fs, double ax, double ay, double bx, double by,
                          int ignoreA, int ignoreB, double thresh) {
    double th2 = thresh * thresh;
    for (int i = 0; i < fs.n; i++) {
        if (i == ignoreA || i == ignoreB || !fs.b[i].active) continue;
        if (fastSegDist2(ax, ay, bx, by, fs.b[i].x, fs.b[i].y) < th2) return false;
    }
    return true;
}

inline double geomPotEase(const FastState& fs, int tIdx, int pi, double cx, double cy) {
    const FastBall& t = fs.b[tIdx];
    const Pocket& p = POCKETS[pi];
    double R = fs.R;

    double pdx = p.x - t.x, pdy = p.y - t.y;
    double objDist = std::sqrt(pdx * pdx + pdy * pdy);
    if (objDist < 2.0 * R) return 0.0;
    double odx = pdx / objDist, ody = pdy / objDist;

    double gx = t.x - odx * 2.0 * R;
    double gy = t.y - ody * 2.0 * R;
    double margin = R + 0.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return 0.0;

    double cdx = gx - cx, cdy = gy - cy;
    double cueDist = std::sqrt(cdx * cdx + cdy * cdy);
    if (cueDist < 2.0 * R) return 0.0;
    double udx = cdx / cueDist, udy = cdy / cueDist;

    double cutCos = udx * odx + udy * ody;
    if (cutCos < 0.14) return 0.0;
    double cutDeg = std::acos(clampd(cutCos, -1.0, 1.0)) * RAD2DEG;
    if (cutDeg > 78.0) return 0.0;

    double clearTh = 2.0 * R - 0.6;
    if (!fastPathClear(fs, cx, cy, gx, gy, fs.cueIdx, tIdx, clearTh)) return 0.0;
    if (!fastPathClear(fs, t.x, t.y, p.x, p.y, tIdx, fs.cueIdx, clearTh)) return 0.0;

    if (!p.corner && std::fabs(ody) < 0.30) return 0.0;

    double ease = 108.0 - cutDeg * 1.18 - cueDist * 0.045 - objDist * 0.068;
    if (!p.corner) ease -= 14.0;
    if (cueDist < 48.0) ease -= (48.0 - cueDist) * 0.15;
    if (objDist < 120.0) ease += (120.0 - objDist) * 0.08;
    return ease > 2.0 ? ease : 2.0;
}

inline double evalEightBallGroupQuality(const FastState& fs, int group) {
    double score = 0.0;
    int cnt = 0;
    for (int i = 0; i < fs.n; i++) {
        const FastBall& b = fs.b[i];
        if (!b.active || i == fs.cueIdx || b.num == 8) continue;
        if (typeOfNum(b.num) != group) continue;
        cnt++;
        int openPockets = 0;
        for (int pi = 0; pi < 6; pi++) {
            double d = hypot2(POCKETS[pi].x - b.x, POCKETS[pi].y - b.y);
            if (d < 2.0 * fs.R) continue;
            if (fastPathClear(fs, b.x, b.y, POCKETS[pi].x, POCKETS[pi].y, i, fs.cueIdx, 2.0 * fs.R - 0.8)) {
                openPockets++;
            }
        }
        score += openPockets * 8.0;
        double edgeDist = std::min({b.x - TABLE_X, TABLE_X + TABLE_W - b.x,
                                    b.y - TABLE_Y, TABLE_Y + TABLE_H - b.y});
        if (edgeDist < fs.R + 6.0) score -= 12.0;
        for (int j = 0; j < fs.n; j++) {
            if (j == i || j == fs.cueIdx || !fs.b[j].active) continue;
            if (hypot2(b.x - fs.b[j].x, b.y - fs.b[j].y) < 3.0 * fs.R) score -= 10.0;
        }
    }
    score += (7 - cnt) * 35.0;
    return score;
}

inline double evalPositionForTargets(const FastState& fs, const std::vector<int>& targets,
                                     Mode mode, bool weightSnookerValue, int& outPottableCount) {
    outPottableCount = 0;
    if (fs.cueIdx < 0 || !fs.b[fs.cueIdx].active || targets.empty()) return -100.0;
    double cx = fs.b[fs.cueIdx].x, cy = fs.b[fs.cueIdx].y;

    double best1 = 0.0, best2 = 0.0;
    double minDistToTarget = 1e9;
    bool hasDirectLine = false;

    for (int tIdx : targets) {
        if (!fs.b[tIdx].active) continue;
        double d = hypot2(fs.b[tIdx].x - cx, fs.b[tIdx].y - cy);
        if (d < minDistToTarget) minDistToTarget = d;
        if (!hasDirectLine && fastPathClear(fs, cx, cy, fs.b[tIdx].x, fs.b[tIdx].y, fs.cueIdx, tIdx, 2.0 * fs.R - 1.0)) {
            hasDirectLine = true;
        }

        double bestForBall = 0.0;
        for (int pi = 0; pi < 6; pi++) {
            double e = geomPotEase(fs, tIdx, pi, cx, cy);
            if (e > bestForBall) bestForBall = e;
        }
        if (bestForBall > 0.0) {
            outPottableCount++;
            double w = bestForBall;
            if (weightSnookerValue && fs.b[tIdx].type == COLOR) {
                w += fs.b[tIdx].value * 15.0;
            }
            if (w > best1) {
                best2 = best1;
                best1 = w;
            } else if (w > best2) {
                best2 = w;
            }
        }
    }

    double score = best1 * 2.5 + best2 * 0.60;
    if (outPottableCount == 0) {
        score -= 58.0;
        if (!hasDirectLine) score -= 72.0; // snookered!
        score -= minDistToTarget * 0.068;
    } else {
        double railDist = std::min({cx - TABLE_X, TABLE_X + TABLE_W - cx,
                                    cy - TABLE_Y, TABLE_Y + TABLE_H - cy});
        if (railDist < fs.R + 8.0) score -= 14.0;
        if (targets.size() >= 2) {
            double distCenter = hypot2(cx - (TABLE_X + TABLE_W * 0.5), cy - (TABLE_Y + TABLE_H * 0.5));
            score -= distCenter * 0.025;
        }
    }

    if ((mode == M_9BALL || mode == M_10BALL || mode == M_ROTATION) && targets.size() == 1) {
        int t0 = targets[0];
        int next2Idx = -1, next2Num = 999;
        for (int i = 0; i < fs.n; i++) {
            if (i == fs.cueIdx || i == t0 || !fs.b[i].active) continue;
            if (fs.b[i].num < next2Num) { next2Num = fs.b[i].num; next2Idx = i; }
        }
        if (next2Idx >= 0 && outPottableCount > 0) {
            double d2 = hypot2(fs.b[next2Idx].x - cx, fs.b[next2Idx].y - cy);
            score -= d2 * 0.018;
        }
        if (mode == M_9BALL || mode == M_10BALL) {
            int keyNum = (mode == M_10BALL) ? 10 : 9;
            int kIdx = -1;
            for (int i = 0; i < fs.n; i++) {
                if (fs.b[i].active && fs.b[i].num == keyNum) { kIdx = i; break; }
            }
            if (kIdx >= 0 && kIdx != t0) {
                double dk = hypot2(fs.b[kIdx].x - fs.b[t0].x, fs.b[kIdx].y - fs.b[t0].y);
                if (dk < 220.0) score += 12.0;
            }
        }
    }

    return score;
}

inline double evalMyNextTurn(const Context& ctx, FastState after, const ShotOutcome& out) {
    if (ctx.mode == M_SNOOKER || ctx.mode == M_SNOOKER6) {
        for (int k = 0; k < after.pottedCount; k++) {
            int idx = after.pottedIdx[k];
            if (idx != after.cueIdx && after.b[idx].type == COLOR) {
                fastRespot(after, idx);
            }
        }
    }

    std::vector<int> nextTargets;
    bool weightColor = false;

    if (ctx.mode == M_9BALL || ctx.mode == M_10BALL || ctx.mode == M_ROTATION) {
        int bestIdx = -1, bestNum = 999;
        for (int i = 0; i < after.n; i++) {
            if (i == after.cueIdx || !after.b[i].active) continue;
            if (after.b[i].num < bestNum) { bestNum = after.b[i].num; bestIdx = i; }
        }
        if (bestIdx >= 0) nextTargets.push_back(bestIdx);
    } else if (ctx.mode == M_8BALL) {
        int g = (ctx.myGroup >= 0) ? ctx.myGroup : out.chosenGroup;
        if (g == 0 || g == 1) {
            for (int i = 0; i < after.n; i++) {
                if (i == after.cueIdx || !after.b[i].active || after.b[i].num == 8) continue;
                if (typeOfNum(after.b[i].num) == g) nextTargets.push_back(i);
            }
            if (nextTargets.empty() && ctx.eightIdx >= 0 && after.b[ctx.eightIdx].active) {
                nextTargets.push_back(ctx.eightIdx);
            }
        } else {
            for (int i = 0; i < after.n; i++) {
                if (i == after.cueIdx || !after.b[i].active || after.b[i].num == 8) continue;
                nextTargets.push_back(i);
            }
        }
    } else {
        int reds = 0;
        for (int i = 0; i < after.n; i++) {
            if (after.b[i].active && after.b[i].type == RED) reds++;
        }
        bool nextIsColor = (ctx.ballOn == "red") || (reds == 0);
        if (nextIsColor) {
            weightColor = true;
            for (int i = 0; i < after.n; i++) {
                if (after.b[i].active && after.b[i].type == COLOR) nextTargets.push_back(i);
            }
        } else {
            for (int i = 0; i < after.n; i++) {
                if (after.b[i].active && after.b[i].type == RED) nextTargets.push_back(i);
            }
        }
    }

    int pottableCnt = 0;
    double pos = evalPositionForTargets(after, nextTargets, ctx.mode, weightColor, pottableCnt);

    // Snooker: reward position on high-value colors (Black/Pink/Blue)
    if ((ctx.mode == M_SNOOKER || ctx.mode == M_SNOOKER6) && weightColor && after.cueIdx >= 0) {
        double cx = after.b[after.cueIdx].x, cy = after.b[after.cueIdx].y;
        for (int tIdx : nextTargets) {
            if (after.b[tIdx].value >= 6) {
                double bestE = 0.0;
                for (int pi = 0; pi < 6; pi++) bestE = std::max(bestE, geomPotEase(after, tIdx, pi, cx, cy));
                if (bestE > 25.0) pos += (after.b[tIdx].value - 4) * 20.0;
            }
        }
    }

    // 8-ball: huge bonus for getting clean shot on the 8-ball!
    if (ctx.mode == M_8BALL && nextTargets.size() == 1 && nextTargets[0] == ctx.eightIdx && pottableCnt > 0) {
        pos += 95.0;
    }

    // 8-ball open table: smart group selection
    if (ctx.mode == M_8BALL && (ctx.openTable || ctx.myGroup == -1) && !ctx.breakShot && out.chosenGroup >= 0) {
        double myQ = evalEightBallGroupQuality(after, out.chosenGroup);
        double oppQ = evalEightBallGroupQuality(after, 1 - out.chosenGroup);
        pos += (myQ - oppQ) * 0.50;
    }

    return pos;
}

inline double evalOpponentThreat(const Context& ctx, FastState after) {
    if (ctx.mode == M_SNOOKER || ctx.mode == M_SNOOKER6) {
        for (int k = 0; k < after.pottedCount; k++) {
            int idx = after.pottedIdx[k];
            if (idx != after.cueIdx && after.b[idx].type == COLOR) {
                fastRespot(after, idx);
            }
        }
    }

    std::vector<int> oppTargets;
    bool weightColor = false;

    if (ctx.mode == M_9BALL || ctx.mode == M_10BALL || ctx.mode == M_ROTATION) {
        int bestIdx = -1, bestNum = 999;
        for (int i = 0; i < after.n; i++) {
            if (i == after.cueIdx || !after.b[i].active) continue;
            if (after.b[i].num < bestNum) { bestNum = after.b[i].num; bestIdx = i; }
        }
        if (bestIdx >= 0) oppTargets.push_back(bestIdx);
    } else if (ctx.mode == M_8BALL) {
        if (ctx.openTable || ctx.myGroup == -1 || ctx.breakShot) {
            for (int i = 0; i < after.n; i++) {
                if (i == after.cueIdx || !after.b[i].active || after.b[i].num == 8) continue;
                oppTargets.push_back(i);
            }
        } else {
            int oppG = (ctx.myGroup == 0) ? 1 : (ctx.myGroup == 1 ? 0 : -1);
            if (oppG >= 0) {
                for (int i = 0; i < after.n; i++) {
                    if (i == after.cueIdx || !after.b[i].active || after.b[i].num == 8) continue;
                    if (typeOfNum(after.b[i].num) == oppG) oppTargets.push_back(i);
                }
            } else {
                for (int i = 0; i < after.n; i++) {
                    if (i == after.cueIdx || !after.b[i].active || after.b[i].num == 8) continue;
                    oppTargets.push_back(i);
                }
            }
            if (oppTargets.empty() && ctx.eightIdx >= 0 && after.b[ctx.eightIdx].active) {
                oppTargets.push_back(ctx.eightIdx);
            }
        }
    } else {
        int reds = 0;
        for (int i = 0; i < after.n; i++) {
            if (after.b[i].active && after.b[i].type == RED) reds++;
        }
        bool oppOnColor = (ctx.ballOn == "red") || (reds == 0);
        if (oppOnColor) {
            weightColor = true;
            for (int i = 0; i < after.n; i++) {
                if (after.b[i].active && after.b[i].type == COLOR) oppTargets.push_back(i);
            }
        } else {
            for (int i = 0; i < after.n; i++) {
                if (after.b[i].active && after.b[i].type == RED) oppTargets.push_back(i);
            }
        }
    }

    int oppPottable = 0;
    double threat = evalPositionForTargets(after, oppTargets, ctx.mode, weightColor, oppPottable);
    if ((ctx.mode == M_9BALL || ctx.mode == M_10BALL) && oppTargets.size() == 1 && oppPottable > 0) {
        threat += 25.0;
    }
    return threat;
}

// ============================================================================
//  Candidate Shot Generation (Direct, Combo, Carom, Bank, Kick)
// ============================================================================
struct RawCand {
    double angle = 0.0;
    double estPower = 0.55;
    double geomScore = 0.0;
    int targetIdx = -1;
    int pocketIdx = -1;
    int kind = 0; // 0=direct, 1=combo, 2=bank, 3=kick, 4=carom
};

inline bool oneCushionAimPoint(double sx, double sy, double tx, double ty, double R, int rail,
                               double& hx, double& hy) {
    if (rail == 0) {
        double rx = TABLE_X + R;
        double d1 = sx - rx, d2 = tx - rx;
        if (d1 < 5.0 || d2 < 5.0) return false;
        double w1 = CUSHION * d1;
        hx = rx;
        hy = sy + (ty - sy) * (w1 / (w1 + d2));
        return hy > TABLE_Y + R + 16.0 && hy < TABLE_Y + TABLE_H - R - 16.0;
    } else if (rail == 1) {
        double rx = TABLE_X + TABLE_W - R;
        double d1 = rx - sx, d2 = rx - tx;
        if (d1 < 5.0 || d2 < 5.0) return false;
        double w1 = CUSHION * d1;
        hx = rx;
        hy = sy + (ty - sy) * (w1 / (w1 + d2));
        return hy > TABLE_Y + R + 16.0 && hy < TABLE_Y + TABLE_H - R - 16.0;
    } else if (rail == 2) {
        double ry = TABLE_Y + R;
        double d1 = sy - ry, d2 = ty - ry;
        if (d1 < 5.0 || d2 < 5.0) return false;
        double w1 = CUSHION * d1;
        hy = ry;
        hx = sx + (tx - sx) * (w1 / (w1 + d2));
        if (std::fabs(hx - (TABLE_X + TABLE_W * 0.5)) < 24.0) return false;
        return hx > TABLE_X + R + 20.0 && hx < TABLE_X + TABLE_W - R - 20.0;
    } else {
        double ry = TABLE_Y + TABLE_H - R;
        double d1 = ry - sy, d2 = ry - ty;
        if (d1 < 5.0 || d2 < 5.0) return false;
        double w1 = CUSHION * d1;
        hy = ry;
        hx = sx + (tx - sx) * (w1 / (w1 + d2));
        if (std::fabs(hx - (TABLE_X + TABLE_W * 0.5)) < 24.0) return false;
        return hx > TABLE_X + R + 20.0 && hx < TABLE_X + TABLE_W - R - 20.0;
    }
}

inline std::vector<RawCand> generateAttackCandidates(const Context& ctx) {
    std::vector<RawCand> out;
    if (ctx.fs.cueIdx < 0) return out;
    const FastBall& cue = ctx.fs.b[ctx.fs.cueIdx];
    const double R = ctx.fs.R;
    const double margin = R + 0.5;

    // 1) Direct pots
    for (int tIdx : ctx.legalIdx) {
        const FastBall& t = ctx.fs.b[tIdx];
        if (!t.active) continue;
        for (int pi = 0; pi < 6; pi++) {
            const Pocket& p = POCKETS[pi];
            double pdx = p.x - t.x, pdy = p.y - t.y;
            double objDist = std::sqrt(pdx * pdx + pdy * pdy);
            if (objDist < 1.8 * R) continue;
            double odx = pdx / objDist, ody = pdy / objDist;

            double gx = t.x - odx * 2.0 * R;
            double gy = t.y - ody * 2.0 * R;
            if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
                gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;

            double cdx = gx - cue.x, cdy = gy - cue.y;
            double cueDist = std::sqrt(cdx * cdx + cdy * cdy);
            if (cueDist < 1.8 * R) continue;
            double udx = cdx / cueDist, udy = cdy / cueDist;

            double cutCos = udx * odx + udy * ody;
            if (cutCos < 0.05) continue;
            double cutDeg = std::acos(clampd(cutCos, -1.0, 1.0)) * RAD2DEG;

            bool clear1 = fastPathClear(ctx.fs, cue.x, cue.y, gx, gy, ctx.fs.cueIdx, tIdx, 1.80 * R);
            bool clear2 = fastPathClear(ctx.fs, t.x, t.y, p.x, p.y, tIdx, ctx.fs.cueIdx, 1.70 * R);
            if (!clear1 || !clear2) continue;

            double score = 1100.0 - cutDeg * 9.0 - cueDist * 0.22 - objDist * 0.35;
            if (!p.corner) score -= 28.0;
            if (ctx.mode == M_SNOOKER || ctx.mode == M_SNOOKER6) {
                score += (t.type == COLOR ? t.value : 1) * 60.0;
            }
            if (ctx.mode == M_8BALL && t.num == 8) score += 250.0;

            RawCand rc;
            rc.angle = std::atan2(cdy, cdx);
            rc.estPower = clampd(0.24 + cutDeg / 90.0 * 0.22 + (cueDist + objDist) / 1600.0, 0.22, 0.85);
            rc.geomScore = score;
            rc.targetIdx = tIdx;
            rc.pocketIdx = pi;
            rc.kind = 0;
            out.push_back(rc);
        }
    }

    // 2) Combo / Plant shots AND Carom shots
    {
        std::vector<int> secondBalls;
        for (int i = 0; i < ctx.fs.n; i++) {
            if (i == ctx.fs.cueIdx || !ctx.fs.b[i].active) continue;
            if (ctx.mode == M_9BALL || ctx.mode == M_10BALL) {
                secondBalls.push_back(i);
            } else if (ctx.mode == M_ROTATION && ctx.fs.b[i].num >= 5) {
                secondBalls.push_back(i);
            } else if (ctx.mode == M_8BALL && ctx.myGroup >= 0 && ctx.myGroup <= 1 &&
                       ctx.fs.b[i].num != 8 && typeOfNum(ctx.fs.b[i].num) == ctx.myGroup) {
                secondBalls.push_back(i);
            } else if ((ctx.mode == M_SNOOKER || ctx.mode == M_SNOOKER6) &&
                       ctx.ballOn == "red" && ctx.fs.b[i].type == RED) {
                secondBalls.push_back(i);
            }
        }

        for (int tIdx : ctx.legalIdx) {
            const FastBall& t = ctx.fs.b[tIdx];
            if (!t.active) continue;
            for (int bIdx : secondBalls) {
                if (bIdx == tIdx) continue;
                const FastBall& b2 = ctx.fs.b[bIdx];
                bool isKeyBall = (ctx.mode == M_9BALL && b2.num == 9) || (ctx.mode == M_10BALL && b2.num == 10);

                for (int pi = 0; pi < 6; pi++) {
                    const Pocket& p = POCKETS[pi];
                    double d2p = hypot2(p.x - b2.x, p.y - b2.y);
                    if (d2p < 2.0 * R) continue;
                    double dir2x = (p.x - b2.x) / d2p, dir2y = (p.y - b2.y) / d2p;
                    double g2x = b2.x - dir2x * 2.0 * R;
                    double g2y = b2.y - dir2y * 2.0 * R;

                    // 2a) Combo: cue -> t -> b2 -> pocket
                    double dtg2 = hypot2(g2x - t.x, g2y - t.y);
                    if (dtg2 >= 1.5 * R && dtg2 <= 520.0) {
                        double dir1x = (g2x - t.x) / dtg2, dir1y = (g2y - t.y) / dtg2;
                        double cut2Cos = dir1x * dir2x + dir1y * dir2y;
                        if (cut2Cos >= 0.35) {
                            double g1x = t.x - dir1x * 2.0 * R;
                            double g1y = t.y - dir1y * 2.0 * R;
                            if (g1x >= TABLE_X + margin && g1x <= TABLE_X + TABLE_W - margin &&
                                g1y >= TABLE_Y + margin && g1y <= TABLE_Y + TABLE_H - margin) {
                                double dcg1 = hypot2(g1x - cue.x, g1y - cue.y);
                                if (dcg1 >= 1.8 * R) {
                                    double udx = (g1x - cue.x) / dcg1, udy = (g1y - cue.y) / dcg1;
                                    double cut1Cos = udx * dir1x + udy * dir1y;
                                    if (cut1Cos >= 0.25 &&
                                        fastPathClear(ctx.fs, cue.x, cue.y, g1x, g1y, ctx.fs.cueIdx, tIdx, 1.80 * R) &&
                                        fastPathClear(ctx.fs, t.x, t.y, g2x, g2y, tIdx, bIdx, 1.80 * R) &&
                                        fastPathClear(ctx.fs, b2.x, b2.y, p.x, p.y, bIdx, tIdx, 1.75 * R)) {
                                        double cut1Deg = std::acos(clampd(cut1Cos, -1.0, 1.0)) * RAD2DEG;
                                        double cut2Deg = std::acos(clampd(cut2Cos, -1.0, 1.0)) * RAD2DEG;
                                        double score = 860.0 - cut1Deg * 6.5 - cut2Deg * 8.0 - (dcg1 + dtg2 + d2p) * 0.25;
                                        if (isKeyBall) score += 620.0;
                                        else if (ctx.mode == M_ROTATION) score += b2.num * 28.0;

                                        RawCand rc;
                                        rc.angle = std::atan2(g1y - cue.y, g1x - cue.x);
                                        rc.estPower = clampd(0.42 + (dcg1 + dtg2 + d2p) / 1550.0, 0.36, 0.90);
                                        rc.geomScore = score;
                                        rc.targetIdx = bIdx;
                                        rc.pocketIdx = pi;
                                        rc.kind = 1;
                                        out.push_back(rc);
                                    }
                                }
                            }
                        }
                    }

                    // 2b) Carom / Cannon (cue -> t -> deflects into b2 -> pocket)
                    if (isKeyBall || (ctx.mode == M_ROTATION && b2.num >= 8)) {
                        double dt = hypot2(t.x - cue.x, t.y - cue.y);
                        double db = hypot2(g2x - t.x, g2y - t.y);
                        if (dt > 2.2 * R && db > 2.0 * R && db < 420.0) {
                            double tx2 = (g2x - t.x) / db, ty2 = (g2y - t.y) / db;
                            double nx1 = -ty2, ny1 = tx2;
                            double nx2 =  ty2, ny2 = -tx2;
                            for (int side = 0; side < 2; side++) {
                                double nx = (side == 0) ? nx1 : nx2;
                                double ny = (side == 0) ? ny1 : ny2;
                                double g1x = t.x - nx * 2.0 * R;
                                double g1y = t.y - ny * 2.0 * R;
                                double dcg = hypot2(g1x - cue.x, g1y - cue.y);
                                if (dcg < 2.0 * R) continue;
                                double udx = (g1x - cue.x) / dcg, udy = (g1y - cue.y) / dcg;
                                double un = udx * nx + udy * ny;
                                double ut = udx * tx2 + udy * ty2;
                                if (un < 0.15 || un > 0.92 || ut < 0.25) continue;
                                double cg2x = g2x - g1x, cg2y = g2y - g1y;
                                double dgg = hypot2(cg2x, cg2y);
                                if (dgg < 2.0 * R) continue;
                                double c2cos = (cg2x / dgg) * dir2x + (cg2y / dgg) * dir2y;
                                if (c2cos < 0.45) continue;
                                if (!fastPathClear(ctx.fs, cue.x, cue.y, g1x, g1y, ctx.fs.cueIdx, tIdx, 1.80 * R)) continue;
                                if (!fastPathClear(ctx.fs, g1x, g1y, g2x, g2y, tIdx, bIdx, 1.80 * R)) continue;
                                if (!fastPathClear(ctx.fs, b2.x, b2.y, p.x, p.y, bIdx, tIdx, 1.75 * R)) continue;

                                RawCand rc;
                                rc.angle = std::atan2(g1y - cue.y, g1x - cue.x);
                                rc.estPower = clampd(0.55 + (dcg + dgg + d2p) / 1500.0, 0.45, 0.94);
                                rc.geomScore = (isKeyBall ? 1380.0 : 920.0) - (dcg + dgg + d2p) * 0.25;
                                rc.targetIdx = bIdx;
                                rc.pocketIdx = pi;
                                rc.kind = 4;
                                out.push_back(rc);
                            }
                        }
                    }
                }
            }
        }
    }

    // 3) 1-Cushion Bank shots
    int easyDirects = 0;
    for (const auto& c : out) if (c.kind == 0 && c.geomScore > 650.0) easyDirects++;
    bool singleTargetMode = (ctx.mode == M_9BALL || ctx.mode == M_10BALL || ctx.mode == M_ROTATION ||
                             (ctx.mode == M_8BALL && ctx.myGroup == 2));

    if (easyDirects < 2 || singleTargetMode) {
        for (int tIdx : ctx.legalIdx) {
            const FastBall& t = ctx.fs.b[tIdx];
            if (!t.active) continue;
            for (int pi = 0; pi < 6; pi++) {
                const Pocket& p = POCKETS[pi];
                for (int rail = 0; rail < 4; rail++) {
                    if (rail == 0 && p.x <= TABLE_X + 1.0) continue;
                    if (rail == 1 && p.x >= TABLE_X + TABLE_W - 1.0) continue;
                    if (rail == 2 && p.y <= TABLE_Y + 1.0) continue;
                    if (rail == 3 && p.y >= TABLE_Y + TABLE_H - 1.0) continue;

                    double hx, hy;
                    if (!oneCushionAimPoint(t.x, t.y, p.x, p.y, R, rail, hx, hy)) continue;

                    double d1 = hypot2(hx - t.x, hy - t.y);
                    double d2 = hypot2(p.x - hx, p.y - hy);
                    if (d1 < 2.0 * R || d2 < 2.0 * R || d1 + d2 > 1150.0) continue;
                    double odx = (hx - t.x) / d1, ody = (hy - t.y) / d1;

                    double gx = t.x - odx * 2.0 * R;
                    double gy = t.y - ody * 2.0 * R;
                    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
                        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;

                    double cd = hypot2(gx - cue.x, gy - cue.y);
                    if (cd < 1.8 * R) continue;
                    double udx = (gx - cue.x) / cd, udy = (gy - cue.y) / cd;
                    double cutCos = udx * odx + udy * ody;
                    if (cutCos < 0.25) continue;
                    double cutDeg = std::acos(clampd(cutCos, -1.0, 1.0)) * RAD2DEG;

                    if (!fastPathClear(ctx.fs, cue.x, cue.y, gx, gy, ctx.fs.cueIdx, tIdx, 1.80 * R)) continue;
                    if (!fastPathClear(ctx.fs, t.x, t.y, hx, hy, tIdx, ctx.fs.cueIdx, 1.80 * R)) continue;
                    if (!fastPathClear(ctx.fs, hx, hy, p.x, p.y, tIdx, ctx.fs.cueIdx, 1.80 * R)) continue;

                    RawCand rc;
                    rc.angle = std::atan2(gy - cue.y, gx - cue.x);
                    rc.estPower = clampd(0.48 + (cd + d1 + d2) / 1700.0, 0.40, 0.92);
                    rc.geomScore = 640.0 - cutDeg * 6.0 - (cd + d1 + d2) * 0.22;
                    rc.targetIdx = tIdx;
                    rc.pocketIdx = pi;
                    rc.kind = 2;
                    out.push_back(rc);
                }
            }
        }
    }

    // 4) 1-Cushion Kick-Pots
    if (easyDirects == 0) {
        for (int tIdx : ctx.legalIdx) {
            const FastBall& t = ctx.fs.b[tIdx];
            if (!t.active) continue;
            for (int pi = 0; pi < 6; pi++) {
                const Pocket& p = POCKETS[pi];
                double d2p = hypot2(p.x - t.x, p.y - t.y);
                if (d2p < 2.0 * R) continue;
                double odx = (p.x - t.x) / d2p, ody = (p.y - t.y) / d2p;
                double gx = t.x - odx * 2.0 * R;
                double gy = t.y - ody * 2.0 * R;
                if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
                    gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;
                if (!fastPathClear(ctx.fs, t.x, t.y, p.x, p.y, tIdx, ctx.fs.cueIdx, 1.80 * R)) continue;

                for (int rail = 0; rail < 4; rail++) {
                    double hx, hy;
                    if (!oneCushionAimPoint(cue.x, cue.y, gx, gy, R, rail, hx, hy)) continue;
                    double d1 = hypot2(hx - cue.x, hy - cue.y);
                    double d2 = hypot2(gx - hx, gy - hy);
                    if (d1 < 2.0 * R || d2 < 2.0 * R || d1 + d2 > 1150.0) continue;
                    double udx = (gx - hx) / d2, udy = (gy - hy) / d2;
                    double cutCos = udx * odx + udy * ody;
                    if (cutCos < 0.30) continue;
                    if (!fastPathClear(ctx.fs, cue.x, cue.y, hx, hy, ctx.fs.cueIdx, tIdx, 1.80 * R)) continue;
                    if (!fastPathClear(ctx.fs, hx, hy, gx, gy, ctx.fs.cueIdx, tIdx, 1.80 * R)) continue;

                    double cutDeg = std::acos(clampd(cutCos, -1.0, 1.0)) * RAD2DEG;
                    RawCand rc;
                    rc.angle = std::atan2(hy - cue.y, hx - cue.x);
                    rc.estPower = clampd(0.48 + (d1 + d2 + d2p) / 1700.0, 0.40, 0.92);
                    rc.geomScore = 560.0 - cutDeg * 6.0 - (d1 + d2 + d2p) * 0.22;
                    rc.targetIdx = tIdx;
                    rc.pocketIdx = pi;
                    rc.kind = 3;
                    out.push_back(rc);
                }
            }
        }
    }

    std::sort(out.begin(), out.end(), [](const RawCand& a, const RawCand& b) {
        return a.geomScore > b.geomScore;
    });

    if (out.size() > 16) out.resize(16);
    return out;
}

// ============================================================================
//  Robustness & Multi-Power Evaluation
// ============================================================================
struct EvaluatedShot {
    bool valid = false;
    double angle = 0.0;
    double power = 0.5;
    double totalScore = -1e18;
    double marginDeg = 0.0;
    int robustness = 0; // 0..4 under ±0.45px perturbation
    bool instantWin = false;
    bool isSafety = false;
    const char* tag = "pot";
};

inline bool isAcceptablePot(const Context& ctx, const ShotOutcome& o) {
    if (o.instantWin) return true;
    if (o.foul || o.instantLoss) return false;
    if (!o.continueTurn) return false;
    if (o.wrongTypePotted) return false;
    if (ctx.mode == M_8BALL && (ctx.myGroup == 0 || ctx.myGroup == 1) && o.ownPotted == 0) return false;
    return true;
}

inline bool testCleanPot(const Context& ctx, double angle, double power,
                         FastState& outAfter, ShotOutcome& outOutcome) {
    outAfter = ctx.fs;
    fastShoot(outAfter, angle, power, ctx.legalMask, true, ctx.forbidIdx);
    outOutcome = classifyShot(ctx, outAfter);
    return isAcceptablePot(ctx, outOutcome);
}

inline int measureQuantizationRobustness(const Context& ctx, double angle, double power, int contactIdx) {
    double px = -std::sin(angle) * 0.45;
    double py =  std::cos(angle) * 0.45;
    int pass = 0;
    static const double shifts[4][4] = {
        { 1.0,  1.0, -1.0, -1.0},
        {-1.0, -1.0,  1.0,  1.0},
        { 1.0,  1.0,  0.0,  0.0},
        {-1.0, -1.0,  0.0,  0.0},
    };
    for (int s = 0; s < 4; s++) {
        FastState pert = ctx.fs;
        pert.b[pert.cueIdx].x += px * shifts[s][0];
        pert.b[pert.cueIdx].y += py * shifts[s][1];
        if (contactIdx >= 0 && contactIdx != pert.cueIdx) {
            pert.b[contactIdx].x += px * shifts[s][2];
            pert.b[contactIdx].y += py * shifts[s][3];
        }
        fastShoot(pert, angle, power, ctx.legalMask, true, ctx.forbidIdx);
        ShotOutcome o = classifyShot(ctx, pert);
        if (isAcceptablePot(ctx, o)) pass++;
    }
    return pass;
}

inline double findWindowCenter(const Context& ctx, double baseAngle, double power,
                               double& outMarginDeg, FastState& outMidAfter, ShotOutcome& outMidOutcome) {
    static const double stepsDeg[] = {0.16, 0.36, 0.65, 1.05, 1.55};
    double leftGood = 0.0, rightGood = 0.0;
    double leftBad = -0.16, rightBad = 0.16;
    bool foundLeftBad = false, foundRightBad = false;

    FastState tmp;
    ShotOutcome tmpOut;

    for (double sd : stepsDeg) {
        if (testCleanPot(ctx, baseAngle + sd * DEG2RAD, power, tmp, tmpOut)) {
            rightGood = sd;
        } else {
            rightBad = sd;
            foundRightBad = true;
            break;
        }
    }
    if (foundRightBad) {
        double mid = 0.5 * (rightGood + rightBad);
        if (testCleanPot(ctx, baseAngle + mid * DEG2RAD, power, tmp, tmpOut)) rightGood = mid;
    }

    for (double sd : stepsDeg) {
        if (testCleanPot(ctx, baseAngle - sd * DEG2RAD, power, tmp, tmpOut)) {
            leftGood = -sd;
        } else {
            leftBad = -sd;
            foundLeftBad = true;
            break;
        }
    }
    if (foundLeftBad) {
        double mid = 0.5 * (leftGood + leftBad);
        if (testCleanPot(ctx, baseAngle + mid * DEG2RAD, power, tmp, tmpOut)) leftGood = mid;
    }

    double centerDeg = 0.5 * (leftGood + rightGood);
    double centerAngle = baseAngle + centerDeg * DEG2RAD;
    outMarginDeg = rightGood - leftGood;

    if (!testCleanPot(ctx, centerAngle, power, outMidAfter, outMidOutcome)) {
        centerAngle = baseAngle;
        testCleanPot(ctx, centerAngle, power, outMidAfter, outMidOutcome);
    }
    return centerAngle;
}

inline double scoreAttackOutcome(const Context& ctx, const FastState& after, const ShotOutcome& o,
                                 double marginDeg, int robustness, int kind) {
    if (o.instantWin) {
        return 100000.0 + robustness * 4000.0 + std::min(marginDeg, 3.0) * 1500.0;
    }

    double score = 1000.0;

    // 1) Reliability under ±0.5px JSON quantization
    score += robustness * 125.0; // 0..500
    score += std::min(marginDeg, 2.2) * 115.0; // 0..253
    if (marginDeg < 0.25) score -= 200.0;
    if (robustness <= 1) score -= 250.0;
    if (kind == 1) score -= 18.0;
    if (kind == 2) score -= 38.0;
    if (kind == 3) score -= 50.0;
    if (kind == 4) score -= 32.0;

    // 2) Immediate reward
    if (ctx.mode == M_ROTATION) {
        score += o.points * 38.0;
    } else if (ctx.mode == M_SNOOKER || ctx.mode == M_SNOOKER6) {
        score += o.points * 72.0;
    } else if (ctx.mode == M_8BALL) {
        score += o.ownPotted * 55.0;
        score -= o.oppPotted * 100.0;
    } else {
        score += o.ownPotted * 48.0;
    }

    // 3) Next-shot position evaluation
    double nextPos = evalMyNextTurn(ctx, after, o);
    score += nextPos * 1.30;

    return score;
}

inline void refineAndRecordPot(const Context& ctx, double seedAng, double p, int kind,
                               const char* tag, EvaluatedShot& bestPot) {
    double marginDeg = 0.0;
    FastState midAfter;
    ShotOutcome midOut;
    double midAng = findWindowCenter(ctx, seedAng, p, marginDeg, midAfter, midOut);

    int rob = 4;
    if (marginDeg < 1.3) {
        rob = measureQuantizationRobustness(ctx, midAng, p, midAfter.firstContactIdx);
    }

    double sc = scoreAttackOutcome(ctx, midAfter, midOut, marginDeg, rob, kind);
    if (sc > bestPot.totalScore) {
        bestPot.valid = true;
        bestPot.angle = midAng;
        bestPot.power = p;
        bestPot.totalScore = sc;
        bestPot.marginDeg = marginDeg;
        bestPot.robustness = rob;
        bestPot.instantWin = midOut.instantWin;
        bestPot.tag = tag;
    }
}

// ============================================================================
//  Direct Sweep Discovery (for 1-target modes: 9/10-ball, Rotation, 8-ball on-8)
// ============================================================================
inline void sweepSingleTargetPots(const Context& ctx, EvaluatedShot& bestPot,
                                  const std::chrono::steady_clock::time_point& tStart) {
    if (ctx.fs.cueIdx < 0 || ctx.legalIdx.size() != 1) return;
    int tIdx = ctx.legalIdx[0];
    const FastBall& cue = ctx.fs.b[ctx.fs.cueIdx];
    const FastBall& t = ctx.fs.b[tIdx];
    double d = hypot2(t.x - cue.x, t.y - cue.y);
    if (d < 1.8 * ctx.fs.R) return;

    double baseAng = std::atan2(t.y - cue.y, t.x - cue.x);
    double maxHitRad = std::asin(clampd((1.95 * ctx.fs.R) / d, 0.0, 0.995));

    static const double sweepPows[] = {0.34, 0.56, 0.80};
    const int N = 22;
    for (int i = -N; i <= N; i++) {
        double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - tStart).count();
        if (ms > 24.0) return;

        double frac = (double)i / (double)N;
        double a = baseAng + frac * maxHitRad;
        for (double p : sweepPows) {
            FastState after = ctx.fs;
            fastShoot(after, a, p, ctx.legalMask, true, ctx.forbidIdx);
            ShotOutcome o = classifyShot(ctx, after);
            if (isAcceptablePot(ctx, o)) {
                refineAndRecordPot(ctx, a, p, 1, o.instantWin ? "sweep-win" : "sweep-pot", bestPot);
                if (bestPot.instantWin && bestPot.robustness >= 4) return;
            }
        }
    }
}

// ============================================================================
//  Break Shot Optimizer
// ============================================================================
inline EvaluatedShot optimizeBreakShot(const Context& ctx) {
    EvaluatedShot best;
    if (ctx.fs.cueIdx < 0) return best;
    const FastBall& cue = ctx.fs.b[ctx.fs.cueIdx];

    int apexIdx = -1;
    double bestD = 1e18;
    if (!ctx.legalIdx.empty()) {
        for (int idx : ctx.legalIdx) {
            double d = hypot2(ctx.fs.b[idx].x - cue.x, ctx.fs.b[idx].y - cue.y);
            if (d < bestD) { bestD = d; apexIdx = idx; }
        }
    } else {
        for (int i = 0; i < ctx.fs.n; i++) {
            if (i == ctx.fs.cueIdx || !ctx.fs.b[i].active) continue;
            double d = hypot2(ctx.fs.b[i].x - cue.x, ctx.fs.b[i].y - cue.y);
            if (d < bestD) { bestD = d; apexIdx = i; }
        }
    }
    if (apexIdx < 0) return best;

    double baseAng = std::atan2(ctx.fs.b[apexIdx].y - cue.y, ctx.fs.b[apexIdx].x - cue.x);

    if (ctx.mode == M_SNOOKER || ctx.mode == M_SNOOKER6) {
        std::vector<double> testAngles;
        int topRed = apexIdx, botRed = apexIdx;
        for (int i = 0; i < ctx.fs.n; i++) {
            if (ctx.fs.b[i].active && ctx.fs.b[i].type == RED) {
                if (ctx.fs.b[i].y < ctx.fs.b[topRed].y) topRed = i;
                if (ctx.fs.b[i].y > ctx.fs.b[botRed].y) botRed = i;
            }
        }
        double angTop = std::atan2(ctx.fs.b[topRed].y - cue.y, ctx.fs.b[topRed].x - cue.x);
        double angBot = std::atan2(ctx.fs.b[botRed].y - cue.y, ctx.fs.b[botRed].x - cue.x);
        for (double d = -2.0; d <= 2.01; d += 0.5) {
            testAngles.push_back(angTop + d * DEG2RAD);
            testAngles.push_back(angBot + d * DEG2RAD);
        }
        for (double d = -1.5; d <= 1.51; d += 0.5) {
            testAngles.push_back(baseAng + d * DEG2RAD);
        }
        static const double snkPowers[] = {0.38, 0.55, 0.72, 0.90};

        for (double a : testAngles) {
            for (double p : snkPowers) {
                FastState after = ctx.fs;
                fastShoot(after, a, p);
                ShotOutcome o = classifyShot(ctx, after);
                if (o.foul || o.instantLoss || o.wrongTypePotted) continue;

                double sc = 0.0;
                if (o.continueTurn) {
                    FastState a1 = ctx.fs, a2 = ctx.fs;
                    fastShoot(a1, a + 0.25 * DEG2RAD, p);
                    fastShoot(a2, a - 0.25 * DEG2RAD, p);
                    ShotOutcome o1 = classifyShot(ctx, a1);
                    ShotOutcome o2 = classifyShot(ctx, a2);
                    int stab = (!o1.foul && o1.continueTurn && !o1.wrongTypePotted ? 1 : 0) +
                               (!o2.foul && o2.continueTurn && !o2.wrongTypePotted ? 1 : 0);
                    sc = 850.0 + stab * 220.0 + o.points * 40.0 + evalMyNextTurn(ctx, after, o);
                } else {
                    double oppThreat = evalOpponentThreat(ctx, after);
                    sc = 300.0 - oppThreat * 1.6;
                    if (after.b[after.cueIdx].x < TABLE_X + TABLE_W * 0.42) sc += 45.0;
                }
                if (sc > best.totalScore) {
                    best.valid = true;
                    best.angle = a;
                    best.power = p;
                    best.totalScore = sc;
                    best.tag = "snooker-break";
                }
            }
        }
        return best;
    }

    static const double offsetsDeg[] = {
        0.0, -0.25, 0.25, -0.5, 0.5, -0.8, 0.8, -1.15, 1.15,
        -1.55, 1.55, -2.0, 2.0, -2.5, 2.5, -3.1, 3.1, -3.8, 3.8
    };
    static const double powers[] = {0.98, 0.90, 0.80, 0.68};

    for (double off : offsetsDeg) {
        double a = baseAng + off * DEG2RAD;
        for (double p : powers) {
            FastState after = ctx.fs;
            fastShoot(after, a, p);
            ShotOutcome o = classifyShot(ctx, after);
            if (o.foul || o.instantLoss) continue;

            double sc = 0.0;
            if (o.instantWin) {
                FastState a1 = ctx.fs, a2 = ctx.fs;
                fastShoot(a1, a + 0.15 * DEG2RAD, p);
                fastShoot(a2, a - 0.15 * DEG2RAD, p);
                ShotOutcome o1 = classifyShot(ctx, a1);
                ShotOutcome o2 = classifyShot(ctx, a2);
                int stab = (o1.instantWin ? 1 : 0) + (o2.instantWin ? 1 : 0);
                sc = 100000.0 + stab * 5000.0;
            } else if (o.continueTurn) {
                FastState a1 = ctx.fs, a2 = ctx.fs;
                fastShoot(a1, a + 0.20 * DEG2RAD, p);
                fastShoot(a2, a - 0.20 * DEG2RAD, p);
                ShotOutcome o1 = classifyShot(ctx, a1);
                ShotOutcome o2 = classifyShot(ctx, a2);
                int stab = (!o1.foul && o1.continueTurn ? 1 : 0) + (!o2.foul && o2.continueTurn ? 1 : 0);
                int noFoul = (!o1.foul ? 1 : 0) + (!o2.foul ? 1 : 0);
                sc = 900.0 + stab * 180.0 + noFoul * 80.0 + o.ownPotted * 95.0 + o.points * 24.0;
                sc += evalMyNextTurn(ctx, after, o) * 1.05;
            } else {
                double oppThreat = evalOpponentThreat(ctx, after);
                sc = 220.0 - oppThreat * 1.6;
            }

            if (sc > best.totalScore) {
                best.valid = true;
                best.angle = a;
                best.power = p;
                best.totalScore = sc;
                best.instantWin = o.instantWin;
                best.tag = o.instantWin ? "golden-break" : (o.continueTurn ? "pot-break" : "safe-break");
            }
        }
    }
    return best;
}

// ============================================================================
//  Safety / Snooker Defense Optimizer
// ============================================================================
inline EvaluatedShot findBestSafety(const Context& ctx, EvaluatedShot& outBonusPot) {
    EvaluatedShot bestSafe;
    if (ctx.fs.cueIdx < 0) return bestSafe;
    const FastBall& cue = ctx.fs.b[ctx.fs.cueIdx];
    const double R = ctx.fs.R;

    struct SafeCand {
        double angle;
        double power;
    };
    std::vector<SafeCand> cands;
    cands.reserve(128);

    std::vector<int> targets = ctx.legalIdx;
    if (targets.size() > 4) {
        std::sort(targets.begin(), targets.end(), [&](int a, int b) {
            return hypot2(ctx.fs.b[a].x - cue.x, ctx.fs.b[a].y - cue.y) <
                   hypot2(ctx.fs.b[b].x - cue.x, ctx.fs.b[b].y - cue.y);
        });
        targets.resize(4);
    }

    for (int tIdx : targets) {
        const FastBall& t = ctx.fs.b[tIdx];
        double d = hypot2(t.x - cue.x, t.y - cue.y);
        double baseAng = std::atan2(t.y - cue.y, t.x - cue.x);
        double maxHitRad = std::asin(clampd((1.88 * R) / std::max(d, 2.0 * R), 0.0, 0.99));

        bool directClear = fastPathClear(ctx.fs, cue.x, cue.y, t.x, t.y, ctx.fs.cueIdx, tIdx, 1.8 * R);
        if (directClear) {
            static const double fracs[] = {0.0, 0.30, -0.30, 0.60, -0.60, 0.85, -0.85};
            static const double pows[] = {0.15, 0.28, 0.46, 0.68};
            for (double f : fracs) {
                for (double p : pows) {
                    cands.push_back({baseAng + f * maxHitRad, p});
                }
            }
        } else {
            static const double fracs[] = {0.55, -0.55, 0.82, -0.82, 0.0};
            for (double f : fracs) {
                cands.push_back({baseAng + f * maxHitRad, 0.42});
            }
        }

        for (int rail = 0; rail < 4; rail++) {
            double hx, hy;
            if (!oneCushionAimPoint(cue.x, cue.y, t.x, t.y, R, rail, hx, hy)) continue;
            if (!fastPathClear(ctx.fs, cue.x, cue.y, hx, hy, ctx.fs.cueIdx, tIdx, 1.7 * R)) continue;
            if (!fastPathClear(ctx.fs, hx, hy, t.x, t.y, ctx.fs.cueIdx, tIdx, 1.7 * R)) continue;
            double ka = std::atan2(hy - cue.y, hx - cue.x);
            cands.push_back({ka, 0.38});
            cands.push_back({ka, 0.58});
            cands.push_back({ka, 0.78});
            cands.push_back({ka + 0.5 * DEG2RAD, 0.52});
            cands.push_back({ka - 0.5 * DEG2RAD, 0.52});
        }
    }

    auto evalCand = [&](double a, double p) {
        FastState after = ctx.fs;
        fastShoot(after, a, p, ctx.legalMask, true, ctx.forbidIdx);
        ShotOutcome o = classifyShot(ctx, after);
        if (o.foul || o.instantLoss) return;

        if (isAcceptablePot(ctx, o)) {
            int rob = measureQuantizationRobustness(ctx, a, p, after.firstContactIdx);
            if (rob >= 2) {
                double sc = scoreAttackOutcome(ctx, after, o, 0.5, rob, 1);
                if (sc > outBonusPot.totalScore) {
                    outBonusPot.valid = true;
                    outBonusPot.angle = a;
                    outBonusPot.power = p;
                    outBonusPot.totalScore = sc;
                    outBonusPot.robustness = rob;
                    outBonusPot.instantWin = o.instantWin;
                    outBonusPot.tag = "safety-pot";
                }
            }
            return;
        }

        double oppThreat = evalOpponentThreat(ctx, after);
        double sc = 500.0 - oppThreat * 2.1;

        if (ctx.mode == M_8BALL) sc -= o.oppPotted * 130.0;
        if (o.wrongTypePotted) sc -= 160.0;

        // Slight tie-breaker to move the target ball a bit out of deadlocked clusters in Rotation/9-ball
        if (ctx.legalIdx.size() == 1) {
            int t0 = ctx.legalIdx[0];
            double moved = hypot2(after.b[t0].x - ctx.fs.b[t0].x, after.b[t0].y - ctx.fs.b[t0].y);
            if (moved > 15.0) sc += 8.0;
        }

        // Verify legal first contact robustness (±0.35°) so we never accidentally foul!
        FastState a1 = ctx.fs, a2 = ctx.fs;
        fastShoot(a1, a + 0.35 * DEG2RAD, p, ctx.legalMask, true, ctx.forbidIdx);
        fastShoot(a2, a - 0.35 * DEG2RAD, p, ctx.legalMask, true, ctx.forbidIdx);
        ShotOutcome o1 = classifyShot(ctx, a1);
        ShotOutcome o2 = classifyShot(ctx, a2);
        if (o1.foul || o1.instantLoss) sc -= 210.0;
        if (o2.foul || o2.instantLoss) sc -= 210.0;

        if (sc > bestSafe.totalScore) {
            bestSafe.valid = true;
            bestSafe.angle = a;
            bestSafe.power = p;
            bestSafe.totalScore = sc;
            bestSafe.isSafety = true;
            bestSafe.tag = "safety";
        }
    };

    for (const auto& sc : cands) {
        evalCand(sc.angle, sc.power);
    }

    if (!bestSafe.valid) {
        for (int deg = 0; deg < 360; deg += 3) {
            double a = deg * DEG2RAD;
            evalCand(a, 0.58);
            if (!bestSafe.valid) evalCand(a, 0.85);
        }
    }

    return bestSafe;
}

// ============================================================================
//  Main Decision Pipeline
// ============================================================================
inline EvaluatedShot decideBestShot(const Context& ctx, const State& st) {
    auto tStart = std::chrono::steady_clock::now();
    auto elapsedMs = [&]() {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - tStart).count();
    };

    // 1) Break shot
    if (ctx.breakShot) {
        EvaluatedShot brk = optimizeBreakShot(ctx);
        if (brk.valid) return brk;
    }

    // 2) Attack candidate generation & multi-power window calibration
    std::vector<RawCand> rawCands = generateAttackCandidates(ctx);

    EvaluatedShot bestPot;
    int calibratedGoodCount = 0;

    static const double searchOffsetsDeg[] = {
        0.0, 0.20, -0.20, 0.45, -0.45, 0.78, -0.78, 1.18, -1.18, 1.65, -1.65
    };
    // Soft-to-firm powers to master 2.7.0 pocketPassesThrough + position play
    static const double posPowers[] = {0.20, 0.32, 0.46, 0.62, 0.80};

    for (size_t ci = 0; ci < rawCands.size(); ci++) {
        if (ci >= 3 && elapsedMs() > 16.0) break;
        if (bestPot.instantWin && bestPot.robustness >= 4 && bestPot.marginDeg >= 0.5) break;
        if (calibratedGoodCount >= 5 && elapsedMs() > 9.0) break;

        const RawCand& rc = rawCands[ci];

        bool found = false;
        double workAng = rc.angle;
        double workPow = rc.estPower;
        FastState workAfter;
        ShotOutcome workOut;

        double tryPows[3] = {
            rc.estPower,
            clampd(rc.estPower * 0.60, 0.18, 0.48),
            clampd(rc.estPower * 1.25, 0.58, 0.90)
        };
        for (double offDeg : searchOffsetsDeg) {
            double a = rc.angle + offDeg * DEG2RAD;
            for (int pi = 0; pi < 3; pi++) {
                if (testCleanPot(ctx, a, tryPows[pi], workAfter, workOut)) {
                    found = true;
                    workAng = a;
                    workPow = tryPows[pi];
                    break;
                }
            }
            if (found) break;
        }
        if (!found) continue;
        calibratedGoodCount++;

        double evalPowers[6];
        int nEvalPow = 0;
        evalPowers[nEvalPow++] = workPow;
        for (double p : posPowers) {
            bool dup = false;
            for (int k = 0; k < nEvalPow; k++) {
                if (std::fabs(evalPowers[k] - p) < 0.07) { dup = true; break; }
            }
            if (!dup) evalPowers[nEvalPow++] = p;
        }

        const char* tag = (rc.kind == 0) ? "pot" :
                          (rc.kind == 1 ? "combo" :
                          (rc.kind == 2 ? "bank" :
                          (rc.kind == 3 ? "kick" : "carom")));

        for (int pi = 0; pi < nEvalPow; pi++) {
            double p = evalPowers[pi];
            double seedAng = workAng;
            FastState seedAfter;
            ShotOutcome seedOut;
            bool ok = false;

            if (pi == 0) {
                ok = true;
                seedAfter = workAfter;
                seedOut = workOut;
            } else {
                static const double microOff[] = {0.0, 0.20, -0.20, 0.45, -0.45, 0.78, -0.78};
                for (double mo : microOff) {
                    if (testCleanPot(ctx, workAng + mo * DEG2RAD, p, seedAfter, seedOut)) {
                        seedAng = workAng + mo * DEG2RAD;
                        ok = true;
                        break;
                    }
                }
            }
            if (!ok) continue;

            refineAndRecordPot(ctx, seedAng, p, rc.kind, tag, bestPot);
        }
    }

    // 2.5) Full-face sweep for single-target modes when no rock-solid pot found yet
    bool singleTarget = (ctx.legalIdx.size() == 1);
    if (singleTarget && (!bestPot.valid || bestPot.robustness < 3) && elapsedMs() < 20.0) {
        sweepSingleTargetPots(ctx, bestPot, tStart);
    }

    // 3) Attack vs Safety decision
    bool potVeryReliable = bestPot.valid && (
        bestPot.instantWin ||
        bestPot.robustness >= 3 ||
        (bestPot.robustness >= 2 && bestPot.marginDeg >= 0.45)
    );

    if (potVeryReliable) {
        return bestPot;
    }

    EvaluatedShot bonusPot;
    EvaluatedShot bestSafe = findBestSafety(ctx, bonusPot);

    if (bonusPot.valid && bonusPot.robustness >= 2 &&
        (!bestPot.valid || bonusPot.totalScore > bestPot.totalScore)) {
        return bonusPot;
    }

    if (bestPot.valid) {
        if (bestPot.robustness >= 2 && (!bestSafe.valid || bestSafe.totalScore < 460.0)) {
            return bestPot;
        }
        if (bestPot.robustness >= 1 && (!bestSafe.valid || bestSafe.totalScore < 300.0)) {
            return bestPot;
        }
    }

    if (bestSafe.valid) {
        return bestSafe;
    }

    if (bestPot.valid) {
        return bestPot;
    }

    EvaluatedShot fallback;
    if (ctx.fs.cueIdx >= 0 && !ctx.legalIdx.empty()) {
        const FastBall& cue = ctx.fs.b[ctx.fs.cueIdx];
        int bestT = ctx.legalIdx[0];
        double bd = 1e18;
        for (int tIdx : ctx.legalIdx) {
            double d = hypot2(ctx.fs.b[tIdx].x - cue.x, ctx.fs.b[tIdx].y - cue.y);
            if (d < bd) { bd = d; bestT = tIdx; }
        }
        fallback.valid = true;
        fallback.angle = std::atan2(ctx.fs.b[bestT].y - cue.y, ctx.fs.b[bestT].x - cue.x);
        fallback.power = 0.45;
        fallback.tag = "fallback";
    }
    return fallback;
}

} // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;

    State st = parseState(stateJson);
    Context ctx = buildContext(st);
    EvaluatedShot shot = decideBestShot(ctx, st);

    char buf[256];
    if (shot.valid) {
        double deg = shot.angle * RAD2DEG;
        double powPct = clampd(shot.power * 100.0, 10.0, 100.0);
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.4f,\"power\":%.2f,\"reason\":\"%s\"}",
                      deg, powPct, shot.tag);
        out = buf;
    } else if (!st.cands.empty()) {
        std::snprintf(buf, sizeof buf,
                      "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"cand-fallback\"}",
                      st.cands[0].id.c_str(), st.cands[0].powerPct);
        out = buf;
    } else {
        out = "{\"angle\":0,\"power\":45,\"reason\":\"empty-fallback\"}";
    }
    return out.c_str();
}
