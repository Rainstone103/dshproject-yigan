// algo.cpp — 一杆清台 AI 算法
// 核心思路：
//   1. 用物理步长反推精确的“幽灵球”接触步数与力度，使目标球以低速到达袋口
//      （高速球会触发 0.8s 快速通过规则，这是几何候选命中率低的真正原因）。
//   2. 对每个可进球候选做解析求解 + 物理模拟验证，避免只信 A1。
//   3. 结合走位/防守评估选择最佳一杆；没有可靠进球时打安全球。
#include "player_api.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace yigan;

#ifdef PROFILE_PHASES
#include <chrono>
static double pSolveMs = 0, pEvalMs = 0, pOppMs = 0, pGeoMs = 0;
static int pSolveCalls = 0, pEvalCalls = 0, pOppCalls = 0;
#define PT0 auto _pt = std::chrono::steady_clock::now()
#define PTADD(var) var += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - _pt).count()
#define PTCNT(var) var++
#else
#define PT0
#define PTADD(var)
#define PTCNT(var)
#endif

namespace {

// 8 球分组无法从输入直接读出（裁判把 players 里的组别固定写成 "-"），
// 因此跨回合记录：是谁在开放球桌上先合法进球，从而确定我方组别。
struct History {
    bool haveGroup = false;
    int myGroup = -1;
    bool lastOpen = true;
    bool lastSimFoul = false;
    bool lastSimContinue = false;
    std::vector<int> prevPotted;
    std::vector<int> lastSimPotted;
    std::vector<int> prevCandNums;
    double lastSimCueX = 0, lastSimCueY = 0;
};
History H;

bool hasNum(const std::vector<int>& v, int n) {
    for (int x : v) if (x == n) return true;
    return false;
}

// 裁判下发坐标时做了取整；真机坐标在 [r, r+1) 区间内。+0.5 是无偏估计。
constexpr double COORD_BIAS = 0.5;

Mode modeFromName(const std::string& s) {
    if (s.find("6") != std::string::npos && s.find("斯诺克") != std::string::npos) return M_SNOOKER6;
    if (s.find("斯诺克") != std::string::npos) return M_SNOOKER;
    if (s.find("九球") != std::string::npos) return M_9BALL;
    if (s.find("十球") != std::string::npos) return M_10BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    return M_8BALL;
}

Game buildGame(const State& st, int knownGroup) {
    Game g;
    g.mode = modeFromName(st.game);
    g.R = st.R > 1 ? st.R : 11.2;

    for (const auto& b : st.balls) {
        Ball x;
        x.id = b.id;
        x.num = b.num;
        x.x = b.x + COORD_BIAS;
        x.y = b.y + COORD_BIAS;
        x.active = true;
        switch (b.type) {
            case 'Q': x.type = CUE; break;
            case 'S': x.type = SOLID; break;
            case 'T': x.type = STRIPE; break;
            case 'E': x.type = EIGHT; break;
            case 'R': x.type = RED; break;
            case 'C': x.type = COLOR; x.value = b.num; break;
            default: x.type = CUE; break;
        }
        g.balls.push_back(x);
    }

    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.ballOn = st.target.empty() ? std::string("red") : st.target;

    int reds = 0;
    for (auto& b : g.balls) if (b.active && b.type == RED) reds++;
    g.redsLeft = reds;

    if (g.mode == M_8BALL) {
        int grp = -1;
        if (!st.openTable) {
            // 8 球分组后，裁判给的候选只会来自“当前击球方”的合法目标（外加规则上的黑八）。
            // cands 里的 target 是球号而不是内部 id，直接用它反推我方组别，跨局也无需记忆。
            for (const auto& c : st.cands) {
                if (c.target != 8) {
                    grp = typeOfNum(c.target);
                    break;
                }
            }
            if (grp < 0) {
                // 候选里只剩黑八：我方组已清空，台面上剩下的非黑八都是对方的。
                for (const auto& b : g.balls) {
                    if (b.active && b.id != 0 && b.num != 8) {
                        grp = 1 - typeOfNum(b.num);
                        break;
                    }
                }
                if (grp < 0) grp = 0;
            }
        }
        g.players[g.current].group = grp;
        g.players[1 - g.current].group = (grp >= 0 ? 1 - grp : -1);
    }
    return g;
}

void updateHistoryBefore(const State& st) {
    if (st.breakShot) {
        H = History();
        H.lastOpen = true;
        return;
    }
    if (st.openTable) {
        H.haveGroup = false;
        H.myGroup = -1;
        return;
    }
    if (H.haveGroup) return;

    std::vector<int> newPotted;
    for (int n : st.potted)
        if (!hasNum(H.prevPotted, n)) newPotted.push_back(n);

    bool wePot = false;
    int ourType = -1;
    if (H.lastOpen && !H.lastSimFoul && !H.lastSimPotted.empty()) {
        bool anyMatch = false;
        for (int n : H.lastSimPotted) {
            if (n == 8) continue;
            if (hasNum(newPotted, n)) {
                anyMatch = true;
                if (ourType < 0) ourType = typeOfNum(n);
            }
        }
        double cx = st.cue.size() == 2 ? st.cue[0] + COORD_BIAS : -1e9;
        double cy = st.cue.size() == 2 ? st.cue[1] + COORD_BIAS : -1e9;
        double cueDelta = hypot2(cx - H.lastSimCueX, cy - H.lastSimCueY);
        if (anyMatch) {
            wePot = true;
        } else if (H.lastSimContinue && cueDelta < 25.0) {
            for (int n : newPotted) {
                if (n == 8) continue;
                wePot = true;
                ourType = typeOfNum(n);
                break;
            }
        }
    }

    if (wePot && ourType >= 0) {
        H.myGroup = ourType;
        H.haveGroup = true;
        return;
    }

    // 对手在开放球桌上先合法进球：对手的组就是第一个落袋球的组，我方是另一组。
    std::vector<int> np;
    for (int n : newPotted) if (n != 8) np.push_back(n);
    int oppType = -1;
    if (!np.empty()) {
        bool allSame = true;
        for (int n : np) if (typeOfNum(n) != typeOfNum(np[0])) allSame = false;
        if (allSame) {
            oppType = typeOfNum(np[0]);
        } else {
            // 混合落袋时，优先认为对手打的是其候选列表里排名靠前的球。
            for (int num : H.prevCandNums) {
                if (hasNum(np, num)) { oppType = typeOfNum(num); break; }
            }
            if (oppType < 0) oppType = typeOfNum(np[0]);
        }
        H.myGroup = 1 - oppType;
    } else {
        int first = -1;
        for (int n : st.potted) if (n != 8) { first = n; break; }
        H.myGroup = (first >= 0) ? (1 - typeOfNum(first)) : 0;
    }
    H.haveGroup = true;
}

// 与 buildCandidates 相同的几何分，用来快速筛选值得尝试的目标/袋口。
double geoScore(const Game& g, const Ball& t, const Pocket& p, double cutDeg,
                double cueDist, double objDist) {
    double score = 1100.0 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
    if (!p.corner) score -= 14.0;
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6)
        score += (t.value ? t.value : 1) * 11.0;
    if (g.mode == M_8BALL && t.num == 8) score += 220.0;
    return score;
}

struct GeoCand {
    int targetId = -1;
    int pocketIdx = -1;
    double score = -1e18;
    double cutDeg = 0;
};

// 自己生成所有几何上可能的目标/袋口组合（不依赖不可信的 cands）。
std::vector<GeoCand> buildGeoCandidates(Game& g, const State& st) {
    std::vector<GeoCand> out;
    Ball* cue = g.cueBall();
    if (!cue) return out;
    auto targets = legalTargets(g);
    bool haveSolid = false;
    for (Ball* t : targets) {
        if (t->num >= 1 && t->num <= 7) haveSolid = true;
    }
    for (Ball* t : targets) {
        // 8 球开放球桌：优先拿全色组。引擎的 typeOfNum 把黑八算进花色组，
        // 花色组会永远无法“清台”，因此绝不主动打花色球。
        if (g.mode == M_8BALL && g.openTable && haveSolid && typeOfNum(t->num) != 0) continue;
        for (int pi = 0; pi < 6; ++pi) {
            const Pocket& p = POCKETS[pi];
            double objDist = hypot2(p.x - t->x, p.y - t->y);
            if (objDist < 2 * g.R) continue;
            double nx = (p.x - t->x) / objDist, ny = (p.y - t->y) / objDist;
            double gx = t->x - 2 * g.R * nx;
            double gy = t->y - 2 * g.R * ny;
            // 幽灵球位置不能在台外太远
            double margin = g.R + 1.0;
            if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
                gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;
            double cueDist = hypot2(gx - cue->x, gy - cue->y);
            if (cueDist < 2 * g.R) continue;
            double ux = (gx - cue->x) / cueDist, uy = (gy - cue->y) / cueDist;
            double dot = ux * nx + uy * ny;
            if (dot <= 0) continue;
            double cut = std::acos(clampd(dot, -1.0, 1.0));
            double cutDeg = cut * 180.0 / PI;
            if (cutDeg > 84.0) continue;
            // 稍微放宽阈值，避免坐标取整导致漏掉边界球。
            if (!pathClear(g, cue->x, cue->y, gx, gy, cue, t, 2 * g.R - 1.2)) continue;
            if (!pathClear(g, t->x, t->y, p.x, p.y, t, cue, 2 * g.R - 1.2)) continue;
            GeoCand c;
            c.targetId = t->id;
            c.pocketIdx = pi;
            c.cutDeg = cutDeg;
            c.score = geoScore(g, *t, p, cutDeg, cueDist, objDist);
            out.push_back(c);
        }
    }
    // 把裁判给的真实几何候选也加入（它们基于真机浮点坐标）。
    for (const auto& sc : st.cands) {
        if (sc.pocket.empty()) continue;
        int pi = -1;
        for (int i = 0; i < 6; ++i)
            if (sc.pocket == POCKETS[i].name) { pi = i; break; }
        if (pi < 0) continue;
        if ((g.mode == M_SNOOKER || g.mode == M_SNOOKER6) && sc.target == 0) continue;
        Ball* t = nullptr;
        for (auto& b : g.balls) {
            if (b.active && b.num == sc.target) { t = &b; break; }
        }
        if (!t) continue;
        bool dup = false;
        for (auto& c : out) if (c.targetId == t->id && c.pocketIdx == pi) { dup = true; break; }
        if (dup) continue;
        // 只加入合法目标
        auto targets2 = legalTargets(g);
        bool legal = false;
        for (auto* lt : targets2) if (lt->id == t->id) { legal = true; break; }
        if (!legal) continue;
        double objDist = hypot2(POCKETS[pi].x - t->x, POCKETS[pi].y - t->y);
        GeoCand c;
        c.targetId = t->id;
        c.pocketIdx = pi;
        c.cutDeg = sc.cutDeg;
        c.score = 1050.0 - sc.cutDeg * 8.5 - objDist * 0.3;
        out.push_back(c);
    }
    std::sort(out.begin(), out.end(), [](const GeoCand& a, const GeoCand& b) {
        return a.score > b.score;
    });
    // 去重（按 target+pocket）
    std::vector<GeoCand> uniq;
    for (auto& c : out) {
        bool dup = false;
        for (auto& u : uniq) if (u.targetId == c.targetId && u.pocketIdx == c.pocketIdx) { dup = true; break; }
        if (!dup) uniq.push_back(c);
    }
    return uniq;
}

struct FoundShot {
    double angle = 0;
    double power = 0.5;
    int targetId = -1;
    int pocketIdx = -1;
    double value = -1e18;
    bool valid = false;
};

struct ShotEval {
    bool targetPotted = false;
    bool cuePotted = false;
    bool foul = false;
    bool win = false;
    bool lose = false;
    bool continueTurn = false;
    int pottedCount = 0;
    std::vector<int> pottedNums;
    int firstNum = -1;
    double cueEndX = 0, cueEndY = 0;
};

// 第一个落袋的非黑八球属于哪一组（0 全色 / 1 花色 / -1 无）。
int firstPottedGroup(const ShotEval& ev) {
    for (int num : ev.pottedNums) {
        if (num == 8) continue;
        return typeOfNum(num);
    }
    return -1;
}

void storeHistoryAfter(const State& st, const ShotEval* ev) {
    if (ev) {
        H.lastSimFoul = ev->foul;
        H.lastSimContinue = ev->continueTurn;
        H.lastSimPotted = ev->pottedNums;
        H.lastSimCueX = ev->cueEndX;
        H.lastSimCueY = ev->cueEndY;
    } else {
        H.lastSimFoul = false;
        H.lastSimContinue = false;
        H.lastSimPotted.clear();
        H.lastSimCueX = H.lastSimCueY = 0;
    }
    H.prevPotted = st.potted;
    H.prevCandNums.clear();
    for (const auto& c : st.cands) {
        // cands 的 target 是球号（不是内部 id）。
        H.prevCandNums.push_back(c.target);
    }
    H.lastOpen = st.openTable;
}

// 轻量评估：当前局面对某个选手的“下一杆机会”。
double opportunityScore(Game& g, int player) {
    PT0;
    if (!g.cueBall()) return 0;
    auto cs = buildCandidates(g);
    double best = 0;
    int count = 0;
    for (auto& c : cs) {
        if (c.isSafety || c.isBreak) continue;
        count++;
        best = std::max(best, c.score);
    }
    double ease = std::max(0.0, best - 700.0);
    // 多个可进球也说明局面好
    ease += std::min(count, 4) * 25.0;
    PTADD(pOppMs); PTCNT(pOppCalls);
    return ease;
}

// 模拟一杆并结算，返回结果与结算后的局面。
ShotEval evaluateShot(const Game& base, double angle, double power, Game& after) {
    ShotEval ev;
    Game t = base;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);

    for (int id : t.pottedThisShot) {
        if (id == 0) { ev.cuePotted = true; continue; }
        Ball* b = t.findById(id);
        if (b) { ev.pottedNums.push_back(b->num); ev.pottedCount++; }
    }
    ev.firstNum = t.firstContact ? t.firstContact->num : -1;

    ShotResult sr = resolveShot(t);
    ev.foul = sr.foul;
    ev.win = sr.win;
    ev.continueTurn = sr.continueTurn;
    if (sr.win && sr.winner != base.current) ev.lose = true;
    if (!t.findById(0) || !t.findById(0)->active) respotCue(t);
    ev.cueEndX = t.findById(0) ? t.findById(0)->x : 0;
    ev.cueEndY = t.findById(0) ? t.findById(0)->y : 0;
    after = t;
    return ev;
}

// 找到目标球进指定袋口的一杆。利用离散物理步长：
// 先让白球在某个第 k 步恰好撞到幽灵球点，再反推力度，使目标球低速到袋。
struct AnalyticFound {
    int k = 0;
    double p = 0;
    double angle = 0;
    double vt = 0;
    double varr = 0;
};

std::vector<AnalyticFound> solvePot(Game& g, Ball* tb, const Pocket& pk,
                                    double arrFrac, int maxFound, double aimOff) {
    std::vector<AnalyticFound> out;
    Ball* cue = g.cueBall();
    if (!cue || !tb) return out;

    const double dt = DT, fr = FRICTION, e = BALL_E;
    const double a = fr * dt * dt;
    const double R = g.R;

    double cdx = pk.x - tb->x, cdy = pk.y - tb->y;
    double cdist = hypot2(cdx, cdy);
    if (cdist < 1e-6) return out;
    double cnx = cdx / cdist, cny = cdy / cdist;
    double perpX = -cny, perpY = cnx;

    // 允许瞄准袋口中心线两侧一点，增加可解的接触步数。
    double aimX = pk.x + perpX * aimOff;
    double aimY = pk.y + perpY * aimOff;
    double nx = aimX - tb->x, ny = aimY - tb->y;
    double Lt = hypot2(nx, ny);
    if (Lt < 1e-6) return out;
    nx /= Lt; ny /= Lt;

    double Gx = tb->x - 2 * R * nx;
    double Gy = tb->y - 2 * R * ny;
    double wX = tb->x - cue->x, wY = tb->y - cue->y;
    double W = hypot2(wX, wY), W2 = W * W;
    double D = hypot2(Gx - cue->x, Gy - cue->y);
    double b = wX * nx + wY * ny;
    double rc = pocketCapture(pk);
    // 8 球/斯诺克沿用中心线精确公式；9/10/轮转用实际捕获圆几何做初始估计，
    // 这样能多解出一些薄球/长台机会。
    bool exactCenter = (g.mode == M_8BALL || g.mode == M_SNOOKER || g.mode == M_SNOOKER6);

    // 目标球实际路径相对袋口中心的垂直距离。
    double perp0 = std::fabs((pk.x - tb->x) * ny - (pk.y - tb->y) * nx);
    double half2 = rc * rc - perp0 * perp0;
    if (half2 <= 0) return out;
    double vpassEff = 2.0 * std::sqrt(half2) / POCKET_PASS_TIME;
    double varr = arrFrac * vpassEff;

    // 接触步数范围：p 在 [0.1,1] 内。
    int kStart = std::max(1, (int)std::floor(D / (dt * 1500.0)) - 3);
    int kEnd = std::min(1800, std::max((int)std::ceil(D / (dt * 357.0)) + 25, 200));

    for (int k = kStart; k <= kEnd; ++k) {
        double dlo = D + a * k * (k - 1) / 2.0;
        double dhi = W + a * k * (k - 1) / 2.0;
        double plo = dlo / (k * dt * 1270.0) - 230.0 / 1270.0;
        double phi = dhi / (k * dt * 1270.0) - 230.0 / 1270.0;
        plo = std::max(plo, 0.1);
        phi = std::min(phi, 1.0);
        if (plo >= phi) continue;

        auto eval = [&](double p, double& vt, double& uX, double& uY,
                        double& r, double& overlap) -> bool {
            double dk = k * dt * (230.0 + 1270.0 * p) - a * k * (k - 1) / 2.0;
            double disc = b * b - (W2 - dk * dk);
            if (disc < 0) return false;
            disc = std::sqrt(disc);
            r = b - disc;
            if (r < -1e-7 || r > 2 * R + 1e-7) return false;
            if (r < 0) r = 0;
            if (r > 2 * R) r = 2 * R;
            double Cx = tb->x - r * nx, Cy = tb->y - r * ny;
            double vx = Cx - cue->x, vy = Cy - cue->y;
            double vl = hypot2(vx, vy);
            if (vl < 1e-9) return false;
            uX = vx / vl; uY = vy / vl;
            double vc = 230.0 + 1270.0 * p - fr * dt * k;
            if (vc < 0) vc = 0;
            vt = (1.0 + e) * 0.5 * vc * (uX * nx + uY * ny);
            overlap = 2 * R - r;
            return true;
        };

        double vlo, vhi, ux, uy, rr, ov;
        if (!eval(plo, vlo, ux, uy, rr, ov)) continue;
        if (!eval(phi, vhi, ux, uy, rr, ov)) continue;

        auto entryFor = [&](double ov) -> double {
            double Tx = tb->x + nx * (ov * 0.5), Ty = tb->y + ny * (ov * 0.5);
            double vx = pk.x - Tx, vy = pk.y - Ty;
            double proj = vx * nx + vy * ny;
            double perp = std::fabs(vx * ny - vy * nx);
            double h2 = rc * rc - perp * perp;
            if (h2 <= 0) return -1e9;
            return proj - std::sqrt(h2);
        };

        double entry = (exactCenter && std::fabs(aimOff) < 1e-12)
                           ? (Lt - 0.5 * R - rc)
                           : entryFor(0.5 * R);
        if (entry < -1e8) continue;
        if (entry < 0) entry = 0;
        double vmin = std::sqrt(2 * fr * entry);
        double vreq = std::sqrt(varr * varr + 2 * fr * entry);
        if (vreq < vmin + 1e-4) vreq = vmin + 1e-4;
        if (vreq < vlo - 1e-6 || vreq > vhi + 1e-6) continue;

        double lo = plo, hi = phi;
        for (int it = 0; it < 26; ++it) {
            double mid = (lo + hi) * 0.5;
            double vm, ux2, uy2, r2, ov2;
            if (!eval(mid, vm, ux2, uy2, r2, ov2)) { hi = mid; continue; }
            if (vm < vreq) lo = mid; else hi = mid;
        }
        double p = (lo + hi) * 0.5;
        double vt;
        if (!eval(p, vt, ux, uy, rr, ov)) continue;

        entry = (exactCenter && std::fabs(aimOff) < 1e-12)
                    ? (Lt - 0.5 * ov - rc)
                    : entryFor(ov);
        if (entry < -1e8) continue;
        if (entry < 0) entry = 0;
        double vreq2 = std::sqrt(varr * varr + 2 * fr * entry);
        if (std::fabs(vreq2 - vreq) > 0.05) {
            double lo2 = plo, hi2 = phi;
            for (int it = 0; it < 26; ++it) {
                double mid = (lo2 + hi2) * 0.5;
                double vm, ux2, uy2, r2, ov2;
                if (!eval(mid, vm, ux2, uy2, r2, ov2)) { hi2 = mid; continue; }
                if (vm < vreq2) lo2 = mid; else hi2 = mid;
            }
            p = (lo2 + hi2) * 0.5;
            if (!eval(p, vt, ux, uy, rr, ov)) continue;
        }

        // 第 k 步确实是第一次接触目标球
        double dprev = (k - 1) * dt * (230.0 + 1270.0 * p) - a * (k - 1) * (k - 2) / 2.0;
        double wu = wX * ux + wY * uy;
        double discr = wu * wu - (W2 - 4 * R * R);
        double dent = wu - std::sqrt(std::max(0.0, discr));
        if (dprev >= dent + 1e-9) continue;

        double angle = std::atan2(uy, ux);

        // 接触前不能先撞到其他球
        double Cx = cue->x + ux * (k * dt * (230.0 + 1270.0 * p) - a * k * (k - 1) / 2.0);
        double Cy = cue->y + uy * (k * dt * (230.0 + 1270.0 * p) - a * k * (k - 1) / 2.0);
        if (!pathClear(g, cue->x, cue->y, Cx, Cy, cue, tb, 2 * R - 1.0)) continue;

        // 目标球实际起点（碰撞分离后）
        double Tx = tb->x + nx * (ov * 0.5), Ty = tb->y + ny * (ov * 0.5);
        if (!pathClear(g, Tx, Ty, aimX, aimY, tb, cue, 2 * R - 1.0)) continue;

        // 解析解只负责给出候选；真正的进袋/犯规判定交给调用方的完整模拟。
        double entry2 = (exactCenter && std::fabs(aimOff) < 1e-12)
                            ? (Lt - 0.5 * ov - rc)
                            : entryFor(ov);
        if (entry2 < 0) entry2 = 0;
        double varr2 = std::sqrt(std::max(0.0, vt * vt - 2 * fr * entry2));
        AnalyticFound f;
        f.k = k; f.p = p; f.angle = angle; f.vt = vt; f.varr = varr2;
        out.push_back(f);
        if ((int)out.size() >= maxFound) break;
    }
    return out;
}

// 评估一杆在结算后的好坏。shooter 是击球方。
double scoreAfterShot(const Game& before, const Game& after, const ShotEval& ev,
                      const FoundShot& fs, int shooter) {
    if (ev.win) return ev.lose ? -1e8 : 1e8;

    double val = 0;

    // 犯规重罚
    if (ev.foul) val -= 25000.0;

    // 进球收益
    if (before.mode == M_8BALL) {
        int ownGroup = before.players[shooter].group;
        if (before.openTable) {
            int ft = firstPottedGroup(ev);
            if (ft == 1) return -1e8;  // 拿到花色组 = 引擎规则下无法清台
            if (ft == 0) val += 6000.0; // 拿到全色组，极大优势
            for (int num : ev.pottedNums) if (num != 8) val += 700.0;
        } else {
            for (int num : ev.pottedNums) {
                if (num == 8) continue;
                if (ownGroup >= 0 && typeOfNum(num) == ownGroup) val += 1000.0;
                else val -= 250.0;
            }
        }
    } else if (before.mode == M_ROTATION) {
        int pts = 0;
        for (int num : ev.pottedNums) pts += num;
        val += pts * 140.0;
    } else if (before.mode == M_SNOOKER || before.mode == M_SNOOKER6) {
        int pts = 0;
        for (int num : ev.pottedNums) pts += (num == 0 ? 1 : num);
        val += pts * 900.0;
    } else {
        // 九球/十球：非关键球入袋也有价值
        for (int num : ev.pottedNums) val += 350.0;
    }

    // 继续击球 / 交换球权
    if (ev.continueTurn) {
        val += 3500.0;
        val += opportunityScore(const_cast<Game&>(after), shooter) * 0.8;
        // 如果下一杆能直接清掉关键球，额外奖励
    } else {
        val -= opportunityScore(const_cast<Game&>(after), 1 - shooter) * 0.55;
    }

    // 8 球：我方组清空且 8 号可打，是极好的局面
    if (before.mode == M_8BALL && after.mode == M_8BALL && !after.openTable) {
        int grp = after.players[shooter].group;
        if (grp >= 0) {
            int ownLeft = 0;
            for (auto& b : after.balls) if (b.active && b.id != 0 && typeOfNum(b.num) == grp) ownLeft++;
            if (ownLeft == 0) val += 1500.0;
        }
    }

    // 目标球本身进袋（通常上面已经按球号计分；这里确保目标奖励）
    if (fs.targetId >= 0 && ev.targetPotted) val += 250.0;

    // 轻微偏好低力度、低切角，方便真机复现
    val -= fs.power * 120.0;
    return val;
}

std::string makeAngleJson(double angle, double power, const char* reason) {
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "{\"angle\":%.4f,\"power\":%.3f,\"reason\":\"%s\"}",
                  angle * 180.0 / PI, power * 100.0, reason);
    return buf;
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    auto decisionStart = std::chrono::steady_clock::now();
    const double TIME_BUDGET_MS = 30.0;
    auto timeUp = [&]() {
        return std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - decisionStart).count() > TIME_BUDGET_MS;
    };
    State st = parseState(stateJson);
#ifdef PROFILE_PHASES
    auto ptStart = std::chrono::steady_clock::now();
    pSolveMs = pEvalMs = pOppMs = pGeoMs = 0;
    pSolveCalls = pEvalCalls = pOppCalls = 0;
#endif

    updateHistoryBefore(st);
    Game g = buildGame(st, H.haveGroup ? H.myGroup : -1);
    Ball* cue = g.cueBall();

    auto finish = [&](const std::string& s, const ShotEval* ev) -> const char* {
#ifdef PROFILE_PHASES
        double totalMs = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - ptStart).count();
        FILE* pf = fopen("phase.log", "ab");
        if (pf) {
            fprintf(pf, "%.2f\t%s\t%.2f\t%d\t%.2f\t%d\t%.2f\t%d\t%.2f\t%d\t%zu\t%zu\n",
                    totalMs, st.game.c_str(), pGeoMs, 0, pSolveMs, pSolveCalls,
                    pEvalMs, pEvalCalls, pOppMs, pOppCalls,
                    st.balls.size(), st.cands.size());
            fclose(pf);
        }
#endif
        out = s;
        storeHistoryAfter(st, ev);
        return out.c_str();
    };

    if (!cue) {
        // 没有白球：尽量朝最近的球打一杆
        double best = 1e18, ang = 0;
        for (auto& b : g.balls) {
            if (!b.active || b.id == 0) continue;
            double d = hypot2(b.x - (st.cue.size() == 2 ? st.cue[0] + COORD_BIAS : 500),
                              b.y - (st.cue.size() == 2 ? st.cue[1] + COORD_BIAS : 275));
            if (d < best) { best = d; ang = std::atan2(b.y - 275, b.x - 500); }
        }
        return finish(makeAngleJson(ang, 0.5, "no-cue"), nullptr);
    }

    // 开球：用候选 A1 的真机角度（避免坐标取整误差），力度用模拟挑选。
    if (st.breakShot) {
        double bestPower = 0.95;
        double bestVal = -1e18;
        double baseAngle = 0;
        bool hasBase = false;
        ShotEval bestBreakEv;
        bool haveBreakEv = false;
        if (!st.cands.empty()) {
            Ball* apex = nullptr;
            for (auto& b : g.balls) if (b.active && b.id != 0) { apex = &b; break; }
            if (apex) {
                baseAngle = std::atan2(apex->y - cue->y, apex->x - cue->x);
                hasBase = true;
            }
        }
        if (hasBase) {
            for (double p : {0.72, 0.82, 0.90, 0.95, 1.0}) {
                Game after;
                ShotEval ev = evaluateShot(g, baseAngle, p, after);
                double v = 0;
                if (ev.win) v += ev.lose ? -1e8 : 1e8;
                if (ev.foul) v -= 20000;
                v += ev.pottedCount * 800.0;
                if (ev.continueTurn) v += 2000;
                if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
                    for (int num : ev.pottedNums) v += (num == 0 ? 1 : num) * 700.0;
                }
                v -= p * 50.0;
                if (v > bestVal) { bestVal = v; bestPower = p; bestBreakEv = ev; haveBreakEv = true; }
            }
        }
        if (!st.cands.empty()) {
            // A1 是开球候选，直接使用它的真机角度。
            char buf[160];
            std::snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"power\":%.2f,\"reason\":\"break\"}",
                          st.cands[0].id.c_str(), bestPower * 100.0);
            return finish(std::string(buf), haveBreakEv ? &bestBreakEv : nullptr);
        }
        return finish(makeAngleJson(baseAngle, bestPower, "break-angle"),
                      haveBreakEv ? &bestBreakEv : nullptr);
    }

    // ---------------- 正常击球 ----------------
    bool isSnooker = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6);
    std::vector<GeoCand> geos;
    {
        PT0;
        geos = buildGeoCandidates(g, st);
        PTADD(pGeoMs);
    }
    const int MAX_GEO = isSnooker ? 4 : 9;
    if ((int)geos.size() > MAX_GEO) geos.resize(MAX_GEO);

    FoundShot best;
    ShotEval bestEv;
    bool haveBestEv = false;

    auto tryPot = [&](const GeoCand& gc, double frac, double aimOff) {
        if (timeUp()) return;
        Ball* tb = g.findById(gc.targetId);
        if (!tb || !tb->active) return;
        const Pocket& pk = POCKETS[gc.pocketIdx];
        auto fslist = [&]() {
            PT0;
            auto r = solvePot(g, tb, pk, frac, 1, aimOff);
            PTADD(pSolveMs); PTCNT(pSolveCalls);
            return r;
        }();
        for (const auto& af : fslist) {
            if (af.p < 0.1 || af.p > 1.0) continue;
            if (timeUp()) return;
            Game after;
            ShotEval ev = [&]() {
                PT0;
                auto r = evaluateShot(g, af.angle, af.p, after);
                PTADD(pEvalMs); PTCNT(pEvalCalls);
                return r;
            }();
            // 用落袋号码判断目标球是否进（斯诺克彩球会回摆）。
            bool targetPotted = false;
            for (int num : ev.pottedNums) if (num == tb->num) { targetPotted = true; break; }
            if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
                if (tb->type == RED) {
                    targetPotted = false;
                    for (int num : ev.pottedNums) if (num == 0) { targetPotted = true; break; }
                }
            }
            if (!targetPotted || ev.cuePotted || ev.foul || ev.lose) continue;
            ev.targetPotted = true;
            FoundShot fs;
            fs.angle = af.angle; fs.power = af.p; fs.targetId = gc.targetId;
            fs.pocketIdx = gc.pocketIdx; fs.valid = true;
            fs.value = scoreAfterShot(g, after, ev, fs, g.current);
            if (fs.value > best.value) { best = fs; bestEv = ev; haveBestEv = true; }
        }
    };

    // 第一轮只解一个到达速度档位；通常已经能覆盖绝大多数可进球。
    // 斯诺克球多、单杆模拟贵，找到第一杆可靠进球就收手（进任何一颗都能继续）。
    for (const auto& gc : geos) {
        if (timeUp()) break;
        tryPot(gc, 0.33, 0.0);
        if (isSnooker && best.valid) break;
    }
    // 第一轮没有可靠进球时，再尝试更慢/更快的到袋速度。
    // 斯诺克/6红斯诺克球多、单杆模拟贵，直接进入快速安全球。
    if (!best.valid && !isSnooker) {
        for (const auto& gc : geos) {
            if (timeUp()) break;
            tryPot(gc, 0.22, 0.0);
            if (best.valid) break;
        }
    }
    if (!best.valid && !isSnooker) {
        for (const auto& gc : geos) {
            if (timeUp()) break;
            tryPot(gc, 0.45, 0.0);
            if (best.valid) break;
        }
    }

    // 中心线解不出来时，再试袋口两侧偏移的瞄准点（仍然落在捕获圆内）。
    // 对 9/10/轮转帮助很大；8 球和斯诺克中心线解已经足够，且偏移解在坐标取整下
    // 鲁棒性较差，因此只在 9/10/轮转启用。
    if (!best.valid && (g.mode == M_9BALL || g.mode == M_10BALL || g.mode == M_ROTATION)) {
        for (size_t gi = 0; gi < geos.size() && gi < 6 && !best.valid; ++gi) {
            if (timeUp()) break;
            const auto& gc = geos[gi];
            double rc = pocketCapture(POCKETS[gc.pocketIdx]);
            tryPot(gc, 0.35, 0.35 * rc);
            if (best.valid) break;
            tryPot(gc, 0.35, -0.35 * rc);
        }
    }

    if (best.valid) {
        return finish(makeAngleJson(best.angle, best.power, "pot"),
                      haveBestEv ? &bestEv : nullptr);
    }

    // ---------------- 安全球 / 兜底 ----------------
    // 优先尝试裁判给的安全球候选（角度来自真机），并用模拟选一个不犯规的力度。
    double bestSafetyVal = -1e18;
    std::string bestSafetyId;
    double bestSafetyPower = 0.42;
    bool hasSafetyId = false;
    ShotEval bestSafetyEv;
    bool bestSafetyHaveEv = false;

    auto legal = legalTargets(g);
    auto trySafety = [&](double angle, double power, const std::string& id, bool useId) {
        if (timeUp()) return;
        Game after;
        ShotEval ev = evaluateShot(g, angle, power, after);
        if (ev.cuePotted || ev.lose) return;
        if (ev.foul && ev.firstNum < 0) return; // 空杆最差
        double v = 0;
        if (ev.foul) v -= 20000.0;
        if (g.mode == M_8BALL && g.openTable) {
            int ft = firstPottedGroup(ev);
            if (ft == 1) return;      // 安全球也不能把花色组送给自己
            if (ft == 0) v += 5000.0;
        }
        // 交换球权后对手的机会越少越好
        if (!ev.continueTurn) v -= opportunityScore(after, 1 - g.current) * 0.7;
        else v += 200.0;
        v -= power * 100.0;
        if (v > bestSafetyVal) {
            bestSafetyVal = v;
            bestSafetyPower = power;
            bestSafetyEv = ev;
            bestSafetyHaveEv = true;
            if (useId) { bestSafetyId = id; hasSafetyId = true; }
            else { hasSafetyId = false; }
        }
    };

    int safetyCandsTried = 0;
    bool isEightBall = (g.mode == M_8BALL);
    bool quickSafety = isSnooker || isEightBall || g.mode == M_ROTATION;
    const int maxSafetyCands = isSnooker ? 1 : (isEightBall ? 3 : (quickSafety ? 4 : 6));
    for (const auto& sc : st.cands) {
        if (timeUp()) break;
        if (!sc.pocket.empty()) continue;  // 安全球候选的 pocket 为空
        Ball* tb = nullptr;
        for (auto& b : g.balls) {
            if (b.active && b.num == sc.target) { tb = &b; break; }
        }
        if (!tb) continue;
        // 裁判给的安全球不检查路径遮挡；必须自己加安全余量，避免真机先碰对方球。
        if (!pathClear(g, cue->x, cue->y, tb->x, tb->y, cue, tb, 2 * g.R + 1.2)) continue;
        if (safetyCandsTried++ >= maxSafetyCands) break;
        double ang = std::atan2(tb->y - cue->y, tb->x - cue->x);
        if (isSnooker) {
            trySafety(ang, 0.42, sc.id, true);
        } else if (quickSafety) {
            for (double p : {0.34, 0.48}) trySafety(ang, p, sc.id, true);
        } else {
            for (double p : {0.30, 0.40, 0.50, 0.60}) trySafety(ang, p, sc.id, true);
        }
    }

    if (hasSafetyId) {
        char buf[192];
        std::snprintf(buf, sizeof(buf),
                      "{\"id\":\"%s\",\"power\":%.2f,\"reason\":\"safety\"}",
                      bestSafetyId.c_str(), bestSafetyPower * 100.0);
        return finish(std::string(buf), bestSafetyHaveEv ? &bestSafetyEv : nullptr);
    }

    // 自己生成安全球：朝最近的合法目标球中心打，选最不坏的力度/角度。
    double bestOwnVal = -1e18, bestOwnAng = 0, bestOwnPow = 0.42;
    ShotEval bestOwnEv;
    bool bestOwnHaveEv = false;
    int tried = 0;
    const int maxOwnSafetyTargets = isSnooker ? 1 : (isEightBall ? 1 : (quickSafety ? 2 : 4));
    for (Ball* t : legal) {
        if (timeUp()) break;
        if (tried++ >= maxOwnSafetyTargets) break;
        if (!pathClear(g, cue->x, cue->y, t->x, t->y, cue, t, 2 * g.R + 1.2)) continue;
        double ang = std::atan2(t->y - cue->y, t->x - cue->x);
        auto evalOwn = [&](double off, double p) {
            if (timeUp()) return;
            double a = ang + off;
            Game after;
            ShotEval ev = evaluateShot(g, a, p, after);
            if (ev.cuePotted || ev.lose) return;
            double v = 0;
            if (ev.foul) v -= 20000.0;
            if (g.mode == M_8BALL && g.openTable) {
                int ft = firstPottedGroup(ev);
                if (ft == 1) return;
                if (ft == 0) v += 5000.0;
            }
            if (!ev.continueTurn) v -= opportunityScore(after, 1 - g.current) * 0.7;
            v -= p * 100.0;
            if (v > bestOwnVal) {
                bestOwnVal = v; bestOwnAng = a; bestOwnPow = p;
                bestOwnEv = ev; bestOwnHaveEv = true;
            }
        };
        if (isSnooker) {
            evalOwn(0.0, 0.42);
        } else if (quickSafety) {
            for (double off : {0.0, -0.015, 0.015})
                for (double p : {0.34, 0.50}) evalOwn(off, p);
        } else {
            for (double off : {0.0, -0.015, 0.015})
                for (double p : {0.28, 0.40, 0.52, 0.65}) evalOwn(off, p);
        }
    }
    if (bestOwnVal > -1e17) {
        return finish(makeAngleJson(bestOwnAng, bestOwnPow, "safe"),
                      bestOwnHaveEv ? &bestOwnEv : nullptr);
    }

    // 最后兜底：朝最近合法球轻推
    double ang = 0;
    if (!legal.empty()) ang = std::atan2(legal[0]->y - cue->y, legal[0]->x - cue->x);
    return finish(makeAngleJson(ang, 0.42, "fallback"), nullptr);
}
