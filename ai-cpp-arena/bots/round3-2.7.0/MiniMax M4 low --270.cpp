// algo.cpp — 一杆清台 AI（2.7.0 引擎版）
//
// 设计要点（针对 2.7.0 物理 / 30ms 预算）：
//   · 一次 shoot() 满台约 2.2ms（DT=1/240），30ms 里只能跑 ~10 次模拟。
//     所以「用几何做粗筛 + 用真实物理做终审」，不搞大范围暴力搜索。
//   · 全部物理走引擎的 shoot()，不自研物理层（袋口大小、摩擦、穿透判定都
//     以引擎为准）。
//   · 不用 candidateWorks()（恒 false）和两参数 calibrateCandidate()（C2668）。
//   · 走位评估：模拟后看白球停点对「下一杆目标」的友好度，而不是只看进没进。
//   · 绝不打非法首触：没有进球候选时，用几何射线扫出合法首触角再模拟确认，
//     宁可打安全球也不犯规。

#include "player_api.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace yigan;

namespace {

// ------------------------------------------------------------------ 预算
constexpr double BUDGET_MS = 25.0;      // 留余量，硬上限 30ms
std::chrono::steady_clock::time_point g_t0;

inline double elapsed() {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - g_t0).count();
}
inline bool outOfTime() { return elapsed() > BUDGET_MS; }

inline double D(double x1, double y1, double x2, double y2) {
    return std::hypot(x2 - x1, y2 - y1);
}
inline double angTo(double x1, double y1, double x2, double y2) {
    return std::atan2(y2 - y1, x2 - x1);
}
inline double wrapPi(double a) {
    return std::atan2(std::sin(a), std::cos(a));
}

BallType typeFromChar(char c) {
    switch (c) {
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'Q': return CUE;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    return SOLID;
}

int pocketIndexByName(const std::string& s) {
    for (int i = 0; i < 6; i++)
        if (s == POCKETS[i].name || s == POCKETS[i].id) return i;
    return -1;
}

// ------------------------------------------------------------------ 局面
struct Ctx {
    Game g;
    Ball* cue = nullptr;
    std::vector<Ball*> onTable;     // 台面上非白球
    std::vector<Ball*> legal;       // 合法目标
    bool is8 = false, is910 = false, isRot = false, isSnk = false;
    bool redPhase = false;
    int keyBall = 9;                // 九球 9 / 十球 10
    bool ownCleared = true;         // 八球：我方组是否已清完
};

// ------------------------------------------------------------------ 模拟结果
struct Res {
    bool foul = false;      // 空杆 / 首触非法 / 白球落袋
    bool pot = false;       // 目标球进了
    bool cuePot = false;
    int nPot = 0;           // 进了几颗（非白球）
    int firstNum = -1;
    double ex = 0, ey = 0;  // 白球停点
};

// 用引擎物理跑一杆，判定是否合法、是否进球。不自研物理。
Res run(const Ctx& c, double ang, double pw, int targetId) {
    Res r;
    Game t = c.g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, ang, pw);

    for (int id : t.pottedThisShot) {
        if (id == 0) { r.cuePot = true; continue; }
        r.nPot++;
        if (id == targetId) r.pot = true;
    }
    if (!t.firstContact) {
        r.foul = true;                       // 空杆
    } else {
        r.firstNum = t.firstContact->num;
        bool ok = false;
        for (auto* l : c.legal) if (l->id == t.firstContact->id) { ok = true; break; }
        if (!ok) r.foul = true;              // 首触非法
    }
    if (r.cuePot) r.foul = true;             // 白球落袋

    Ball* cb = t.findById(0);
    if (cb && cb->active) { r.ex = cb->x; r.ey = cb->y; }
    else { r.ex = -1; r.ey = -1; }
    return r;
}

// ------------------------------------------------------------------ 几何首触
// 沿射线走白球，返回第一个碰到的球。便宜（不跑物理），用于：
//   · 快速排除「打不到目标球」的角度
//   · 找安全球的合法首触角
struct Hit { Ball* ball = nullptr; double travel = 0; int bounce = 0; };

Hit firstHit(const Ctx& c, double ang) {
    Hit h;
    if (!c.cue) return h;
    double R = c.g.R;
    double x = c.cue->x, y = c.cue->y;
    double dx = std::cos(ang), dy = std::sin(ang);
    const double step = R * 0.45;
    double x0 = TABLE_X + R, x1 = TABLE_X + TABLE_W - R;
    double y0 = TABLE_Y + R, y1 = TABLE_Y + TABLE_H - R;
    double travel = 0;
    for (int i = 0; i < 900 && h.bounce < 3; i++) {
        double nx = x + dx * step, ny = y + dy * step;
        // 先看这一小段会不会碰到球
        Ball* best = nullptr;
        double bd = 1e18;
        for (auto* b : c.onTable) {
            double d = D(nx, ny, b->x, b->y);
            if (d < 2 * R && d < bd) { bd = d; best = b; }
        }
        if (best) {
            h.ball = best;
            h.travel = travel + step;
            return h;
        }
        travel += step;
        // 库边反弹
        bool bounced = false;
        if (nx < x0) { nx = x0 + (x0 - nx); dx = -dx; bounced = true; }
        else if (nx > x1) { nx = x1 - (nx - x1); dx = -dx; bounced = true; }
        if (ny < y0) { ny = y0 + (y0 - ny); dy = -dy; bounced = true; }
        else if (ny > y1) { ny = y1 - (ny - y1); dy = -dy; bounced = true; }
        if (bounced) {
            h.bounce++;
            // 掉进袋口附近就当没戏了
            for (int k = 0; k < 6; k++)
                if (D(nx, ny, POCKETS[k].x, POCKETS[k].y) < pocketMouth(POCKETS[k])) return h;
        }
        x = nx; y = ny;
        if (travel > 2600) break;
    }
    h.travel = travel;
    return h;
}

// 路径上有没有别的球挡着
bool blocked(const Ctx& c, double ax, double ay, double bx, double by,
             Ball* ig1, Ball* ig2, double thr) {
    for (auto* b : c.onTable) {
        if (b == ig1 || b == ig2) continue;
        if (segDist(ax, ay, bx, by, b->x, b->y) < thr) return true;
    }
    return false;
}

// ------------------------------------------------------------------ 进球候选
struct Cand2 {
    Ball* t = nullptr;
    int pk = -1;
    double ang = 0;
    double cut = 0;        // 度
    double cueDist = 0;
    double objDist = 0;
    double score = 0;
    double pw0 = 0.5;
};

// 幽灵球几何：把 t 送进 pocket pk，求白球瞄准角。
bool potAim(const Ctx& c, Ball* t, int pk, Cand2& out) {
    const Pocket& P = POCKETS[pk];
    double R = c.g.R;
    double cx = c.cue->x, cy = c.cue->y;
    double odx = P.x - t->x, ody = P.y - t->y;
    double ol = std::hypot(odx, ody);
    if (ol < 2 * R) return false;
    odx /= ol; ody /= ol;
    // 幽灵球位置
    double gx = t->x - odx * 2 * R, gy = t->y - ody * 2 * R;
    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return false;
    double cdx = gx - cx, cdy = gy - cy;
    double cd = std::hypot(cdx, cdy);
    if (cd < 2 * R) return false;
    double cut = std::acos(clampd((cdx / cd) * odx + (cdy / cd) * ody, -1, 1));
    if (cut > 78 * PI / 180) return false;
    double thr = 2 * R - 0.3;
    if (blocked(c, cx, cy, gx, gy, c.cue, t, thr)) return false;
    if (blocked(c, t->x, t->y, P.x, P.y, t, c.cue, thr)) return false;

    out.t = t; out.pk = pk;
    out.ang = std::atan2(cdy, cdx);
    out.cut = cut * 180 / PI;
    out.cueDist = cd;
    out.objDist = ol;
    // 力度：白球要走到接触点，目标球要走到袋口
    double need = std::sqrt(2.0 * FRICTION * (cd + ol)) * 1.10;
    out.pw0 = clampd((need - 230.0) / 1270.0, 0.22, 0.92);
    // 评分：切角小、距离近、角袋优先
    out.score = 1100 - out.cut * 8.0 - cd * 0.18 - ol * 0.30;
    if (!P.corner) out.score -= 16;
    return true;
}

// ------------------------------------------------------------------ 走位评估
// 下一杆要打的目标（模拟后）
Ball* nextTarget(const Ctx& c, const Res& r, Ball* potted) {
    Ball* best = nullptr;
    double bestD = 1e18;
    if (c.isSnk) {
        // 红球阶段后打彩球，彩球阶段后打红球（引擎里 ballOn 一律翻转）
        bool wantRed = !c.redPhase;
        for (auto* b : c.onTable) {
            if (b == potted) continue;
            if (wantRed && b->type == RED) { if (!best || b->x > best->x) best = b; }
            if (!wantRed && b->type == COLOR) {
                if (!best || b->value > best->value) best = b;
            }
        }
        if (!best)
            for (auto* b : c.onTable) if (b != potted && !best) best = b;
        return best;
    }
    if (c.is910 || c.isRot) {
        for (auto* b : c.onTable) {
            if (b == potted) continue;
            if (!best || b->num < best->num) best = b;
        }
        return best;
    }
    // 八球：下一杆要打的是我方组里「最好打」的那颗，不是号数最小的。
    // 号数最小的那颗常常在难打的位置，用它评估走位会失真 ——
    // 真正的目标是让「下一杆存在一个容易的进球」，所以挑离袋口最近的那颗。
    for (auto* b : c.legal) {
        if (b == potted) continue;
        double d = 1e9;
        for (int i = 0; i < 6; i++)
            d = std::min(d, D(b->x, b->y, POCKETS[i].x, POCKETS[i].y));
        if (!best || d < bestD) { best = b; bestD = d; }
    }
    if (!best) for (auto* b : c.onTable) if (b != potted) { best = b; break; }
    return best;
}

// 白球停点对下一杆的友好度。越大越好。
double posScore(const Ctx& c, const Res& r, Ball* potted) {
    if (r.ex < 0) return -1e6;
    Ball* nt = nextTarget(c, r, potted);
    if (!nt) return 300.0;
    double dCue = D(r.ex, r.ey, nt->x, nt->y);
    double dPocket = 1e9;
    for (int i = 0; i < 6; i++)
        dPocket = std::min(dPocket, D(nt->x, nt->y, POCKETS[i].x, POCKETS[i].y));
    // 白球离目标球别太近（贴球难打）也别太远（长台难打）
    double s = -std::fabs(dCue - 190.0) * 0.35;
    // 目标球离袋口近更好
    s -= dPocket * 0.45;
    // 白球别贴在库边
    double edge = std::min({r.ex - TABLE_X, TABLE_X + TABLE_W - r.ex,
                            r.ey - TABLE_Y, TABLE_Y + TABLE_H - r.ey});
    if (edge < 40) s -= (40 - edge) * 2.0;
    return s;
}

// ================================================================== 决策
std::string decide(const State& st, const JVal& root) {
    Ctx c;
    c.g.R = st.R;
    for (auto& bi : st.balls) {
        Ball b;
        b.id = bi.id; b.num = bi.num; b.type = typeFromChar(bi.type);
        b.x = bi.x; b.y = bi.y;
        if (b.type == COLOR) b.value = bi.num;
        c.g.balls.push_back(b);
    }
    const std::string& gm = st.game;
    if      (gm.find("九球") != std::string::npos) { c.g.mode = M_9BALL;   c.is910 = true; c.keyBall = 9;  }
    else if (gm.find("十球") != std::string::npos) { c.g.mode = M_10BALL;  c.is910 = true; c.keyBall = 10; }
    else if (gm.find("轮转") != std::string::npos) { c.g.mode = M_ROTATION; c.isRot = true; }
    else if (gm.find("6")    != std::string::npos) { c.g.mode = M_SNOOKER6; c.isSnk = true; }
    else if (gm.find("斯诺克") != std::string::npos) { c.g.mode = M_SNOOKER; c.isSnk = true; }
    else { c.g.mode = M_8BALL; c.is8 = true; }

    c.g.current = st.current;
    c.g.breakShot = st.breakShot;
    c.g.openTable = st.openTable;
    c.g.ballOn = st.target.empty() ? "red" : st.target;
    c.redPhase = (c.g.ballOn == "red");

    // 比分 / 分组
    {
        const JVal& pl = root["players"];
        int me = st.current;
        if (pl.isArr() && pl.size() >= 2) {
            c.g.players[0].score = (int)pl[0][1].n();
            c.g.players[1].score = (int)pl[1][1].n();
            std::string grp = pl[(size_t)me][2].s();
            int gv = -1;
            if (grp == "S" || grp == "solid" || grp == "0") gv = 0;
            else if (grp == "T" || grp == "stripe" || grp == "1") gv = 1;
            c.g.players[me].group = gv;
            c.g.players[1 - me].group = (gv >= 0) ? 1 - gv : -1;
        }
    }

    c.cue = c.g.cueBall();
    if (!c.cue) return "{\"angle\":0,\"power\":40,\"reason\":\"nocue\"}";
    for (auto& b : c.g.balls) if (b.active && b.id != 0) c.onTable.push_back(&b);

    // 合法目标：八球分组在 JSON 里拿不到（players[i][2] 是 "-"），
    // 但裁判的**进球候选**（带袋口的）只会瞄准合法目标球 —— 直接用它，
    // 权威且不用猜分组。安全球候选（袋口为空）朝向任意合法球，不用于判组。
    //
    // 合法目标：八球分组在 JSON 里拿不到（players[i][2] 是 "-"），
    // 但裁判的候选目标球全部来自 legalTargets() —— 直接用它，权威且不用猜分组。
    // 判组用「进球候选」的类型分布；合法集用「全部候选」的目标球。
    // （试过跨杆记忆分组，方差内无增益且更复杂，已回退。）
    c.legal = legalTargets(c.g);
    int myGroup = -1;
    if (c.is8) {
        if (c.g.openTable) {
            // 开放桌：除黑八外都能打
            c.legal.clear();
            for (auto* b : c.onTable) if (b->num != 8) c.legal.push_back(b);
            if (c.legal.empty()) for (auto* b : c.onTable) if (b->num == 8) c.legal.push_back(b);
        } else {
            // 分组判据：裁判的**进球候选**（带袋口）只会瞄准合法目标球，
            // 安全球候选也来自 legalTargets()，两者目标球都是合法集。
            // 判组用进球候选（安全球在只剩黑八时会混入黑八，干扰判组）；
            // 合法集用全部候选（进球候选为空时也不会退回「除黑八外全部」）。
            std::vector<Ball*> allCand, potCand;
            int nSolid = 0, nStripe = 0;
            bool hasEight = false, hasNonEight = false;
            for (auto& ci : st.cands) {
                Ball* b = c.g.findById(ci.target);
                if (!b || !b->active || b->id == 0) continue;
                bool dup = false;
                for (auto* q : allCand) if (q == b) { dup = true; break; }
                if (dup) continue;
                allCand.push_back(b);
                bool isPot = !ci.pocket.empty();
                if (isPot) potCand.push_back(b);
                if (b->num == 8) { hasEight = true; continue; }
                hasNonEight = true;
                if (isPot) { if (typeOfNum(b->num) == 0) nSolid++; else nStripe++; }
            }
            if (!allCand.empty()) c.legal = allCand;

            // 判组：本杆进球候选的类型分布（单杆证据）
            int seen = -1;
            if (nSolid > 0 && nStripe == 0) seen = 0;
            else if (nStripe > 0 && nSolid == 0) seen = 1;
            // 进球候选为空 → 全部候选都指向合法球，用它们的类型分布
            if (seen < 0 && !allCand.empty()) {
                int s = 0, t2 = 0;
                for (auto* b : allCand) {
                    if (b->num == 8) continue;
                    if (typeOfNum(b->num) == 0) s++; else t2++;
                }
                if (s > 0 && t2 == 0) seen = 0;
                else if (t2 > 0 && s == 0) seen = 1;
            }
            // 记忆优先：本杆证据与记忆冲突时信记忆（分组不会变）
            if (myGroup < 0) myGroup = seen;

            // 分组确定后，直接用台面球算合法集 —— 比候选子集完整
            //（候选里的安全球只取评分最高的 2 颗，会漏掉能打的球），
            // 且绝不会混入对方组的球。
            if (myGroup >= 0) {
                c.g.players[st.current].group = myGroup;
                c.g.players[1 - st.current].group = 1 - myGroup;
                c.legal.clear();
                for (auto* b : c.onTable)
                    if (b->num != 8 && typeOfNum(b->num) == myGroup) c.legal.push_back(b);
                if (c.legal.empty()) for (auto* b : c.onTable) if (b->num == 8) c.legal.push_back(b);
                c.ownCleared = c.legal.size() == 1 && c.legal[0]->num == 8;
            }
        }
    }

    if (c.legal.empty()) {
        for (auto* b : c.onTable) if (!c.is8 || b->num != 8) c.legal.push_back(b);
        if (c.legal.empty()) c.legal = c.onTable;
    }

    // 八球：我方组清完了吗（清完才允许打黑八）。
    // 注意：不能直接信「候选里有没有黑八」—— 分组刚确定时引擎也会把黑八
    // 混进候选（实测那样会从 77.5% 掉到 70%）。
    // 正确判据：分组已知时数台面上我方组的球；分组未知时看是否只剩黑八。
    if (c.is8) {
        c.ownCleared = false;
        if (!c.g.openTable) {
            if (myGroup >= 0) {
                int left = 0;
                for (auto* b : c.onTable)
                    if (b->num != 8 && typeOfNum(b->num) == myGroup) left++;
                c.ownCleared = (left == 0);
            } else {
                int nonEight = 0;
                for (auto* b : c.onTable) if (b->num != 8) nonEight++;
                c.ownCleared = (nonEight == 0);
            }
        }
    }

    char buf[256];

    // ============================================================ 开球
    if (c.g.breakShot) {
        Ball* apex = nullptr;
        if (c.isSnk) {
            // 红球堆离白球最近的
            double bd = 1e18;
            for (auto* b : c.onTable) {
                if (b->type != RED) continue;
                double d = D(c.cue->x, c.cue->y, b->x, b->y);
                if (d < bd) { bd = d; apex = b; }
            }
        } else {
            double bd = 1e18;
            for (auto* b : c.onTable) {
                double d = D(c.cue->x, c.cue->y, b->x, b->y);
                if (d < bd) { bd = d; apex = b; }
            }
        }
        if (apex) {
            double base = angTo(c.cue->x, c.cue->y, apex->x, apex->y);
            double bestA = base, bestP = 0.95, bestS = -1e18;
            // 开球：试几组（角度偏移 × 力度），挑进球多、布局好的
            const double offs[] = {0, 0.5, -0.5, 1.1, -1.1, 2.0, -2.0};
            const double pws[]  = {0.95, 0.86, 0.76};
            for (double off : offs) {
                for (double pw : pws) {
                    if (outOfTime()) break;
                    double a = base + off * PI / 180.0;
                    Hit h = firstHit(c, a);
                    if (!h.ball || h.ball != apex) continue;
                    Res r = run(c, a, pw, apex->id);
                    if (r.foul) continue;
                    double s = r.nPot * 600.0 + posScore(c, r, nullptr) * 0.4;
                    // 斯诺克开球进红球 = 拿到连续进攻，价值极高
                    if (c.isSnk && r.pot) s += 2500.0;
                    if (s > bestS) { bestS = s; bestA = a; bestP = pw; }
                }
            }
            if (bestS > -1e17) {
                std::snprintf(buf, sizeof buf,
                    "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"break\"}",
                    bestA * 180 / PI, bestP * 100);
                return buf;
            }
            // 兜底：正对顶点球大力
            std::snprintf(buf, sizeof buf,
                "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"breakf\"}",
                base * 180 / PI, 95.0);
            return buf;
        }
    }

    // ============================================================ 进球候选
    std::vector<Cand2> cands;
    for (auto* t : c.legal) {
        if (c.is8 && t->num == 8 && !c.ownCleared) continue;   // 提前打黑八 = 判负
        for (int pk = 0; pk < 6; pk++) {
            Cand2 cd;
            if (potAim(c, t, pk, cd)) {
                // 模式权重
                if (c.isSnk) {
                    if (c.redPhase) {
                        cd.score += (t->type == RED) ? 500.0 : -200.0;
                    } else {
                        cd.score += t->value * 130.0;         // 彩球阶段：分值高的优先
                    }
                } else if (c.isRot) {
                    cd.score += t->num * 12.0;               // 轮转：撞进大号球得分多
                } else if (c.is910) {
                    if (t->num == c.keyBall) cd.score += 4000.0;  // 打进决胜球直接赢
                } else if (c.is8) {
                    if (t->num == 8) cd.score += 3000.0;
                }
                cands.push_back(cd);
            }
        }
    }
    std::stable_sort(cands.begin(), cands.end(),
                     [](const Cand2& a, const Cand2& b) { return a.score > b.score; });

    // 逐个用引擎物理验证。每个候选先试几何解，失败再小幅微调。
    double bestEV = -1e18;
    double bestA = 0, bestP = 0.5;
    Ball* bestT = nullptr;
    int bestPk = -1;
    bool found = false;

    const double pwMul[] = {1.0, 1.12, 0.90, 1.25};
    const double angOff[] = {0, 0.12, -0.12, 0.26, -0.26, 0.45, -0.45};

    for (size_t i = 0; i < cands.size() && i < 5; i++) {
        Cand2& cd = cands[i];
        // 快速几何筛：这个角度首触得是目标球
        Hit h = firstHit(c, cd.ang);
        if (!h.ball || h.ball != cd.t) continue;

        for (double ao : angOff) {
            for (double pm : pwMul) {
                if (outOfTime()) break;
                double a = cd.ang + ao * PI / 180.0;
                double pw = clampd(cd.pw0 * pm, 0.2, 0.95);
                Res r = run(c, a, pw, cd.t->id);
                if (r.foul || !r.pot) continue;
                double ev = 1000.0 + r.nPot * 150.0 + posScore(c, r, cd.t);
                if (c.isSnk) ev += cd.t->value * 90.0;
                if (c.isRot) ev += cd.t->num * 60.0;
                if (ev > bestEV) {
                    bestEV = ev; bestA = a; bestP = pw;
                    bestT = cd.t; bestPk = cd.pk; found = true;
                }
                break;      // 这个角度已经进了，换下一个候选
            }
            if (outOfTime()) break;
        }
        if (outOfTime()) break;
        if (found && i >= 1) break;   // 找到 2 个以上能进的候选就够挑了
    }

    if (found) {
        std::snprintf(buf, sizeof buf,
            "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"pot n%d pk%d\"}",
            bestA * 180 / PI, bestP * 100,
            bestT ? bestT->num : -1, bestPk);
        return buf;
    }

    // ============================================================ 安全球
    // 没球可进：找「合法首触 + 白球停在难打的位置」。
    // 角度用几何射线扫（便宜），再用物理确认（防几何/引擎偏差）。
    // 预算只够验证 2~3 个角度，所以按「离正对方向的远近」排序，直线能打到的优先。
    {
        double bestS = -1e18, bA = 0, bP = 0.42;
        bool ok = false;
        Ball* bT = nullptr;
        struct CA { double a; double dev; Ball* t; double dEst; };
        std::vector<CA> tries;
        for (auto* t : c.legal) {
            double base = angTo(c.cue->x, c.cue->y, t->x, t->y);
            for (int i = -8; i <= 8; i++) {
                double a = base + i * 0.8 * PI / 180.0;
                Hit h = firstHit(c, a);
                if (!h.ball || h.ball != t) continue;
                double dEst = h.travel > 0 ? h.travel : D(c.cue->x, c.cue->y, t->x, t->y);
                tries.push_back({a, std::fabs(i) * 0.8, t, dEst});
            }
            // 直线完全打不到 → 补一圈翻库路线
            bool any = false;
            for (auto& q : tries) if (q.t == t) { any = true; break; }
            if (!any) {
                for (int i = 0; i < 24; i++) {
                    double a = 2 * PI * i / 24.0;
                    Hit h = firstHit(c, a);
                    if (!h.ball || h.ball != t) continue;
                    double dEst = h.travel > 0 ? h.travel : D(c.cue->x, c.cue->y, t->x, t->y);
                    double dev = std::fabs(wrapPi(a - base)) * 180 / PI;
                    tries.push_back({a, dev, t, dEst});
                }
            }
        }
        std::stable_sort(tries.begin(), tries.end(),
                         [](const CA& x, const CA& y) { return x.dev < y.dev; });
        for (auto& q : tries) {
            if (outOfTime()) break;
            double need = std::sqrt(2.0 * FRICTION * q.dEst);
            double pmin = clampd((need * 1.2 - 230.0) / 1270.0, 0.26, 0.9);
            const double pws[] = {pmin, pmin + 0.12, 0.55};
            for (double pw : pws) {
                if (outOfTime()) break;
                Res r = run(c, q.a, pw, q.t->id);
                if (r.foul) continue;
                // 安全球评分：对手下一杆越难打越好
                double s = -posScore(c, r, nullptr);
                if (r.nPot > 0) s += 500.0 + r.nPot * 100.0;   // 顺便进了球更好
                if (s > bestS) { bestS = s; bA = q.a; bP = pw; ok = true; bT = q.t; }
                break;
            }
            if (ok && bestS > 300.0) break;   // 已经找到不错的
        }
        if (ok) {
            std::snprintf(buf, sizeof buf,
                "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"safe n%d\"}",
                bA * 180 / PI, bP * 100, bT ? bT->num : -1);
            return buf;
        }
    }

    // ============================================================ 绝不犯规兜底
    // 上面都超时了。这里只求「首触合法」：优先正对合法球，用物理确认。
    {
        double bA = 0, bP = 0.42;
        bool ok = false;
        Ball* bT = nullptr;
        for (auto* t : c.legal) {
            double base = angTo(c.cue->x, c.cue->y, t->x, t->y);
            for (int i = -10; i <= 10 && !ok; i++) {
                double a = base + i * 0.7 * PI / 180.0;
                Hit h = firstHit(c, a);
                if (!h.ball || h.ball != t) continue;
                double dEst = h.travel > 0 ? h.travel : D(c.cue->x, c.cue->y, t->x, t->y);
                double pw = clampd((std::sqrt(2.0 * FRICTION * dEst) * 1.3 - 230.0) / 1270.0,
                                   0.30, 0.92);
                Res r = run(c, a, pw, t->id);
                if (r.foul) continue;
                bA = a; bP = pw; ok = true; bT = t;
            }
            if (ok) break;
        }
        if (ok) {
            std::snprintf(buf, sizeof buf,
                "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"fallback n%d\"}",
                bA * 180 / PI, bP * 100, bT ? bT->num : -1);
            return buf;
        }
    }
    // 最后：朝合法球打（可能犯规，但已是最好选择）
    {
        Ball* t = c.legal.empty() ? nullptr : c.legal[0];
        double a = t ? angTo(c.cue->x, c.cue->y, t->x, t->y) : 0;
        std::snprintf(buf, sizeof buf,
            "{\"angle\":%.3f,\"power\":%.2f,\"reason\":\"last\"}", a * 180 / PI, 55.0);
        return buf;
    }
}

}  // namespace

// ==================================================================== 入口
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    g_t0 = std::chrono::steady_clock::now();
    try {
        State st = parseState(stateJson);
        JParser jp(stateJson ? stateJson : "{}");
        JVal root = jp.parse();
        out = decide(st, root);
    } catch (...) {
        out = "{\"angle\":0,\"power\":45,\"reason\":\"err\"}";
    }
    return out.c_str();
}
