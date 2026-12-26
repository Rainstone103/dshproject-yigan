// algo.cpp — 强化台球算法（一杆清台）
//
// 核心思路：
//   1. 候选杆是纯几何，命中率仅 15~30%。用物理引擎逐杆验证，
//      在候选几何角附近做角度+力度数值搜索，找到「真能干净进球」的一杆。
//   2. 进球后评估白球停位（走位），选下一杆最好打的那一杆。
//   3. 八球绝不提前碰黑八；九球/十球/轮转必须先碰最小号；斯诺克红彩交替。
//   4. 自由球：选候选的落点，并做力度校准。
//   5. 没把握进球时打安全球（轻碰合法目标，避免犯规送自由球）。
//   6. 开球：满力打顶点球。

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace yigan;

// ---------------------------------------------------------------- 常量
static const double DEG = PI / 180.0;

// 全局物理模拟预算（保证单次决策 < 50ms）
static int g_simBudget = 0;

// 角度偏移（度）与力度候选表。角度按从小到大的顺序，便于早停。
static const double ANG_OFFS[] = {
    0.0, 0.3, -0.3, 0.6, -0.6, 0.9, -0.9, 1.2, -1.2, 1.5, -1.5
};
static const int N_ANG = (int)(sizeof(ANG_OFFS) / sizeof(double));

static const double POWS[] = {0.5, 0.4, 0.6, 0.35, 0.7, 0.8, 0.3, 0.55};
static const int N_POW = (int)(sizeof(POWS) / sizeof(double));

// 单个候选最多消耗的模拟次数（避免被「几何好但实际打不进」的候选拖垮）
static const int CAND_SIM_CAP = 12;

// ---------------------------------------------------------------- 模式/类型映射
static Mode mapMode(const std::string& s) {
    if (s.find("6") != std::string::npos && s.find("斯诺克") != std::string::npos) return M_SNOOKER6;
    if (s.find("斯诺克") != std::string::npos) return M_SNOOKER;
    if (s.find("八球") != std::string::npos) return M_8BALL;
    if (s.find("九球") != std::string::npos) return M_9BALL;
    if (s.find("十球") != std::string::npos) return M_10BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    return M_8BALL;
}

static BallType mapType(char c) {
    switch (c) {
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'Q': return CUE;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    return CUE;
}

static const Pocket* pocketByName(const std::string& name) {
    for (int i = 0; i < 6; i++)
        if (name == POCKETS[i].name) return &POCKETS[i];
    return nullptr;
}

// 候选的 target 字段是「球号(num)」而非 id。按 num 找球（白球 num=0，跳过）。
static const BallInfo* findBallByNum(const State& st, int num) {
    for (const auto& b : st.balls)
        if (b.num == num && b.type != 'Q') return &b;
    return nullptr;
}

// ---------------------------------------------------------------- 局面重建
static Game buildGame(const State& st) {
    Game g;
    g.mode = mapMode(st.game);
    g.R = st.R;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.freeBall = st.inHand;

    for (const auto& bi : st.balls) {
        Ball b;
        b.id = bi.id;
        b.num = bi.num;
        b.type = mapType(bi.type);
        b.x = bi.x;
        b.y = bi.y;
        b.active = true;
        if (b.type == COLOR) { b.value = bi.num; b.colorName = ""; }
        g.balls.push_back(b);
    }

    // 确保白球存在
    Ball* cue = g.findById(0);
    if (!cue) {
        Ball c;
        c.id = 0; c.num = 0; c.type = CUE; c.active = true;
        if (st.cue.size() == 2) { c.x = st.cue[0]; c.y = st.cue[1]; }
        else { c.x = TABLE_X + TABLE_W * 0.22; c.y = TABLE_Y + TABLE_H / 2; }
        g.balls.push_back(c);
    } else if (st.cue.size() == 2) {
        cue->x = st.cue[0];
        cue->y = st.cue[1];
    }

    g.players[0].name = "我方";
    g.players[1].name = "对手";
    g.current = 0;

    // 八球：从候选目标(球号)推断我方分组
    int myGroup = -1;
    if (g.mode == M_8BALL && !st.openTable) {
        for (const auto& c : st.cands) {
            const BallInfo* tb = findBallByNum(st, c.target);
            if (tb && tb->num != 8) { myGroup = typeOfNum(tb->num); break; }
        }
    }
    g.players[0].group = myGroup;
    g.players[1].group = (myGroup >= 0) ? 1 - myGroup : -1;

    // 斯诺克：用顶层 target 字段判断当前该打红/彩
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        g.ballOn = (st.target == "red") ? "red" : "color";
        int n = 0;
        for (const auto& b : g.balls) if (b.type == RED) n++;
        g.redsLeft = n;
    }

    return g;
}

// ---------------------------------------------------------------- 几何
static double aimAngleToPocket(double cx, double cy, double tx, double ty,
                               double px, double py, double R) {
    double dx = px - tx, dy = py - ty;
    double len = std::hypot(dx, dy);
    if (len < 1e-9) len = 1;
    double gx = tx - dx / len * 2 * R;
    double gy = ty - dy / len * 2 * R;
    return std::atan2(gy - cy, gx - cx);
}

// ---------------------------------------------------------------- 计划
struct Plan {
    bool ok = false;
    double angle = 0, power = 0;
    double cueX = 0, cueY = 0;
    int potted = 0;
    double score = -1e18;
    std::vector<int> pottedIds;
};

static double snookerValue(const BallInfo* tb) {
    if (!tb) return 0;
    if (tb->type == 'C') return (double)tb->num;   // 彩球分值
    if (tb->type == 'R') return 1.0;               // 红球
    return 0;
}

// 验证一杆是否「干净进球」：目标进袋、白球不落袋、首触合法、无非法落袋
static bool verify(Game& g, double cueX, double cueY, double angle, double power,
                   int targetId, const std::vector<int>& legalIds, bool onEight, Plan& out) {
    Game t = g;
    Ball* c = t.findById(0);
    if (!c) return false;
    c->x = cueX; c->y = cueY; c->vx = c->vy = 0;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);

    Ball* tb = t.findById(targetId);
    if (!tb || tb->active) return false;           // 目标没进

    Ball* ca = t.findById(0);
    if (!ca || !ca->active) return false;          // 白球落袋

    if (!t.firstContact) return false;             // 空杆
    bool firstOk = false;
    for (int id : legalIds) if (t.firstContact->id == id) { firstOk = true; break; }
    if (!firstOk) return false;                    // 首触非法

    for (int id : t.pottedThisShot) {
        if (id == 0) continue;
        Ball* pb = t.findById(id);
        if (pb && g.mode == M_8BALL && pb->num == 8 && !onEight) return false; // 提前黑八
    }

    out.angle = angle;
    out.power = power;
    out.cueX = ca->x;
    out.cueY = ca->y;
    out.potted = (int)t.pottedThisShot.size();
    out.pottedIds.clear();
    for (int id : t.pottedThisShot) if (id != 0) out.pottedIds.push_back(id);
    out.ok = true;
    return true;
}

// ---------------------------------------------------------------- 走位评估
static double evaluatePosition(const Game& g, const Plan& p, int myGroup, bool onEight, double value) {
    double cx = p.cueX, cy = p.cueY;
    double R = g.R;
    double m = R + 2;
    double dl = cx - (TABLE_X + m), dr = (TABLE_X + TABLE_W - m) - cx;
    double dt = cy - (TABLE_Y + m), db = (TABLE_Y + TABLE_H - m) - cy;
    double dmin = std::min(std::min(dl, dr), std::min(dt, db));
    double pen = (dmin < 0) ? -dmin * 6.0 : ((dmin < 2 * R) ? (2 * R - dmin) * 0.4 : 0.0);

    auto isPotted = [&](int id) {
        for (int x : p.pottedIds) if (x == id) return true;
        return false;
    };

    double bestD = 1e9;
    if (g.mode == M_9BALL || g.mode == M_10BALL || g.mode == M_ROTATION) {
        int lowest = 9999; bool found = false; double lx = 0, ly = 0;
        for (const auto& b : g.balls) {
            if (b.id == 0 || !b.active || isPotted(b.id)) continue;
            if (b.num < lowest) { lowest = b.num; lx = b.x; ly = b.y; found = true; }
        }
        if (found) bestD = std::hypot(cx - lx, cy - ly);
    } else if (g.mode == M_8BALL) {
        for (const auto& b : g.balls) {
            if (b.id == 0 || !b.active || isPotted(b.id)) continue;
            bool isNext = onEight ? (b.num == 8) : (typeOfNum(b.num) == myGroup);
            if (isNext) { double d = std::hypot(cx - b.x, cy - b.y); if (d < bestD) bestD = d; }
        }
    } else {
        for (const auto& b : g.balls) {
            if (b.id == 0 || !b.active || isPotted(b.id)) continue;
            if (b.type == RED) { double d = std::hypot(cx - b.x, cy - b.y); if (d < bestD) bestD = d; }
        }
    }

    double distPen = (bestD < 1e9 && bestD < 2.4 * R) ? (2.4 * R - bestD) * 0.5 : 0.0;
    double sc = -(pen + distPen);
    if (bestD < 1e9) sc -= bestD * 0.01;
    sc += p.potted * 3.0;
    sc += value * 30.0;
    return sc;
}

// ---------------------------------------------------------------- 校准（角度+力度搜索，早停）
static void calibrate(Game& g, double cx, double cy, double th0, int targetId,
                      const std::vector<int>& legalIds, bool onEight,
                      int myGroup, double value, Plan& best) {
    int spent = 0;
    for (int i = 0; i < N_ANG; i++) {
        double a = th0 + ANG_OFFS[i] * DEG;
        for (int j = 0; j < N_POW; j++) {
            if (g_simBudget <= 0 || spent >= CAND_SIM_CAP) return;
            g_simBudget--; spent++;
            Plan cand;
            if (verify(g, cx, cy, a, POWS[j], targetId, legalIds, onEight, cand)) {
                cand.score = evaluatePosition(g, cand, myGroup, onEight, value);
                if (!best.ok || cand.score > best.score) best = cand;
                return;  // 找到即停，交给上层继续尝试其它候选
            }
        }
    }
}

// ---------------------------------------------------------------- 打一杆（返回杆后局面）
static Game applyShot(const Game& g, double cx, double cy, double angle, double power) {
    Game t = g;
    Ball* c = t.findById(0);
    c->x = cx; c->y = cy; c->vx = c->vy = 0;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);
    return t;
}

// ---------------------------------------------------------------- 1步前瞻（非斯诺克）
// 评估进这一杆后，下一杆是否还有干净进球（走位质量）
static double lookaheadScore(Game& after, int myGroup) {
    std::vector<Ball*> next = legalTargets(after);
    if (next.empty()) return 50.0;                 // 已无目标（清台/获胜）

    Ball* cue = after.cueBall();
    if (!cue) return -100.0;

    std::vector<int> nextIds;
    for (auto* b : next) nextIds.push_back(b->id);

    bool onEight = (after.mode == M_8BALL && !after.openTable &&
                    after.players[0].group >= 0 &&
                    countGroup(after, 0, after.players[0].group) == 0);

    int spent = 0;
    for (auto* tb : next) {
        if (after.mode == M_8BALL && tb->num == 8 && !onEight) continue;
        for (int pi = 0; pi < 6; pi++) {
            const Pocket& pk = POCKETS[pi];
            double th0 = aimAngleToPocket(cue->x, cue->y, tb->x, tb->y, pk.x, pk.y, after.R);
            for (int a = 0; a < 3; a++) {
                double ang = th0 + (a - 1) * 0.4 * DEG;
                for (int p = 0; p < 3; p++) {
                    if (g_simBudget <= 0 || spent >= 16) {
                        return -20.0;             // 预算耗尽，视为无下一杆
                    }
                    g_simBudget--; spent++;
                    double pw = (p == 0) ? 0.5 : (p == 1 ? 0.4 : 0.6);
                    Plan cand;
                    if (verify(after, cue->x, cue->y, ang, pw, tb->id, nextIds, onEight, cand)) {
                        double d = std::hypot(cue->x - tb->x, cue->y - tb->y);
                        return 30.0 - d * 0.02;   // 下一杆能干净进，越近越好
                    }
                }
            }
        }
    }
    return -20.0;                                  // 下一杆没有干净进球
}

// ---------------------------------------------------------------- 开球
static void breakShot(Game& g, double& ang, double& pow) {
    double apexX = TABLE_X + TABLE_W * 0.75, apexY = TABLE_Y + TABLE_H / 2;
    Ball* apex = nullptr;
    double bd = 1e18;
    for (auto& b : g.balls) {
        if (b.id == 0 || !b.active) continue;
        double d = std::hypot(b.x - apexX, b.y - apexY);
        if (d < bd) { bd = d; apex = &b; }
    }
    Ball* cue = g.cueBall();
    if (apex && cue) {
        ang = std::atan2(apex->y - cue->y, apex->x - cue->x);
        pow = 1.0;
    } else {
        ang = 0;
        pow = 0.95;
    }
}

// ---------------------------------------------------------------- 安全球
static void safetyShot(Game& g, const std::vector<int>& legalIds, double& ang, double& pow) {
    Ball* cue = g.cueBall();
    if (!cue) { ang = 0; pow = 0.4; return; }

    auto isLegal = [&](int id) {
        for (int x : legalIds) if (x == id) return true;
        return false;
    };

    // 优先找有清晰直路的合法目标（避免打到对方球或空杆）
    Ball* best = nullptr;
    double bd = 1e18;
    for (auto& b : g.balls) {
        if (b.id == 0 || !b.active || !isLegal(b.id)) continue;
        double d = std::hypot(b.x - cue->x, b.y - cue->y);
        if (d < bd && pathClear(g, cue->x, cue->y, b.x, b.y, cue, &b, 2 * g.R - 0.5)) {
            bd = d; best = &b;
        }
    }
    if (best) {
        ang = std::atan2(best->y - cue->y, best->x - cue->x);
        pow = 0.42;
        return;
    }
    // 没有清晰直路：仍朝最近的合法目标软推（至少尝试接触）
    best = nullptr; bd = 1e18;
    for (auto& b : g.balls) {
        if (b.id == 0 || !b.active || !isLegal(b.id)) continue;
        double d = std::hypot(b.x - cue->x, b.y - cue->y);
        if (d < bd) { bd = d; best = &b; }
    }
    if (best) { ang = std::atan2(best->y - cue->y, best->x - cue->x); pow = 0.4; }
    else { ang = 0; pow = 0.4; }
}

// ---------------------------------------------------------------- 输出
static void makeOutAngle(std::string& out, double angleRad, double power01) {
    char buf[128];
    double deg = angleRad / DEG;
    int pct = (int)std::lround(power01 * 100.0);
    if (pct < 5) pct = 5;
    if (pct > 100) pct = 100;
    std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%d}", deg, pct);
    out = buf;
}

static void makeOutId(std::string& out, const std::string& id, double power01) {
    char buf[160];
    int pct = (int)std::lround(power01 * 100.0);
    if (pct < 5) pct = 5;
    if (pct > 100) pct = 100;
    std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%d}", id.c_str(), pct);
    out = buf;
}

// ---------------------------------------------------------------- 决策
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;

    State st = parseState(stateJson);
    Game g = buildGame(st);

    g_simBudget = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) ? 36 : 90;

    // 开球
    if (st.breakShot) {
        double ang, pow;
        breakShot(g, ang, pow);
        makeOutAngle(out, ang, pow);
        return out.c_str();
    }

    std::vector<Ball*> legal = legalTargets(g);
    std::vector<int> legalIds;
    for (auto* b : legal) legalIds.push_back(b->id);

    int myGroup = g.players[0].group;
    bool onEight = false;
    if (g.mode == M_8BALL && !g.openTable) {
        if (myGroup >= 0) onEight = (countGroup(g, 0, myGroup) == 0);
        else onEight = true;   // 候选全为 8 => 清台打黑八
    }
    bool isSnooker = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6);

    // 自由球：选候选落点 + 力度校准
    if (st.inHand) {
        Plan best;
        std::string bestId;
        for (const auto& ci : st.cands) {
            if (g_simBudget <= 0) break;
            const BallInfo* tb = findBallByNum(st, ci.target);
            if (!tb) continue;
            if (g.mode == M_8BALL && tb->num == 8 && !onEight) continue;
            const Pocket* pk = pocketByName(ci.pocket);
            if (!pk) continue;
            double th = aimAngleToPocket(ci.cueX, ci.cueY, tb->x, tb->y, pk->x, pk->y, g.R);
            Plan cbest;
            double val = snookerValue(tb);
            for (int j = 0; j < N_POW; j++) {
                if (g_simBudget-- <= 0) break;
                Plan cand;
                if (verify(g, ci.cueX, ci.cueY, th, POWS[j], tb->id, legalIds, onEight, cand)) {
                    cand.score = evaluatePosition(g, cand, myGroup, onEight, val);
                    if (!cbest.ok || cand.score > cbest.score) cbest = cand;
                }
            }
            if (cbest.ok && cbest.score > best.score) { best = cbest; bestId = ci.id; }
        }
        if (best.ok && !bestId.empty()) {
            makeOutId(out, bestId, best.power);
            return out.c_str();
        }
        if (!st.cands.empty()) {
            makeOutId(out, st.cands[0].id, 0.5);
            return out.c_str();
        }
        double ang, pow;
        safetyShot(g, legalIds, ang, pow);
        makeOutAngle(out, ang, pow);
        return out.c_str();
    }

    // 普通：用引擎重建候选（拿到真实 targetId/angle），逐杆物理校准 + 走位前瞻
    Ball* cue = g.cueBall();
    std::vector<Cand> cands = buildCandidates(g);
    Plan best;
    for (const auto& c : cands) {
        if (g_simBudget <= 0) break;
        if (c.isSafety || c.isBreak) continue;
        if (g.mode == M_8BALL && c.targetNum == 8 && !onEight) continue;
        Ball* tb = g.findById(c.targetId);
        double value = isSnooker ? (tb ? (tb->type == RED ? 1.0 : (double)tb->num) : 0.0) : 0.0;
        Plan pot;
        calibrate(g, cue->x, cue->y, c.angle, c.targetId, legalIds, onEight,
                  myGroup, value, pot);
        if (!pot.ok) continue;
        if (isSnooker) {
            pot.score = evaluatePosition(g, pot, myGroup, onEight, value);
        } else {
            Game after = applyShot(g, cue->x, cue->y, pot.angle, pot.power);
            double nextS = lookaheadScore(after, myGroup);
            pot.score = nextS + pot.potted * 2.0;
        }
        if (pot.score > best.score) best = pot;
    }

    if (best.ok) {
        makeOutAngle(out, best.angle, best.power);
        return out.c_str();
    }

    // 回退：安全球
    double ang, pow;
    safetyShot(g, legalIds, ang, pow);
    makeOutAngle(out, ang, pow);
    return out.c_str();
}
