// algo.cpp — 一杆清台 C++ 算法（多模式 + 自由球 + 鲁棒性）
//
// 设计要点（对应任务要求）：
//   * 兼容全部 8 种模式：经典八球 / 九球 / 十球 / 三球 / 六球 / 轮转追分 / 斯诺克 / 6 红球斯诺克。
//     新增的「三球 / 六球」按轮转类处理（必须先碰台面最小号球），模式检测对中文名与数字名都兼容。
//   * 不过度相信候选：候选角度是纯几何（真实命中率 15~30%），这里对每个候选都用物理模拟
//     校准角度/力度，只保留「真的能干净进球」的杆。
//   * 不过度相信内置物理：对通过的杆做「扰动鲁棒性」测试（角度/力度轻微变化仍能进），
//     优先选容错高、切角小、不贴袋的稳健杆，避免薄切大力擦袋（快速穿袋）等脆弱杆。
//   * 自由球处理（重点）：自由球时每个候选自带白球位置 cueX/cueY，逐个模拟验证，
//     选「最稳 + 走位最好」的那个候选摆放点，而不是盲选 A1。
//   * 走位：进球后按白球停点到下一颗目标球的距离与贴袋风险打分，兼顾下一杆。
//   * 八球防黑八：未清完自己组时不碰/不进黑八（否则直接判负），只在引擎给出黑八候选时才打黑八。
//
// 输出：普通杆用 {"angle","power"}（可自由校准角度）；自由球用 {"id","power"}（id 决定摆位）。
// 单次决策限时 ~42ms，全程用 std::chrono 守护。

#include "player_api.h"

#include <chrono>
#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>

using namespace yigan;

namespace {

// ---------------------------------------------------------------- 计时
std::chrono::steady_clock::time_point g_start;
inline void startTimer() { g_start = std::chrono::steady_clock::now(); }
inline double elapsedMs() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - g_start).count();
}
inline bool timeUp(double budgetMs = 150.0) { return elapsedMs() > budgetMs; }

// ---------------------------------------------------------------- 模式
enum RuleMode { M8, M9, M10, M3, M6, MROT, MSNOOK, MSNOOK6, MUNK };

RuleMode detectMode(const std::string& s) {
    // 顺序很重要：先判斯诺克（"6 红球斯诺克" 含 "6" 但属斯诺克）。
    if (s.find("斯诺克") != std::string::npos || s.find("snooker") != std::string::npos)
        return (s.find("红") != std::string::npos || s.find("6") != std::string::npos) ? MSNOOK6 : MSNOOK;
    if (s.find("八球") != std::string::npos || s.find("8") != std::string::npos) return M8;
    if (s.find("轮转") != std::string::npos || s.find("rotation") != std::string::npos) return MROT;
    if (s.find("九球") != std::string::npos) return M9;
    if (s.find("十球") != std::string::npos) return M10;
    if (s.find("三球") != std::string::npos) return M3;
    if (s.find("六球") != std::string::npos) return M6;
    // 数字/英文名兜底（如 "3ball"/"6ball"/"9ball"）
    if (s.find("3") != std::string::npos) return M3;
    if (s.find("6") != std::string::npos) return M6;
    if (s.find("9") != std::string::npos) return M9;
    if (s.find("10") != std::string::npos) return M10;
    return MUNK;
}

// 轮转类：必须先碰最小号球（九/十/三/六/轮转）
inline bool isRotation(RuleMode m) { return m == M9 || m == M10 || m == M3 || m == M6 || m == MROT; }

// const 版查球（findById 非 const）
inline const Ball* findBall(const Game& g, int id) {
    for (const auto& b : g.balls) if (b.id == id) return &b;
    return nullptr;
}

inline BallType typeFromChar(char c) {
    switch (c) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    return SOLID;
}

// ---------------------------------------------------------------- 从 State 搭 Game
Game buildGame(const State& st) {
    Game g;
    g.R = st.R;
    g.mode = M_8BALL;                 // 只用 shoot() 做物理，判罚逻辑我们自己写
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    for (const auto& bi : st.balls) {
        Ball b;
        b.id = bi.id; b.num = bi.num; b.type = typeFromChar(bi.type);
        b.x = bi.x; b.y = bi.y; b.vx = b.vy = 0; b.active = true;
        if (b.type == COLOR) b.value = bi.num;
        if (b.type == RED) b.value = 1;
        g.balls.push_back(b);
    }
    return g;
}

// ---------------------------------------------------------------- 几何
const Pocket* pocketByName(const std::string& name) {
    for (const auto& p : POCKETS) if (name == p.name) return &p;
    return nullptr;
}

// 白球从 (cx,cy) 出发、把 target 送进 pocket 的几何瞄准角（与引擎 potCandidate 一致）
double geomAngle(double R, double cx, double cy,
                 double tx, double ty, double px, double py) {
    Vec objDir = normv(px - tx, py - ty);
    double gx = tx - objDir.x * 2 * R;
    double gy = ty - objDir.y * 2 * R;
    return std::atan2(gy - cy, gx - cx);
}

// 切角（度）
double cutDegOf(double R, double cx, double cy,
                double tx, double ty, double px, double py) {
    Vec objDir = normv(px - tx, py - ty);
    double gx = tx - objDir.x * 2 * R, gy = ty - objDir.y * 2 * R;
    Vec cueDir = normv(gx - cx, gy - cy);
    double c = cueDir.x * objDir.x + cueDir.y * objDir.y;
    return std::acos(clampd(c, -1, 1)) * 180.0 / PI;
}

inline double dist(double ax, double ay, double bx, double by) { return std::hypot(ax - bx, ay - by); }

// ---------------------------------------------------------------- 模拟 + 判定
struct SimOut {
    bool targetPotted = false;
    bool cuePotted = false;
    bool eightPotted = false;
    int  firstId = -1;
    double cueX = 0, cueY = 0;
    int  pottedOthers = 0;
};

SimOut runSim(const Game& g0, int targetId, double angle, double pow) {
    Game g = g0;
    shoot(g, angle, pow);
    SimOut o;
    const Ball* t = g.findById(targetId);
    if (t && !t->active) o.targetPotted = true;
    const Ball* cue = g.findById(0);
    if (!cue || !cue->active) o.cuePotted = true;
    else { o.cueX = cue->x; o.cueY = cue->y; }
    if (g.firstContact) o.firstId = g.firstContact->id;
    for (const auto& b : g.balls) {
        if (b.id != 0 && !b.active) {
            if (b.num == 8) o.eightPotted = true;
            else if (b.id != targetId) o.pottedOthers++;
        }
    }
    return o;
}

// 干净进球：目标进 + 白球不落 + 首触即目标（避免犯规）+ 不误进黑八
bool cleanPot(const Game& g0, int targetId, double angle, double pow,
              bool avoidEight, double* cutOut = nullptr, SimOut* outOpt = nullptr) {
    SimOut o = runSim(g0, targetId, angle, pow);
    if (outOpt) *outOpt = o;
    if (!o.targetPotted) return false;
    if (o.cuePotted) return false;
    if (avoidEight && o.eightPotted) return false;
    if (o.firstId != targetId) return false;   // 首触必须是目标球，杜绝先碰错球犯规
    return true;
}

// 扰动鲁棒性：力度/角度轻微抖动仍能干净进球的比例（应对「别过度相信内置物理」）。
// 力度最敏感（能否"缓入"袋口），重点扰动力度。
double robustness(const Game& g0, int targetId, double angle, double pow, bool avoidEight) {
    static const double dp[] = {0.0, 0.05, -0.05, 0.11, -0.11};
    int ok = 0, total = 0;
    for (double p : dp) {
        total++;
        if (cleanPot(g0, targetId, angle, clampd(pow + p, 0.14, 1.0), avoidEight)) ok++;
    }
    return total ? (double)ok / total : 0.0;
}

// 走位评分：进球后看「下一颗合法目标是否好打」。
// 用几何估计下一杆的最佳（切角小 + 距离短）进球机会，越容易越好；并惩罚白球贴袋/贴库。
// 斯诺克按红/彩交替：打完红下杆彩、打完彩下杆红。
double positionScore(const Game& g0, const SimOut& o, int targetId, RuleMode mode) {
    if (o.cuePotted) return -60.0;
    double cx = o.cueX, cy = o.cueY;
    const Ball* potted = findBall(g0, targetId);
    bool snooker = (mode == MSNOOK || mode == MSNOOK6);

    auto nextTypeOk = [&](const Ball& b) -> bool {
        if (snooker && potted) {
            if (potted->type == RED) return b.type == COLOR;   // 打完红 -> 打彩
            return b.type == RED;                              // 打完彩 -> 打红
        }
        if (mode == M8 && potted) {
            // 八球：下一杆打同组球（或清完组后打黑八）
            if (b.num == 8) return true;
            return ((b.num < 8) == (potted->num < 8));
        }
        return true;
    };

    double bestEase = -1e18;
    for (const auto& b : g0.balls) {
        if (b.id == 0 || b.id == targetId || !b.active) continue;
        if (!nextTypeOk(b)) continue;
        for (int pi = 0; pi < 6; pi++) {
            const Pocket& pk = POCKETS[pi];
            if (dist(b.x, b.y, pk.x, pk.y) < 2 * g0.R) continue;
            double cut = cutDegOf(g0.R, cx, cy, b.x, b.y, pk.x, pk.y);
            double d = dist(cx, cy, b.x, b.y) + dist(b.x, b.y, pk.x, pk.y);
            double ease = -(cut * 1.1 + d * 0.032);
            if (ease > bestEase) bestEase = ease;
        }
    }
    if (bestEase < -1e17) bestEase = 20.0;        // 清台了，无所谓走位

    // 白球贴袋风险（下杆易洗袋）
    Pocket np = nearestPocket(cx, cy);
    double pd = dist(cx, cy, np.x, np.y);
    if (pd < 78.0) bestEase -= (78.0 - pd) * 0.35;
    // 贴库略扣
    double rail = std::min(std::min(cx - TABLE_X, TABLE_X + TABLE_W - cx),
                           std::min(cy - TABLE_Y, TABLE_Y + TABLE_H - cy));
    if (rail < 24.0) bestEase -= (24.0 - rail) * 0.3;
    return bestEase;
}

// ---------------------------------------------------------------- 选项
struct Option {
    double angle = 0, pow = 0.5;
    int targetId = -1;
    double placeX = 0, placeY = 0;
    std::string candId;        // 自由球/候选时用于 id 输出
    bool fromCand = false;
    int pocketIdx = -1;
};

struct Eval {
    bool ok = false;
    double angle = 0, pow = 0.5;
    double robust = 0, pos = 0, cut = 0;
    double total = -1e18;
    int targetId = -1;
    double placeX = 0, placeY = 0;
    std::string candId;
    bool fromCand = false;
};

// 对一个（摆位+目标+口袋）做角度/力度搜索，返回最佳评价
Eval evaluate(const Game& g0, RuleMode mode, int targetId, int pocketIdx,
              double baseAngle, double basePow,
              double placeX, double placeY,
              const std::string& candId, bool fromCand,
              bool avoidEight) {
    Eval best;
    best.targetId = targetId;
    best.placeX = placeX; best.placeY = placeY;
    best.candId = candId; best.fromCand = fromCand;

    const Ball* tb = findBall(g0, targetId);
    if (!tb) return best;
    const Pocket& pk = POCKETS[pocketIdx < 0 ? 0 : pocketIdx];
    double cut = cutDegOf(g0.R, placeX, placeY, tb->x, tb->y, pk.x, pk.y);
    if (cut > 78.0) return best;                  // 切角太大，几乎必失，直接放弃

    // 路径清空：白球→目标、目标→袋 都不能被其他球挡住，否则会先碰错球犯规/被挡
    {
        Vec objDir = normv(pk.x - tb->x, pk.y - tb->y);
        double gx = tb->x - objDir.x * 2 * g0.R, gy = tb->y - objDir.y * 2 * g0.R;
        for (const auto& b : g0.balls) {
            if (b.id == 0 || b.id == targetId || !b.active) continue;
            if (segDist(placeX, placeY, gx, gy, b.x, b.y) < 2 * g0.R - 0.3) return best;   // 白球路径被挡
            if (segDist(tb->x, tb->y, pk.x, pk.y, b.x, b.y) < 2 * g0.R - 0.3) return best;  // 目标进袋路径被挡
        }
    }

    // 该目标打进后台面还剩几颗（用于胜负手加分）
    int remain = 0;
    for (const auto& b : g0.balls)
        if (b.active && b.id != 0 && b.id != targetId) remain++;

    auto consider = [&](double ang, double pow, const SimOut& so) {
        double rob = robustness(g0, targetId, ang, pow, avoidEight);
        double pos = positionScore(g0, so, targetId, mode);
        double total = 1000.0 + rob * 260.0 + pos * 2.5 - cut * 0.3;
        if (remain == 0) total += 300.0;                        // 打进即清台/致胜
        if (mode == M9 && tb->num == 9) total += 240.0;
        if (mode == M10 && tb->num == 10) total += 240.0;
        if (mode == M3 && tb->num == 3) total += 240.0;         // 三球关键球
        if (mode == M6 && tb->num == 6) total += 240.0;         // 六球关键球
        if (mode == M8 && tb->num == 8) total += 360.0;         // 合法黑八=胜
        if (total > best.total) {
            best.ok = true;
            best.angle = ang; best.pow = pow;
            best.robust = rob; best.pos = pos; best.cut = cut;
            best.total = total;
        }
    };

    // 力度细扫（能否"缓入"袋口是进球关键），先几何角，再角度微调兜底
    static const double angOffDeg[] = {0.0, 0.3, -0.3, 0.6, -0.6, 1.1, -1.1};
    // Phase 0：几何角 + 力度细扫
    for (double p = 0.30; p <= 0.94 && !timeUp(); p += 0.045) {
        SimOut so;
        if (cleanPot(g0, targetId, baseAngle, p, avoidEight, nullptr, &so))
            consider(baseAngle, p, so);
    }
    if (best.ok) return best;
    // Phase 1：几何角没进，做角度微调
    for (int ai = 1; ai < 7 && !timeUp(); ai++) {
        double ang = baseAngle + angOffDeg[ai] * PI / 180.0;
        for (double p = 0.34; p <= 0.94 && !timeUp(); p += 0.07) {
            SimOut so;
            if (cleanPot(g0, targetId, ang, p, avoidEight, nullptr, &so)) {
                consider(ang, p, so);
                break;
            }
        }
        if (best.ok) break;
    }
    return best;
}

// ---------------------------------------------------------------- 自由球摆位有效性
bool validPlacement(const Game& g0, double x, double y) {
    if (x < TABLE_X + g0.R || x > TABLE_X + TABLE_W - g0.R) return false;
    if (y < TABLE_Y + g0.R || y > TABLE_Y + TABLE_H - g0.R) return false;
    for (const auto& b : g0.balls) {
        if (b.id == 0 || !b.active) continue;
        if (dist(b.x, b.y, x, y) < 2 * g0.R + 0.4) return false;
    }
    // 不要摆在袋口里
    Pocket np = nearestPocket(x, y);
    if (dist(x, y, np.x, np.y) < pocketCapture(np) + g0.R) return false;
    return true;
}

}  // namespace

// ================================================================
//  决策入口
// ================================================================
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    startTimer();

    State st = parseState(stateJson);
    if (st.balls.empty()) {
        out = "{\"angle\":0,\"power\":50,\"reason\":\"empty\"}";
        return out.c_str();
    }

    Game g0 = buildGame(st);
    RuleMode mode = detectMode(st.game);

    // ---- 目标球是否可合法打进黑八（八球） ----
    bool eightLegal = false;
    for (const auto& c : st.cands) {
        const Ball* b = findBall(g0, c.target);
        if (b && b->num == 8) { eightLegal = true; break; }
    }
    bool avoidEight = (mode == M8) && !eightLegal;

    // 斯诺克红/彩交替：用 target 字段判定当前「目标球」类型，杜绝先碰错球犯规。
    // target: "red" / "color" / "last-color" / 彩球分值(2~7)。
    auto snookerOn = [&](const Ball& b) -> bool {
        if (mode != MSNOOK && mode != MSNOOK6) return true;
        const std::string& t = st.target;
        if (t == "red") return b.type == RED;
        if (t == "color" || t == "last-color") return b.type == COLOR;
        int v = std::atoi(t.c_str());
        if (v >= 2 && v <= 7) return b.type == COLOR && b.value == v;
        return true;   // 未知则放行（以候选为准）
    };

    // ---- 合法目标集合（用于自生成杆）：取候选里出现过的目标 id，且符合斯诺克目标类型 ----
    std::vector<int> legalTargets;
    for (const auto& c : st.cands) {
        const Ball* tb = findBall(g0, c.target);
        if (!tb || !snookerOn(*tb)) continue;
        if (std::find(legalTargets.begin(), legalTargets.end(), c.target) == legalTargets.end())
            legalTargets.push_back(c.target);
    }
    if (legalTargets.empty()) {
        // 退化：取第一颗合法球（斯诺克按目标类型；轮转取最小号；八球避开黑八）
        int pick = -1;
        for (const auto& b : st.balls) {
            const Ball* gb = findBall(g0, b.id);
            if (b.id == 0 || !gb || !snookerOn(*gb)) continue;
            if (mode == M8 && b.num == 8 && avoidEight) continue;
            if (pick < 0) pick = b.id;
            const Ball* pb = findBall(g0, pick);
            if (isRotation(mode) && pb && b.num < pb->num) pick = b.id;
        }
        if (pick >= 0) legalTargets.push_back(pick);
    }

    // ---- 开球：大力冲球，但只冲合法目标（斯诺克冲红球） ----
    if (st.breakShot) {
        int apex = -1;
        double bx = TABLE_X + TABLE_W * 0.75, by = TABLE_Y + TABLE_H * 0.5;
        double bestD = 1e18;
        for (const auto& b : st.balls) {
            const Ball* gb = findBall(g0, b.id);
            if (b.id == 0 || !gb || !snookerOn(*gb)) continue;
            if (mode == M8 && b.num == 8 && avoidEight) continue;
            // 路径清空（斯诺克开球常被中间的彩球挡，选一条能干净碰到目标的路线）
            bool clear = true;
            for (const auto& ob : st.balls) {
                if (ob.id == 0 || ob.id == b.id) continue;
                const Ball* obg = findBall(g0, ob.id);
                if (!obg || !obg->active) continue;
                if (segDist(st.cue[0], st.cue[1], b.x, b.y, ob.x, ob.y) < 2 * g0.R - 0.3) { clear = false; break; }
            }
            double d = dist(b.x, b.y, bx, by) + (clear ? 0 : 900);
            if (d < bestD) { bestD = d; apex = b.id; }
        }
        if (apex >= 0) {
            const Ball* ab = findBall(g0, apex);
            double ang = std::atan2(ab->y - st.cue[1], ab->x - st.cue[0]);
            char buf[128];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":95,\"reason\":\"break\"}", ang * 180.0 / PI);
            out = buf;
            return out.c_str();
        }
    }

    // ---- 主搜索 ----
    Eval best;
    bool haveBest = false;

    if (st.inHand) {
        // ===== 自由球：每个候选自带白球摆位，逐个验证选最优 =====
        for (const auto& c : st.cands) {
            if (timeUp()) break;
            double px = c.cueX, py = c.cueY;
            if (!validPlacement(g0, px, py)) continue;
            const Ball* tb = findBall(g0, c.target);
            const Pocket* pk = pocketByName(c.pocket);
            if (!tb || !pk || !snookerOn(*tb)) continue;   // 安全球候选/非法目标跳过
            double ang = geomAngle(g0.R, px, py, tb->x, tb->y, pk->x, pk->y);
            Eval e = evaluate(g0, mode, c.target, (int)(pk - POCKETS), ang, 0.5,
                              px, py, c.id, true, avoidEight);
            if (e.ok && (!haveBest || e.total > best.total)) { best = e; haveBest = true; }
        }
        // 自由球兜底：若无候选可用，退回候选头部
        if (!haveBest && !st.cands.empty()) {
            best.fromCand = true; best.candId = st.cands[0].id;
            best.angle = 0; best.pow = st.cands[0].powerPct / 100.0;
            best.targetId = st.cands[0].target;
            haveBest = true;
        }
    } else {
        // ===== 普通杆：自生成（目标×袋口）+ 候选，模拟校准选最优 =====
        double cx = st.cue[0], cy = st.cue[1];

        // 先做候选（保证覆盖引擎认为可行的杆）
        for (const auto& c : st.cands) {
            if (timeUp()) break;
            const Ball* tb = findBall(g0, c.target);
            const Pocket* pk = pocketByName(c.pocket);
            if (!tb || !pk || !snookerOn(*tb)) continue;
            double ang = geomAngle(g0.R, cx, cy, tb->x, tb->y, pk->x, pk->y);
            Eval e = evaluate(g0, mode, c.target, (int)(pk - POCKETS), ang, 0.5,
                              cx, cy, c.id, false, avoidEight);
            if (e.ok && (!haveBest || e.total > best.total)) { best = e; haveBest = true; }
        }
        // 自生成：对每个合法目标尝试全部袋口（补充候选可能漏掉的稳健杆）
        for (int tid : legalTargets) {
            if (timeUp()) break;
            const Ball* tb = findBall(g0, tid);
            if (!tb) continue;
            for (int pi = 0; pi < 6; pi++) {
                if (timeUp()) break;
                const Pocket& pk = POCKETS[pi];
                if (dist(pk.x, pk.y, tb->x, tb->y) < 2 * g0.R) continue;
                double ang = geomAngle(g0.R, cx, cy, tb->x, tb->y, pk.x, pk.y);
                Eval e = evaluate(g0, mode, tid, pi, ang, 0.5, cx, cy, "", false, avoidEight);
                if (e.ok && (!haveBest || e.total > best.total)) { best = e; haveBest = true; }
            }
        }
    }

    // ---- 输出 ----
    char buf[224];
    if (!haveBest) {
        // 兜底安全杆：直指最近的「路径清空」合法球，中等力度，保证先碰合法球不犯规（不求进）
        double cx = st.inHand ? (st.cands.empty() ? TABLE_X + TABLE_W * 0.25 : st.cands[0].cueX) : st.cue[0];
        double cy = st.inHand ? (st.cands.empty() ? TABLE_Y + TABLE_H * 0.5 : st.cands[0].cueY) : st.cue[1];
        int tid = -1; double bestScore = 1e18, ang = 0;
        for (int lt : legalTargets) {
            const Ball* tb = findBall(g0, lt);
            if (!tb) continue;
            bool clear = true;
            for (const auto& b : g0.balls) {
                if (b.id == 0 || b.id == lt || !b.active) continue;
                if (segDist(cx, cy, tb->x, tb->y, b.x, b.y) < 2 * g0.R - 0.3) { clear = false; break; }
            }
            // 安全球应尽量不给对手留易进的球：优先离袋口远的球
            Pocket np = nearestPocket(tb->x, tb->y);
            double pocketFar = dist(tb->x, tb->y, np.x, np.y);
            double score = dist(cx, cy, tb->x, tb->y) + (clear ? 0 : 600) - std::min(pocketFar, 320.0) * 0.35;
            if (score < bestScore) {
                bestScore = score; tid = lt;
                ang = std::atan2(tb->y - cy, tb->x - cx) * 180.0 / PI;
            }
        }
        double pow = 0.5;
        if (tid >= 0) {
            // 轻推：刚好够到目标球且到达时较慢，尽量少扰动台面（安全）
            const Ball* tb2 = findBall(g0, tid);
            if (tb2) pow = clampd(0.26 + dist(cx, cy, tb2->x, tb2->y) / 1300.0, 0.30, 0.55);
        }
        if (st.inHand) {
            // 自由球需要摆位：选第一个合法候选的 id
            for (const auto& c : st.cands) {
                const Ball* tb = findBall(g0, c.target);
                if (tb && snookerOn(*tb)) {
                    std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"safe-fb\"}", c.id.c_str(), pow * 100);
                    out = buf; return out.c_str();
                }
            }
        }
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"safe\"}", ang, pow * 100);
        out = buf;
        return out.c_str();
    }

    if (best.fromCand) {
        // 自由球 / 需要摆位：用 id 决定摆位，附 power（0-100）
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"fb\"}",
                      best.candId.c_str(), best.pow * 100.0);
    } else {
        // 普通杆：直接给校准后的角度与力度
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"cal\"}",
                      best.angle * 180.0 / PI, best.pow * 100.0);
    }
    out = buf;
    return out.c_str();
}
