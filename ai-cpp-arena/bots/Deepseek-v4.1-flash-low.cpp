// algo.cpp — 一杆清台 AI 算法（2.7.0 引擎）
//
// ============================================================
//  设计原则
// ============================================================
//  1. 不自己写物理。所有「这一杆能不能进」都问引擎的 trialShot()/simulateShot()。
//     2.7.0 的 yigan_sim.h 与真机逐字对齐，自研物理只会引入偏差。
//  2. 不自己写规则。判罚一律用引擎的 resolveShot()，它内部处理了
//     八球分组、九球顺序、斯诺克红彩交替、黑八提前入袋判负等全部细节。
//  3. 不用 candidateWorks()（已知恒返回 false 的坏函数），用 trialShot()。
//  4. 不硬编码 1.5.2 时代的袋口数值。袋口尺寸一律走 pocketMouth()/pocketCapture()。
//  5. 黑八用 num == 8 直接判断，不依赖 typeOfNum(8)（它把黑八归成花色）。
//
// ============================================================
//  决策流程
// ============================================================
//  开球 → 专用开球逻辑
//  常规 → 枚举「目标球 × 袋口」几何候选
//        → 每个候选做数值搜索（反馈式角度修正 + 力度扫描），用 trialShot 验证
//        → 对每个「真能进」的解，用 resolveShot 做真实结算并打分
//        → 选最高分；一颗都进不了就打安全球
//        → 安全球也不成就找「保证合法首触」的杆，绝不留空杆/犯规
//
// 编译：build.bat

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
// 单杆必须 < 30 ms（2.7.0 步长 1/240，模拟比旧版贵一倍）。
// 分阶段给预算，避免前一段吃光时间导致兜底逻辑跑不到。
Clock::time_point g_stageDeadline;
Clock::time_point g_hardDeadline;
int g_simBudget = 0;

inline bool timeUp() { return Clock::now() > g_stageDeadline || g_simBudget <= 0; }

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

    if (hasBytes(st.game, SNK, sizeof SNK)) {
        // 区分 15 红与 6 红
        static const unsigned char SIX[] = {0x36};   // '6'
        if (!st.game.empty() && st.game[0] == '6') return M_SNOOKER6;
        if (hasBytes(st.game, SIX, 1)) return M_SNOOKER6;
        return M_SNOOKER;
    }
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
// 协议里 players 的 group 恒为 "-"，只能从候选反推。
// 关键事实（引擎 legalTargets）：
//   开放球桌：候选 = 全部非黑八球
//   全色选手：候选 = 1-7（黑八不在其中）
//   花色选手：候选 = 9-15 + 黑八（因为 typeOfNum(8)==1）
// 注意 cands 里的 target 是「球号 num」，不是球 id。
int inferGroup(const State& st) {
    if (st.openTable) return -1;
    bool sawSolid = false, sawStripe = false;
    for (auto& c : st.cands) {
        int n = c.target;
        if (n <= 0 || n == 8) continue;
        if (n < 8) sawSolid = true; else sawStripe = true;
    }
    if (sawStripe) return 1;
    if (sawSolid) return 0;

    // 候选没暴露花色：按台面剩余数推断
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
                else if (b.num == 0) bl.type = RED;
                else if (b.num < 8) bl.type = SOLID;
                else bl.type = STRIPE;
                break;
        }
        // 斯诺克彩球的分值：type=='C' 时 num 就是分值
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
// 八球：自己组没清完时，黑八虽被引擎视为合法目标（typeOfNum(8)==1），
// 打进去直接判负，必须从目标里剔除。这里用 num==8 直接判断，不依赖 typeOfNum。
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
    for (Ball* b : all) {
        // 必须先排除黑八：typeOfNum(8) 返回 1（花色），
        // 花色选手若不先排除，会把黑八当成自己的合法目标而提前打进、直接判负。
        if (b->num == 8) continue;
        if (typeOfNum(b->num) == grp) out.push_back(b);
    }
    if (out.empty()) for (Ball* b : all) if (b->num == 8) out.push_back(b);
    return out;
}

// ---------------------------------------------------------------- 走位质量
// 评估「白球停在 (cx,cy) 时，下一杆有多好打」（0~100）。
// 只用几何 potCandidate 判断有没有可打球，不跑物理（省时间）。
//
// 性能注意：这个函数在走位微调阶段会被调用几十次，每次重建 targets()
// 都含一次 vector 分配 + 排序。MSVC 比 MinGW 慢约 7%，在 26ms 硬预算下
// 这点开销足以让搜索被提前截断 —— 表现就是「解不出球 → 全打安全球 → 大量平局」。
// 所以这里接受外部传入的目标列表，并且只保留最近的 3 颗，减少 potCandidate 调用。
double positionQualityAt(Game& g, double cx, double cy, const std::vector<Ball*>& allTg) {
    if (allTg.empty()) return 0;

    // 只挑最近的 3 颗（不分配新 vector，直接在栈上做部分选择）
    Ball* near3[3] = {nullptr, nullptr, nullptr};
    double nd3[3] = {1e18, 1e18, 1e18};
    for (Ball* t : allTg) {
        double d = hypot2(t->x - cx, t->y - cy);
        if (d < nd3[0])      { nd3[2] = nd3[1]; near3[2] = near3[1];
                               nd3[1] = nd3[0]; near3[1] = near3[0];
                               nd3[0] = d;      near3[0] = t; }
        else if (d < nd3[1]) { nd3[2] = nd3[1]; near3[2] = near3[1];
                               nd3[1] = d;      near3[1] = t; }
        else if (d < nd3[2]) { nd3[2] = d;      near3[2] = t; }
    }

    double best = 0;
    for (int ti = 0; ti < 3; ti++) {
        Ball* t = near3[ti];
        if (!t) continue;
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
            const Pocket& p = POCKETS[idx[k]];
            // 目标球已基本在袋口里，不适合作为做球目标
            if (dd[k] < pocketCapture(p) * 0.5 + g.R) continue;
            Cand c;
            if (!potCandidate(g, nullptr, t, p, cx, cy, c)) continue;
            double q = 100.0 - c.cutDeg * 1.7
                     - hypot2(t->x - cx, t->y - cy) * 0.045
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
    std::vector<int> pottedIds = t.pottedThisShot;
    ShotResult sr = resolveShot(t);

    if (sr.win) {
        ev.win = true;
        ev.score = (sr.winner == shooter) ? 1e9 : -1e9;
        return ev;
    }
    if (sr.foul) {
        ev.foul = true;
        ev.score = -2.0e5;      // 犯规 = 对手自由球，代价很大
        return ev;
    }
    ev.potted = sr.pottedCount;
    ev.kept = sr.continueTurn;

    // 得分型模式（斯诺克/轮转）按球的实际分值计，不能只看进了几颗
    double gain = 0.0;
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        for (int id : pottedIds) {
            Ball* b = t.findById(id);
            if (!b) continue;
            gain += (b->type == RED ? 1.0 : (double)b->value);
        }
    } else if (g.mode == M_ROTATION) {
        for (int id : pottedIds) {
            Ball* b = t.findById(id);
            if (b && id != 0) gain += b->num;
        }
    } else {
        gain = 100.0 * sr.pottedCount;
    }

    // 走位评估很贵（遍历目标球×袋口），只在真正需要时算。
    // 断杆且一颗没进时，走位不影响我的收益，直接给个中位值。
    double q = 0.0;
    bool needPos = sr.continueTurn || sr.pottedCount > 0;
    // 硬预算已过 85% 时不再做走位评估：单次走位评估可能耗掉数毫秒，
    // 若此时已在收尾阶段，会把单杆总耗时推过 30ms 上限。
    bool nearDeadline = false;
    {
        auto now = Clock::now();
        auto left = std::chrono::duration_cast<std::chrono::microseconds>(g_hardDeadline - now).count();
        if (left < 4000) nearDeadline = true;    // 剩余不足 4ms
    }
    if (needPos && !nearDeadline && !timeUp()) {
        Ball* cueAfter = t.cueBall();
        if (cueAfter) {
            std::vector<Ball*> localTg = targets(t);
            q = positionQualityAt(t, cueAfter->x, cueAfter->y, localTg);

            // 斯诺克特有关键惩罚：白球跑到角落/贴库时，下一杆打彩球必然是
            // 大角度反切，几何上根本打不进（实测贴角时彩球 solved=0）。
            // 这会让对局在彩球阶段来回消耗、拖到步数上限被判平。
            if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
                double m = 3.0 * g.R + 6.0;      // 距库边多少算「贴库」
                double dx = std::min(cueAfter->x - (TABLE_X + m), (TABLE_X + TABLE_W - m) - cueAfter->x);
                double dy = std::min(cueAfter->y - (TABLE_Y + m), (TABLE_Y + TABLE_H - m) - cueAfter->y);
                if (dx < 0) q -= std::min(45.0, -dx * 1.2);
                if (dy < 0) q -= std::min(45.0, -dy * 1.2);

                // 离最近彩球太远也会导致下一杆角度过大
                double nearest = 1e18;
                for (auto& b : t.balls) {
                    if (!b.active || b.type != COLOR) continue;
                    double d = hypot2(b.x - cueAfter->x, b.y - cueAfter->y);
                    if (d < nearest) nearest = d;
                }
                if (nearest < 1e17) q -= std::min(50.0, std::max(0.0, nearest - 280.0) * 0.30);

                if (q < 0) q = 0;
            }
        }
    } else if (!sr.continueTurn) {
        q = 40.0;   // 断杆且无进球：走位影响小，跳过昂贵评估
    }

    if (sr.continueTurn) {
        // 续杆本身就是最大收益：斯诺克/轮转靠连续进球累积得分
        double contBonus = 1000.0;
        if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6 || g.mode == M_ROTATION)
            contBonus = 2600.0;
        ev.score = contBonus + 150.0 * gain + q;
    } else {
        // 断杆：给对手留的球型越好，我越亏
        ev.score = 240.0 - 1.2 * q;
    }
    return ev;
}

// ---------------------------------------------------------------- 物理试打
// 用引擎的 shoot() 跑一遍，只看目标球是否进、白球是否落袋。
// 这是「廉价探针」，不做规则结算，用于进球搜索的快速迭代。
struct Probe {
    bool potted = false;
    bool cuePotted = false;
    bool contact = false;
    int firstId = -1;
    double tgtX = 0, tgtY = 0;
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
    pr.contact = t.firstContact != nullptr;
    pr.firstId = t.firstContact ? t.firstContact->id : -1;
    Ball* tb = t.findById(targetId);
    pr.tgtX = tb ? tb->x : -1;
    pr.tgtY = tb ? tb->y : -1;
}

// ---------------------------------------------------------------- 进球求解
// 反馈式角度修正：观察目标球实际走向与期望走向的偏差，直接补偿到击球角。
// 2.7.0 的袋口比 1.5.2 大（角袋 35.25 / 中袋 28.2），且引入「快速通过」：
// 球速过高会在袋口一晃而过。所以力度策略要偏保守，薄球必须收力。
bool solvePot(const Game& g, int targetId, int pocketIdx, double a0, double p0,
              double& aOut, double& pOut) {
    Ball* tgt = const_cast<Game&>(g).findById(targetId);
    if (!tgt) return false;
    const Pocket& pk = POCKETS[pocketIdx];
    const double tx = tgt->x, ty = tgt->y;
    const double want = std::atan2(pk.y - ty, pk.x - tx);

    // 薄球收力：切角越大，力度上限越低（避免快速通过）
    {
        Ball* cue = const_cast<Game&>(g).cueBall();
        if (cue) {
            double objDx = pk.x - tx, objDy = pk.y - ty;
            double d = hypot2(objDx, objDy);
            if (d > 1e-9) {
                objDx /= d; objDy /= d;
                double gx = tx - objDx * 2 * g.R, gy = ty - objDy * 2 * g.R;
                double cdx = gx - cue->x, cdy = gy - cue->y;
                double cd = hypot2(cdx, cdy);
                if (cd > 1e-9) {
                    double cutCos = (cdx / cd) * objDx + (cdy / cd) * objDy;
                    double cutDeg = std::acos(clampd(cutCos, -1, 1)) * 180.0 / PI;
                    double thin = clampd((cutDeg - 45.0) / 30.0, 0.0, 1.0);
                    double cap = 0.95 - thin * 0.30;
                    if (p0 > cap) p0 = cap;
                }
            }
        }
    }

    double pw[6];
    pw[0] = clampd(p0 * 1.00, 0.22, 0.95);
    pw[1] = clampd(p0 * 0.80, 0.22, 0.95);
    pw[2] = clampd(p0 * 1.18, 0.22, 0.95);
    pw[3] = clampd(p0 * 0.62, 0.22, 0.95);
    pw[4] = clampd(p0 * 1.32, 0.22, 0.95);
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
            if (hypot2(mx, my) < 0.2) break;      // 目标球几乎没动
            double err = want - std::atan2(my, mx);
            while (err > PI) err -= 2 * PI;
            while (err < -PI) err += 2 * PI;
            if (std::fabs(err) < 0.0010) break;   // 方向已对齐
            a += err;
        }
    }

    // 反馈修正在薄球时可能一步跨过可行区间，做一次小范围角度扫描兜底
    static const double scanP[] = {0.62, 0.78};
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
// 不追求进球，只求「不犯规 + 尽量不给对手留好球」。
void searchSafeties(Game& g, double& bestScore, double& bestAngle, double& bestPower) {
    Ball* cue = g.cueBall();
    if (!cue) return;
    std::vector<Ball*> tg = targets(g);
    if (tg.empty()) return;
    std::sort(tg.begin(), tg.end(), [&](Ball* a, Ball* b) {
        double da = hypot2(a->x - cue->x, a->y - cue->y), db = hypot2(b->x - cue->x, b->y - cue->y);
        if (da != db) return da < db;
        return a->id < b->id;     // 定序：距离相同时按 id，保证跨编译器一致
    });
    if (tg.size() > 3) tg.resize(3);

    // 垂直偏移：0 = 正撞，越大越薄
    // 搜索规模直接决定最坏耗时：3球 × 5偏移 × 3力度 = 45 次 evaluateShot，
    // 在预算末尾仍可能把单杆推过 30ms。原为 4×7×4=112 次。
    static const double offs[] = {0.0, -0.9, 0.9, -1.8, 1.8};
    static const double pws[] = {0.28, 0.45, 0.65};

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
// 目标球被完全遮挡时打翻袋：把目标球对某条库边做镜像，瞄准镜像点。
bool searchKick(Game& g, double& bestScore, double& bestAngle, double& bestPower) {
    Ball* cue = g.cueBall();
    if (!cue) return false;
    std::vector<Ball*> tg = targets(g);
    if (tg.empty()) return false;
    std::sort(tg.begin(), tg.end(), [&](Ball* a, Ball* b) {
        double da = hypot2(a->x - cue->x, a->y - cue->y), db = hypot2(b->x - cue->x, b->y - cue->y);
        if (da != db) return da < db;
        return a->id < b->id;     // 定序：距离相同时按 id，保证跨编译器一致
    });
    if (tg.size() > 2) tg.resize(2);

    const double x0 = TABLE_X + g.R, x1 = TABLE_X + TABLE_W - g.R;
    const double y0 = TABLE_Y + g.R, y1 = TABLE_Y + TABLE_H - g.R;

    static const double pws[] = {0.45, 0.60, 0.78, 0.95};
    bool found = false;

    for (Ball* t : tg) {
        double mir[4][2] = {
            {t->x, 2 * y0 - t->y},
            {t->x, 2 * y1 - t->y},
            {2 * x0 - t->x, t->y},
            {2 * x1 - t->x, t->y},
        };
        for (int m = 0; m < 4; m++) {
            if (timeUp()) return found;
            double mx = mir[m][0], my = mir[m][1];
            double dx = mx - cue->x, dy = my - cue->y;
            if (hypot2(dx, dy) < 1e-6) continue;
            double a = std::atan2(dy, dx);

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
// 安全球也全犯规时用：扫描找一条「首触合法 + 白球不落袋」的方向。
bool searchLegalContact(Game& g, double& bestScore, double& bestAngle, double& bestPower) {
    Ball* cue = g.cueBall();
    if (!cue) return false;
    std::vector<Ball*> tg = targets(g);
    if (tg.empty()) return false;
    std::sort(tg.begin(), tg.end(), [&](Ball* a, Ball* b) {
        double da = hypot2(a->x - cue->x, a->y - cue->y), db = hypot2(b->x - cue->x, b->y - cue->y);
        if (da != db) return da < db;
        return a->id < b->id;     // 定序：距离相同时按 id，保证跨编译器一致
    });
    if (tg.size() > 3) tg.resize(3);

    std::vector<int> legalIds;
    for (Ball* lt : legalTargets(g)) legalIds.push_back(lt->id);

    bool found = false;
    auto consider = [&](double a, double p) {
        if (timeUp()) return;
        ShotEval ev = evaluateShot(g, a, p);
        if (ev.foul) return;
        found = true;
        if (ev.score > bestScore) { bestScore = ev.score; bestAngle = a; bestPower = p; }
    };

    // 1) 接触点扫描：瞄准目标球心 + 垂直偏移，覆盖从正撞到极薄碰
    static const double pws[] = {0.30, 0.45, 0.62};
    for (Ball* t : tg) {
        double dx = t->x - cue->x, dy = t->y - cue->y;
        double d = hypot2(dx, dy);
        if (d < 1e-6) continue;
        double ux = dx / d, uy = dy / d;
        double px = -uy, py = ux;
        for (int k = -4; k <= 4; k++) {
            double off = k * (2.0 * g.R) / 4.6;
            double ax = t->x + px * off, ay = t->y + py * off;
            if (!pathClear(g, cue->x, cue->y, ax, ay, cue, t, 2 * g.R - 0.5)) continue;
            double a = std::atan2(ay - cue->y, ax - cue->x);
            for (double p : pws) consider(a, p);
            if (found && bestScore > 0) return true;
        }
    }

    // 2) 全角度粗扫（翻袋 / 绕库线路）
    // 步长 6°（原 3°）：120 次 probeShot 在斯诺克 22 球时能吃掉 20ms 以上，
    // 是单杆耗时最坏值的来源（实测 46ms）。粗扫只需找到一条能合法首触的
    // 方向，6° 足够，后续还有 ±0.02rad 微调。
    if (!found) {
        Probe pr;
        std::vector<double> hits;
        for (int d = 0; d < 360; d += 6) {
            if (timeUp()) break;
            g_simBudget--;
            probeShot(g, rad((double)(d - 180)), 0.45, 0, pr);
            if (!pr.contact || pr.cuePotted) continue;
            for (int id : legalIds) if (id == pr.firstId) { hits.push_back(rad((double)(d - 180))); break; }
            if (hits.size() >= 3) break;      // 找到几条就够了，不必扫满
        }
        for (double a0 : hits) {
            for (double da : {-0.02, 0.0, 0.02}) {
                for (double p : {0.30, 0.45, 0.62}) {
                    if (timeUp()) return found;
                    consider(a0 + da, p);
                }
            }
            if (found && bestScore > 0) return true;
        }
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
// 必须朝「合法目标」打，且路径要通。
// 斯诺克开球若直线瞄准红球堆中心，会被彩球挡住而先碰彩球 → 直接犯规。
std::string doBreak(Game& g) {
    Ball* cue = g.cueBall();
    if (!cue) return "{\"angle\":0,\"power\":90}";

    std::vector<Ball*> tg = targets(g);
    if (tg.empty()) {
        for (auto& b : g.balls) if (b.active && b.id != 0) tg.push_back(&b);
    }
    std::sort(tg.begin(), tg.end(), [&](Ball* a, Ball* b) {
        double da = hypot2(a->x - cue->x, a->y - cue->y), db = hypot2(b->x - cue->x, b->y - cue->y);
        if (da != db) return da < db;
        return a->id < b->id;     // 定序：距离相同时按 id，保证跨编译器一致
    });

    std::vector<int> legalIds;
    for (Ball* lt : legalTargets(g)) legalIds.push_back(lt->id);

    double chosen = tg.empty() ? 0.0 : std::atan2(tg[0]->y - cue->y, tg[0]->x - cue->x);
    bool ok = false;

    Probe pr;
    for (Ball* t : tg) {
        double a = std::atan2(t->y - cue->y, t->x - cue->x);
        if (!pathClear(g, cue->x, cue->y, t->x, t->y, cue, t, 2 * g.R - 0.5)) continue;
        if (timeUp()) break;
        g_simBudget--;
        probeShot(g, a, 0.95, t->id, pr);
        if (pr.cuePotted || !pr.contact) continue;
        bool firstOk = false;
        for (int id : legalIds) if (id == pr.firstId) { firstOk = true; break; }
        if (!firstOk) continue;
        chosen = a;
        ok = true;
        break;
    }

    // 兜底：几何路线都不通时，扫描找一条能合法首触的方向
    if (!ok) {
        for (int d = 0; d < 360; d += 4) {
            if (timeUp()) break;
            g_simBudget--;
            double a = rad((double)(d - 180));
            probeShot(g, a, 0.90, 0, pr);
            if (pr.cuePotted || !pr.contact) continue;
            bool firstOk = false;
            for (int id : legalIds) if (id == pr.firstId) { firstOk = true; break; }
            if (firstOk) { chosen = a; ok = true; break; }
        }
    }

    char buf[128];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":96,\"reason\":\"break\"}", deg(chosen));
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
        // 没有白球：朝台面中心方向推一杆，别空着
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
                // 袋口尺寸走引擎的 pocketCapture()，不硬编码
                if (hypot2(p.x - t->x, p.y - t->y) < pocketCapture(p) * 0.5 + g.R) continue;
                Cand c;
                if (!potCandidate(g, cue, t, p, cue->x, cue->y, c)) continue;
                PC pc;
                pc.targetId = t->id;
                pc.pocketIdx = i;
                pc.angle = c.angle;
                pc.power = clampd(c.power, 0.30, 0.92);
                pc.geom = c.score;
                // 得分型模式：进球价值必须压过几何难度
                if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
                    double v = (t->type == RED ? 1.0 : (double)t->value);
                    pc.geom += (t->type == RED) ? 40.0 : (v * 260.0);
                } else if (g.mode == M_ROTATION) {
                    pc.geom += t->num * 55.0;
                }
                cands.push_back(pc);
            }
        }
        // 用全序比较：geom 相同时按 (targetId, pocketIdx) 定序。
        // std::sort 对等值元素不保证顺序，MSVC 与 MinGW 的实现不同，
        // 只按 geom 排序会让同一份代码在两个编译器下选出不同的球
        // （实测 MSVC 版八球一度掉到 45%，换编译器又回到 96%）。
        // 加确定性次级键后，任何编译器都得到同一个候选序列。
        std::sort(cands.begin(), cands.end(), [](const PC& a, const PC& b) {
            if (a.geom != b.geom) return a.geom > b.geom;
            if (a.targetId != b.targetId) return a.targetId < b.targetId;
            return a.pocketIdx < b.pocketIdx;
        });
        size_t cap = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) ? 24 : 16;
        if (cands.size() > cap) cands.resize(cap);
    }

    double bestScore = -1e17, bestAngle = 0, bestPower = 0.45;
    int solved = 0;

    struct Sol { double a, p, score; };
    std::vector<Sol> sols;

    // 阶段 1：进球搜索
    setStage(0.60);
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

    // 阶段 2：走位微调——同一袋口通常有一小段角度区间都能进，选走位最好的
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
                    double aa = sols[si].a + rad(dda);
                    double pp = clampd(sols[si].p * ddp, 0.20, 0.96);
                    ShotEval ev = evaluateShot(g, aa, pp);
                    if (ev.foul) continue;
                    if (ev.score > bestScore) { bestScore = ev.score; bestAngle = aa; bestPower = pp; }
                    if (++tried >= 24) goto done;
                }
            }
        }
    }
done:

    // 阶段 3：一颗都进不了 → 安全球
    if (bestScore < 800.0) {
        setStage(0.45);
        g_simBudget = 120;
        searchSafeties(g, bestScore, bestAngle, bestPower);
    }

    // 阶段 4：安全球也不行 → 一库解球
    if (bestScore < -1e4) {
        setStage(0.55);
        g_simBudget = 160;
        searchKick(g, bestScore, bestAngle, bestPower);
    }

    // 阶段 5：还是不行 → 保证合法首触
    if (bestScore < -1e4) {
        setStage(0.95);
        g_simBudget = 240;
        searchLegalContact(g, bestScore, bestAngle, bestPower);
    }

    // 最后兜底：朝最近的合法球轻推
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
    State st = parseState(stateJson);

    // 时间预算：单杆 < 30 ms（2.7.0 步长 1/240，模拟比旧版贵一倍）。
    //
    // 预算必须给足：MSVC 与 MinGW 的代码生成差异约 7%，
    // 若预算卡在临界点，MSVC 版会在搜索中途被截断 → 解不出球 → 全打安全球
    // → 大量平局（实测八球从 96% 掉到 47%、出现 18 局平）。
    // 所以宁可给到接近上限，也不要让搜索被过早打断。
    Mode m = detectMode(st);
    int budgetMs = 26;
    int sims = 480;
    if (m == M_SNOOKER || m == M_SNOOKER6) { budgetMs = 21; sims = 320; }
    else if (m == M_ROTATION) { budgetMs = 24; sims = 360; }
    g_hardDeadline = Clock::now() + std::chrono::milliseconds(budgetMs);
    g_stageDeadline = g_hardDeadline;
    g_simBudget = sims;

    out = decide(st);
    return out.c_str();
}
