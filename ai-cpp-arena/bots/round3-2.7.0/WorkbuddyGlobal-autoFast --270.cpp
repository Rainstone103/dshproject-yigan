// algo.cpp — 一杆清台 · 强 AI 决策器（标准 C++17，仅依赖工作区头文件）
//
// 结构：
//   1) 规则模型（合法目标/八球分组/斯诺克 ballOn/九球最低号），与 yigan_engine.h 对齐
//   2) 物理复核：对候选 (角度,力度) 调用 shoot 并模拟判罚（首触合法、白球不落袋、黑八判负）
//   3) 进球扫描：每个合法目标 x 6 袋，ghost-ball 解析瞄准 + 角度/力度微调
//   4) 走位评分：进球后自己下一杆的几何机会（续杆）与对手机会（防守）加权
//   5) 防守扫描：选一个合法首触、对手机会最小、白球不贴库的杆
//   6) 自由球：多个候选摆点 + 分析；协议无 cueX 字段，最终仍以 angle/power 输出
//   7) 开球：沿顶点球方向扫角度/力度，追求入袋数

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <ctime>

using namespace yigan;

namespace {

// 八球：识别「新的一局」用的记忆。
// 协议里不携带 players 的真实分组（裁判传的是占位符，分组列恒为 0 / "-"），
// 所以只能从「台面已落袋的球」反推分组，再记住我方/对手各自的组。
int gPrevS = 7, gPrevT = 7;     // 上一杆时台面上全色/花色球数
int gPrevCur = -1;              // 上一杆时轮到谁
bool gPrevOpen = true;          // 上一杆时是否开放球桌
int gKnownMyGroup = -1;         // 我方已知分组（0=全色 1=花色 -1=未定）
int gKnownOppGroup = -1;        // 对手已知分组

inline void decodeUtf8(const std::string& in, std::vector<std::string>& out) {
    out.clear();
    for (size_t i = 0; i < in.size();) {
        unsigned char c = (unsigned char)in[i];
        int len = 1;
        if ((c & 0x80) == 0) len = 1;
        else if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > in.size()) break;
        out.push_back(in.substr(i, len));
        i += len;
    }
}

constexpr double PI_D = 3.14159265358979323846;
constexpr double DEG = 180.0 / PI_D;
constexpr double RAD = PI_D / 180.0;

inline double clampD(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }
inline double dist(double x1, double y1, double x2, double y2) { return std::hypot(x2 - x1, y2 - y1); }
double nowMs() {
    static auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// ============================================================ 规则模型
Mode modeOf(const State& st) {
    const std::string& gm = st.game;
    if (gm.find("斯诺克") != std::string::npos || gm.find("红球") != std::string::npos)
        return (gm.find("6") != std::string::npos || gm.find("六") != std::string::npos) ? M_SNOOKER6 : M_SNOOKER;
    if (gm.find("九球") != std::string::npos) return M_9BALL;
    if (gm.find("十球") != std::string::npos) return M_10BALL;
    if (gm.find("轮转") != std::string::npos) return M_ROTATION;
    return M_8BALL;
}

struct BallI { int id = 0, num = 0; char type = 'S'; double x = 0, y = 0; };

struct Scene {
    Mode mode = M_8BALL;
    double R = 11.2;
    int current_ = 0;
    int myGroup = -1;     // 0 = SOLID（1-7）, 1 = STRIPE（9-15）
    int ownPot = 0, oppPot = 0;   // 八球：我/对手已入袋的己组球数
    int ownLeft = 0, oppLeft = 0; // 八球：我/对手组台面剩余数
    bool open8 = false;   // 八球开放球桌
    bool snooker = false;
    bool rotation = false;
    int ballOn = 0;       // 斯诺克：0=红 1=任意彩 2..7=指定彩
    int redsLeft = 0;
    std::vector<BallI> balls;
    std::vector<int> goal;     // 合法目标下标
    std::vector<int> oppGoal;  // 对手合法目标下标
};

// 与引擎 legalTargets 对齐的合法目标
void computeGoals(const Scene& sc, std::vector<int>& goal) {
    goal.clear();
    if (sc.mode == M_9BALL || sc.mode == M_10BALL || sc.mode == M_ROTATION) {
        int bi = -1;
        for (int i = 0; i < (int)sc.balls.size(); i++) {
            if (sc.balls[i].id == 0) continue;
            if (bi < 0 || sc.balls[i].num < sc.balls[bi].num) bi = i;
        }
        if (bi >= 0) goal.push_back(bi);
        return;
    }
    if (sc.mode == M_8BALL) {
        if (sc.open8 || sc.myGroup < 0) {
            for (int i = 0; i < (int)sc.balls.size(); i++)
                if (sc.balls[i].id != 0 && sc.balls[i].num != 8) goal.push_back(i);
            if (goal.empty())
                for (int i = 0; i < (int)sc.balls.size(); i++)
                    if (sc.balls[i].id != 0 && sc.balls[i].num == 8) goal.push_back(i);
            return;
        }
        for (int i = 0; i < (int)sc.balls.size(); i++)
            if (sc.balls[i].id != 0 && sc.balls[i].num != 8 && typeOfNum(sc.balls[i].num) == sc.myGroup)
                goal.push_back(i);
        if (goal.empty())
            for (int i = 0; i < (int)sc.balls.size(); i++)
                if (sc.balls[i].id != 0 && sc.balls[i].num == 8) goal.push_back(i);
        return;
    }
    for (int i = 0; i < (int)sc.balls.size(); i++) {
        if (sc.balls[i].id == 0) continue;
        if (sc.ballOn == 0) { if (sc.balls[i].type == 'R') goal.push_back(i); }
        else if (sc.ballOn == 1) { if (sc.balls[i].type == 'C') goal.push_back(i); }
        else { if (sc.balls[i].type == 'C' && sc.balls[i].num == sc.ballOn) goal.push_back(i); }
    }
}

void computeOppGoals(const Scene& sc, std::vector<int>& goal) {
    goal.clear();
    if (sc.mode == M_9BALL || sc.mode == M_10BALL || sc.mode == M_ROTATION) {
        int bi = -1;
        for (int i = 0; i < (int)sc.balls.size(); i++) {
            if (sc.balls[i].id == 0) continue;
            if (bi < 0 || sc.balls[i].num < sc.balls[bi].num) bi = i;
        }
        if (bi >= 0) goal.push_back(bi);
        return;
    }
    if (sc.mode == M_8BALL) {
        if (sc.open8 || sc.myGroup < 0) {
            for (int i = 0; i < (int)sc.balls.size(); i++)
                if (sc.balls[i].id != 0 && sc.balls[i].num != 8) goal.push_back(i);
            return;
        }
        int og = 1 - sc.myGroup;
        for (int i = 0; i < (int)sc.balls.size(); i++)
            if (sc.balls[i].id != 0 && sc.balls[i].num != 8 && typeOfNum(sc.balls[i].num) == og)
                goal.push_back(i);
        if (goal.empty())
            for (int i = 0; i < (int)sc.balls.size(); i++)
                if (sc.balls[i].id != 0 && sc.balls[i].num == 8) goal.push_back(i);
        return;
    }
    for (int i = 0; i < (int)sc.balls.size(); i++)
        if (sc.balls[i].id != 0 && (sc.balls[i].type == 'R' || sc.balls[i].type == 'C')) goal.push_back(i);
}

void computeOppGoals(const Scene& sc, std::vector<int>& goal);
double geoChance(const Scene& sc, const std::vector<BallI>& balls, const std::vector<int>& goals, double cx, double cy);

Scene makeScene(const State& st) {
    Scene sc;
    sc.mode = modeOf(st);
    sc.R = st.R > 0 ? st.R : 11.2;
    sc.ballOn = 0;
    sc.current_ = st.current;
    sc.snooker = (sc.mode == M_SNOOKER || sc.mode == M_SNOOKER6);
    sc.rotation = (sc.mode == M_ROTATION);
    sc.open8 = (sc.mode == M_8BALL) && (st.openTable || st.breakShot);
    for (const auto& b : st.balls) sc.balls.push_back({b.id, b.num, b.type, b.x, b.y});
    if (sc.mode == M_8BALL) {
        int sLeft = 0, tLeft = 0;
        for (auto& b : sc.balls) {
            if (b.id == 0 || b.num == 8) continue;
            if (b.num >= 1 && b.num <= 7) sLeft++;
            else if (b.num >= 9 && b.num <= 15) tLeft++;
        }
        // ---- 1) 判定：是否新的一局（开球 / 球数回升 / 上一个状态属于上一局）
        bool newGame = false;
        if (st.breakShot) newGame = true;
        if (gPrevCur == -1) newGame = true;
        if (gKnownMyGroup >= 0 && sc.open8 && !st.breakShot) newGame = false; // 本局已开放但记忆未清 -> 不是新局（下面按开放桌处理）
        if (sLeft > gPrevS || tLeft > gPrevT) newGame = true;  // 球数回升，必是新局/换赛
        if (newGame) {
            gKnownMyGroup = -1; gKnownOppGroup = -1;
            gPrevS = sLeft; gPrevT = tLeft; gPrevCur = st.current; gPrevOpen = sc.open8;
        } else {
            int ds = gPrevS - sLeft;   // 上一杆全色入袋数
            int dt = gPrevT - tLeft;   // 上一杆花色入袋数
            int shooter = gPrevCur;    // 上一杆谁打的（0=我）
            bool meShot = (shooter == 0);
            if (ds > 0 || dt > 0) {
                int sg = -1;   // 上一杆入袋球属于哪组
                if (ds > 0 && dt == 0) sg = SOLID;
                else if (dt > 0 && ds == 0) sg = STRIPE;
                else sg = (ds > dt) ? SOLID : ((dt > ds) ? STRIPE : -1);   // 两组进入数相同：无法判定
                if (sg >= 0) {
                    if (gPrevOpen) {
                        // 开放球桌：打者打进的第一颗非 8 球锁定其组 => 打者的组 = sg
                        if (meShot) { gKnownMyGroup = sg; gKnownOppGroup = 1 - sg; }
                        else { gKnownOppGroup = sg; gKnownMyGroup = 1 - sg; }
                    } else {
                        // 已分组：打者打进的是自己组的球（干净的一杆会继续击球）
                        if (meShot) gKnownMyGroup = sg; else gKnownOppGroup = sg;
                    }
                }
            } else if (gPrevOpen == false && sc.open8 == false) {
                // 上一杆没进球也没分组，无信息
            }
            // 若上一杆和我方现在是同一人（没换手）但球数变少，仍是同一局：保持记忆
            gPrevS = sLeft; gPrevT = tLeft; gPrevCur = st.current; gPrevOpen = sc.open8;
        }

        // ---- 2) 决定我方分组
        if (sc.open8) {
            sc.myGroup = -1;           // 开放桌：任意非 8 球为目标
        } else {
            // (a) 已知记忆优先
            int mg = gKnownMyGroup;
            // (b) 数量推断：我方正持杆 => 我组剩余数 <= 对手组剩余数（我进过球 => 更少；换手 => 相等）
            if (mg < 0 && gKnownOppGroup >= 0) mg = 1 - gKnownOppGroup;
            if (mg < 0) {
                if (sLeft < tLeft) mg = SOLID;
                else if (tLeft < sLeft) mg = STRIPE;
            }
            if (mg >= 0) {
                int cont = (mg == SOLID) ? sLeft : tLeft;
                int ocnt = (mg == SOLID) ? tLeft : sLeft;
                if (cont > ocnt + 1) mg = -1;   // 数量与记忆矛盾 -> 丢弃记忆重新推断
            }
            // 守恒校验：对方组的球不可能比我方组多出 7 颗以上……（没有意义，略）
            // 若记忆存在，但对方组颗数 == 7（对方一颗未进）而我方组颗数 == 7 且记忆是「连续失误后的旧记忆」，
            // 数量相等时以「上一杆进球方」的记忆为准。
            if (mg < 0) {
                if (sLeft < tLeft) mg = SOLID;
                else if (tLeft < sLeft) mg = STRIPE;
                else mg = SOLID;   // 平局且无记忆：赌全色（概率 50%）
            }
            sc.myGroup = mg;
            gKnownMyGroup = mg; gKnownOppGroup = 1 - mg;
        }
    }
    if (sc.snooker) {
        for (auto& b : sc.balls) if (b.type == 'R') sc.redsLeft++;
        const std::string& tg = st.target;
        auto has = [&](const char* s) { return tg.find(s) != std::string::npos; };
        if (has("红") || tg == "red") sc.ballOn = 0;
        else if (has("彩") || tg == "color" || tg == "last-color") sc.ballOn = 1;
        else if (has("黄") || tg == "2") sc.ballOn = 2;
        else if (has("绿") || tg == "3") sc.ballOn = 3;
        else if (has("棕") || tg == "4") sc.ballOn = 4;
        else if (has("蓝") || tg == "5") sc.ballOn = 5;
        else if (has("粉") || tg == "6") sc.ballOn = 6;
        else if (has("黑") || tg == "7") sc.ballOn = 7;
        else sc.ballOn = (sc.redsLeft > 0) ? 0 : 1;
        if (sc.ballOn == 0 && sc.redsLeft == 0) sc.ballOn = 1;
    }
    computeGoals(sc, sc.goal);
    computeOppGoals(sc, sc.oppGoal);
    return sc;
}

// ============================================================ 物理模拟
struct ShotOut {
    bool simOk = false;
    int firstId = -1;
    double endX = 0, endY = 0;
    std::vector<int> pottedIds;
    std::vector<BallI> after;
    std::vector<int> pottedNums;
    bool potted8 = false;
    bool pottedKey = false;
};

inline void shootRaw(const Game& base, double angle, double power, ShotOut& o) {
    Game t = base;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);
    o.simOk = true;
    o.firstId = t.firstContact ? t.firstContact->id : -1;
    o.pottedIds = t.pottedThisShot;
    o.after.clear();
    o.pottedNums.clear();
    o.potted8 = false; o.pottedKey = false;
    for (auto& b : t.balls) {
        if (!b.active) continue;
        char ty = 'S';
        switch (b.type) {
            case CUE: ty = 'Q'; break;
            case SOLID: ty = 'S'; break;
            case STRIPE: ty = 'T'; break;
            case EIGHT: ty = 'E'; break;
            case RED: ty = 'R'; break;
            case COLOR: ty = 'C'; break;
        }
        o.after.push_back({b.id, b.num, ty, b.x, b.y});
        if (b.id == 0) { o.endX = b.x; o.endY = b.y; }
    }
    for (int id : o.pottedIds) {
        if (id == 0) continue;
        for (auto& b : t.balls) {
            if (b.id == id) {
                o.pottedNums.push_back(b.num);
                if (b.num == 8) o.potted8 = true;
                if ((b.num == 9 && t.mode == M_9BALL) || (b.num == 10 && t.mode == M_10BALL)) o.pottedKey = true;
                break;
            }
        }
    }
}

struct Verdict {
    bool ok = false;
    bool foul = false;
    bool win = false;
    bool lose = false;
    bool potted = false;
    int pottedCount = 0;
    int pottedPts = 0;
    bool pottedGoal = false;
    int pottedGoalCount = 0;
};

Verdict judgeShot(const Scene& sc, const ShotOut& o) {
    Verdict v;
    if (o.firstId < 0) { v.foul = true; return v; }
    bool firstOk = false;
    for (int gi : sc.goal) if (sc.balls[gi].id == o.firstId) { firstOk = true; break; }
    if (!firstOk) { v.foul = true; return v; }
    for (int id : o.pottedIds) if (id == 0) { v.foul = true; return v; }
    bool cueAlive = false;
    for (auto& b : o.after) if (b.id == 0) cueAlive = true;
    if (!cueAlive) { v.foul = true; return v; }
    v.ok = true;

    bool clearedOwn = (sc.mode == M_8BALL && sc.myGroup >= 0 && !sc.open8);
    if (clearedOwn) {
        int cnt = 0;
        for (auto& b : sc.balls)
            if (b.id != 0 && b.num != 8 && typeOfNum(b.num) == sc.myGroup) cnt++;
        if (cnt > 0) clearedOwn = false;
    }
    if (sc.mode == M_8BALL && o.potted8) {
        if (clearedOwn) v.win = true; else v.lose = true;
    }
    if (o.pottedKey) v.win = true;

    for (int id : o.pottedIds) {
        if (id == 0) continue;
        char ty = 'S'; int num = 0;
        for (auto& b : sc.balls) if (b.id == id) { ty = b.type; num = b.num; break; }
        v.pottedCount++;
        if (sc.snooker) v.pottedPts += (ty == 'R') ? 1 : (num > 0 ? num : 1);
        else if (sc.mode == M_ROTATION) v.pottedPts += num;
        else v.pottedPts += 1;
        for (int gi : sc.goal) if (sc.balls[gi].id == id) { v.pottedGoal = true; v.pottedGoalCount++; break; }
    }
    v.potted = v.pottedCount > 0;
    return v;
}

// 纯几何：给定白球位置 + 目标集合，估算一杆进袋机会分（0..1）
double geoChance(const Scene& sc, const std::vector<BallI>& balls, const std::vector<int>& goals,
                 double cx, double cy) {
    double best = 0;
    const double R = sc.R;
    for (int bi : goals) {
        if (bi < 0 || bi >= (int)balls.size()) continue;
        const BallI& b = balls[bi];
        for (int pi = 0; pi < 6; pi++) {
            const Pocket& pk = POCKETS[pi];
            double d2 = dist(b.x, b.y, pk.x, pk.y);
            if (d2 < 2 * R) continue;
            Vec od = normv(pk.x - b.x, pk.y - b.y);
            double gx = b.x - od.x * 2 * R, gy = b.y - od.y * 2 * R;
            double d1 = dist(cx, cy, gx, gy);
            if (d1 < 2 * R) continue;
            Vec cd = normv(gx - cx, gy - cy);
            double cut = std::acos(clampD(cd.x * od.x + cd.y * od.y, -1, 1)) * DEG;
            if (cut > 82) continue;
            bool blocked = false;
            for (int i = 0; i < (int)balls.size(); i++) {
                if (balls[i].id == 0 || i == bi) continue;
                if (segDist(cx, cy, gx, gy, balls[i].x, balls[i].y) < 2 * R - 1.0) { blocked = true; break; }
                if (segDist(b.x, b.y, pk.x, pk.y, balls[i].x, balls[i].y) < 2 * R - 1.5) { blocked = true; break; }
            }
            if (blocked) continue;
            double chance = clampD(1.0 - cut / 90.0, 0, 1)
                          * clampD(1.0 - d1 / 800.0, 0.10, 1.0)
                          * clampD(1.0 - d2 / 800.0, 0.10, 1.0);
            if (!pk.corner) chance *= 0.85;
            if (chance > best) best = chance;
        }
    }
    return best;
}

// 击球后场景重建（用于走位评估）
Scene buildAfterScene(const Scene& sc, const ShotOut& o, int nextPlayer) {
    Scene ns;
    ns.mode = sc.mode; ns.R = sc.R; ns.current_ = nextPlayer;
    ns.myGroup = sc.myGroup; ns.snooker = sc.snooker; ns.rotation = sc.rotation; ns.open8 = sc.open8;
    ns.redsLeft = 0;
    ns.balls = o.after;
    if (ns.snooker) {
        for (auto& b : o.after) if (b.type == 'R') ns.redsLeft++;
        for (int id : o.pottedIds) {
            if (id == 0) continue;
            for (auto& b : sc.balls) {
                if (b.id == id && b.type == 'C') {
                    ns.balls.push_back({b.id, b.num, 'C', TABLE_X + TABLE_W * 0.75, TABLE_Y + TABLE_H * 0.5});
                    break;
                }
            }
        }
    } else if (ns.mode == M_8BALL && ns.open8) {
        for (int id : o.pottedIds) {
            if (id == 0) continue;
            int num = -1;
            for (auto& b : sc.balls) if (b.id == id) { num = b.num; break; }
            if (num > 0 && num != 8) {
                ns.myGroup = typeOfNum(num);
                ns.open8 = false;
                break;
            }
        }
    }
    computeGoals(ns, ns.goal);
    computeOppGoals(ns, ns.oppGoal);
    return ns;
}

// ============================================================ 决策
struct Action {
    bool valid = false;
    double angle = 0;
    double power = 0.55;
    double score = -1e18;
    std::string reason;
    double cueX = 0, cueY = 0;
    bool isPot = false;
};

Game buildGame(const Scene& sc, double cx, double cy) {
    Game g;
    g.mode = sc.mode;
    g.R = sc.R;
    g.current = 0;
    g.breakShot = false;
    g.openTable = sc.open8;
    if (sc.snooker) {
        g.ballOn = sc.ballOn == 0 ? "red" : (sc.ballOn == 1 ? "color" : std::to_string(sc.ballOn));
        g.redsLeft = sc.redsLeft;
    }
    for (const auto& b : sc.balls) {
        Ball nb;
        nb.id = b.id; nb.num = b.num; nb.x = b.x; nb.y = b.y; nb.active = true;
        switch (b.type) {
            case 'Q': nb.type = CUE; break;
            case 'S': nb.type = SOLID; break;
            case 'T': nb.type = STRIPE; break;
            case 'E': nb.type = EIGHT; break;
            case 'R': nb.type = RED; break;
            case 'C': nb.type = COLOR; break;
            default: nb.type = CUE; break;
        }
        if (sc.snooker && nb.type == COLOR) nb.value = b.num;
        if (b.id == 0) { nb.x = cx; nb.y = cy; }
        g.balls.push_back(nb);
    }
    return g;
}

inline bool inBoundsCue(const Scene& sc, double cx, double cy) {
    const double R = sc.R;
    if (cx < TABLE_X + R || cx > TABLE_X + TABLE_W - R || cy < TABLE_Y + R || cy > TABLE_Y + TABLE_H - R) return false;
    for (const auto& b : sc.balls) {
        if (b.id == 0) continue;
        if (dist(cx, cy, b.x, b.y) < 2 * R + 0.5) return false;
    }
    return true;
}

// ============================================================ 进球扫描
struct PotCand { double score; double ang, pow; int gi; bool win; };

bool findPotAt(const Scene& sc, const Game& base, double cx, double cy, double deadlineMs,
               std::vector<PotCand>& out) {
    out.clear();
    const double R = sc.R;
    // 第一遍：纯几何筛出所有可行 (目标,袋口)，按质量排序（不耗物理时间）
    struct Geo { int gi; int pi; double cut; double d1; double d2; double baseA; double refPow; double q; };
    std::vector<Geo> geos;
    for (int gi : sc.goal) {
        const BallI& tb = sc.balls[gi];
        for (int pi = 0; pi < 6; pi++) {
            const Pocket& pk = POCKETS[pi];
            double d2b = dist(tb.x, tb.y, pk.x, pk.y);
            if (d2b < 2 * R) continue;
            Vec od = normv(pk.x - tb.x, pk.y - tb.y);
            double gx = tb.x - od.x * 2 * R, gy = tb.y - od.y * 2 * R;
            double d1 = dist(cx, cy, gx, gy);
            if (d1 < 2 * R) continue;
            Vec cd = normv(gx - cx, gy - cy);
            double cut = std::acos(clampD(cd.x * od.x + cd.y * od.y, -1, 1)) * DEG;
            if (cut > 84) continue;
            bool blocked = false;
            for (int i = 0; i < (int)sc.balls.size(); i++) {
                if (sc.balls[i].id == 0 || i == gi) continue;
                if (segDist(cx, cy, gx, gy, sc.balls[i].x, sc.balls[i].y) < 2 * R - 1.0) { blocked = true; break; }
                if (segDist(tb.x, tb.y, pk.x, pk.y, sc.balls[i].x, sc.balls[i].y) < 2 * R - 1.5) { blocked = true; break; }
            }
            if (blocked) continue;
            double baseA = std::atan2(gy - cy, gx - cx);
            double refPow = clampD(0.32 + cut / 120.0 + (d1 + d2b) / 1800.0, 0.26, 0.95);
            double q = 1100.0 - cut * 8.5 - d1 * 0.18 - d2b * 0.3 - (pk.corner ? 0 : 14.0);
            if (sc.mode == M_8BALL && tb.num == 8) q += 220.0;
            geos.push_back({gi, pi, cut, d1, d2b, baseA, refPow, q});
        }
    }
    std::sort(geos.begin(), geos.end(), [](const Geo& a, const Geo& b) { return a.q > b.q; });

    // 第二遍：按质量顺序做物理复核（偏移从小到大），命中即停
    static const double offs[] = {0.0, -0.22, 0.22, -0.45, 0.45, -0.75, 0.75, -1.1, 1.1, -1.5, 1.5, -2.0, 2.0};
    static const double pws[] = {1.0, 0.85, 1.15};
    int sims = 0;
    for (size_t k = 0; k < geos.size(); k++) {
        if (nowMs() > deadlineMs) break;
        if (sims > 180) break;
        const Geo& g = geos[k];
        const BallI& tb = sc.balls[g.gi];
        const Pocket& pk = POCKETS[g.pi];
        bool hit = false;
        for (int oi = 0; oi < 13 && !hit; oi++) {
            if (oi > 0 && nowMs() > deadlineMs) break;
            double a = g.baseA + offs[oi] * RAD;
            for (int wi = 0; wi < 3 && !hit; wi++) {
                double p = clampD(g.refPow * pws[wi], 0.16, 1.0);
                ShotOut o;
                shootRaw(base, a, p, o);
                sims++;
                Verdict v = judgeShot(sc, o);
                if (!v.ok || v.foul || v.lose) continue;
                bool targetIn = false;
                for (int id : o.pottedIds) if (id == tb.id) { targetIn = true; break; }
                if (!targetIn && !v.win) continue;
                double s = 300.0 - g.cut * 0.4 + (600.0 - g.d2 * 0.08) * 0.25 - (pk.corner ? 0 : 12.0);
                // 我方组清台进度：八球里「清组」= 最终能打黑八，优先减少我方组剩余
                if (sc.mode == M_8BALL && sc.myGroup >= 0 && !sc.open8) {
                    int ownBefore = 0, ownAfter = 0;
                    for (auto& bb : sc.balls) if (bb.id != 0 && bb.num >= 1 && bb.num <= 15 && bb.num != 8 && typeOfNum(bb.num) == sc.myGroup) ownBefore++;
                    for (auto& bb : o.after) if (bb.id != 0 && bb.num >= 1 && bb.num <= 15 && bb.num != 8 && typeOfNum(bb.num) == sc.myGroup) ownAfter++;
                    if (ownAfter == 0) s += 260.0;
                    else if (ownAfter < ownBefore) s += 60.0;
                }
                if (v.win) s = 1e7;
                if (sc.snooker) s += v.pottedPts * 60.0;
                if (sc.rotation) s += v.pottedPts * 22.0;
                s += (v.pottedCount - 1) * 45.0;
                if (sc.mode == M_8BALL && sc.open8) {
                    s += 120.0;
                    // 开放球桌：优先选「该组剩余球更少」的组定组（更接近清台）
                    int g0 = 0;
                    for (int id : o.pottedIds) {
                        if (id == 0) continue;
                        for (auto& bb : sc.balls) if (bb.id == id && bb.num != 8 && bb.num != 0) { g0 = typeOfNum(bb.num); break; }
                    }
                    int gLeft = 0;
                    for (auto& bb : sc.balls) if (bb.id != 0 && bb.num != 8 && bb.num >= 1 && bb.num <= 15) if (typeOfNum(bb.num) == g0) gLeft++;
                    s += (7 - gLeft) * 18.0;
                }
                s += clampD(std::min({o.endX - TABLE_X, TABLE_X + TABLE_W - o.endX,
                                      o.endY - TABLE_Y, TABLE_Y + TABLE_H - o.endY}), 0, 100) * 0.3;
                if (sc.mode == M_8BALL && !sc.open8 && sc.myGroup >= 0) {
                    // 打自己球时，严禁把黑八碰进袋（否则判负）
                    for (int id : o.pottedIds) {
                        for (auto& bb : sc.balls) if (bb.id == id && bb.num == 8) s = -1e8;
                    }
                }
                out.push_back({s, a, p, g.gi, v.win});
                hit = true;
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const PotCand& a, const PotCand& b) { return a.score > b.score; });
    return !out.empty();
}

// 完整评估：返回最佳着法（含防守）
Action analyzePosition(const Scene& sc, double cx, double cy, double deadlineMs) {
    Action best;
    if (!inBoundsCue(sc, cx, cy)) return best;
    const double R = sc.R;
    Game base = buildGame(sc, cx, cy);

    // ---- 1) 进球 ----
    std::vector<PotCand> pots;
    double potDeadline = std::min(deadlineMs, nowMs() + 0.62 * (deadlineMs - nowMs()));
    findPotAt(sc, base, cx, cy, potDeadline, pots);
    int tried = 0;
    for (auto& pc : pots) {
        if (++tried > 5) break;
        ShotOut o;
        shootRaw(base, pc.ang, pc.pow, o);
        Verdict v = judgeShot(sc, o);
        if (!v.ok || v.lose) continue;
        double s = pc.score;
        if (!v.win) {
            Scene afterSelf = buildAfterScene(sc, o, 0);
            double myNext = geoChance(afterSelf, afterSelf.balls, afterSelf.goal, o.endX, o.endY);
            double opNext = geoChance(afterSelf, afterSelf.balls, afterSelf.oppGoal, o.endX, o.endY);
            s += myNext * 130.0 - opNext * 90.0;
            if (v.potted) s += 120.0;
            double dEdge = std::min({o.endX - TABLE_X, TABLE_X + TABLE_W - o.endX,
                                     o.endY - TABLE_Y, TABLE_Y + TABLE_H - o.endY});
            if (dEdge < 2 * R + 4) s -= 15.0;
        }
        if (s > best.score) {
            best.valid = true; best.score = s; best.angle = pc.ang; best.power = pc.pow;
            best.reason = (v.win) ? "win" : "pot"; best.cueX = cx; best.cueY = cy; best.isPot = true;
        }
    }

    // ---- 2) 防守：只在没有进球（或进球分低）时做，省时间 ----
    if (nowMs() < deadlineMs && !best.valid) {
        double defBudget = deadlineMs;
        for (int gi : sc.goal) {
            if (nowMs() > defBudget) break;
            const BallI& tb = sc.balls[gi];
            double baseA = std::atan2(tb.y - cy, tb.x - cx);
            double d = dist(cx, cy, tb.x, tb.y);
            double baseP = clampD(0.26 + d / 1500.0, 0.22, 0.80);
            for (int di = -3; di <= 3 && nowMs() <= defBudget; di++) {
                double a = baseA + di * 1.4 * RAD;
                for (int wi = 0; wi < 2; wi++) {
                    double p = baseP * (wi == 0 ? 1.0 : 0.72);
                    ShotOut o;
                    shootRaw(base, a, p, o);
                    Verdict v = judgeShot(sc, o);
                    if (!v.ok || v.foul || v.lose) continue;
                    double s = -200.0;
                    if (v.win) s = 1e7;
                    if (v.potted) {
                        if (sc.rotation) s += v.pottedPts * 55.0;
                        else if (sc.snooker) s += v.pottedPts * 45.0;
                        else s += 150.0;
                        if (sc.mode == M_8BALL && sc.open8) s += 80.0;
                    }
                    if (sc.mode == M_8BALL && !sc.open8 && sc.myGroup >= 0) {
                        for (int id : o.pottedIds) {
                            for (auto& bb : sc.balls) if (bb.id == id && bb.num == 8) s = -1e8;
                        }
                    }
                    Scene after = buildAfterScene(sc, o, 1);
                    double oc = geoChance(sc, after.balls, after.oppGoal, o.endX, o.endY);
                    s -= oc * 520.0;
                    // 自己下一杆也要有机会（进攻型防守）
                    double mc = geoChance(after, after.balls, after.goal, o.endX, o.endY);
                    s += mc * 60.0;
                    double dEdge = std::min({o.endX - TABLE_X, TABLE_X + TABLE_W - o.endX,
                                             o.endY - TABLE_Y, TABLE_Y + TABLE_H - o.endY});
                    s += clampD(dEdge, 0, 80) * 0.30;
                    if (s > best.score) {
                        best.valid = true; best.score = s; best.angle = a; best.power = p;
                        best.reason = "safe"; best.cueX = cx; best.cueY = cy; best.isPot = false;
                    }
                }
            }
        }
    }
    return best;
}

// ============================================================ 自由球
struct HandSpot { double x, y, cut, score; };

void collectHandSpots(const Scene& sc, std::vector<HandSpot>& out) {
    out.clear();
    const double R = sc.R;
    for (int gi : sc.goal) {
        const BallI& tb = sc.balls[gi];
        for (int pi = 0; pi < 6; pi++) {
            const Pocket& pk = POCKETS[pi];
            double d2 = dist(tb.x, tb.y, pk.x, pk.y);
            if (d2 < 2 * R) continue;
            Vec od = normv(pk.x - tb.x, pk.y - tb.y);
            double gx = tb.x - od.x * 2 * R, gy = tb.y - od.y * 2 * R;
            for (double back : {2.0 * R + 3.0, 4.0 * R, 7.0 * R, 11.0 * R, 16.0 * R, 23.0 * R, 32.0 * R, 44.0 * R, 60.0 * R, 80.0 * R, 105.0 * R}) {
                double px = gx - od.x * back, py = gy - od.y * back;
                if (!inBoundsCue(sc, px, py)) continue;
                bool blocked = false;
                for (int i = 0; i < (int)sc.balls.size(); i++) {
                    if (sc.balls[i].id == 0 || i == gi) continue;
                    if (segDist(px, py, gx, gy, sc.balls[i].x, sc.balls[i].y) < 2 * R - 0.5) { blocked = true; break; }
                }
                if (blocked) continue;
                double d1 = dist(px, py, gx, gy);
                Vec cd = normv(gx - px, gy - py);
                double cut = std::acos(clampD(cd.x * od.x + cd.y * od.y, -1, 1)) * DEG;
                if (cut > 80) continue;
                double s = 1000.0 - cut * 6.0 - d2 * 0.10 - d1 * 0.06 - (pk.corner ? 0.0 : 14.0);
                out.push_back({px, py, cut, s});
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const HandSpot& a, const HandSpot& b) { return a.score > b.score; });
}

Action decideInHand(const Scene& sc, double budgetMs) {
    Action best;
    if (sc.goal.empty()) return best;
    const double R = sc.R;
    double deadline = nowMs() + budgetMs;
    double margin = R + 1.5;
    double x0 = TABLE_X + margin, x1 = TABLE_X + TABLE_W - margin;
    double y0 = TABLE_Y + margin, y1 = TABLE_Y + TABLE_H - margin;

    std::vector<HandSpot> spots;
    collectHandSpots(sc, spots);
    std::vector<HandSpot> uniq;
    for (auto& s : spots) {
        bool dup = false;
        for (auto& u : uniq) if (dist(s.x, s.y, u.x, u.y) < 4.0) { dup = true; break; }
        if (!dup) uniq.push_back(s);
        if (uniq.size() >= 36) break;
    }
    for (auto& s : uniq) {
        if (nowMs() > deadline) break;
        Action a = analyzePosition(sc, s.x, s.y, std::min(deadline, nowMs() + 8.0));
        if (a.valid && a.score > best.score) {
            best = a;
            best.cueX = s.x; best.cueY = s.y;
            best.reason = a.isPot ? "inhand-pot" : "inhand-safe";
        }
        if (best.valid && best.isPot && best.score >= 500.0 && nowMs() > deadline - 8.0) break;
    }
    if (!best.valid) {
        int nx = 12, ny = 6;
        for (int i = 0; i <= nx; i++) {
            for (int j = 0; j <= ny; j++) {
                double px = x0 + (x1 - x0) * i / nx, py = y0 + (y1 - y0) * j / ny;
                if (!inBoundsCue(sc, px, py)) continue;
                if (nowMs() > deadline) break;
                Action a = analyzePosition(sc, px, py, std::min(deadline, nowMs() + 8.0));
                if (a.valid && a.score > best.score) {
                    best = a; best.cueX = px; best.cueY = py;
                    best.reason = a.isPot ? "inhand-pot" : "inhand-safe";
                }
            }
            if (nowMs() > deadline) break;
        }
    }
    return best;
}

// ============================================================ 开球
Action chooseBreak(const Scene& sc, double budgetMs) {
    Action best;
    const double R = sc.R;
    const BallI* apex = nullptr;
    double minX = 1e18;
    for (auto& b : sc.balls) {
        if (b.id == 0) continue;
        if (!apex || b.x < minX) { minX = b.x; apex = &b; }
    }
    if (!apex) return best;
    double cx = 0, cy = 0;
    for (auto& b : sc.balls) if (b.id == 0) { cx = b.x; cy = b.y; }
    double baseA = std::atan2(apex->y - cy, apex->x - cx);
    Game base = buildGame(sc, cx, cy);
    double deadline = nowMs() + budgetMs;
    for (double d = -2.4; d <= 2.4 + 1e-9; d += 0.4) {
        for (double p = 0.95; p <= 1.0 + 1e-9; p += 0.05) {
            if (nowMs() > deadline) break;
            ShotOut o;
            shootRaw(base, baseA + d * RAD, p, o);
            if (o.firstId < 0) continue;
            bool cuePot = false, eightPot = false;
            for (int id : o.pottedIds) {
                if (id == 0) { cuePot = true; continue; }
                for (auto& bb : sc.balls) if (bb.id == id && bb.num == 8) eightPot = true;
            }
            if (cuePot) continue;
            if (sc.mode == M_8BALL && eightPot) continue;   // 开球碰进黑八会回摆，但会打乱局面，直接排除
            // 开球后不留「小号球贴脸大球」的局面：奖励让 apex 附近球散开、白球离球堆远一点
            double spread = 0.0;
            int nearApex = 0, minNumNear = 99;
            for (auto& b : o.after) {
                if (b.id == 0) continue;
                double dd = dist(b.x, b.y, apex->x, apex->y);
                if (dd < 80.0) { nearApex++; if (b.num < minNumNear) minNumNear = b.num; }
            }
            spread = (double)nearApex;
            double s = (double)o.pottedIds.size() * 400.0 - std::fabs(d) * 10.0 + p * 25.0 - spread * 2.0;
            // 小号球(九球1号/八球1&9)不能被大球堆埋住：最低号离 apex 越远越好
            int lowest = 99;
            for (auto& b : o.after) if (b.id != 0 && b.num < lowest) lowest = b.num;
            {
                // 最低号球到 apex 的散布：越大越好（避免开局被埋）
                for (auto& b : o.after) {
                    if (b.id != 0 && b.num == lowest) {
                        double dd = dist(b.x, b.y, apex->x, apex->y);
                        s += clampD(dd, 0, 120) * 0.35;
                    }
                }
            }
            if (s > best.score) {
                best.valid = true; best.angle = baseA + d * RAD; best.power = p;
                best.score = s; best.reason = "break"; best.cueX = cx; best.cueY = cy;
            }
        }
        if (nowMs() > deadline) break;
    }
    if (!best.valid) { best.valid = true; best.angle = baseA; best.power = 0.95; best.reason = "break-fb"; }
    return best;
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    State st = parseState(stateJson);
    Scene sc = makeScene(st);
    double start = nowMs();

    Action best;
    if (st.breakShot) {
        // 开球候选：扫角度/力度，2~6ms
        best = chooseBreak(sc, 14.0);
    } else if (st.inHand) {
        // 自由球：先按多个摆点探索（若协议将来支持 cueX 也用得上），
        // 但输出协议只有 angle/power，实际白球位置以当前 cue 为准 -> 最后按原位重算
        Action explored = decideInHand(sc, 26.0);
        double cx = 0, cy = 0;
        for (auto& b : sc.balls) if (b.id == 0) { cx = b.x; cy = b.y; break; }
        Action cur = analyzePosition(sc, cx, cy, nowMs() + 12.0);
        if (cur.valid) best = cur;
        else if (explored.valid) best = explored;
    } else {
        double cx = 0, cy = 0;
        for (auto& b : sc.balls) if (b.id == 0) { cx = b.x; cy = b.y; break; }
        best = analyzePosition(sc, cx, cy, start + 40.0);
    }

    if (!best.valid) {
        // 兜底：在目标球方向上扫描，取第一个「合法首触 + 白球不落袋」的杆
        double cx = 0, cy = 0;
        for (auto& b : sc.balls) if (b.id == 0) { cx = b.x; cy = b.y; break; }
        Game base = buildGame(sc, cx, cy);
        static const double offs2[] = {0, 0.5, -0.5, 1.0, -1.0, 1.8, -1.8, 2.8, -2.8, 4.2, -4.2, 6.0, -6.0, 8.5, -8.5, 11.5, -11.5, 15.0, -15.0, 19.0, -19.0, 24.0, -24.0, 30.0};
        struct Cand { double a, p, d; };
        std::vector<Cand> cands;
        for (int gi : sc.goal) {
            const BallI& tb = sc.balls[gi];
            double d = dist(cx, cy, tb.x, tb.y);
            double a0 = std::atan2(tb.y - cy, tb.x - cx);
            double p0 = clampD(0.3 + d / 1400.0, 0.25, 0.85);
            for (int k = 0; k < 24; k++) cands.push_back({a0 + offs2[k] * RAD, p0, d - std::fabs(offs2[k]) * 0.5});
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
        bool found = false;
        int sims = 0;
        for (auto& c : cands) {
            if (nowMs() > start + 47.0 || sims > 150) break;
            for (double p : {c.p, c.p * 0.7, std::min(1.0, c.p * 1.25)}) {
                ShotOut o; shootRaw(base, c.a, p, o);
                sims++;
                Verdict v = judgeShot(sc, o);
                if (v.ok && !v.foul && !v.lose) {
                    best.valid = true; best.angle = c.a; best.power = p; best.reason = "fallback";
                    found = true; break;
                }
            }
            if (found) break;
        }
        if (!found) {
            // 最后手段：朝最近合法目标直打
            const BallI* tp = nullptr; double bd = 1e18;
            for (int gi : sc.goal) {
                const BallI& tb = sc.balls[gi];
                double d = dist(cx, cy, tb.x, tb.y);
                if (d < bd) { bd = d; tp = &tb; }
            }
            best.valid = true;
            best.angle = tp ? std::atan2(tp->y - cy, tp->x - cx) : 0;
            best.power = 0.5; best.reason = "fallback";
        }
    }

    double angDeg = best.angle * DEG;
    while (angDeg > 180.0) angDeg -= 360.0;
    while (angDeg <= -180.0) angDeg += 360.0;
    double powerPct = clampD(best.power * 100.0, 10.0, 100.0);
    char buf[256];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"%s\"}",
                  angDeg, powerPct, best.reason.c_str());
    out = buf;
    return out.c_str();
}
