// algo.cpp — 一杆清台 强算法（物理搜索校准 + 走位评估 + 安全球 + 自由球）
//
// 策略概述：
//   1. 用 parseState 解析局面，按 JSON 中的球位/类型/半径重建 yigan::Game；
//   2. 合法目标集合：以候选杆 target（裁判只给合法目标）为权威，再按模式规则补全；
//   3. 对每个「目标球 × 袋口」做几何瞄准，得到初始角度/力度与线路遮挡检查；
//   4. 用引擎自带物理 shoot() 做局部角度/力度网格搜索，只保留【真的能进、
//      首触合法、白球不落袋】的杆，并测量进球窗口宽度作为抗量化误差的余量；
//   5. 对成功杆模拟到静止，按「下一杆几何可打性 + 余量 + 力度控制」选最优走位；
//   6. 没有可靠进球时打全力保证首触合法的安全球，坚决不送自由球；
//   7. 自由球（inHand，主要见于 APK 2.8.2）时搜索最佳白球摆放点并通过扩展字段回传。
//
// 标准 C++17，无第三方依赖，只导出 yigan_decide。

#include "player_api.h"

#include <string>
#include <vector>
#include <set>
#include <map>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <algorithm>

using namespace yigan;

namespace pl {

// ------------------------------------------------------------ 小工具
static inline double deg2rad(double d) { return d * PI / 180.0; }
static inline double rad2deg(double r) { return r * 180.0 / PI; }
static inline double clampP(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }

// 决策结果
struct Decision {
    std::string json;
    double angle = 0.0;   // 度
    double power = 50.0;  // 0..100
    bool direct = false;  // 是否直接给 angle/power
    int sims = 0;
    long long us = 0;
    std::string tag;
    // 自由球摆放（若宿主支持扩展字段）
    bool place = false;
    double px = 0, py = 0;
};

// ------------------------------------------------------------ 状态 -> Game
inline Mode parseMode(const std::string& g) {
    if (g.find("九球") != std::string::npos) return M_9BALL;
    if (g.find("十球") != std::string::npos) return M_10BALL;
    if (g.find("轮转") != std::string::npos) return M_ROTATION;
    if (g.find("6") != std::string::npos && g.find("红") != std::string::npos) return M_SNOOKER6;
    if (g.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

inline BallType typeFromChar(char t, int num) {
    switch (t) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    if (num == 0) return CUE;
    if (num == 8) return EIGHT;
    if (num < 8) return SOLID;
    return STRIPE;
}

// 用 JSON 局面重建物理对局（坐标为裁判给出的整数坐标，物理常量与裁判一致）
inline Game toGame(const State& st) {
    Game g;
    g.mode = parseMode(st.game);
    g.R = st.R > 1.0 ? st.R : 11.2;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    for (const auto& b : st.balls) {
        Ball nb = makeBall(b.id, b.num, typeFromChar(b.type, b.num), b.x, b.y);
        if (nb.type == COLOR) nb.value = b.num;  // 斯诺克彩球分值=号码
        nb.active = true;
        g.balls.push_back(nb);
    }
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        int reds = 0;
        for (auto& b : g.balls) if (b.type == RED) reds++;
        g.redsLeft = reds;
        g.ballOn = reds > 0 ? "red" : "last-color";
    }
    return g;
}

inline const BallInfo* findBI(const State& st, int id) {
    for (const auto& b : st.balls) if (b.id == id) return &b;
    return nullptr;
}

// ------------------------------------------------------------ 合法目标集合
// 裁判给出的 cands 全部由 legalTargets 生成，其 target 必为当前合法目标；
// 再按各模式规则补全候选未覆盖到的合法球。
inline std::vector<int> legalTargetIds(const State& st, const Game& g) {
    std::set<int> ids;
    for (const auto& c : st.cands)
        if (c.target > 0) ids.insert(c.target);

    Mode m = parseMode(st.game);
    std::vector<const BallInfo*> objs;
    for (const auto& b : st.balls) if (b.id != 0) objs.push_back(&b);

    if (m == M_9BALL || m == M_10BALL || m == M_ROTATION) {
        const BallInfo* low = nullptr;
        for (auto* b : objs) if (!low || b->num < low->num) low = b;
        if (low) ids.insert(low->id);
    } else if (m == M_8BALL) {
        bool hasEight = false;
        int inferredGroup = -1;  // 0 全色 1 花色
        for (const auto& c : st.cands) {
            const BallInfo* b = findBI(st, c.target);
            if (!b) continue;
            if (b->num == 8) hasEight = true;
            else inferredGroup = (b->num < 8) ? 0 : 1;
        }
        if (st.openTable) {
            for (auto* b : objs) if (b->num != 8) ids.insert(b->id);
        } else if (inferredGroup >= 0) {
            bool any = false;
            for (auto* b : objs)
                if (b->num != 8 && typeOfNum(b->num) == inferredGroup) { ids.insert(b->id); any = true; }
            if (!any) ids.insert(8);
        } else {
            // 候选里只有黑八或无候选：按台面是否还存在某组推断
            int solids = 0, stripes = 0;
            for (auto* b : objs) {
                if (b->num == 8) continue;
                if (b->num < 8) solids++; else stripes++;
            }
            if (hasEight || (solids == 0 && stripes == 0)) ids.insert(8);
            else for (auto* b : objs) if (b->num != 8) ids.insert(b->id);
        }
    } else {
        // 斯诺克：cands 已权威覆盖；无候选时按红球是否存在兜底
        if (ids.empty()) {
            bool reds = false;
            for (auto* b : objs) if (b->type == 'R') reds = true;
            for (auto* b : objs) {
                if (reds) { if (b->type == 'R') ids.insert(b->id); }
                else if (b->type == 'C') ids.insert(b->id);
            }
        }
    }

    std::vector<int> out(ids.begin(), ids.end());
    // 稳定顺序：按号码（便于优先处理最小号）
    std::sort(out.begin(), out.end(), [&](int a, int b) {
        const BallInfo* ba = findBI(st, a); const BallInfo* bb = findBI(st, b);
        int na = ba ? ba->num : 999, nb = bb ? bb->num : 999;
        if (na != nb) return na < nb;
        return a < b;
    });
    return out;
}

// ------------------------------------------------------------ 几何进球线
struct Line {
    int targetId = -1;
    int pocketIdx = -1;
    double angle0 = 0;   // 度
    double power0 = 0.5; // 0..1
    double cutDeg = 0;
    double geoScore = 0;
    double gx = 0, gy = 0; // 假想球位置
    double objDist = 0, cueDist = 0;
};

// 与 yigan_engine.h potCandidate 相同的几何/遮挡判定
inline bool buildLine(const Game& g, double cx, double cy, const Ball& t, const Pocket& p, Line& out) {
    double R = g.R;
    double ox = p.x - t.x, oy = p.y - t.y;
    double ol = std::hypot(ox, oy);
    if (ol < 1e-9) return false;
    ox /= ol; oy /= ol;
    double gx = t.x - ox * 2 * R, gy = t.y - oy * 2 * R;

    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return false;

    double dx = gx - cx, dy = gy - cy;
    double cueDist = std::hypot(dx, dy);
    if (cueDist < 2 * R) return false;
    double dxn = dx / cueDist, dyn = dy / cueDist;

    double cutCos = clampP(dxn * ox + dyn * oy, -1, 1);
    double cut = std::acos(cutCos);
    if (cut > 80 * PI / 180) return false;

    // 遮挡：白球 -> 假想球（自算杆要对 JSON 整数坐标的 ±1px 量化误差鲁棒，
    // 阈值比碰撞距离 2R 再预留 ~1px，避免在宿主精确局面下薄蹭错球导致犯规）
    for (const auto& b : g.balls) {
        if (!b.active || b.id == 0 || b.id == t.id) continue;
        if (segDist(cx, cy, gx, gy, b.x, b.y) < 2 * R + 0.8) return false;
    }
    // 遮挡：目标球 -> 袋口
    for (const auto& b : g.balls) {
        if (!b.active || b.id == t.id || b.id == 0) continue;
        if (segDist(t.x, t.y, p.x, p.y, b.x, b.y) < 2 * R - 0.5) return false;
    }

    double objDist = std::hypot(p.x - t.x, p.y - t.y);
    double cutDeg = rad2deg(cut);
    double score = 1100 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
    if (!p.corner) score -= 14;

    out.targetId = t.id;
    out.pocketIdx = (int)(&p - POCKETS);
    out.angle0 = rad2deg(std::atan2(dy, dx));
    out.cutDeg = cutDeg;
    out.gx = gx; out.gy = gy;
    out.cueDist = cueDist; out.objDist = objDist;
    out.power0 = clampP(0.34 + cutDeg / 90.0 * 0.26 + (cueDist + objDist) / 1400.0, 0.28, 0.92);
    out.geoScore = score;
    return true;
}

// ------------------------------------------------------------ 一杆模拟结果
struct Hit {
    bool ran = false;
    bool firstLegal = false;
    bool targetPotted = false;
    bool cueAlive = false;
    bool eightPotted = false;
    int firstId = -1;
    double ex = 0, ey = 0;
    Game end;
};

inline Hit runHit(const Game& base, double angleDeg, double power01, int targetId,
                  const std::vector<int>& legalIds) {
    Hit h;
    Game g = base;
    shoot(g, deg2rad(angleDeg), clampP(power01, 0.1, 1.0));
    h.ran = true;
    h.end = g;
    Ball* first = g.firstContact;
    if (first) {
        h.firstId = first->id;
        for (int id : legalIds) if (id == first->id) { h.firstLegal = true; break; }
    }
    Ball* tb = g.findById(targetId);
    h.targetPotted = (tb && !tb->active);
    for (int pid : g.pottedThisShot) if (pid == 8) h.eightPotted = true;
    Ball* cue = g.findById(0);
    h.cueAlive = (cue && cue->active);
    if (cue && cue->active) { h.ex = cue->x; h.ey = cue->y; }
    return h;
}

// 评估一杆是否为「干净的目标进球」
inline bool cleanPot(const Hit& h, int targetId, bool allowEightPot) {
    if (!h.ran || !h.targetPotted || !h.cueAlive || !h.firstLegal) return false;
    if (h.firstId != targetId) return false;       // 必须先碰到目标球
    if (h.eightPotted && !allowEightPot) return false;
    return true;
}

// ------------------------------------------------------------ 零分配快速模拟器
// 物理步骤与 yigan_sim.h 的 simulateStep/shoot 逐行对齐，仅把 std::vector 换成
// 固定数组，避免每杆数百次堆分配（本机实测可快 10 倍以上），供大规模搜索使用。
struct FOut {
    bool ran = false;
    int firstId = -1;
    bool firstLegal = false;
    bool targetPotted = false;
    bool cueAlive = false;
    bool eightPotted = false;
    double ex = 0, ey = 0;
    Ball fb[32];
    int nf = 0;
};

inline bool cleanPotF(const FOut& h, int targetId, bool allowEightPot) {
    if (!h.ran || !h.targetPotted || !h.cueAlive || !h.firstLegal) return false;
    if (h.firstId != targetId) return false;
    if (h.eightPotted && !allowEightPot) return false;
    return true;
}

inline FOut fastShoot(const Game& base, double angleDeg, double power01, int targetId,
                      const std::vector<int>& legalIds) {
    FOut o;
    Ball b[32];
    int n = 0;
    for (const auto& bb : base.balls) if (n < 32) b[n++] = bb;
    const double R = base.R;

    int cueIdx = -1;
    for (int i = 0; i < n; i++) if (b[i].id == 0) cueIdx = i;
    if (cueIdx < 0) return o;

    double power = clampP(power01, 0.1, 1.0);
    double speed = 230.0 + power * 1270.0;
    double ang = deg2rad(angleDeg);
    b[cueIdx].vx = std::cos(ang) * speed;
    b[cueIdx].vy = std::sin(ang) * speed;

    int firstId = -1;
    int potted[32]; int np = 0;

    for (int steps = 0; steps < STEP_CAP; steps++) {
        bool moving = false;
        for (int i = 0; i < n; i++)
            if (b[i].active && hypot2(b[i].vx, b[i].vy) > REST_SPEED) { moving = true; break; }
        if (!moving) break;

        // 1) 位移 + 摩擦
        for (int i = 0; i < n; i++) {
            Ball& q = b[i];
            if (!q.active) continue;
            q.x += q.vx * DT; q.y += q.vy * DT;
            double sp = hypot2(q.vx, q.vy);
            if (sp > 0) {
                double dec = FRICTION * DT;
                if (sp <= dec) { q.vx = q.vy = 0; }
                else { double ns = (sp - dec) / sp; q.vx *= ns; q.vy *= ns; }
            }
        }
        // 2) 落袋
        for (int i = 0; i < n; i++) {
            Ball& q = b[i];
            if (!q.active) continue;
            Pocket p = nearestPocket(q.x, q.y);
            if (hypot2(q.x - p.x, q.y - p.y) < pocketCapture(p) && !pocketPassesThrough(q, p)) {
                q.active = false; q.vx = q.vy = 0;
                if (np < 32) potted[np++] = q.id;
            }
        }
        // 3) 球球碰撞
        for (int i = 0; i < n; i++) {
            Ball& a = b[i];
            if (!a.active) continue;
            for (int j = i + 1; j < n; j++) {
                Ball& bb = b[j];
                if (!bb.active) continue;
                double dx = bb.x - a.x, dy = bb.y - a.y;
                double d = hypot2(dx, dy);
                if (d >= 2 * R) continue;
                if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
                double nx = dx / d, ny = dy / d;
                double overlap = 2 * R - d;
                a.x -= nx * overlap * 0.5; a.y -= ny * overlap * 0.5;
                bb.x += nx * overlap * 0.5; bb.y += ny * overlap * 0.5;
                double rvx = bb.vx - a.vx, rvy = bb.vy - a.vy;
                double rel = rvx * nx + rvy * ny;
                if (rel < 0) {
                    double imp = -(1 + BALL_E) * rel * 0.5;
                    a.vx -= imp * nx; a.vy -= imp * ny;
                    bb.vx += imp * nx; bb.vy += imp * ny;
                    if (firstId < 0 && (a.id == 0 || bb.id == 0))
                        firstId = (a.id == 0 ? bb.id : a.id);
                }
            }
        }
        // 4) 库边
        for (int i = 0; i < n; i++) {
            Ball& q = b[i];
            if (!q.active) continue;
            if (q.x < TABLE_X - R * 2 || q.x > TABLE_X + TABLE_W + R * 2 ||
                q.y < TABLE_Y - R * 2 || q.y > TABLE_Y + TABLE_H + R * 2) {
                Pocket p = nearestPocket(q.x, q.y);
                if (hypot2(q.x - p.x, q.y - p.y) < pocketMouth(p) * 3.2) {
                    q.active = false; q.vx = q.vy = 0;
                    if (np < 32) potted[np++] = q.id;
                    continue;
                }
                q.x = clampd(q.x, TABLE_X + R, TABLE_X + TABLE_W - R);
                q.y = clampd(q.y, TABLE_Y + R, TABLE_Y + TABLE_H - R);
                q.vx = q.vy = 0;
                continue;
            }
            if (q.x < TABLE_X + R)              { q.x = TABLE_X + R;              q.vx =  std::fabs(q.vx) * CUSHION; }
            if (q.x > TABLE_X + TABLE_W - R)    { q.x = TABLE_X + TABLE_W - R;    q.vx = -std::fabs(q.vx) * CUSHION; }
            if (q.y < TABLE_Y + R)              { q.y = TABLE_Y + R;              q.vy =  std::fabs(q.vy) * CUSHION; }
            if (q.y > TABLE_Y + TABLE_H - R)    { q.y = TABLE_Y + TABLE_H - R;    q.vy = -std::fabs(q.vy) * CUSHION; }
        }
    }

    o.ran = true;
    o.nf = n;
    for (int i = 0; i < n; i++) o.fb[i] = b[i];
    o.firstId = firstId;
    for (int id : legalIds) if (id == firstId) { o.firstLegal = true; break; }
    for (int k = 0; k < np; k++) {
        if (potted[k] == targetId) o.targetPotted = true;
        if (potted[k] == 8) o.eightPotted = true;
    }
    if (cueIdx >= 0 && b[cueIdx].active) { o.cueAlive = true; o.ex = b[cueIdx].x; o.ey = b[cueIdx].y; }
    return o;
}

// 用快速模拟终局球位构造一个只读 Game（用于走位几何评分）
inline Game gameFromFOut(const FOut& o, Mode m, double R) {
    Game g;
    g.mode = m; g.R = R;
    for (int i = 0; i < o.nf; i++) g.balls.push_back(o.fb[i]);
    return g;
}

// 从 cueEnd 评估下一杆几何可打性（只做几何，不模拟），返回 0..~1100 的最佳分
inline double nextGeoScore(const Game& end, double ex, double ey,
                           const std::vector<int>& nextIds) {
    double best = -1e9;
    for (int id : nextIds) {
        const Ball* t = nullptr;
        for (const auto& b : end.balls) if (b.id == id && b.active) { t = &b; break; }
        if (!t) continue;
        for (const Pocket& p : POCKETS) {
            Line ln;
            // buildLine 需要 Game&，end 可改但我们不改；const_cast 安全
            if (buildLine(const_cast<Game&>(end), ex, ey, *t, p, ln))
                best = std::max(best, ln.geoScore);
        }
    }
    return best < -1e8 ? 0.0 : best;
}

// 计算「下一杆合法目标 id」（用于走位评估）
inline std::vector<int> nextLegalIds(const State& st, const Game& g, int pottedTarget) {
    std::vector<int> ids;
    Mode m = g.mode;
    auto activeNum = [&](int id) -> int {
        for (auto& b : g.balls) if (b.id == id) return b.num;
        return -1;
    };
    if (m == M_9BALL || m == M_10BALL || m == M_ROTATION) {
        int low = 999, lid = -1;
        for (auto& b : g.balls)
            if (b.active && b.id != 0 && b.num < low) { low = b.num; lid = b.id; }
        if (lid >= 0) ids.push_back(lid);
        return ids;
    }
    if (m == M_8BALL) {
        // 用当前候选推断的组（与本杆相同的合法集合；若本组已清则黑八）
        int group = -1;
        for (const auto& c : st.cands) {
            const BallInfo* b = findBI(st, c.target);
            if (b && b->num != 8) { group = b->num < 8 ? 0 : 1; break; }
        }
        bool groupLeft = false;
        for (auto& b : g.balls)
            if (b.active && b.id != 0 && b.num != 8) {
                if (group < 0 || typeOfNum(b.num) == group) { groupLeft = true; ids.push_back(b.id); }
            }
        if (!groupLeft) {
            for (auto& b : g.balls) if (b.active && b.num == 8) ids.push_back(b.id);
        }
        return ids;
    }
    // 斯诺克：当前合法目标含红球 => 下一杆彩球；否则下一杆红球（或顺序彩球）
    bool legalHasRed = false, legalHasColor = false;
    for (const auto& c : st.cands) {
        const BallInfo* b = findBI(st, c.target);
        if (!b) continue;
        if (b->type == 'R') legalHasRed = true;
        if (b->type == 'C') legalHasColor = true;
    }
    int reds = 0;
    for (auto& b : g.balls) if (b.active && b.type == RED) reds++;
    if (legalHasRed) {
        for (auto& b : g.balls) if (b.active && b.type == COLOR) ids.push_back(b.id);
    } else if (reds > 0) {
        for (auto& b : g.balls) if (b.active && b.type == RED) ids.push_back(b.id);
    } else {
        // 红已清：按黄2绿3棕4蓝5粉6黑7顺序
        static const int order[6] = {2, 3, 4, 5, 6, 7};
        for (int v : order)
            for (auto& b : g.balls) if (b.active && b.type == COLOR && b.value == v) { ids.push_back(b.id); break; }
    }
    (void)activeNum;
    return ids;
}

// ------------------------------------------------------------ 搜索上下文
struct Ctx {
    const State& st;
    Game base;
    std::vector<int> legal;
    long long budgetUs = 30000;   // 单次决策软预算（比赛硬限制 50ms，留余量给解析/序列化）
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    int sims = 0;
    int simCap = 1000;
    bool dead = false;
    bool overtime() {
        if (dead) return true;
        ++sims;
        if ((sims & 3) == 0) {
            if (sims >= simCap) { dead = true; return true; }
            auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0).count();
            if (us > budgetUs) { dead = true; return true; }
        }
        return false;
    }
    explicit Ctx(const State& s) : st(s), base(toGame(s)), legal(legalTargetIds(s, base)) {}
};

// 对一条几何线搜索稳健进球，返回最佳 Decision 片段
struct PotChoice {
    bool found = false;
    double angle = 0, power = 0; // 度 / 0..1
    double margin = 0;
    double position = 0;
    double total = 0;
    int targetId = -1;
    FOut fo;
};

inline PotChoice searchLine(Ctx& cx, const Line& ln) {
    PotChoice best;
    const State& st = cx.st;
    const bool allowEight = (ln.targetId == 8);

    // 评估一个已验证干净进球的点：测窗口余量 + 走位评分
    auto evaluate = [&](double a, double p, const FOut& h0) {
        double marginDeg = 0.0;
        for (double probe : {0.20, 0.40, 0.65, 0.90}) {
            if (cx.overtime()) break;
            FOut hl = fastShoot(cx.base, a - probe, p, ln.targetId, cx.legal);
            if (cx.overtime()) break;
            FOut hr = fastShoot(cx.base, a + probe, p, ln.targetId, cx.legal);
            if (cleanPotF(hl, ln.targetId, allowEight) && cleanPotF(hr, ln.targetId, allowEight))
                marginDeg = probe;
            else break;
        }
        Game end = gameFromFOut(h0, cx.base.mode, cx.base.R);
        std::vector<int> nextIds = nextLegalIds(st, end, ln.targetId);
        double geo = nextGeoScore(end, h0.ex, h0.ey, nextIds);
        double posN = clampP((geo - 480.0) / 620.0, 0.0, 1.0);

        double pocketD = 1e9;
        for (const Pocket& pk : POCKETS)
            pocketD = std::min(pocketD, std::hypot(h0.ex - pk.x, h0.ey - pk.y));
        double pocketPen = (pocketD < 30.0) ? (30.0 - pocketD) * 3.0 : 0.0;

        double total = 1000.0 + marginDeg * 30.0 + posN * 160.0
                     + ln.geoScore * 0.03 - p * 12.0 - pocketPen;
        if (!best.found || total > best.total) {
            best.found = true;
            best.angle = a;
            best.power = p;
            best.margin = marginDeg;
            best.position = posN;
            best.total = total;
            best.targetId = ln.targetId;
            best.fo = h0;
        }
    };

    double p0 = ln.power0;
    std::vector<double> powers;
    auto addP = [&](double p) {
        p = clampP(p, 0.20, 0.97);
        for (double q : powers) if (std::fabs(q - p) < 0.015) return;
        powers.push_back(p);
    };
    addP(p0);
    addP(p0 - 0.09);
    addP(p0 + 0.09);
    addP(0.52);
    addP(0.64);
    addP(0.78);

    // 角度扫描顺序：几何角优先，然后近邻（覆盖整数坐标量化 + 近库边修正）
    static const double offs[] = {0.0, -0.15, 0.15, -0.32, 0.32, -0.52, 0.52,
                                  -0.75, 0.75, -1.0, 1.0, -1.3, 1.3};

    for (double p : powers) {
        bool foundThisPower = false;
        for (double off : offs) {
            if (cx.overtime()) return best;
            double a = ln.angle0 + off;
            FOut h = fastShoot(cx.base, a, p, ln.targetId, cx.legal);
            if (cleanPotF(h, ln.targetId, allowEight)) {
                evaluate(a, p, h);
                foundThisPower = true;
                break;  // 该力度取第一个（最靠近几何中心）成功点
            }
        }
        // 已有宽余量的杆，无需再加大力度搜索
        if (foundThisPower && best.found && best.margin >= 0.40) break;
    }
    return best;
}

// ------------------------------------------------------------ 安全球搜索
struct SafeChoice {
    bool found = false;
    double angle = 0, power = 0;
    double score = -1e9;
    int targetId = -1;
};

inline SafeChoice searchSafety(Ctx& cx) {
    SafeChoice best;
    // 对每个合法目标打直线保证首触；中心被挡时做小角度扫描。
    std::vector<int> ids = cx.legal;
    int tried = 0;
    for (int id : ids) {
        if (tried >= 6 || cx.dead) break;
        const Ball* t = nullptr;
        for (auto& b : cx.base.balls) if (b.id == id) { t = &b; break; }
        const Ball* cue = cx.base.cueBall();
        if (!t || !cue) continue;
        tried++;
        double a0 = rad2deg(std::atan2(t->y - cue->y, t->x - cue->x));
        static const double da[] = {0.0, -0.8, 0.8, -1.8, 1.8, -3.0, 3.0};
        for (double dang : da) {
            for (double p : {0.36, 0.50, 0.64}) {
                if (cx.overtime()) return best;
                double a = a0 + dang;
                FOut h = fastShoot(cx.base, a, p, id, cx.legal);
                if (!h.ran || !h.firstLegal || h.firstId != id || !h.cueAlive) continue;
                if (h.eightPotted) continue;  // 安全球绝不碰进黑八
                double dp = 1e9;
                for (const Pocket& pk : POCKETS) dp = std::min(dp, std::hypot(h.ex - pk.x, h.ey - pk.y));
                double center = std::hypot(h.ex - (TABLE_X + TABLE_W / 2), h.ey - (TABLE_Y + TABLE_H / 2));
                double sc = dp * 1.2 - center * 0.25 - p * 20.0 - std::fabs(dang) * 6.0;
                if (h.targetPotted) sc += 500;  // 意外打进 => 转进攻
                if (sc > best.score) {
                    best.found = true; best.angle = a; best.power = p; best.score = sc; best.targetId = id;
                }
            }
            if (best.found && best.targetId == id) break;  // 该目标已找到合法接触
        }
    }
    return best;
}

// ------------------------------------------------------------ 自由球摆点搜索
// 本地 2.7.0 裁判不会发 inHand；此函数主要服务 APK 2.8.2 扩展协议。
// 在球台内网格搜索一个不与球重叠、且能对某个合法目标形成几何进球线的白球点。
struct PlaceChoice { bool found = false; double x = 0, y = 0; int targetId = -1; };

inline PlaceChoice searchPlace(Ctx& cx) {
    PlaceChoice pc;
    const Game& g = cx.base;
    double bestScore = -1e9;
    // 粗网格 + 候选目标附近区域
    std::vector<double> xs, ys;
    for (double x = TABLE_X + g.R + 4; x <= TABLE_X + TABLE_W - g.R - 4; x += 42) xs.push_back(x);
    for (double y = TABLE_Y + g.R + 4; y <= TABLE_Y + TABLE_H - g.R - 4; y += 42) ys.push_back(y);

    for (double x : xs) for (double y : ys) {
        bool clash = false;
        for (auto& b : g.balls) {
            if (!b.active || b.id == 0) continue;
            if (std::hypot(b.x - x, b.y - y) < 2 * g.R + 1.0) { clash = true; break; }
        }
        if (clash) continue;
        // 对每个合法目标×袋口找最佳几何线
        for (int id : cx.legal) {
            const Ball* t = nullptr;
            for (auto& b : g.balls) if (b.id == id) { t = &b; break; }
            if (!t) continue;
            for (const Pocket& pk : POCKETS) {
                Line ln;
                Game& gg = const_cast<Game&>(g);
                if (!buildLine(gg, x, y, *t, pk, ln)) continue;
                double sc = ln.geoScore;
                if (sc > bestScore) {
                    bestScore = sc; pc.found = true; pc.x = x; pc.y = y; pc.targetId = id;
                }
            }
        }
    }
    return pc;
}

// ------------------------------------------------------------ 主决策
inline Decision choose(const State& st) {
    Decision d;
    auto t_start = std::chrono::steady_clock::now();

    // 无白球坐标（极端情况）：返回温和推杆，避免空杆格式错误
    if (st.cue.size() != 2 && !st.inHand) {
        d.direct = true; d.angle = 0; d.power = 40; d.tag = "no-cue";
        d.json = "{\"angle\":0.00,\"power\":40,\"reason\":\"no-cue\"}";
        return d;
    }

    Ctx cx(st);

    // ---------------- 开球：全力朝顶点球全中
    if (st.breakShot) {
        const BallInfo* apex = nullptr;
        for (const auto& b : st.balls) if (b.id != 0) { apex = &b; break; }
        double cx0 = st.cue.size() == 2 ? st.cue[0] : TABLE_X + TABLE_W * 0.22;
        double cy0 = st.cue.size() == 2 ? st.cue[1] : TABLE_Y + TABLE_H / 2;
        double a = 0.0;
        if (apex) a = rad2deg(std::atan2(apex->y - cy0, apex->x - cx0));
        d.direct = true; d.angle = a; d.power = 96; d.tag = "break";
        char bbuf[128];
        std::snprintf(bbuf, sizeof bbuf, "{\"angle\":%.3f,\"power\":96,\"reason\":\"break\"}", a);
        d.json = bbuf;
        d.us = std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now() - t_start).count();
        return d;
    }

    // ---------------- 自由球：先找摆点（若宿主可能支持），再在该点规划
    PlaceChoice pc;
    bool wePlaced = false;
    if (st.inHand) {
        pc = searchPlace(cx);
        if (pc.found) {
            wePlaced = true;
            // 把重建对局的白球移到摆点，后续搜索基于该点
            if (Ball* cue = cx.base.cueBall()) { cue->x = pc.x; cue->y = pc.y; cue->active = true; }
        }
    }

    const Ball* cue = cx.base.cueBall();
    if (!cue) {
        d.direct = true; d.angle = 0; d.power = 40; d.tag = "no-cue2";
        d.json = "{\"angle\":0.00,\"power\":40}";
        return d;
    }

    // ---------------- 生成全部几何进球线并按几何分排序、限量
    std::vector<Line> lines;
    for (int id : cx.legal) {
        const Ball* t = nullptr;
        for (auto& b : cx.base.balls) if (b.id == id) { t = &b; break; }
        if (!t || !t->active) continue;
        // 开放球桌/任何情况下都不主动直接打黑八，除非黑八是唯一合法目标（本组已清）
        if (t->num == 8 && cx.legal.size() > 1) continue;
        for (const Pocket& pk : POCKETS) {
            Line ln;
            if (buildLine(cx.base, cue->x, cue->y, *t, pk, ln)) lines.push_back(ln);
        }
    }
    std::sort(lines.begin(), lines.end(), [](const Line& a, const Line& b) {
        return a.geoScore > b.geoScore;
    });
    const size_t MAX_LINES = 10;
    if (lines.size() > MAX_LINES) lines.resize(MAX_LINES);

    // ---------------- 逐条搜索稳健进球，选总分最高
    PotChoice bestPot;
    for (const Line& ln : lines) {
        if (cx.overtime()) break;
        PotChoice pc2 = searchLine(cx, ln);
        if (pc2.found && (!bestPot.found || pc2.total > bestPot.total)) bestPot = pc2;
    }

    // ---------------- 裁判官方候选 id 安全网
    // 候选 target 全部来自合法目标，用 id 返回时角度由宿主内部精确生成，
    // 绝不会因我们用整数坐标重建产生首触偏差 -> 犯规率最低。
    auto officialIdJson = [&]() -> std::string {
        // A1 是裁判评分最高候选（通常是最可行的进球线，角度由宿主精确生成）；
        // 仅当没有任何进球候选时才退而取安全候选。
        const CandInfo* pick = nullptr;
        for (const auto& c : st.cands) if (!c.pocket.empty()) { pick = &c; break; }
        if (!pick && !st.cands.empty()) pick = &st.cands[0];
        if (!pick) return std::string();
        char b[192];
        std::snprintf(b, sizeof b, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"cid\"}",
                      pick->id.c_str(), pick->powerPct);
        return std::string(b);
    };

    // ---------------- 决策输出
    char buf[320];
    d.sims = cx.sims;
    // 自算校准杆：fastShoot 已验证首触 exactly 合法目标、白球不落袋，
    // 且几何段用保守遮挡阈值，直接采用（total 排序天然偏好宽窗口/好走位）。
    const bool robustPot = bestPot.found;
    if (robustPot) {
        d.direct = true;
        d.angle = bestPot.angle;
        d.power = bestPot.power * 100.0;
        d.tag = "pot t" + std::to_string(bestPot.targetId);
        if (wePlaced) {
            std::snprintf(buf, sizeof buf,
                "{\"angle\":%.3f,\"power\":%.1f,\"cueX\":%.1f,\"cueY\":%.1f,\"reason\":\"pot+place\"}",
                bestPot.angle, bestPot.power * 100.0, pc.x, pc.y);
        } else {
            std::snprintf(buf, sizeof buf,
                "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"pot\"}",
                bestPot.angle, bestPot.power * 100.0);
        }
        d.json = buf;
    } else {
        // 优先用裁判官方候选 id 保底（合法、不送自由球）
        std::string oj = officialIdJson();
        if (!oj.empty()) {
            d.tag = bestPot.found ? "cid-narrow" : "cid";
            d.json = oj;
        } else {
        // 无候选可用时：安全球（已在模拟中验证首触合法、白球不落袋）
        SafeChoice sc = searchSafety(cx);
        if (sc.found) {
            d.direct = true; d.angle = sc.angle; d.power = sc.power * 100.0;
            d.tag = "safe t" + std::to_string(sc.targetId);
            if (wePlaced) {
                std::snprintf(buf, sizeof buf,
                    "{\"angle\":%.3f,\"power\":%.1f,\"cueX\":%.1f,\"cueY\":%.1f,\"reason\":\"safe+place\"}",
                    sc.angle, sc.power * 100.0, pc.x, pc.y);
            } else {
                std::snprintf(buf, sizeof buf,
                    "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"safe\"}",
                    sc.angle, sc.power * 100.0);
            }
            d.json = buf;
        } else {
            // 最后兜底：优先朝合法目标，其次最近球，中力推一杆避免空杆
            double bx = st.cue.size() == 2 ? st.cue[0] : TABLE_X + TABLE_W * 0.22;
            double by = st.cue.size() == 2 ? st.cue[1] : TABLE_Y + TABLE_H / 2;
            const BallInfo* tgt = nullptr;
            for (int id : cx.legal) { tgt = findBI(st, id); if (tgt) break; }
            if (!tgt) {
                double bd = 1e18;
                for (auto& b : st.balls) {
                    if (b.id == 0) continue;
                    double dd = std::hypot(b.x - bx, b.y - by);
                    if (dd < bd) { bd = dd; tgt = &b; }
                }
            }
            double ba = tgt ? rad2deg(std::atan2(tgt->y - by, tgt->x - bx)) : 0.0;
            d.direct = true; d.angle = ba; d.power = 45; d.tag = "fallback";
            std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":45,\"reason\":\"fallback\"}", ba);
            d.json = buf;
        }
        }
    }

    d.us = std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now() - t_start).count();

    // 可选追踪日志：YIGAN_TRACE=1 写决策摘要；YIGAN_DUMP=1 追加原始状态供 replay
    static int traceOn = -1, dumpOn = -1;
    if (traceOn < 0) traceOn = std::getenv("YIGAN_TRACE") ? 1 : 0;
    if (dumpOn < 0) dumpOn = std::getenv("YIGAN_DUMP") ? 1 : 0;
    if (traceOn) {
        if (FILE* f = std::fopen("_analysis/algo_trace.log", "ab")) {
            std::string ids;
            for (int id : cx.legal) { ids += std::to_string(id); ids += ","; }
            std::fprintf(f, "[%s] game=%s sims=%d us=%lld angle=%.2f pow=%.1f legal=[%s] open=%d json=%s\n",
                         d.tag.c_str(), st.game.c_str(), cx.sims, d.us, d.angle, d.power,
                         ids.c_str(), st.openTable ? 1 : 0, d.json.c_str());
            std::fclose(f);
        }
    }
    if (dumpOn && !st.raw.empty()) {
        if (FILE* f = std::fopen("_analysis/states_real.log", "ab")) {
            static long long dumpN = 0;
            std::fprintf(f, "\n===== CALL %lld =====\n%s\n", ++dumpN, st.raw.c_str());
            std::fclose(f);
        }
    }
    return d;
}

}  // namespace pl

// ================================================================
//  导出决策函数
// ================================================================
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    // 全量顺序 dump（含开球），供离线 replay/对杆
    static int dumpAll = -1;
    if (dumpAll < 0) dumpAll = std::getenv("YIGAN_DUMP") ? 1 : 0;
    if (dumpAll && stateJson) {
        if (FILE* f = std::fopen("_analysis/states_all.log", "ab")) {
            static long long n = 0;
            std::fprintf(f, "\n===== CALL %lld =====\n%s\n", ++n, stateJson);
            std::fclose(f);
        }
    }
    yigan::State st = yigan::parseState(stateJson ? stateJson : "{}");
    pl::Decision d = pl::choose(st);
    out = d.json;
    return out.c_str();
}
