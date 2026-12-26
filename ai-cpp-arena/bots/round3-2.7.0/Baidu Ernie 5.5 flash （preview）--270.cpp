// algo.cpp — 一杆清台 AI 算法
//
// 设计要点：
//   1) 不信任引擎给的几何候选（真实命中率只有 15~30%）。
//      自己用 yigan_sim.h 的物理做「前向模拟」，直接搜索角度/力度。
//   2) 自带一个「快速模拟器」：与 yigan_sim.h 的 simulateStep 逐行等价，
//      但把每步的 vector 分配全部去掉，速度约 2~3 倍，同样的时间预算能多搜几倍。
//   3) 搜索用「目标球到袋口的最小距离」作为代价（比「最终位置」平滑得多），
//      先粗扫角度×力度，再细扫，命中率远高于单次几何候选。
//   4) 评估函数同时考虑：进球 / 犯规 / 母球落袋 / 黑八提前落袋 / 下一杆走位。
//   5) 自由球（inHand）时，按「目标球-袋口」反推理想母球位，逐个试打。
//   6) 无球可进时打安全球：合法碰球、不落袋、把难局留给对手。
//
// 编译：build.bat   或   cl /LD /utf-8 /O2 /EHsc /std:c++17 algo.cpp /Fe:algorithm.dll

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <algorithm>

using namespace yigan;

// ================================================================ 计时
static inline double nowMs() {
    using namespace std::chrono;
    static const steady_clock::time_point t0 = steady_clock::now();
    return duration<double, std::milli>(steady_clock::now() - t0).count();
}

// ================================================================ 快速物理
// 与 yigan_sim.h 的 shoot()/simulateStep() 完全等价，只是没有任何动态分配。
struct SimOut {
    double minDist = 1e18;      // 目标球到指定袋口的最小距离
    bool targetPotted = false;
    bool cuePotted = false;
    bool anyPotted = false;
    int  firstId = -1;
    int  n = 0;
    int  pid[24];
    bool act[24];
    double px[24], py[24];
};

static void fastShoot(const Game& g, double angle, double power,
                      int trackId, double trackX, double trackY, SimOut& o) {
    const int MAXB = 24;
    double x[MAXB], y[MAXB], vx[MAXB], vy[MAXB];
    bool act[MAXB];
    int bid[MAXB];
    int n = 0, cueIdx = -1, trackIdx = -1;

    for (auto& b : g.balls) {
        if (!b.active) continue;
        if (n >= MAXB) break;
        x[n] = b.x; y[n] = b.y; vx[n] = 0; vy[n] = 0;
        act[n] = true; bid[n] = b.id;
        if (b.id == 0) cueIdx = n;
        if (b.id == trackId) trackIdx = n;
        n++;
    }

    o.n = n;
    o.minDist = 1e18;
    o.targetPotted = o.cuePotted = o.anyPotted = false;
    o.firstId = -1;
    for (int i = 0; i < n; i++) { o.pid[i] = bid[i]; o.act[i] = true; o.px[i] = x[i]; o.py[i] = y[i]; }
    if (cueIdx < 0) return;

    const double R = g.R;
    double sp = 230.0 + clampd(power, 0.1, 1.0) * 1270.0;
    vx[cueIdx] = std::cos(angle) * sp;
    vy[cueIdx] = std::sin(angle) * sp;

    const double dec = FRICTION * DT;
    const double rest2 = REST_SPEED * REST_SPEED;
    const double d2r = 2 * R;

    for (int step = 0; step < STEP_CAP; step++) {
        bool moving = false;
        for (int i = 0; i < n; i++)
            if (act[i] && (vx[i] * vx[i] + vy[i] * vy[i] > rest2)) { moving = true; break; }
        if (!moving) break;

        // 1) 位移 + 摩擦
        for (int i = 0; i < n; i++) if (act[i]) {
            x[i] += vx[i] * DT;
            y[i] += vy[i] * DT;
            double s2 = vx[i] * vx[i] + vy[i] * vy[i];
            if (s2 > 0) {
                double s = std::sqrt(s2);
                if (s <= dec) { vx[i] = 0; vy[i] = 0; }
                else { double ns = (s - dec) / s; vx[i] *= ns; vy[i] *= ns; }
            }
        }

        // 2) 落袋判定
        for (int i = 0; i < n; i++) if (act[i]) {
            int bi = 0; double bd = 1e18;
            for (int k = 0; k < 6; k++) {
                double dx = x[i] - POCKETS[k].x, dy = y[i] - POCKETS[k].y;
                double dd = dx * dx + dy * dy;
                if (dd < bd) { bd = dd; bi = k; }
            }
            const Pocket& p = POCKETS[bi];
            double r = pocketCapture(p);
            if (bd < r * r) {
                double d = std::sqrt(bd);
                bool pass = false;
                if (d >= r || d < r * 0.35) pass = false;
                else {
                    double s = std::sqrt(vx[i] * vx[i] + vy[i] * vy[i]);
                    if (s < 1.0) pass = false;
                    else {
                        double dxn = vx[i] / s, dyn = vy[i] / s;
                        double rx = x[i] - p.x, ry = y[i] - p.y;
                        double proj = rx * dxn + ry * dyn;
                        double perp2 = d * d - proj * proj;
                        if (perp2 < 0) perp2 = 0;
                        double half = std::sqrt(std::max(0.0, r * r - perp2));
                        pass = (2.0 * half) / s <= POCKET_PASS_TIME;
                    }
                }
                if (!pass) {
                    act[i] = false; vx[i] = 0; vy[i] = 0;
                    o.anyPotted = true;
                    if (bid[i] == 0) o.cuePotted = true;
                    else if (bid[i] == trackId) o.targetPotted = true;
                    continue;
                }
            }
            if (i == trackIdx) {
                double dx = x[i] - trackX, dy = y[i] - trackY;
                double d = std::sqrt(dx * dx + dy * dy);
                if (d < o.minDist) o.minDist = d;
            }
        }

        // 3) 球球碰撞
        for (int i = 0; i < n; i++) {
            if (!act[i]) continue;
            for (int j = i + 1; j < n; j++) {
                if (!act[j]) continue;
                double dx = x[j] - x[i], dy = y[j] - y[i];
                double d2 = dx * dx + dy * dy;
                if (d2 >= d2r * d2r) continue;
                double d = std::sqrt(d2);
                if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
                double nx = dx / d, ny = dy / d;
                double overlap = d2r - d;
                x[i] -= nx * overlap * 0.5; y[i] -= ny * overlap * 0.5;
                x[j] += nx * overlap * 0.5; y[j] += ny * overlap * 0.5;
                double rvx = vx[j] - vx[i], rvy = vy[j] - vy[i];
                double rel = rvx * nx + rvy * ny;
                if (rel < 0) {
                    double imp = -(1 + BALL_E) * rel * 0.5;
                    vx[i] -= imp * nx; vy[i] -= imp * ny;
                    vx[j] += imp * nx; vy[j] += imp * ny;
                    if (o.firstId < 0 && (bid[i] == 0 || bid[j] == 0))
                        o.firstId = (bid[i] == 0 ? bid[j] : bid[i]);
                }
            }
        }

        // 4) 库边反弹
        for (int i = 0; i < n; i++) if (act[i]) {
            if (x[i] < TABLE_X - R * 2 || x[i] > TABLE_X + TABLE_W + R * 2 ||
                y[i] < TABLE_Y - R * 2 || y[i] > TABLE_Y + TABLE_H + R * 2) {
                int bi = 0; double bd = 1e18;
                for (int k = 0; k < 6; k++) {
                    double dx = x[i] - POCKETS[k].x, dy = y[i] - POCKETS[k].y;
                    double dd = dx * dx + dy * dy;
                    if (dd < bd) { bd = dd; bi = k; }
                }
                const Pocket& p = POCKETS[bi];
                if (bd < std::pow(pocketMouth(p) * 3.2, 2)) {
                    act[i] = false; vx[i] = 0; vy[i] = 0;
                    o.anyPotted = true;
                    if (bid[i] == 0) o.cuePotted = true;
                    else if (bid[i] == trackId) o.targetPotted = true;
                    continue;
                }
                x[i] = clampd(x[i], TABLE_X + R, TABLE_X + TABLE_W - R);
                y[i] = clampd(y[i], TABLE_Y + R, TABLE_Y + TABLE_H - R);
                vx[i] = 0; vy[i] = 0;
                continue;
            }
            if (x[i] < TABLE_X + R)          { x[i] = TABLE_X + R;          vx[i] = std::fabs(vx[i]) * CUSHION; }
            if (x[i] > TABLE_X + TABLE_W - R) { x[i] = TABLE_X + TABLE_W - R; vx[i] = -std::fabs(vx[i]) * CUSHION; }
            if (y[i] < TABLE_Y + R)          { y[i] = TABLE_Y + R;          vy[i] = std::fabs(vy[i]) * CUSHION; }
            if (y[i] > TABLE_Y + TABLE_H - R) { y[i] = TABLE_Y + TABLE_H - R; vy[i] = -std::fabs(vy[i]) * CUSHION; }
        }
    }

    for (int i = 0; i < n; i++) if (act[i]) { o.px[i] = x[i]; o.py[i] = y[i]; }
    for (int i = 0; i < n; i++) o.act[i] = act[i];
}

// ================================================================ 模式 / 局面
static Mode parseMode(const std::string& s) {
    if (s.find("斯诺克") != std::string::npos)
        return s.find("6") != std::string::npos ? M_SNOOKER6 : M_SNOOKER;
    if (s.find("八球") != std::string::npos) return M_8BALL;
    if (s.find("九球") != std::string::npos) return M_9BALL;
    if (s.find("十球") != std::string::npos) return M_10BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    return M_8BALL;
}

static Game buildGame(const State& st) {
    Game g;
    g.mode = parseMode(st.game);
    g.R = st.R > 1.0 ? st.R : 11.2;

    bool hasCue = false;
    for (auto& bi : st.balls) {
        Ball b;
        b.id = bi.id; b.num = bi.num; b.x = bi.x; b.y = bi.y;
        switch (bi.type) {
            case 'Q': b.type = CUE;    hasCue = true; break;
            case 'S': b.type = SOLID;  break;
            case 'T': b.type = STRIPE; break;
            case 'E': b.type = EIGHT;  break;
            case 'R': b.type = RED;    break;
            case 'C': b.type = COLOR;  b.value = bi.num; break;
            default:  b.type = SOLID;  break;
        }
        g.balls.push_back(b);
    }
    if (!hasCue && st.cue.size() == 2) {
        Ball c; c.id = 0; c.num = 0; c.type = CUE; c.x = st.cue[0]; c.y = st.cue[1];
        g.balls.insert(g.balls.begin(), c);
    }

    g.current    = st.current;
    g.breakShot  = st.breakShot;
    g.openTable  = st.openTable;
    g.ballInHand = st.inHand;

    JParser jp(st.raw.c_str());
    JVal root = jp.parse();
    JVal pv = root["players"];
    if (pv.isArr()) {
        for (int i = 0; i < 2 && i < (int)pv.size(); i++) {
            JVal p = pv[(size_t)i];
            if (!p.isArr() || p.size() < 1) continue;
            g.players[i].name  = p[0].s();
            g.players[i].score = (int)p[1].n();
            JVal gr = p[2];
            int group = -1;
            if (gr.isNum()) group = (int)gr.n();
            else if (gr.isStr()) {
                std::string gs = gr.s();
                if (gs == "0" || gs == "全色" || gs == "S" || gs == "s") group = 0;
                else if (gs == "1" || gs == "花色" || gs == "T" || gs == "t") group = 1;
            }
            g.players[i].group = group;
        }
    }

    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        g.ballOn = st.target.empty() ? "red" : st.target;
        int n = 0;
        for (auto& b : g.balls) if (b.type == RED) n++;
        g.redsLeft = n;
    }
    return g;
}

// ================================================================ 几何
static double potDifficulty(const Game& g, const Ball* cue, const Ball* t, const Pocket& p) {
    double R = g.R;
    Vec objDir = normv(p.x - t->x, p.y - t->y);
    double gx = t->x - objDir.x * 2 * R;
    double gy = t->y - objDir.y * 2 * R;
    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin) return 1e9;
    if (gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return 1e9;

    double cueDist = hypot2(gx - cue->x, gy - cue->y);
    if (cueDist < 2 * R) return 1e9;
    Vec cueDir = normv(gx - cue->x, gy - cue->y);
    double cutCos = cueDir.x * objDir.x + cueDir.y * objDir.y;
    double cut = std::acos(clampd(cutCos, -1, 1));
    if (cut > (80 * PI) / 180) return 1e9;

    for (auto& b : g.balls) {
        if (!b.active || &b == cue || &b == t) continue;
        if (segDist(cue->x, cue->y, gx, gy, b.x, b.y) < 2 * R - 0.5) return 1e9;
        if (segDist(t->x, t->y, p.x, p.y, b.x, b.y) < 2 * R - 0.5) return 1e9;
    }

    double objDist = hypot2(p.x - t->x, p.y - t->y);
    double d = (cut * 180 / PI) * 8.5 + cueDist * 0.18 + objDist * 0.3;
    if (!p.corner) d += 14;
    return d;
}

static double bestPotDifficulty(Game& g) {
    Ball* cue = g.cueBall();
    if (!cue) return 1e9;
    double best = 1e9;
    std::vector<Ball*> targets = legalTargets(g);
    for (auto* t : targets)
        for (auto& p : POCKETS) {
            double d = potDifficulty(g, cue, t, p);
            if (d < best) best = d;
        }
    return best;
}

// 物理力度模型：让目标球刚好以 vArrive 的速度到达袋口
static double modelPower(const Game& g, const Ball* cue, const Ball* t, const Pocket& p, double cutDeg) {
    double objDist = hypot2(p.x - t->x, p.y - t->y);
    double cueDist = hypot2(t->x - cue->x, t->y - cue->y);
    const double vArrive = 210.0;
    double vObj0 = std::sqrt(vArrive * vArrive + 2 * FRICTION * objDist);
    double vCueContact = vObj0 / (0.9725 * std::max(0.25, std::cos(cutDeg * PI / 180.0)));
    double vCue0 = std::sqrt(vCueContact * vCueContact + 2 * FRICTION * cueDist);
    return clampd((vCue0 - 230.0) / 1270.0, 0.22, 0.96);
}

// ================================================================ 单杆评估（完整规则）
struct EvalR {
    bool legal = true;
    bool pot   = false;
    bool win   = false;
    bool lose  = false;
    double score = -1e18;
    int myPot = 0;
    int anyPot = 0;
    int pts = 0;
};

static EvalR evalShot(Game& g, double angle, double power, int me) {
    EvalR R;
    Game t = g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);
    ShotResult sr = resolveShot(t);

    if (sr.foul) R.legal = false;
    if (sr.win) { if (sr.winner == me) R.win = true; else R.lose = true; }

    bool openBefore = g.openTable;
    int myGroup = g.players[me].group;

    for (int id : t.pottedThisShot) {
        if (id == 0) continue;
        Ball* b = t.findById(id);
        if (!b) continue;
        R.anyPot++;
        bool mine = true;
        if (g.mode == M_8BALL) {
            if (b->num == 8) mine = false;
            else if (!openBefore && myGroup >= 0) mine = (typeOfNum(b->num) == myGroup);
        }
        if (mine) R.myPot++;
        if (g.mode == M_ROTATION) R.pts += b->num;
        else if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6)
            R.pts += (b->type == RED ? 1 : (b->value ? b->value : 1));
    }

    double score = 0.0;
    if (R.lose)   score -= 1e9;
    if (R.win)    score += 1e9;
    if (!R.legal) score -= 2e6;

    if (g.mode == M_8BALL)         score += 900.0 * R.myPot - 150.0 * (R.anyPot - R.myPot);
    else if (g.mode == M_ROTATION) score += 55.0 * R.pts;
    else if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) score += 130.0 * R.pts;
    else                           score += 700.0 * R.anyPot;

    int nextShooter = sr.continueTurn ? me : 1 - me;
    Game ng = t;
    ng.current = nextShooter;
    double diff = bestPotDifficulty(ng);
    if (diff > 1e8) diff = 500.0;
    score += (nextShooter == me) ? -diff : 0.5 * std::min(diff, 400.0);

    R.pot = (g.mode == M_8BALL) ? (R.myPot > 0) : (R.anyPot > 0);
    R.score = score;
    return R;
}

// ================================================================ 主决策
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;

    State st = parseState(stateJson);
    Game g   = buildGame(st);
    const int me = g.current;
    const double t0 = nowMs();
    const double BUDGET = 34.0;   // ms
    const double POT_BUDGET = 34.0;

    bool cueMissing = (g.cueBall() == nullptr);
    if (cueMissing) {
        Ball c; c.id = 0; c.num = 0; c.type = CUE;
        c.x = TABLE_X + TABLE_W * 0.22;
        c.y = TABLE_Y + TABLE_H / 2;
        g.balls.insert(g.balls.begin(), c);
    }

    double bestScore = -1e18;
    double bestAng   = 0.0;
    double bestPow   = 50.0;
    bool   havePot   = false;
    bool   useCuePos = false;
    double bestCueX  = 0.0, bestCueY = 0.0;

    std::vector<Cand> cands = buildCandidates(g);

    // ---------------- 开球 ----------------
    if (g.breakShot) {
        Ball* cue = g.cueBall();
        Ball* apex = nullptr;
        for (auto& b : g.balls) if (b.id != 0 && b.active) { apex = &b; break; }
        double baseAng = apex ? std::atan2(apex->y - cue->y, apex->x - cue->x) : 0.0;
        const double pows[] = {0.75, 0.85, 0.95, 1.00};
        const double das[]  = {0.0, 0.3, -0.3, 0.6, -0.6};
        for (double p : pows) {
            for (double da : das) {
                double a = baseAng + da * PI / 180.0;
                EvalR e = evalShot(g, a, p, me);
                if (e.score > bestScore) {
                    bestScore = e.score; bestAng = a; bestPow = p * 100.0;
                }
            }
            if (nowMs() - t0 > BUDGET) break;
        }
    } else {
        // ---------------- 自由球：反推理想母球位 ----------------
        if (st.inHand) {
            std::vector<Ball*> targets = legalTargets(g);
            Ball* cue0 = g.cueBall();
            double ox = cue0->x, oy = cue0->y;
            for (auto* t : targets) {
                for (auto& p : POCKETS) {
                    if (nowMs() - t0 > BUDGET) break;
                    Vec objDir = normv(p.x - t->x, p.y - t->y);
                    double gx = t->x - objDir.x * 2 * g.R;
                    double gy = t->y - objDir.y * 2 * g.R;
                    Vec back = normv(gx - p.x, gy - p.y);
                    for (double dist : {160.0, 250.0}) {
                        double cx = gx + back.x * dist;
                        double cy = gy + back.y * dist;
                        if (cx < TABLE_X + g.R || cx > TABLE_X + TABLE_W - g.R) continue;
                        if (cy < TABLE_Y + g.R || cy > TABLE_Y + TABLE_H - g.R) continue;
                        bool clash = false;
                        for (auto& b : g.balls) {
                            if (b.id == 0 || !b.active) continue;
                            if (hypot2(b.x - cx, b.y - cy) < 2 * g.R + 1) { clash = true; break; }
                        }
                        if (clash) continue;
                        cue0->x = cx; cue0->y = cy;
                        double cut = 0.0;
                        Vec cd = normv(gx - cx, gy - cy);
                        cut = std::acos(clampd(cd.x * objDir.x + cd.y * objDir.y, -1, 1)) * 180 / PI;
                        double pm = modelPower(g, cue0, t, p, cut);
                        SimOut so;
                        fastShoot(g, std::atan2(gy - cy, gx - cx), pm, t->id, p.x, p.y, so);
                        if (so.targetPotted && !so.cuePotted) {
                            EvalR e = evalShot(g, std::atan2(gy - cy, gx - cx), pm, me);
                            if (e.score > bestScore) {
                                bestScore = e.score;
                                bestAng = std::atan2(gy - cy, gx - cx);
                                bestPow = pm * 100.0;
                                useCuePos = true; bestCueX = cx; bestCueY = cy;
                            }
                            havePot = true;
                        }
                    }
                }
            }
            cue0->x = ox; cue0->y = oy;
            if (!havePot) {
                // 自由球但没找到进球：用候选杆兜底（保留 cueX/cueY）
                for (auto& c : cands) {
                    if (c.isSafety) continue;
                    EvalR e = evalShot(g, c.angle, c.power, me);
                    if (e.score > bestScore) {
                        bestScore = e.score; bestAng = c.angle; bestPow = c.power * 100.0;
                    }
                    break;
                }
            }
        } else {
            // ---------------- 候选杆：角度×力度 搜索 ----------------
            std::vector<Cand*> list;
            std::vector<int> seenKey;
            for (auto& c : cands) {
                if (c.isSafety) continue;
                int key = c.targetId * 16 + c.pocketIdx;
                bool dup = false;
                for (int k : seenKey) if (k == key) { dup = true; break; }
                if (dup) continue;
                seenKey.push_back(key);
                list.push_back(&c);
            }

            int pots = 0;
            for (size_t ci = 0; ci < list.size(); ci++) {
                if (nowMs() - t0 > POT_BUDGET) break;
                Cand& c = *list[ci];
                Ball* cue = g.cueBall();
                Ball* tgt = g.findById(c.targetId);
                if (!tgt || c.pocketIdx < 0) continue;
                const Pocket& pk = POCKETS[c.pocketIdx];

                Vec objDir = normv(pk.x - tgt->x, pk.y - tgt->y);
                double gx = tgt->x - objDir.x * 2 * g.R;
                double gy = tgt->y - objDir.y * 2 * g.R;
                Vec cd0 = normv(gx - cue->x, gy - cue->y);
                double cut0 = std::acos(clampd(cd0.x * objDir.x + cd0.y * objDir.y, -1, 1)) * 180 / PI;
                double p0 = modelPower(g, cue, tgt, pk, cut0);

                double bd = 1e18, ba = c.angle, bp = p0;
                bool got = false;

                // 粗扫
                for (double da = -2.0; da <= 2.0 + 1e-9; da += 0.4) {
                    double a = c.angle + da * PI / 180.0;
                    for (double dp : {-0.18, 0.0, 0.18}) {
                        double p = clampd(p0 + dp, 0.15, 1.0);
                        SimOut so;
                        fastShoot(g, a, p, c.targetId, pk.x, pk.y, so);
                        if (so.targetPotted && !so.cuePotted) {
                            EvalR e = evalShot(g, a, p, me);
                            if (e.score > bestScore && e.legal && !e.lose) {
                                bestScore = e.score; bestAng = a; bestPow = p * 100.0;
                                got = true; havePot = true;
                            }
                        }
                        if (so.minDist < bd) { bd = so.minDist; ba = a; bp = p; }
                    }
                    if (nowMs() - t0 > POT_BUDGET) break;
                }
                if (got) { pots++; if (pots >= 2) break; else continue; }
                if (nowMs() - t0 > POT_BUDGET) break;

                // 细扫
                for (double da = -0.3; da <= 0.3 + 1e-9; da += 0.1) {
                    double a = ba + da * PI / 180.0;
                    for (double dp : {-0.08, -0.04, 0.0, 0.04, 0.08}) {
                        double p = clampd(bp + dp, 0.15, 1.0);
                        SimOut so;
                        fastShoot(g, a, p, c.targetId, pk.x, pk.y, so);
                        if (so.targetPotted && !so.cuePotted) {
                            EvalR e = evalShot(g, a, p, me);
                            if (e.score > bestScore && e.legal && !e.lose) {
                                bestScore = e.score; bestAng = a; bestPow = p * 100.0;
                                got = true; havePot = true;
                            }
                        }
                        if (so.minDist < bd) { bd = so.minDist; ba = a; bp = p; }
                    }
                    if (nowMs() - t0 > POT_BUDGET) break;
                }
                if (got) { pots++; if (pots >= 2) break; }
            }

            // ---------------- 没有进球：安全球 ----------------
            if (!havePot) {
                std::vector<Ball*> targets = legalTargets(g);
                Ball* cue = g.cueBall();
                for (auto* t : targets) {
                    if (nowMs() - t0 > BUDGET + 12.0) break;
                    double ang = std::atan2(t->y - cue->y, t->x - cue->x);
                    double d = hypot2(t->x - cue->x, t->y - cue->y);
                    double p = clampd((std::sqrt(2 * FRICTION * d) * 1.15 - 230.0) / 1270.0, 0.18, 0.9);
                    EvalR e = evalShot(g, ang, p, me);
                    if (e.score > bestScore) {
                        bestScore = e.score; bestAng = ang; bestPow = p * 100.0;
                    }
                }
            }
        }
    }

    if (bestScore < -1e17) {
        Ball* cue = g.cueBall();
        double bdd = 1e18, ang = 0.0;
        std::vector<Ball*> targets = legalTargets(g);
        for (auto* t : targets) {
            double d = hypot2(t->x - cue->x, t->y - cue->y);
            if (d < bdd) { bdd = d; ang = std::atan2(t->y - cue->y, t->x - cue->x); }
        }
        bestAng = ang; bestPow = 45.0;
    }

    char buf[256];
    if (useCuePos)
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.2f,\"power\":%.1f,\"cueX\":%.1f,\"cueY\":%.1f,\"reason\":\"free\"}",
                      bestAng * 180.0 / PI, bestPow, bestCueX, bestCueY);
    else
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.2f,\"power\":%.1f,\"reason\":\"sim\"}",
                      bestAng * 180.0 / PI, bestPow);
    out = buf;
    return out.c_str();
}