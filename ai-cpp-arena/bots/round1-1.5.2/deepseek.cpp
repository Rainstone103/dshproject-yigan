// algo.cpp — 一杆清台 C++ 算法
//
// 设计要点
//   1. 用 yigan_engine 精确重建对局状态（球位、模式、分组），与真机一致
//   2. 判罚一律调用引擎自己的 resolveShot()，绝不自己重写规则
//      （引擎里黑八被 typeOfNum 归进花色组，自己重写极易踩坑）
//   3. 进球靠「物理数值搜索」：先用几何鬼球角打一杆，观察目标球实际走向，
//      用方向误差反馈修正击球角，通常 1~2 次迭代即可收敛；
//      再用力度扫描兜底（高力度时单步位移大、碰撞判定粗，命中率明显更低）
//   4. 每杆用 resolveShot 的真判罚结果打分：进球 / 走位 / 留给对手的球型
//   5. 没有可进球时打安全球：不犯规 + 尽量不给对手留好球
//   6. 全程时间预算，超时立即用当前最优解返回（单杆 < 50 ms）
//
// 编译：build.bat（或 g++ -shared -O2 -std=c++17 -o algorithm.dll algo.cpp）

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <chrono>

using namespace yigan;

namespace {

using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------- 时间预算
// 分阶段预算：进球搜索 / 安全球 / 合法击球兜底各自有额度，
// 避免前一段把时间吃光、导致后面的兜底根本没跑。
Clock::time_point g_stageDeadline;
Clock::time_point g_hardDeadline;
int g_simBudget = 0;

inline bool timeUp() { return Clock::now() > g_stageDeadline || g_simBudget <= 0; }
inline bool hardTimeUp() { return Clock::now() > g_hardDeadline; }

// 给下一阶段分配剩余时间的一个比例
inline void setStage(double fracOfRemaining) {
    auto now = Clock::now();
    auto left = std::chrono::duration_cast<std::chrono::microseconds>(g_hardDeadline - now).count();
    if (left < 0) left = 0;
    g_stageDeadline = now + std::chrono::microseconds((long long)(left * fracOfRemaining));
}

inline double deg(double r) { return r * 180.0 / PI; }
inline double rad(double d) { return d * PI / 180.0; }

// ---------------------------------------------------------------- 模式识别
// game 字段是 UTF-8 中文，按字节匹配，避免依赖控制台代码页。
bool hasBytes(const std::string& s, const unsigned char* pat, size_t n) {
    if (s.size() < n) return false;
    return s.find(std::string((const char*)pat, n)) != std::string::npos;
}

Mode detectMode(const State& st) {
    static const unsigned char SNK[] = {0xE6, 0x96, 0xAF, 0xE8, 0xAF, 0xBA, 0xE5, 0x85, 0x8B}; // 斯诺克
    static const unsigned char LUN[] = {0xE8, 0xBD, 0xAE, 0xE8, 0xBD, 0xAC};                     // 轮转
    static const unsigned char SHI[] = {0xE5, 0x8D, 0x81, 0xE7, 0x90, 0x83};                     // 十球
    static const unsigned char JIU[] = {0xE4, 0xB9, 0x9D, 0xE7, 0x90, 0x83};                     // 九球
    static const unsigned char BA[]  = {0xE5, 0x85, 0xAB, 0xE7, 0x90, 0x83};                     // 八球

    if (hasBytes(st.game, SNK, sizeof SNK)) return M_SNOOKER;
    if (hasBytes(st.game, LUN, sizeof LUN)) return M_ROTATION;
    if (hasBytes(st.game, SHI, sizeof SHI)) return M_10BALL;
    if (hasBytes(st.game, JIU, sizeof JIU)) return M_9BALL;
    if (hasBytes(st.game, BA, sizeof BA))   return M_8BALL;

    // 兜底：按球型推断
    bool red = false, color = false, eight = false, ten = false;
    int obj = 0;
    for (auto& b : st.balls) {
        if (b.type == 'R') red = true;
        if (b.type == 'C') color = true;
        if (b.type == 'E') eight = true;
        if (b.num == 10) ten = true;
        if (b.id != 0) obj++;
    }
    if (red || color) return M_SNOOKER;
    if (eight && ten) return M_10BALL;
    if (eight && obj <= 9) return M_9BALL;
    if (eight && st.openTable) return M_8BALL;
    if (obj > 10) return M_ROTATION;
    return M_8BALL;
}

// ---------------------------------------------------------------- 分组推断
// 八球的分组信息协议里没直接给（players 的 group 恒为 "-"），只能从候选目标反推。
// 关键事实（来自引擎 legalTargets）：
//   - 开放球桌 / 未分组：候选 = 全部非黑八球
//   - 全色选手：候选 = 全色球 1-7（黑八不在其中）
//   - 花色选手：候选 = 花色球 9-15 + 黑八（因为 typeOfNum(8)==1）
// 所以：候选里出现 9-15 → 我是花色；只出现 1-7 → 我是全色。
// 注意 cands 里的 target 是「球号 num」，不是球 id。
int inferGroup(const State& st) {
    if (st.openTable) return -1;
    bool sawSolid = false, sawStripe = false;
    for (auto& c : st.cands) {
        int n = c.target;
        if (n <= 0 || n == 8) continue;   // 黑八/红球对判定无信息
        if (n < 8) sawSolid = true; else sawStripe = true;
    }
    if (sawStripe) return 1;
    if (sawSolid) return 0;

    // 候选没暴露花色（例如只剩黑八）：按台面剩余数推断
    int solids = 0, stripes = 0;
    for (auto& b : st.balls) {
        if (b.id == 0 || b.num == 8 || b.num == 0) continue;
        if (b.num < 8) solids++; else stripes++;
    }
    if (solids == 0 && stripes == 0) return -1;
    if (solids == 0) return 0;
    if (stripes == 0) return 1;
    return solids <= stripes ? 0 : 1;
}

// ---------------------------------------------------------------- 状态重建
Game buildGame(const State& st, Mode mode, int myGroup) {
    Game g;
    g.mode = mode;
    g.R = st.R;
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;

    for (auto& b : st.balls) {
        Ball bl;
        bl.id = b.id;
        bl.num = b.num;
        switch (b.type) {
            case 'Q': bl.type = CUE; break;
            case 'S': bl.type = SOLID; break;
            case 'T': bl.type = STRIPE; break;
            case 'E': bl.type = EIGHT; break;
            case 'R': bl.type = RED; break;
            case 'C': bl.type = COLOR; break;
            default:
                if (b.id == 0) bl.type = CUE;
                else if (b.num == 8) bl.type = EIGHT;
                else if (b.num < 8) bl.type = SOLID;
                else bl.type = STRIPE;
                break;
        }
        if (bl.type == COLOR) bl.value = b.num;
        bl.x = b.x;
        bl.y = b.y;
        bl.active = true;
        g.balls.push_back(bl);
    }

    if (mode == M_SNOOKER || mode == M_SNOOKER6) {
        g.ballOn = st.target.empty() ? std::string("red") : st.target;
        int reds = 0;
        for (auto& b : g.balls) if (b.active && b.type == RED) reds++;
        g.redsLeft = reds;
    }

    if (mode == M_8BALL && myGroup >= 0 && !st.openTable) {
        g.players[st.current].group = myGroup;
        g.players[1 - st.current].group = 1 - myGroup;
    }
    return g;
}

// ---------------------------------------------------------------- 目标球筛选
// 八球：自己组还没清完时，黑八虽被引擎视为合法目标，打进去直接判负，
// 必须从目标里剔除。
std::vector<Ball*> targets(Game& g) {
    std::vector<Ball*> out;
    if (g.mode != M_8BALL) return legalTargets(g);

    std::vector<Ball*> all;
    for (auto& b : g.balls) if (b.active && b.id != 0) all.push_back(&b);

    int grp = g.players[g.current].group;
    if (g.openTable || grp < 0) {
        for (Ball* b : all) if (b->num != 8) out.push_back(b);
        if (out.empty()) for (Ball* b : all) if (b->num == 8) out.push_back(b);
        return out;
    }
    for (Ball* b : all) if (b->num != 8 && typeOfNum(b->num) == grp) out.push_back(b);
    if (out.empty()) for (Ball* b : all) if (b->num == 8) out.push_back(b);
    return out;
}

// ---------------------------------------------------------------- 走位质量
// 下一杆最好能有多好打（0~100）
double positionQuality(Game& g) {
    Ball* cue = g.cueBall();
    if (!cue) return 0;
    std::vector<Ball*> tg = targets(g);
    if (tg.empty()) return 0;

    std::sort(tg.begin(), tg.end(), [&](Ball* a, Ball* b) {
        return hypot2(a->x - cue->x, a->y - cue->y) < hypot2(b->x - cue->x, b->y - cue->y);
    });
    if (tg.size() > 4) tg.resize(4);

    double best = 0;
    for (Ball* t : tg) {
        int idx[6];
        double dd[6];
        for (int i = 0; i < 6; i++) {
            idx[i] = i;
            dd[i] = hypot2(POCKETS[i].x - t->x, POCKETS[i].y - t->y);
        }
        for (int i = 0; i < 6; i++)
            for (int j = i + 1; j < 6; j++)
                if (dd[j] < dd[i]) { std::swap(dd[i], dd[j]); std::swap(idx[i], idx[j]); }

        for (int k = 0; k < 3; k++) {
            if (dd[k] < 2 * g.R) continue;
            const Pocket& p = POCKETS[idx[k]];
            Cand c;
            if (!potCandidate(g, cue, t, p, cue->x, cue->y, c)) continue;
            double q = 100.0 - c.cutDeg * 1.7
                     - hypot2(t->x - cue->x, t->y - cue->y) * 0.045
                     - dd[k] * 0.02;
            if (q > best) best = q;
        }
        if (best > 90) break;
    }
    return best;
}

// ---------------------------------------------------------------- 一杆评估
// 判罚完全交给引擎的 resolveShot，保证与真机一致。
struct ShotEval {
    double score = -1e17;
    bool win = false;
    bool foul = false;
    bool kept = false;
    int potted = 0;
};

ShotEval evaluateShot(const Game& g, double angle, double power) {
    ShotEval ev;
    Game t = g;
    t.pottedThisShot.clear();
    t.firstContact = nullptr;
    shoot(t, angle, power);

    int shooter = g.current;
    ShotResult sr = resolveShot(t);

    if (sr.win) {
        ev.win = true;
        ev.score = (sr.winner == shooter) ? 1e9 : -1e9;
        return ev;
    }
    if (sr.foul) {
        ev.foul = true;
        // 犯规代价：对手拿到自由球。仍比「黑八提前入袋」好得多。
        ev.score = -2.0e5;
        return ev;
    }
    ev.potted = sr.pottedCount;
    ev.kept = sr.continueTurn;
    double q = positionQuality(t);
    if (sr.continueTurn) {
        ev.score = 1000.0 + 150.0 * sr.pottedCount + q;
    } else {
        ev.score = 240.0 - 1.2 * q;
    }
    return ev;
}

// ---------------------------------------------------------------- 物理试打
// 只跑物理、不做判罚，用于进球求解的快速迭代。
struct Probe {
    bool potted = false;
    bool cuePotted = false;
    bool contact = false;
    int firstId = -1;
    double tgtX = 0, tgtY = 0;
    int pottedCount = 0;
};

void probeShot(const Game& g, double angle, double power, int targetId, Probe& pr) {
    Game t = g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);
    pr.potted = false;
    pr.cuePotted = false;
    for (int id : t.pottedThisShot) {
        if (id == 0) pr.cuePotted = true;
        else if (id == targetId) pr.potted = true;
    }
    pr.pottedCount = (int)t.pottedThisShot.size();
    pr.contact = t.firstContact != nullptr;
    pr.firstId = t.firstContact ? t.firstContact->id : -1;
    Ball* tb = t.findById(targetId);
    pr.tgtX = tb ? tb->x : -1;
    pr.tgtY = tb ? tb->y : -1;
}

// ---------------------------------------------------------------- 进球求解
// 反馈式角度修正：目标球实际走向与期望走向的偏差，直接补偿到击球角。
// 力度策略：从低往高扫。低力度单步位移小、碰撞判定准，命中率最高；
// 只有当低力度到不了（球没滚够）时才逐步加力。
bool solvePot(const Game& g, int targetId, int pocketIdx, double a0, double p0,
              double& aOut, double& pOut) {
    Ball* tgt = const_cast<Game&>(g).findById(targetId);
    if (!tgt) return false;
    const Pocket& pk = POCKETS[pocketIdx];
    const double tx = tgt->x, ty = tgt->y;
    const double want = std::atan2(pk.y - ty, pk.x - tx);

    // 以几何力度为基准，先试原值，再向两侧铺开（几何力度通常已接近最优）
    double pw[6];
    pw[0] = clampd(p0 * 1.00, 0.22, 0.95);
    pw[1] = clampd(p0 * 0.80, 0.22, 0.95);
    pw[2] = clampd(p0 * 1.20, 0.22, 0.95);
    pw[3] = clampd(p0 * 0.62, 0.22, 0.95);
    pw[4] = clampd(p0 * 1.45, 0.22, 0.95);
    pw[5] = clampd(p0 * 0.45, 0.22, 0.95);

    Probe pr;
    for (int pi = 0; pi < 6; pi++) {
        double p = pw[pi];
        double a = a0;
        for (int it = 0; it < 2; it++) {
            if (timeUp()) return false;
            g_simBudget--;
            probeShot(g, a, p, targetId, pr);
            if (pr.potted && !pr.cuePotted) { aOut = a; pOut = p; return true; }
            if (pr.cuePotted) break;
            if (pr.tgtX < 0) break;
            double mx = pr.tgtX - tx, my = pr.tgtY - ty;
            if (hypot2(mx, my) < 0.2) break;     // 目标球几乎没动
            double err = want - std::atan2(my, mx);
            while (err > PI) err -= 2 * PI;
            while (err < -PI) err += 2 * PI;
            if (std::fabs(err) < 0.0010) break;  // 方向已对齐
            a += err;
        }
    }

    // 反馈修正在「薄球 + 袋口容差窄」时可能一步跨过可行区间，
    // 用一次小范围角度扫描兜底（只扫 ±0.8°，步长 0.2°，共 9 杆，代价可控）。
    static const double scanP[] = {0.70, 0.88};
    for (double p : scanP) {
        for (int k = -4; k <= 4; k++) {
            if (k == 0) continue;
            if (timeUp()) return false;
            g_simBudget--;
            double a = a0 + rad(k * 0.2);
            probeShot(g, a, p, targetId, pr);
            if (pr.potted && !pr.cuePotted) { aOut = a; pOut = p; return true; }
        }
    }
    return false;
}

// ---------------------------------------------------------------- 安全球
void searchSafeties(Game& g, double& bestScore, double& bestAngle, double& bestPower) {
    Ball* cue = g.cueBall();
    if (!cue) return;
    std::vector<Ball*> tg = targets(g);
    if (tg.empty()) return;
    std::sort(tg.begin(), tg.end(), [&](Ball* a, Ball* b) {
        return hypot2(a->x - cue->x, a->y - cue->y) < hypot2(b->x - cue->x, b->y - cue->y);
    });
    if (tg.size() > 4) tg.resize(4);

    static const double offs[] = {0.0, -0.7, 0.7, -1.3, 1.3, -2.0, 2.0};
    static const double pws[] = {0.26, 0.38, 0.52, 0.70};

    for (Ball* t : tg) {
        double base = std::atan2(t->y - cue->y, t->x - cue->x);
        double nx = -std::sin(base), ny = std::cos(base);
        for (double off : offs) {
            double ax = t->x + nx * off * g.R;
            double ay = t->y + ny * off * g.R;
            double a = std::atan2(ay - cue->y, ax - cue->x);
            for (double p : pws) {
                if (timeUp()) return;
                ShotEval ev = evaluateShot(g, a, p);
                if (ev.foul) continue;
                if (ev.score > bestScore) { bestScore = ev.score; bestAngle = a; bestPower = p; }
            }
        }
    }
}

// ---------------------------------------------------------------- 一库解球
// 目标球被完全遮挡时，只能打翻袋（kick shot）。
// 标准做法：把目标球对某一库边做镜像，瞄准镜像点即可让白球撞库后奔向目标球。
// 只搜单库，覆盖绝大多数「贴库死角」局面，代价很低。
bool searchKick(Game& g, double& bestScore, double& bestAngle, double& bestPower) {
    Ball* cue = g.cueBall();
    if (!cue) return false;
    std::vector<Ball*> tg = targets(g);
    if (tg.empty()) return false;
    std::sort(tg.begin(), tg.end(), [&](Ball* a, Ball* b) {
        return hypot2(a->x - cue->x, a->y - cue->y) < hypot2(b->x - cue->x, b->y - cue->y);
    });
    if (tg.size() > 2) tg.resize(2);

    const double x0 = TABLE_X + g.R, x1 = TABLE_X + TABLE_W - g.R;
    const double y0 = TABLE_Y + g.R, y1 = TABLE_Y + TABLE_H - g.R;

    static const double pws[] = {0.45, 0.60, 0.78, 0.95};
    bool found = false;

    for (Ball* t : tg) {
        // 四个库边的镜像点
        double mir[4][2] = {
            {t->x, 2 * y0 - t->y},   // 上库
            {t->x, 2 * y1 - t->y},   // 下库
            {2 * x0 - t->x, t->y},   // 左库
            {2 * x1 - t->x, t->y},   // 右库
        };
        for (int m = 0; m < 4; m++) {
            if (timeUp()) return found;
            double mx = mir[m][0], my = mir[m][1];
            double dx = mx - cue->x, dy = my - cue->y;
            double d = hypot2(dx, dy);
            if (d < 1e-6) continue;
            double a = std::atan2(dy, dx);

            // 求白球到库边的撞击点，检查两段路径是否通畅
            double hitX, hitY;
            if (m == 0)      { double tt = (y0 - cue->y) / dy; hitX = cue->x + dx * tt; hitY = y0; }
            else if (m == 1) { double tt = (y1 - cue->y) / dy; hitX = cue->x + dx * tt; hitY = y1; }
            else if (m == 2) { double tt = (x0 - cue->x) / dx; hitX = x0; hitY = cue->y + dy * tt; }
            else             { double tt = (x1 - cue->x) / dx; hitX = x1; hitY = cue->y + dy * tt; }

            if (hitX < x0 - 1 || hitX > x1 + 1 || hitY < y0 - 1 || hitY > y1 + 1) continue;
            if (!pathClear(g, cue->x, cue->y, hitX, hitY, cue, t, 2 * g.R - 0.5)) continue;
            if (!pathClear(g, hitX, hitY, t->x, t->y, cue, t, 2 * g.R - 0.5)) continue;

            for (double p : pws) {
                if (timeUp()) return found;
                ShotEval ev = evaluateShot(g, a, p);
                if (ev.foul) continue;
                found = true;
                if (ev.score > bestScore) { bestScore = ev.score; bestAngle = a; bestPower = p; }
            }
            if (found && bestScore > 0) return true;
        }
    }
    return found;
}

// ---------------------------------------------------------------- 合法击球兜底
// 安全球也全被判犯规时用（典型情况：目标球被完全挡住 / 贴库死角）。
// 分两步：
//   1) 对最近的合法球做「接触点扫描」：瞄准目标球心 + 垂直偏移（|d| < 2R 都能碰到），
//      覆盖从正撞到极薄碰的全部角度，先用几何 pathClear 粗筛，再模拟确认；
//   2) 仍不行就做 360° 粗扫（找翻袋 / 绕库的线路），模拟确认。
bool searchLegalContact(Game& g, double& bestScore, double& bestAngle, double& bestPower) {
    Ball* cue = g.cueBall();
    if (!cue) return false;
    std::vector<Ball*> tg = targets(g);
    if (tg.empty()) return false;

    std::sort(tg.begin(), tg.end(), [&](Ball* a, Ball* b) {
        return hypot2(a->x - cue->x, a->y - cue->y) < hypot2(b->x - cue->x, b->y - cue->y);
    });
    if (tg.size() > 3) tg.resize(3);

    bool found = false;
    auto consider = [&](double a, double p) {
        if (timeUp()) return;
        ShotEval ev = evaluateShot(g, a, p);
        if (ev.foul) return;
        found = true;
        if (ev.score > bestScore) { bestScore = ev.score; bestAngle = a; bestPower = p; }
    };

    // ---- 1) 接触点扫描
    static const double pws[] = {0.30, 0.45, 0.62};
    for (Ball* t : tg) {
        double dx = t->x - cue->x, dy = t->y - cue->y;
        double d = hypot2(dx, dy);
        if (d < 1e-6) continue;
        double ux = dx / d, uy = dy / d;
        double px = -uy, py = ux;              // 垂直方向
        for (int k = -4; k <= 4; k++) {
            double off = k * (2.0 * g.R) / 4.6;   // |off| < 2R
            double ax = t->x + px * off, ay = t->y + py * off;
            // 粗筛：白球到瞄准点的路要通（否则必定先撞到别的球）
            if (!pathClear(g, cue->x, cue->y, ax, ay, cue, t, 2 * g.R - 0.5)) continue;
            double a = std::atan2(ay - cue->y, ax - cue->x);
            for (double p : pws) consider(a, p);
            if (found && bestScore > 0) return true;
        }
    }
    // ---- 2) 全角度粗扫（翻袋 / 绕库线路）
    // 先用便宜的 probe 找「首触合法」的方向，再用 resolveShot 精评，
    // 避免每个方向都跑一次完整结算。
    if (!found) {
        // 合法首触集合（一次性取出，避免在循环里重复调用 legalTargets）
        std::vector<int> legalIds;
        for (Ball* lt : legalTargets(g)) legalIds.push_back(lt->id);

        std::vector<double> hits;
        Probe pr;
        for (int d = 0; d < 360; d += 3) {
            if (timeUp()) break;
            g_simBudget--;
            probeShot(g, rad((double)d), 0.45, tg[0]->id, pr);
            if (!pr.contact || pr.cuePotted) continue;
            bool ok = false;
            for (int id : legalIds) if (id == pr.firstId) { ok = true; break; }
            if (ok) hits.push_back(rad((double)d));
        }
        // 命中方向附近细化，挑走位最好的
        for (double a0 : hits) {
            for (double da : {-0.02, 0.0, 0.02}) {
                for (double p : {0.30, 0.45, 0.62}) {
                    if (timeUp()) return found;
                    consider(a0 + da, p);
                }
            }
            if (found && bestScore > 0) return true;
        }
        // 极端情况：连合法首触都找不到，就随便打一杆（总比空杆好）
        if (!found && !hits.empty()) {
            bestScore = 100.0;
            bestAngle = hits[0];
            bestPower = 0.45;
            found = true;
        }
    }
    return found;
}

// ---------------------------------------------------------------- 开球
// 朝顶点球打，力度拉满；杆头略微偏一点能让球堆散得更开。
std::string doBreak(Game& g) {
    Ball* cue = g.cueBall();
    Ball* apex = nullptr;
    double bd = 1e18;
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0) continue;
        double d = hypot2(b.x - cue->x, b.y - cue->y);
        if (d < bd) { bd = d; apex = &b; }
    }
    double a = apex ? deg(std::atan2(apex->y - cue->y, apex->x - cue->x)) : 0.0;
    char buf[128];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":97,\"reason\":\"break\"}", a);
    return buf;
}

// ---------------------------------------------------------------- 主决策
std::string decide(const State& st) {
    Mode mode = detectMode(st);
    int myGroup = -1;
    if (mode == M_8BALL && !st.openTable) myGroup = inferGroup(st);
    Game g = buildGame(st, mode, myGroup);

    Ball* cue = g.cueBall();
    if (!cue) {
        // 没有白球：随便朝最近的球推一杆，别空着
        for (auto& b : g.balls) {
            if (!b.active || b.id == 0) continue;
            double a = deg(std::atan2(b.y - (TABLE_Y + TABLE_H / 2), b.x - (TABLE_X + TABLE_W / 2)));
            char buf[96];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":45}", a);
            return buf;
        }
        return "{\"angle\":0,\"power\":45}";
    }

    if (g.breakShot) return doBreak(g);

    // ---- 几何候选（目标球 × 袋口）
    struct PC { int targetId; int pocketIdx; double angle; double power; double geom; };
    std::vector<PC> cands;
    {
        std::vector<Ball*> tg = targets(g);
        for (Ball* t : tg) {
            for (int i = 0; i < 6; i++) {
                const Pocket& p = POCKETS[i];
                if (hypot2(p.x - t->x, p.y - t->y) < 2 * g.R) continue;
                Cand c;
                if (!potCandidate(g, cue, t, p, cue->x, cue->y, c)) continue;
                PC pc;
                pc.targetId = t->id;
                pc.pocketIdx = i;
                pc.angle = c.angle;
                pc.power = clampd(c.power, 0.30, 0.92);
                pc.geom = c.score;
                cands.push_back(pc);
            }
        }
        std::sort(cands.begin(), cands.end(), [](const PC& a, const PC& b) { return a.geom > b.geom; });
        if (cands.size() > 16) cands.resize(16);
    }

    double bestScore = -1e17, bestAngle = 0, bestPower = 0.45;
    int solved = 0;

    // 阶段 1：进球搜索（占总预算 60%）
    setStage(0.60);

    // 先解出几杆能进的球，记录 (角度, 力度, 分数)
    struct Sol { double a, p, score; };
    std::vector<Sol> sols;

    for (size_t i = 0; i < cands.size(); i++) {
        if (timeUp()) break;
        double a, p;
        if (!solvePot(g, cands[i].targetId, cands[i].pocketIdx, cands[i].angle, cands[i].power, a, p))
            continue;
        ShotEval ev = evaluateShot(g, a, p);
        sols.push_back({a, p, ev.score});
        if (ev.score > bestScore) { bestScore = ev.score; bestAngle = a; bestPower = p; }
        if (ev.win) break;
        if (++solved >= 6) break;
    }

    // ---- 走位微调：在能进球的解附近小范围搜索，找「进球 + 下一杆更好打」的组合。
    // 同一个袋口通常有一小段角度区间都能进，选其中走位最好的那个。
    if (!sols.empty() && bestScore < 1e8) {
        setStage(0.55);
        std::sort(sols.begin(), sols.end(), [](const Sol& x, const Sol& y) { return x.score > y.score; });
        static const double da[] = {-0.55, -0.28, 0.0, 0.28, 0.55};
        static const double dp[] = {0.86, 1.0, 1.16};
        int tried = 0;
        for (size_t si = 0; si < sols.size() && si < 2; si++) {
            for (double dda : da) {
                for (double ddp : dp) {
                    if (timeUp()) goto done;
                    ShotEval ev = evaluateShot(g, sols[si].a + rad(dda),
                                               clampd(sols[si].p * ddp, 0.20, 0.96));
                    if (ev.foul) continue;
                    if (ev.score > bestScore) { bestScore = ev.score; bestAngle = sols[si].a + rad(dda); bestPower = clampd(sols[si].p * ddp, 0.20, 0.96); }
                    if (++tried >= 24) goto done;
                }
            }
        }
    }
done:

    // ---- 一颗都进不了：打安全球（占总预算剩余的一半）
    if (bestScore < 800.0) {
        setStage(0.45);
        g_simBudget = 120;
        searchSafeties(g, bestScore, bestAngle, bestPower);
    }

    // ---- 安全球不行：试一库解球（翻袋碰目标球）
    if (bestScore < -1e4) {
        setStage(0.55);
        g_simBudget = 200;
        searchKick(g, bestScore, bestAngle, bestPower);
    }

    // ---- 还是不行：保证合法首触的兜底
    if (bestScore < -1e4) {
        setStage(0.95);
        g_simBudget = 300;
        searchLegalContact(g, bestScore, bestAngle, bestPower);
    }

    // ---- 最后的兜底：朝最近的合法球轻推
    if (bestScore < -1e5) {
        std::vector<Ball*> tg = targets(g);
        if (!tg.empty()) {
            bestAngle = std::atan2(tg[0]->y - cue->y, tg[0]->x - cue->x);
            bestPower = 0.40;
        }
    }

    char buf[160];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":%.1f}",
                  deg(bestAngle), clampd(bestPower * 100.0, 8.0, 100.0));
    return buf;
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    g_hardDeadline = Clock::now() + std::chrono::milliseconds(34);
    g_stageDeadline = g_hardDeadline;
    g_simBudget = 600;

    State st = parseState(stateJson);
    out = decide(st);
    return out.c_str();
}
