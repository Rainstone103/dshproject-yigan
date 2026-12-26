// algo.cpp — 一杆清台 AI 算法
//
// 核心思路：
//   1. 解析局面 JSON，重建 yigan::Game；
//   2. 在「模拟次数预算」内（单次模拟 ~1-2ms，总预算 < 50ms）：
//      - 对进球候选做便宜的角度校准 + 物理验证，只留「真能进、不犯规」的杆；
//      - 用「下一杆好不好打」的位置分挑最佳；
//      - 官方候选漏掉的薄切/翻袋，预算有剩再补搜；
//      - 都进不了 → 验证过的安全球。
//   3. 输出 {"angle":度,"power":0-100} 直给（裁判接受，且能交出校准后的精确角度）。
//
// 规则要点：八球防黑八、九/十球/轮转按号码顺序、斯诺克红彩交替、
// 犯规送自由球，所以所有候选杆都先模拟验证首触合法 + 白球不落袋。

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <chrono>

#ifdef YIGAN_DEBUG
#include <cstdio>
#define DBG(...) std::fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif

using namespace yigan;

namespace {

inline double degOf(double rad) { return rad * 180.0 / PI; }

// ------------------------------------------------------------------ 快速物理
// 与 yigan_sim.h 的 simulateStep/shoot 逐行等价的实现，只是去掉了
// 每步 4 次 activeBalls() 向量分配（实测快 3~5 倍）。语义完全一致：
// 球序、碰撞对顺序、落袋判定、firstContact 记录都保持原样。
inline void simStepFast(Game& g, double dt) {
    const int n = (int)g.balls.size();
    const double R2 = 2 * g.R;

    // 1) 位移 + 摩擦
    for (int i = 0; i < n; i++) {
        Ball* b = &g.balls[i];
        if (!b->active) continue;
        b->x += b->vx * dt;
        b->y += b->vy * dt;
        double sp = hypot2(b->vx, b->vy);
        if (sp > 0) {
            double dec = FRICTION * dt;
            if (sp <= dec) { b->vx = b->vy = 0; }
            else { double ns = (sp - dec) / sp; b->vx *= ns; b->vy *= ns; }
        }
    }

    // 2) 落袋
    for (int i = 0; i < n; i++) {
        Ball* b = &g.balls[i];
        if (!b->active) continue;
        int bi = 0; double bd = 1e18;
        for (int k = 0; k < 6; k++) {
            double d = hypot2(b->x - POCKETS[k].x, b->y - POCKETS[k].y);
            if (d < bd) { bd = d; bi = k; }
        }
        const Pocket& p = POCKETS[bi];
        if (bd < pocketCapture(p) && !pocketPassesThrough(*b, p)) {
            b->active = false;
            b->vx = b->vy = 0;
            g.pottedThisShot.push_back(b->id);
        }
    }

    // 3) 球球碰撞
    double e = BALL_E;
    for (int i = 0; i < n; i++) {
        Ball* a = &g.balls[i];
        if (!a->active) continue;
        for (int j = i + 1; j < n; j++) {
            Ball* b = &g.balls[j];
            if (!b->active) continue;
            double dx = b->x - a->x, dy = b->y - a->y;
            double d = hypot2(dx, dy);
            if (d >= R2) continue;
            if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
            double nx = dx / d, ny = dy / d;
            double overlap = R2 - d;
            a->x -= nx * overlap * 0.5; a->y -= ny * overlap * 0.5;
            b->x += nx * overlap * 0.5; b->y += ny * overlap * 0.5;
            double rvx = b->vx - a->vx, rvy = b->vy - a->vy;
            double rel = rvx * nx + rvy * ny;
            if (rel < 0) {
                double imp = -(1 + e) * rel * 0.5;
                a->vx -= imp * nx; a->vy -= imp * ny;
                b->vx += imp * nx; b->vy += imp * ny;
                if (!g.firstContact && (a->id == 0 || b->id == 0))
                    g.firstContact = (a->id == 0 ? b : a);
            }
        }
    }

    // 4) 库边
    for (int i = 0; i < n; i++) {
        Ball* b = &g.balls[i];
        if (!b->active) continue;
        if (b->x < TABLE_X - g.R * 2 || b->x > TABLE_X + TABLE_W + g.R * 2 ||
            b->y < TABLE_Y - g.R * 2 || b->y > TABLE_Y + TABLE_H + g.R * 2) {
            int bi = 0; double bd = 1e18;
            for (int k = 0; k < 6; k++) {
                double d = hypot2(b->x - POCKETS[k].x, b->y - POCKETS[k].y);
                if (d < bd) { bd = d; bi = k; }
            }
            const Pocket& p = POCKETS[bi];
            if (bd < pocketMouth(p) * 3.2) {
                b->active = false; b->vx = b->vy = 0;
                g.pottedThisShot.push_back(b->id);
                continue;
            }
            b->x = clampd(b->x, TABLE_X + g.R, TABLE_X + TABLE_W - g.R);
            b->y = clampd(b->y, TABLE_Y + g.R, TABLE_Y + TABLE_H - g.R);
            b->vx = b->vy = 0;
            continue;
        }
        double rest = CUSHION;
        if (b->x < TABLE_X + g.R)            { b->x = TABLE_X + g.R;            b->vx =  std::fabs(b->vx) * rest; }
        if (b->x > TABLE_X + TABLE_W - g.R)  { b->x = TABLE_X + TABLE_W - g.R;  b->vx = -std::fabs(b->vx) * rest; }
        if (b->y < TABLE_Y + g.R)            { b->y = TABLE_Y + g.R;            b->vy =  std::fabs(b->vy) * rest; }
        if (b->y > TABLE_Y + TABLE_H - g.R)  { b->y = TABLE_Y + TABLE_H - g.R;  b->vy = -std::fabs(b->vy) * rest; }
    }
}

inline bool shootFast(Game& g, double angle, double power) {
    Ball* cue = g.cueBall();
    if (!cue) return false;
    g.firstContact = nullptr;
    g.pottedThisShot.clear();
    power = clampd(power, 0.1, 1.0);
    double speed = 230 + power * 1270;
    cue->vx = std::cos(angle) * speed;
    cue->vy = std::sin(angle) * speed;

    for (int steps = 0; steps < STEP_CAP; steps++) {
        bool moving = false;
        for (auto& b : g.balls)
            if (b.active && hypot2(b.vx, b.vy) > REST_SPEED) { moving = true; break; }
        if (!moving) return true;
        simStepFast(g, DT);
    }
    for (auto& b : g.balls) { if (b.active) { b.vx = b.vy = 0; } }
    return false;
}

int pocketIdxByName(const std::string& name) {
    for (int i = 0; i < 6; i++)
        if (name == POCKETS[i].name) return i;
    return -1;
}

Mode modeFromGame(const std::string& g) {
    if (g.find("八球") != std::string::npos) return M_8BALL;
    if (g.find("九球") != std::string::npos) return M_9BALL;
    if (g.find("十球") != std::string::npos) return M_10BALL;
    if (g.find("轮转") != std::string::npos) return M_ROTATION;
    if (g.find("6") != std::string::npos && g.find("斯诺克") != std::string::npos) return M_SNOOKER6;
    if (g.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

BallType typeFromChar(char t) {
    switch (t) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    return CUE;
}

// ------------------------------------------------------------------ 求解器
struct Solver {
    Game g;
    State st;
    int sims = 0;            // 已用模拟次数
    int budget = 110;        // 单次决策的模拟预算
    std::chrono::steady_clock::time_point deadline;
    bool eightCleared = false;   // 八球：我方组已清完（候选只剩黑八）
    int myGroup = -1;

    bool outOfTime() const {
        return sims >= budget || std::chrono::steady_clock::now() > deadline;
    }

    // 打一杆并拿到完整结果（1 次模拟）
    struct Outcome {
        std::vector<int> pottedIds;
        std::vector<int> pottedNums;
        bool cuePotted = false;
        bool firstLegal = false;
        int firstNum = -1;
        bool targetPotted = false;
        Game after;
    };

    Outcome runShot(double angle, double power, int targetId) {
        Outcome o;
        o.after = g;
        shootFast(o.after, angle, power);
        sims++;
        for (int id : o.after.pottedThisShot) {
            o.pottedIds.push_back(id);
            Ball* b = o.after.findById(id);
            if (id == 0) o.cuePotted = true;
            else {
                if (b) o.pottedNums.push_back(b->num);
                if (targetId >= 0 && id == targetId) o.targetPotted = true;
            }
        }
        Ball* fc = o.after.firstContact;
        if (fc) {
            o.firstNum = fc->num;
            auto legal = legalTargets(g);
            for (auto* lt : legal) if (lt->id == fc->id) { o.firstLegal = true; break; }
        }
        return o;
    }

    // 校准：与引擎 calibrateCandidate 同序的完整搜索（±0.9°、9 档力度），
    // 受 sims/deadline 预算控制。成功时把完整结果写进 out。
    bool calibFast(Cand& c, Outcome& out) {
        // 原参数直接验证
        {
            Outcome o = runShot(c.angle, c.power, c.targetId);
            DBG("    [try0] tgt=%d pot=%d cuePot=%d firstLegal=%d firstNum=%d pottedN=%d sims=%d\n",
                c.targetNum, (int)o.targetPotted, (int)o.cuePotted, (int)o.firstLegal, o.firstNum,
                (int)o.pottedNums.size(), sims);
            if (o.targetPotted && !o.cuePotted && o.firstLegal) { out = std::move(o); return true; }
        }
        const double step = 0.15 * PI / 180.0;
        const int steps = 6;   // 环 1..6 → ±0.15°..±0.9°
        const double powCands[] = {c.power, 0.45, 0.55, 0.65, 0.75, 0.35, 0.85, 0.30, 0.90};
        for (int ring = 1; ring <= steps; ring++) {
            for (int sign = -1; sign <= 1; sign += 2) {
                double a = c.angle + sign * ring * step;
                for (double p : powCands) {
                    if (outOfTime()) return false;
                    Outcome o = runShot(a, p, c.targetId);
                    if (o.targetPotted && !o.cuePotted && o.firstLegal) {
                        c.angle = a; c.power = p;
                        out = std::move(o);
                        return true;
                    }
                }
            }
        }
        return false;
    }

    // 官方候选重建（JSON 候选没有角度，用引擎同款几何重建）
    bool rebuildCand(const CandInfo& ci, Cand& out) {
        Ball* cue = g.cueBall();
        if (!cue) return false;
        Ball* tb = g.findById(ci.target);
        if (!tb || !tb->active) return false;
        int pi = pocketIdxByName(ci.pocket);
        if (pi < 0) return false;
        const Pocket& pk = POCKETS[pi];

        double ox = cue->x, oy = cue->y;
        if (ci.cueX != 0 || ci.cueY != 0) { ox = ci.cueX; oy = ci.cueY; }

        out = Cand();
        out.id = ci.id;
        out.targetId = ci.target;
        out.targetNum = tb->num;
        out.pocketIdx = pi;
        out.cutDeg = ci.cutDeg;
        out.power = clampd(ci.powerPct / 100.0, 0.1, 1.0);
        out.cueX = ox; out.cueY = oy; out.hasCue = true;

        Vec objDir = normv(pk.x - tb->x, pk.y - tb->y);
        double gx = tb->x - objDir.x * 2 * g.R;
        double gy = tb->y - objDir.y * 2 * g.R;
        out.angle = std::atan2(gy - oy, gx - ox);
        out.score = 500;
        return true;
    }

    // 下一杆质量（引擎同款几何评分），越高越好
    double nextShotQuality(Game& t) {
        auto targets = legalTargets(t);
        if (targets.empty()) return 1200;
        Ball* cue = t.cueBall();
        if (!cue) return -500;

        double best = -1e9;
        for (auto* tb : targets) {
            for (int i = 0; i < 6; i++) {
                const Pocket& p = POCKETS[i];
                if (hypot2(p.x - tb->x, p.y - tb->y) < 2 * t.R) continue;
                Vec objDir = normv(p.x - tb->x, p.y - tb->y);
                double gx = tb->x - objDir.x * 2 * t.R;
                double gy = tb->y - objDir.y * 2 * t.R;
                if (gx < TABLE_X + t.R || gx > TABLE_X + TABLE_W - t.R ||
                    gy < TABLE_Y + t.R || gy > TABLE_Y + TABLE_H - t.R) continue;
                double cueDist = hypot2(gx - cue->x, gy - cue->y);
                if (cueDist < 2 * t.R) continue;
                Vec cueDir = normv(gx - cue->x, gy - cue->y);
                double cutDeg = std::acos(clampd(cueDir.x * objDir.x + cueDir.y * objDir.y, -1, 1)) * 180 / PI;
                if (cutDeg > 80) continue;
                if (!pathClear(t, cue->x, cue->y, gx, gy, cue, tb, 2 * t.R - 0.5)) continue;
                if (!pathClear(t, tb->x, tb->y, p.x, p.y, tb, cue, 2 * t.R - 0.5)) continue;
                double objDist = hypot2(p.x - tb->x, p.y - tb->y);
                double score = 1100 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
                if (!p.corner) score -= 14;
                if (score > best) best = score;
            }
        }
        return (best < -1e8) ? -300 : best;
    }

    // 对手下一杆难度（安全球用），越低越好
    double opponentNextQuality(Game& t) {
        Ball* cue = t.cueBall();
        if (!cue) return 1200;
        std::vector<Ball*> targets;
        if (t.mode == M_9BALL || t.mode == M_10BALL || t.mode == M_ROTATION) {
            Ball* low = nullptr;
            for (auto& b : t.balls) if (b.active && b.id != 0 && (!low || b.num < low->num)) low = &b;
            if (low) targets.push_back(low);
        } else if (t.mode == M_8BALL) {
            int oppGroup = t.players[1 - t.current].group;
            for (auto& b : t.balls) {
                if (!b.active || b.id == 0) continue;
                if (t.openTable || oppGroup < 0) { if (b.num != 8) targets.push_back(&b); }
                else if (typeOfNum(b.num) == oppGroup) targets.push_back(&b);
            }
            if (targets.empty()) for (auto& b : t.balls) if (b.active && b.num == 8) targets.push_back(&b);
        } else {
            bool reds = false;
            for (auto& b : t.balls) if (b.active && b.type == RED) { reds = true; break; }
            for (auto& b : t.balls) {
                if (!b.active) continue;
                if (reds && b.type == RED) targets.push_back(&b);
                else if (!reds && b.type == COLOR) targets.push_back(&b);
            }
        }
        if (targets.empty()) return 1200;
        double best = -1e9;
        for (auto* tb : targets) {
            for (int i = 0; i < 6; i++) {
                const Pocket& p = POCKETS[i];
                if (hypot2(p.x - tb->x, p.y - tb->y) < 2 * t.R) continue;
                Vec objDir = normv(p.x - tb->x, p.y - tb->y);
                double gx = tb->x - objDir.x * 2 * t.R;
                double gy = tb->y - objDir.y * 2 * t.R;
                if (gx < TABLE_X + t.R || gx > TABLE_X + TABLE_W - t.R ||
                    gy < TABLE_Y + t.R || gy > TABLE_Y + TABLE_H - t.R) continue;
                double cueDist = hypot2(gx - cue->x, gy - cue->y);
                if (cueDist < 2 * t.R) continue;
                Vec cueDir = normv(gx - cue->x, gy - cue->y);
                double cutDeg = std::acos(clampd(cueDir.x * objDir.x + cueDir.y * objDir.y, -1, 1)) * 180 / PI;
                if (cutDeg > 80) continue;
                if (!pathClear(t, cue->x, cue->y, gx, gy, cue, tb, 2 * t.R - 0.5)) continue;
                if (!pathClear(t, tb->x, tb->y, p.x, p.y, tb, cue, 2 * t.R - 0.5)) continue;
                double objDist = hypot2(p.x - tb->x, p.y - tb->y);
                double score = 1100 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
                if (!p.corner) score -= 14;
                if (score > best) best = score;
            }
        }
        return (best < -1e8) ? -300 : best;
    }

    double cuePocketPenalty(Game& t) {
        Ball* cue = t.cueBall();
        if (!cue) return 0;
        double bd = 1e18;
        for (int i = 0; i < 6; i++) bd = std::min(bd, hypot2(cue->x - POCKETS[i].x, cue->y - POCKETS[i].y));
        if (bd < 30) return -80;
        if (bd < 50) return -25;
        return 0;
    }

    int keyBallNum() const {
        if (g.mode == M_9BALL) return 9;
        if (g.mode == M_10BALL) return 10;
        return -1;
    }

    // 路径余量：JSON 坐标是整数（真机内部是浮点），在「擦边」球路上
    // 验证通过的杆，真实执行时可能先碰到别的球 → 犯规。
    // 要求球路两侧留有额外余量，过滤掉这种脆弱杆。
    bool pathMarginOk(double ax, double ay, double bx, double by,
                      int ignoreIdA, int ignoreIdB, double extra) {
        for (auto& b : g.balls) {
            if (!b.active || b.id == ignoreIdA || b.id == ignoreIdB) continue;
            if (segDist(ax, ay, bx, by, b.x, b.y) < 2 * g.R + extra) return false;
        }
        return true;
    }

    // 给「验证过能进」的杆打分
    double scorePot(const Cand& c, Outcome& o) {
        double s = 1000;
        if (g.mode == M_ROTATION) {
            for (int n : o.pottedNums) s += n * 40;
        } else if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
            for (int n : o.pottedNums) {
                if (n == 0) s += 60;          // 红球
                else s += n * 30;             // 彩球按分值
            }
        }
        int key = keyBallNum();
        for (int n : o.pottedNums) if (n == key) s += 60000;
        if (g.mode == M_8BALL) {
            for (int n : o.pottedNums) if (n == 8 && eightCleared) s += 60000;
        }
        s += nextShotQuality(o.after) * 0.55;
        s += cuePocketPenalty(o.after);
        if (o.pottedNums.size() > 1) s += 60 * ((int)o.pottedNums.size() - 1);
        if (c.power > 0.85) s -= 15;
        return s;
    }

    // 八球分组跟踪状态见 decide() 前的 g_track（文件级静态）。
    std::vector<int> pendingPots;   // 本杆（按模拟）进的球号，下次调用时消费
};

// ------------------------------------------------------------------ 八球分组跟踪
struct EightTrack {
    bool tracked = false;
    std::vector<int> lastPotted;   // 上次看到的 potted 列表
    std::vector<int> myAllPots;    // 我打进的所有球（含开球）
    std::vector<int> breakPots;    // 开球进的球（不决定分组）
    int knownGroup = -1;
};
static EightTrack g_track;

// 返回推断出的我方分组（-1 = 未知）；消费 pendingPots。
int trackEightGroup(const State& st, Game& g, const std::vector<int>& pendingPots) {
    if (st.breakShot) {
        g_track.tracked = true;
        g_track.lastPotted = st.potted;
        g_track.myAllPots.clear();
        g_track.breakPots.clear();
        g_track.knownGroup = -1;
        return -1;
    }
    if (!g_track.tracked || g.mode != M_8BALL) return -1;

    for (int n : pendingPots) g_track.myAllPots.push_back(n);

    if (g.openTable) { g_track.lastPotted = st.potted; return g_track.knownGroup; }

    std::vector<int> fresh;
    size_t keep = std::min(g_track.lastPotted.size(), st.potted.size());
    for (size_t i = keep; i < st.potted.size(); i++) fresh.push_back(st.potted[i]);
    g_track.lastPotted = st.potted;

    // 去掉开球进的球
    {
        std::vector<bool> used(fresh.size(), false);
        for (int bn : g_track.breakPots) {
            if (bn == 8) continue;
            for (size_t i = 0; i < fresh.size(); i++)
                if (!used[i] && fresh[i] == bn) { used[i] = true; break; }
        }
        std::vector<int> ff;
        for (size_t i = 0; i < fresh.size(); i++) if (!used[i]) ff.push_back(fresh[i]);
        fresh.swap(ff);
    }
    if (fresh.empty()) return g_track.knownGroup;

    if (g_track.knownGroup < 0) {
        int firstFresh = -1;
        for (int n : fresh) if (n != 8) { firstFresh = n; break; }
        if (firstFresh > 0) {
            bool mine = false;
            for (int n : g_track.myAllPots) if (n == firstFresh) { mine = true; break; }
            g_track.knownGroup = mine ? typeOfNum(firstFresh) : 1 - typeOfNum(firstFresh);
            DBG("  [group] infer knownGroup=%d firstFresh=%d mine=%d myAllPots=[", g_track.knownGroup, firstFresh, (int)mine);
            for (int n : g_track.myAllPots) DBG("%d,", n);
            DBG("] fresh=[");
            for (int n : fresh) DBG("%d,", n);
            DBG("]\n");
        }
    }
    return g_track.knownGroup;
}

// ------------------------------------------------------------------ 主流程
const char* decide(const char* stateJson) {
    static std::string out;
    Solver sv;
    sv.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
    sv.st = parseState(stateJson);
    sv.g.mode = modeFromGame(sv.st.game);
    sv.g.R = sv.st.R > 0 ? sv.st.R : 11.2;
    for (auto& b : sv.st.balls) {
        Ball nb;
        nb.id = b.id; nb.num = b.num;
        nb.type = typeFromChar(b.type);
        nb.x = b.x; nb.y = b.y;
        nb.value = (nb.type == COLOR) ? b.num : 0;
        nb.active = true;
        sv.g.balls.push_back(nb);
    }
    Ball* cue = sv.g.cueBall();
    if (!cue) {
        Ball cb;
        cb.id = 0; cb.type = CUE;
        cb.x = TABLE_X + TABLE_W * 0.22;
        cb.y = TABLE_Y + TABLE_H / 2;
        for (int tries = 0; tries < 40; tries++) {
            bool clash = false;
            for (auto& o : sv.g.balls) {
                if (!o.active) continue;
                if (hypot2(o.x - cb.x, o.y - cb.y) < 2 * sv.g.R + 0.5) { clash = true; break; }
            }
            if (!clash) break;
            cb.x -= 2 * sv.g.R + 1;
        }
        sv.g.balls.push_back(cb);
        cue = sv.g.cueBall();
    }
    sv.g.breakShot = sv.st.breakShot;
    sv.g.openTable = sv.st.openTable;
    sv.g.current = sv.st.current;
    sv.g.players[0].name = sv.st.you.empty() ? "P0" : sv.st.you;
    sv.g.players[1].name = "P1";
    if (sv.g.mode == M_8BALL) {
        sv.myGroup = trackEightGroup(sv.st, sv.g, sv.pendingPots);
        sv.g.players[sv.g.current].group = sv.myGroup;
        sv.g.players[1 - sv.g.current].group = (sv.myGroup < 0) ? -1 : 1 - sv.myGroup;
    }
    if (sv.g.mode == M_SNOOKER || sv.g.mode == M_SNOOKER6) {
        sv.g.ballOn = sv.st.target.empty() ? "red" : sv.st.target;
        int reds = 0;
        for (auto& b : sv.g.balls) if (b.active && b.type == RED) reds++;
        sv.g.redsLeft = reds;
    }

    Game& g = sv.g;

    // ---------------- 开球：试几个力度，挑散开效果好/能进球的
    if (sv.st.breakShot && cue) {
        Ball* apex = nullptr;
        for (auto& b : g.balls) if (b.id != 0 && b.active) { apex = &b; break; }
        if (apex) {
            double ang = std::atan2(apex->y - cue->y, apex->x - cue->x);
            double bestScore = -1e18, bestPow = 0.95;
            std::vector<int> bestPots;
            const double pows[] = {0.95, 0.85, 1.0, 0.75};
            int key = (g.mode == M_9BALL) ? 9 : (g.mode == M_10BALL) ? 10 : -1;
            for (double p : pows) {
                Solver::Outcome o = sv.runShot(ang, p, apex->id);
                double s = (double)o.pottedNums.size() * 120;
                for (int n : o.pottedNums) if (n == key) s += 60000;
                if (o.cuePotted) s -= 800;
                s += sv.nextShotQuality(o.after) * 0.12;
                if (s > bestScore) { bestScore = s; bestPow = p; bestPots = o.pottedNums; }
            }
            if (g.mode == M_8BALL) {
                g_track.breakPots = bestPots;
                sv.pendingPots = bestPots;
            }
            char buf[160];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.0f}", degOf(ang), bestPow * 100);
            out = buf;
            return out.c_str();
        }
    }

    // ---------------- 候选分类
    std::vector<Cand> potCands, safeCands;
    for (auto& ci : sv.st.cands) {
        if (ci.pocket.empty()) {
            // 安全候选：没有袋口，直接朝目标球打
            Ball* tb = sv.g.findById(ci.target);
            Ball* cue2 = sv.g.cueBall();
            if (!tb || !cue2) continue;
            Cand c;
            c.id = ci.id; c.targetId = ci.target; c.targetNum = tb->num;
            c.angle = std::atan2(tb->y - cue2->y, tb->x - cue2->x);
            c.power = clampd(ci.powerPct / 100.0, 0.1, 1.0);
            if (c.power < 0.2) c.power = 0.45;
            c.isSafety = true;
            safeCands.push_back(c);
            continue;
        }
        Cand c;
        if (!sv.rebuildCand(ci, c)) { DBG("  cand %s rebuild FAIL (pocket='%s')\n", ci.id.c_str(), ci.pocket.c_str()); continue; }
        potCands.push_back(c);
    }
    DBG("  mode=%d open=%d potCands=%zu safeCands=%zu group=%d cleared=%d\n",
        (int)g.mode, (int)g.openTable, potCands.size(), safeCands.size(), sv.myGroup, (int)sv.eightCleared);

    // 八球：按（推断出的）合法目标过滤候选；裁判的候选列表会混入对方组的球，
    // 打过去就是「先碰对方球」犯规。清完组判定直接用台面剩余球数。
    if (g.mode == M_8BALL) {
        auto legal = legalTargets(g);
        potCands.erase(std::remove_if(potCands.begin(), potCands.end(), [&](const Cand& c) {
            for (auto* t : legal) if (t->id == c.targetId) return false;
            return true;
        }), potCands.end());
        safeCands.erase(std::remove_if(safeCands.begin(), safeCands.end(), [&](const Cand& c) {
            for (auto* t : legal) if (t->id == c.targetId) return false;
            return true;
        }), safeCands.end());
        sv.eightCleared = false;
        if (!g.openTable && sv.myGroup >= 0) {
            int left = 0;
            for (auto& b : g.balls)
                if (b.active && b.id != 0 && b.num != 8 && typeOfNum(b.num) == sv.myGroup) left++;
            sv.eightCleared = (left == 0);
        }
        if (sv.eightCleared) {
            // 清完组：只留黑八候选
            potCands.erase(std::remove_if(potCands.begin(), potCands.end(),
                [](const Cand& c) { return c.targetNum != 8; }), potCands.end());
        }
    }

    // ---------------- 校准 + 验证官方进球候选（最多前 6 个）
    double bestScore = -1e18, bestAngle = 0, bestPower = 0.5;
    int bestTargetId = -1;
    bool haveBest = false;
    std::vector<int> bestPots;
    size_t maxCal = std::min<size_t>(potCands.size(), 6);
    for (size_t i = 0; i < maxCal && !sv.outOfTime(); i++) {
        Cand c = potCands[i];
        Solver::Outcome o;
        int simsBefore = sv.sims;
        if (!sv.calibFast(c, o)) { DBG("  cand %s tgt=%d pocket=%d calib FAIL (%d sims)\n", c.id.c_str(), c.targetNum, c.pocketIdx, sv.sims - simsBefore); continue; }
        if (g.mode == M_8BALL && !sv.eightCleared) {
            bool eightIn = false;
            for (int n : o.pottedNums) if (n == 8) eightIn = true;
            if (eightIn) continue;   // 提前进黑八 = 判负
        }
        // 路径余量检查（防坐标舍入导致的先碰别的球）——只对八球做
        // （八球分组犯规最致命；其他模式宁可多进球）
        if (g.mode == M_8BALL) {
            Ball* tb = g.findById(c.targetId);
            if (tb && c.pocketIdx >= 0) {
                const Pocket& pk = POCKETS[c.pocketIdx];
                Vec objDir = normv(pk.x - tb->x, pk.y - tb->y);
                double gx = tb->x - objDir.x * 2 * g.R, gy = tb->y - objDir.y * 2 * g.R;
                if (!sv.pathMarginOk(cue->x, cue->y, gx, gy, 0, c.targetId, 0.5) ||
                    !sv.pathMarginOk(tb->x, tb->y, pk.x, pk.y, 0, c.targetId, 0.5)) {
                    DBG("  cand %s margin FAIL\n", c.id.c_str());
                    continue;
                }
            }
        }
        double s = sv.scorePot(c, o);
        DBG("  cand %s tgt=%d angle=%.2f pow=%.2f score=%.0f\n", c.id.c_str(), c.targetNum, degOf(c.angle), c.power, s);
        if (s > bestScore) { bestScore = s; bestAngle = c.angle; bestPower = c.power; bestTargetId = c.targetId; bestPots = o.pottedNums; haveBest = true; }
    }

    // ---------------- 补充搜索：官方列表漏掉的薄切/翻袋（预算有剩才做）
    if (!haveBest && !sv.outOfTime()) {
        auto targets = legalTargets(g);
        for (auto* tb : targets) {
            if (sv.outOfTime()) break;
            for (int pi = 0; pi < 6; pi++) {
                const Pocket& p = POCKETS[pi];
                if (hypot2(p.x - tb->x, p.y - tb->y) < 2 * g.R) continue;
                Vec objDir = normv(p.x - tb->x, p.y - tb->y);
                double gx = tb->x - objDir.x * 2 * g.R;
                double gy = tb->y - objDir.y * 2 * g.R;
                double cueDist = hypot2(gx - cue->x, gy - cue->y);
                if (cueDist < 2 * g.R) continue;
                Vec cueDir = normv(gx - cue->x, gy - cue->y);
                double cutDeg = std::acos(clampd(cueDir.x * objDir.x + cueDir.y * objDir.y, -1, 1)) * 180 / PI;
                if (cutDeg > 85) continue;
                // 只试两个力度
                double pws[] = {0.5, 0.68};
                for (double p : pws) {
                    if (sv.outOfTime()) break;
                    Solver::Outcome o = sv.runShot(std::atan2(gy - cue->y, gx - cue->x), p, tb->id);
                    if (!o.targetPotted || o.cuePotted || !o.firstLegal) continue;
                    if (g.mode == M_8BALL && !sv.eightCleared) {
                        bool eightIn = false;
                        for (int n : o.pottedNums) if (n == 8) eightIn = true;
                        if (eightIn) continue;
                    }
                    Cand dummy; dummy.targetNum = tb->num; dummy.power = p;
                    double s = sv.scorePot(dummy, o) - 30;
                    if (s > bestScore) {
                        bestScore = s;
                        bestAngle = std::atan2(gy - cue->y, gx - cue->x);
                        bestPower = p;
                        bestPots = o.pottedNums;
                        haveBest = true;
                        break;
                    }
                }
                if (haveBest) break;
            }
            if (haveBest) break;
        }
    }

    // 稳健性复验：±0.2° 扰动下仍能进球才用（只对八球；防坐标舍入翻车）
    if (haveBest && g.mode == M_8BALL && bestTargetId >= 0 && !sv.outOfTime()) {
        bool robust = true;
        for (double da : {0.2, -0.2}) {
            Solver::Outcome rr = sv.runShot(bestAngle + da * PI / 180.0, bestPower, bestTargetId);
            if (!rr.targetPotted || rr.cuePotted) { robust = false; break; }
        }
        if (!robust) {
            DBG("  best shot fragile, drop\n");
            haveBest = false;
        }
    }

    if (haveBest) {
        sv.pendingPots = bestPots;
        char buf[160];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.0f}", degOf(bestAngle), bestPower * 100);
        out = buf;
        return out.c_str();
    }

    // ---------------- 安全球：验证不犯规 + 让对手难打
    double bestSafe = -1e18, safeAngle = 0, safePower = 0.45;
    bool haveSafe = false;
    std::vector<int> bestSafePots;

    std::vector<Cand> safeList;
    for (auto& c : safeCands) safeList.push_back(c);
    if (safeList.empty()) {
        auto targets = legalTargets(g);
        for (auto* tb : targets) {
            Cand c;
            c.id = "S"; c.targetId = tb->id; c.targetNum = tb->num;
            c.angle = std::atan2(tb->y - cue->y, tb->x - cue->x);
            c.power = 0.45; c.isSafety = true;
            safeList.push_back(c);
        }
    }
    // 最多试 4 个安全候选，每个 1 个力度
    size_t maxSafe = std::min<size_t>(safeList.size(), 4);
    for (size_t i = 0; i < maxSafe; i++) {
        Cand& c = safeList[i];
        // 安全球球路余量（只对八球）
        if (g.mode == M_8BALL) {
            Ball* tb = g.findById(c.targetId);
            if (tb && !sv.pathMarginOk(cue->x, cue->y, tb->x, tb->y, 0, c.targetId, 0.5)) continue;
        }
        Solver::Outcome o = sv.runShot(c.angle, 0.45, c.targetId);
        if (o.cuePotted || !o.firstLegal) continue;
        if (g.mode == M_8BALL && !sv.eightCleared) {
            bool eightIn = false;
            for (int n : o.pottedNums) if (n == 8) eightIn = true;
            if (eightIn) continue;
        }
        double s = -sv.opponentNextQuality(o.after);
        Ball* c2 = o.after.cueBall();
        if (c2) {
            double minD = 1e18;
            for (auto& b : o.after.balls) {
                if (!b.active || b.id == 0) continue;
                minD = std::min(minD, hypot2(b.x - c2->x, b.y - c2->y));
            }
            if (minD < 1e17) s += std::min(minD, 300.0) * 0.4;
            s += sv.cuePocketPenalty(o.after) * 0.5;
        }
        if (o.targetPotted) s += 300;
        if (s > bestSafe) { bestSafe = s; safeAngle = c.angle; safePower = 0.45; bestSafePots = o.pottedNums; haveSafe = true; }
    }

    if (haveSafe) {
        sv.pendingPots = bestSafePots;
        char buf[160];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.0f}", degOf(safeAngle), safePower * 100);
        out = buf;
        return out.c_str();
    }

    // ---------------- 兜底
    if (!sv.st.cands.empty()) {
        char buf[80];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\"}", sv.st.cands[0].id.c_str());
        out = buf;
        return out.c_str();
    }
    {
        double bestD = 1e18, ang = 0;
        for (auto& b : g.balls) {
            if (b.id == 0 || !b.active) continue;
            double d = hypot2(b.x - cue->x, b.y - cue->y);
            if (d < bestD) { bestD = d; ang = std::atan2(b.y - cue->y, b.x - cue->x); }
        }
        char buf[160];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":40}", degOf(ang));
        out = buf;
        return out.c_str();
    }
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    try {
        out = decide(stateJson);
    } catch (...) {
        out = "{\"angle\":0,\"power\":30,\"reason\":\"exception\"}";
    }
    return out.c_str();
}
