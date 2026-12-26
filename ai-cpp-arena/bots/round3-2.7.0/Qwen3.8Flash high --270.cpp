// algo.cpp — 台球算法：局面重建 + 快速物理复刻 + 候选校准 + 二阶走位 + 自由球处理
//
// 编译：build.bat（自动找 MSVC / MinGW）
// 自测：referee.exe algorithm.dll --games 20 [--vs high]
//
// 核心思路：
//   1. 把 stateJson 重建成 yigan::Game（物理常量与裁判同源）
//   2. 内置零分配快速物理复刻（与 yigan_sim.h 逐步一致），单杆模拟提速 ~10x，
//      每次决策可跑几百次模拟
//   3. 裁判候选按本地 legalTargets 过滤（候选本身可能含非法目标球），
//      八球分组用 DLL 内跨杆 potted 增量跟踪，斯诺克 ballOn 用 target 字段
//   4. 对进球候选做角度/力度数值校准直到真正能进，再用角度微扰测稳健性
//   5. 走位评分：几何一阶 + playShot 结算后真实校准下一杆的二阶验证
//   6. 自由球优先使用候选自带摆放点（cueX/cueY）逐个摆放校准评估
//   7. 无进球机会时打安全球：首触合法、不洗杆，让对手下一杆难打

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <algorithm>

using namespace yigan;

namespace {

// ---------------------------------------------------------------- 时间/预算
using Clock = std::chrono::steady_clock;
Clock::time_point g_t0;
int g_simCount = 0;
int g_simBudget = 500;          // 快速模拟便宜，预算给足（自适应调整）
double g_deadlineMs = 32.0;     // 软超时，真机硬超时 50ms

inline double elapsedMs() {
    return std::chrono::duration<double, std::milli>(Clock::now() - g_t0).count();
}
inline bool outOfTime() { return elapsedMs() > g_deadlineMs || g_simCount >= g_simBudget; }

// 调试：设置环境变量 YIGAN_LOG=路径 时把每杆输入局面写进文件，便于离线分析
void debugLog(const char* json) {
    static const char* p = std::getenv("YIGAN_LOG");
    if (!p || !*p) return;
    FILE* f = std::fopen(p, "a");
    if (!f) return;
    std::fprintf(f, "%s\n", json);
    std::fclose(f);
}
void debugLogDec(const char* dec) {
    static const char* p = std::getenv("YIGAN_LOG");
    if (!p || !*p) return;
    FILE* f = std::fopen(p, "a");
    if (!f) return;
    std::fprintf(f, "DEC %s\n", dec);
    std::fclose(f);
}

// ---------------------------------------------------------------- 模式识别
Mode modeFromName(const std::string& s) {
    if (s.find("八球") != std::string::npos) return M_8BALL;
    if (s.find("九球") != std::string::npos) return M_9BALL;
    if (s.find("十球") != std::string::npos) return M_10BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    if (s.find("斯诺克") != std::string::npos)
        return s.find("6") != std::string::npos ? M_SNOOKER6 : M_SNOOKER;
    return M_8BALL;
}

// ---------------------------------------------------------------- 局面重建
Game buildGame(const State& st, Mode md, double cueX, double cueY, bool setCue) {
    Game g;
    g.mode = md;
    g.R = st.R;
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;

    for (auto& b : st.balls) {
        Ball bb;
        bb.id = b.id; bb.num = b.num; bb.x = b.x; bb.y = b.y;
        bb.vx = bb.vy = 0; bb.active = true;
        switch (b.type) {
            case 'Q': bb.type = CUE;    break;
            case 'E': bb.type = EIGHT;  break;
            case 'T': bb.type = STRIPE; break;
            case 'R': bb.type = RED;    break;
            case 'C': bb.type = COLOR;  bb.value = b.num; break;
            default:  bb.type = SOLID;  break;
        }
        g.balls.push_back(bb);
    }
    Ball* c = nullptr;
    for (auto& b : g.balls) if (b.type == CUE) { c = &b; break; }
    if (!c) {
        Ball cc; cc.id = 0; cc.num = 0; cc.type = CUE; cc.x = cueX; cc.y = cueY;
        g.balls.push_back(cc);
    } else if (setCue) {
        c->x = cueX; c->y = cueY; c->active = true; c->vx = c->vy = 0;
    }

    if (md == M_SNOOKER || md == M_SNOOKER6) {
        std::string t = st.target;   // 斯诺克的 target 字段真实可信
        static const struct { const char* n; int v; } cmap[] = {
            {"yellow", 2}, {"green", 3}, {"brown", 4}, {"blue", 5}, {"pink", 6}, {"black", 7}
        };
        for (auto& cm : cmap)
            if (t == cm.n) { t = std::to_string(cm.v); break; }
        if (t == "red" || t == "color" || t == "last-color") g.ballOn = t;
        else if (!t.empty() && std::isdigit((unsigned char)t[0])) g.ballOn = t;
        else {
            bool reds = false;
            for (auto& b : g.balls) if (b.active && b.type == RED) { reds = true; break; }
            g.ballOn = reds ? "red" : "color";
        }
    }
    return g;
}

// ---------------------------------------------------------------- 快速物理
// 与 yigan_sim.h 的 simulateStep 逐行对应（积分顺序、碰撞、库边、落袋、
// 快速通过），但用定长数组零分配，单杆模拟快约 10 倍。
struct FBall { double x, y, vx, vy; int id; bool active; };

struct FWorld {
    FBall b[24];
    int n = 0;
    double R = 11.2;
};

struct FRes {
    int firstId = -1;
    int potted[24]; int nPotted = 0;
    double cueX = 0, cueY = 0;
    bool cueAlive = false;
};

inline FWorld makeWorld(const Game& g) {
    FWorld w;
    w.R = g.R;
    for (auto& b : g.balls) {
        if (!b.active) continue;
        FBall& f = w.b[w.n++];
        f.x = b.x; f.y = b.y; f.vx = 0; f.vy = 0; f.id = b.id; f.active = true;
    }
    return w;
}

inline FRes fshoot(FWorld& w, double angle, double power) {
    FRes res;
    power = clampd(power, 0.1, 1.0);
    double speed = 230 + power * 1270;
    int ci = -1;
    for (int i = 0; i < w.n; i++) if (w.b[i].id == 0) { ci = i; break; }
    if (ci < 0) return res;
    w.b[ci].vx = std::cos(angle) * speed;
    w.b[ci].vy = std::sin(angle) * speed;

    const double DT = 1.0 / 240.0, FR = 470.0, E = 0.945, REST = 0.79;
    const double minX = TABLE_X, maxX = TABLE_X + TABLE_W;
    const double minY = TABLE_Y, maxY = TABLE_Y + TABLE_H;

    for (int step = 0; step < 5000; step++) {
        bool moving = false;
        for (int i = 0; i < w.n; i++) {
            if (!w.b[i].active) continue;
            double s2 = w.b[i].vx * w.b[i].vx + w.b[i].vy * w.b[i].vy;
            if (s2 > 1.44) { moving = true; break; }
        }
        if (!moving) break;

        // 1) 位移 + 摩擦
        for (int i = 0; i < w.n; i++) {
            if (!w.b[i].active) continue;
            FBall& b = w.b[i];
            b.x += b.vx * DT; b.y += b.vy * DT;
            double sp = std::sqrt(b.vx * b.vx + b.vy * b.vy);
            if (sp > 0) {
                double dec = FR * DT;
                if (sp <= dec) { b.vx = b.vy = 0; }
                else { double ns = (sp - dec) / sp; b.vx *= ns; b.vy *= ns; }
            }
        }
        // 2) 落袋（含快速通过）
        for (int i = 0; i < w.n; i++) {
            if (!w.b[i].active) continue;
            FBall& b = w.b[i];
            int best = 0; double bd = 1e18;
            for (int k = 0; k < 6; k++) {
                double dx = b.x - POCKETS[k].x, dy = b.y - POCKETS[k].y;
                double d2 = dx * dx + dy * dy;
                if (d2 < bd) { bd = d2; best = k; }
            }
            double d = std::sqrt(bd);
            const Pocket& p = POCKETS[best];
            double cap = pocketCapture(p);
            if (d < cap) {
                bool pass = false;
                if (d >= cap * 0.35) {
                    double sp = std::sqrt(b.vx * b.vx + b.vy * b.vy);
                    if (sp >= 1.0) {
                        double dxu = b.vx / sp, dyu = b.vy / sp;
                        double rx = b.x - p.x, ry = b.y - p.y;
                        double proj = rx * dxu + ry * dyu;
                        double perp2 = d * d - proj * proj;
                        if (perp2 < 0) perp2 = 0;
                        double half = std::sqrt(std::max(0.0, cap * cap - perp2));
                        pass = (2.0 * half) / sp <= 0.8;
                    }
                }
                if (!pass) {
                    b.active = false; b.vx = b.vy = 0;
                    res.potted[res.nPotted++] = b.id;
                }
            }
        }
        // 3) 球球碰撞
        for (int i = 0; i < w.n; i++) {
            if (!w.b[i].active) continue;
            for (int j = i + 1; j < w.n; j++) {
                if (!w.b[j].active) continue;
                FBall& a = w.b[i]; FBall& c2 = w.b[j];
                double dx = c2.x - a.x, dy = c2.y - a.y;
                double d = std::sqrt(dx * dx + dy * dy);
                if (d >= 2 * w.R) continue;
                if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
                double nx = dx / d, ny = dy / d;
                double ov = 2 * w.R - d;
                a.x -= nx * ov * 0.5; a.y -= ny * ov * 0.5;
                c2.x += nx * ov * 0.5; c2.y += ny * ov * 0.5;
                double rvx = c2.vx - a.vx, rvy = c2.vy - a.vy;
                double rel = rvx * nx + rvy * ny;
                if (rel < 0) {
                    double imp = -(1 + E) * rel * 0.5;
                    a.vx -= imp * nx; a.vy -= imp * ny;
                    c2.vx += imp * nx; c2.vy += imp * ny;
                    if (res.firstId < 0 && (a.id == 0 || c2.id == 0))
                        res.firstId = (a.id == 0 ? c2.id : a.id);
                }
            }
        }
        // 4) 库边反弹（含逃逸保护）
        for (int i = 0; i < w.n; i++) {
            if (!w.b[i].active) continue;
            FBall& b = w.b[i];
            if (b.x < minX - w.R * 2 || b.x > maxX + w.R * 2 ||
                b.y < minY - w.R * 2 || b.y > maxY + w.R * 2) {
                int best = 0; double bd = 1e18;
                for (int k = 0; k < 6; k++) {
                    double dx = b.x - POCKETS[k].x, dy = b.y - POCKETS[k].y;
                    double d2 = dx * dx + dy * dy;
                    if (d2 < bd) { bd = d2; best = k; }
                }
                if (std::sqrt(bd) < pocketMouth(POCKETS[best]) * 3.2) {
                    b.active = false; b.vx = b.vy = 0;
                    res.potted[res.nPotted++] = b.id;
                    continue;
                }
                b.x = clampd(b.x, minX + w.R, maxX - w.R);
                b.y = clampd(b.y, minY + w.R, maxY - w.R);
                b.vx = b.vy = 0;
                continue;
            }
            if (b.x < minX + w.R)           { b.x = minX + w.R;      b.vx =  std::fabs(b.vx) * REST; }
            if (b.x > maxX - w.R)           { b.x = maxX - w.R;      b.vx = -std::fabs(b.vx) * REST; }
            if (b.y < minY + w.R)           { b.y = minY + w.R;      b.vy =  std::fabs(b.vy) * REST; }
            if (b.y > maxY - w.R)           { b.y = maxY - w.R;      b.vy = -std::fabs(b.vy) * REST; }
        }
    }
    for (int i = 0; i < w.n; i++)
        if (w.b[i].id == 0 && w.b[i].active) {
            res.cueAlive = true; res.cueX = w.b[i].x; res.cueY = w.b[i].y;
        }
    return res;
}

// 把快速模拟结果写回 Game（相当于 playShot 的 shoot 部分）
void applyFRes(Game& g, const FWorld& w, const FRes& r) {
    g.pottedThisShot.clear();
    for (int i = 0; i < r.nPotted; i++) g.pottedThisShot.push_back(r.potted[i]);
    for (auto& b : g.balls) {
        for (int i = 0; i < w.n; i++) {
            if (w.b[i].id != b.id) continue;
            b.x = w.b[i].x; b.y = w.b[i].y; b.vx = b.vy = 0;
            b.active = w.b[i].active;
            break;
        }
    }
    g.firstContact = r.firstId >= 0 ? g.findById(r.firstId) : nullptr;
}

// ---------------------------------------------------------------- 合法目标集
struct LegalSet { int ids[24]; int n = 0; };

LegalSet legalSetOf(Game& g) {
    LegalSet ls;
    auto v = legalTargets(g);
    for (auto* b : v) if (ls.n < 24) ls.ids[ls.n++] = b->id;
    return ls;
}
inline bool inLegal(const LegalSet& ls, int id) {
    if (id < 0) return false;
    for (int i = 0; i < ls.n; i++) if (ls.ids[i] == id) return true;
    return false;
}

// ---------------------------------------------------------------- 模拟原语
// 干净进球：目标进、首触合法、白球不落袋。res 可选返回详情。
bool shotWorks(const FWorld& base, const LegalSet& ls, int targetId,
               double ang, double pow, FRes* res = nullptr) {
    if (g_simCount >= g_simBudget || elapsedMs() > g_deadlineMs) return false;
    g_simCount++;
    FWorld w = base;
    FRes r = fshoot(w, ang, pow);
    bool tp = false;
    for (int i = 0; i < r.nPotted; i++) if (r.potted[i] == targetId) { tp = true; break; }
    if (res) *res = r;
    return tp && r.cueAlive && inLegal(ls, r.firstId);
}

// ---------------------------------------------------------------- 候选校准
bool calibrate(const FWorld& base, const LegalSet& ls, Cand& c, int maxRing = 8) {
    if (shotWorks(base, ls, c.targetId, c.angle, c.power)) return true;
    static const double pows[] = {0.45, 0.55, 0.65, 0.75, 0.35, 0.85, 0.30, 0.90, 0.95};
    const double step = 0.15 * PI / 180.0;
    for (int ring = 1; ring <= maxRing; ring++) {
        if (outOfTime()) return false;
        for (int sign = -1; sign <= 1; sign += 2) {
            double a = c.angle + sign * ring * step;
            if (shotWorks(base, ls, c.targetId, a, c.power)) { c.angle = a; return true; }
            for (double p : pows) {
                if (shotWorks(base, ls, c.targetId, a, p)) { c.angle = a; c.power = p; return true; }
            }
        }
    }
    return false;
}

// 稳健性：角度微扰后仍能进球的次数（0~4）
int robustness(const FWorld& base, const LegalSet& ls, const Cand& c) {
    static const double offs[] = {-0.25, -0.12, 0.12, 0.25};
    int ok = 0;
    for (double o : offs) {
        if (outOfTime()) break;
        if (shotWorks(base, ls, c.targetId, c.angle + o * PI / 180.0, c.power)) ok++;
    }
    return ok;
}

// ---------------------------------------------------------------- 走位评估
// 纯几何评估「白球放在 (cx,cy) 时」最好下一杆的价值，不跑物理（便宜）
double nextGeo(Game& g, double cx, double cy, bool forSelf, int potNum = -1) {
    Game g2 = g;
    Ball* cue = g2.findById(0);
    if (!cue) return 0;
    for (auto& b : g2.balls)
        if (&b != cue && b.active && hypot2(b.x - cx, b.y - cy) < 2 * g2.R + 0.5)
            return -80.0;
    cue->x = cx; cue->y = cy; cue->vx = cue->vy = 0;
    g2.breakShot = false;
    if (!forSelf) g2.current = 1 - g2.current;

    if (g2.mode == M_8BALL && g2.openTable && potNum > 0 && potNum != 8) {
        g2.players[g2.current].group = typeOfNum(potNum);
        g2.players[1 - g2.current].group = 1 - typeOfNum(potNum);
        g2.openTable = false;
    }
    if (g2.mode == M_SNOOKER || g2.mode == M_SNOOKER6)
        g2.ballOn = (g2.ballOn == "red") ? "color" : "red";

    double best = 0;
    int opts = 0;
    auto targets = legalTargets(g2);
    for (auto* t : targets) {
        for (auto& p : POCKETS) {
            if (hypot2(p.x - t->x, p.y - t->y) < 2 * g2.R) continue;
            Cand c;
            if (potCandidate(g2, cue, t, p, cx, cy, c)) {
                opts++;
                best = std::max(best, c.score);
            }
        }
    }
    return best + opts * 28.0;
}

// ---------------------------------------------------------------- 决策辅助
const BallInfo* ballInfo(const State& st, int id) {
    for (auto& b : st.balls) if (b.id == id) return &b;
    return nullptr;
}

int pocketIdxByName(const std::string& name) {
    for (int i = 0; i < 6; i++)
        if (name == POCKETS[i].name) return i;
    return -1;
}

// 由候选信息（含自由球摆放点）重建带几何角度的 Cand；pocket 为空返回 false
bool candFromInfo(const State& st, const CandInfo& ci, double defCX, double defCY, Cand& out) {
    const BallInfo* tb = ballInfo(st, ci.target);
    int pk = pocketIdxByName(ci.pocket);
    if (!tb || pk < 0) return false;
    double cx = (st.inHand) ? ci.cueX : defCX;
    double cy = (st.inHand) ? ci.cueY : defCY;
    if (cx == 0 && cy == 0) { cx = defCX; cy = defCY; }
    Vec od = normv(POCKETS[pk].x - tb->x, POCKETS[pk].y - tb->y);
    double gx = tb->x - od.x * 2 * st.R;
    double gy = tb->y - od.y * 2 * st.R;
    out = Cand();
    out.id = ci.id;
    out.targetId = ci.target;
    out.targetNum = tb->num;
    out.pocketIdx = pk;
    out.angle = std::atan2(gy - cy, gx - cx);
    out.power = clampd(ci.powerPct > 1.5 ? ci.powerPct / 100.0 : ci.powerPct, 0.1, 1.0);
    out.cueX = cx; out.cueY = cy; out.hasCue = true;
    out.cutDeg = ci.cutDeg;
    return true;
}

// ---------------------------------------------------------------- 组合球
// 白球 → 合法首触球 L → 目标球 t → 袋。裁判候选只有直线球，
// 九球/十球/轮转允许借最小号球传进任意球（轮转高分值球、九球直接传 9 制胜），
// 八球可借己方球传己方球。几何生成后用快速物理验证首触与落袋。
std::vector<Cand> comboCandidates(Game& g) {
    std::vector<Cand> out;
    Ball* cue = g.cueBall();
    if (!cue) return out;
    auto firsts = legalTargets(g);
    std::vector<Ball*> all;
    for (auto& b : g.balls) if (b.active && b.id != 0) all.push_back(&b);
    bool eightMode = (g.mode == M_8BALL);

    for (auto* L : firsts) {
        for (auto* t : all) {
            if (t == L) continue;
            if (eightMode) {   // 八球：传击目标也必须是我方合法球
                bool ok = false;
                for (auto* f : firsts) if (f == t) { ok = true; break; }
                if (!ok) continue;
            }
            for (auto& p : POCKETS) {
                if (hypot2(p.x - t->x, p.y - t->y) < 2 * g.R) continue;
                Vec tp = normv(p.x - t->x, p.y - t->y);
                double gtx = t->x - tp.x * 2 * g.R, gty = t->y - tp.y * 2 * g.R;
                Vec ld = normv(gtx - L->x, gty - L->y);
                double distLT = hypot2(gtx - L->x, gty - L->y);
                if (distLT < 2 * g.R) continue;
                double cut = ld.x * tp.x + ld.y * tp.y;
                double cutDeg = std::acos(clampd(cut, -1, 1)) * 180 / PI;
                if (cutDeg > 45) continue;   // 传击要够厚
                double Lcx = L->x - ld.x * 2 * g.R, Lcy = L->y - ld.y * 2 * g.R;
                if (Lcx < TABLE_X + g.R || Lcx > TABLE_X + TABLE_W - g.R ||
                    Lcy < TABLE_Y + g.R || Lcy > TABLE_Y + TABLE_H - g.R) continue;
                double cueDist = hypot2(Lcx - cue->x, Lcy - cue->y);
                if (cueDist < 2 * g.R) continue;
                if (!pathClear(g, cue->x, cue->y, Lcx, Lcy, cue, L, 2 * g.R - 0.5)) continue;
                if (!pathClear(g, L->x, L->y, gtx, gty, L, t, 2 * g.R - 0.5)) continue;
                if (!pathClear(g, t->x, t->y, p.x, p.y, t, L, 2 * g.R - 0.5)) continue;
                Cand c;
                c.targetId = t->id;
                c.targetNum = t->num;
                c.pocketIdx = (int)(&p - POCKETS);
                c.angle = std::atan2(Lcy - cue->y, Lcx - cue->x);
                c.cutDeg = cutDeg;
                c.power = 0.7;
                c.score = 900 - cutDeg * 10 - distLT * 0.2 - cueDist * 0.15;
                out.push_back(c);
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const Cand& a, const Cand& b) {
        return a.score > b.score;
    });
    if (out.size() > 6) out.resize(6);
    return out;
}

// ---------------------------------------------------------------- 开球
const char* doBreak(Game& g, std::string& out) {
    Ball* cue = g.cueBall();
    Ball* apex = nullptr;
    for (auto& b : g.balls) if (b.id != 0 && b.active) { apex = &b; break; }
    double base = apex ? std::atan2(apex->y - cue->y, apex->x - cue->x) : 0;
    FWorld w0 = makeWorld(g);
    LegalSet ls = legalSetOf(g);

    double bestVal = -1e18, bestAng = base, bestPow = 0.95;
    static const double angsN[] = {0, 1.2, -1.2, 2.5, -2.5, 0.5, -0.5};
    const double* angs = angsN;
    int nAng = 7;
    bool snk = false;
    for (int ai = 0; ai < nAng; ai++) {
        if (outOfTime()) break;
        double a = base + angs[ai] * PI / 180.0;
        g_simCount++;
        FWorld w = w0;
        FRes r = fshoot(w, a, 0.95);
        int pots = 0;
        for (int i = 0; i < r.nPotted; i++) {
            Ball* b = g.findById(r.potted[i]);
            if (b && b->num != 8) pots++;
        }
        double val = pots * 350.0;
        if (!r.cueAlive) val -= 1800.0;
        if (!inLegal(ls, r.firstId)) val -= (snk ? 9000.0 : 1200.0);
        if (r.cueAlive) {
            val += 0.25 * nextGeo(g, r.cueX, r.cueY, true);
            val -= std::fabs(r.cueY - (TABLE_Y + TABLE_H / 2)) * 0.15;
        }
        if (val > bestVal) { bestVal = val; bestAng = a; bestPow = 0.95; }
    }
    char buf[128];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":%.0f,\"reason\":\"break\"}",
                  bestAng * 180.0 / PI, bestPow * 100.0);
    out = buf;
    return out.c_str();
}

// ---------------------------------------------------------------- 安全球
struct SafetyPick { bool found = false; double ang = 0, pow = 0.5; std::string useId;
                    bool potRed = false; };

SafetyPick doSafety(Game& g, const State& st, bool inHandNoCue) {
    SafetyPick sp;
    Ball* cue = g.cueBall();
    if (!cue) return sp;
    auto targets = legalTargets(g);
    LegalSet ls = legalSetOf(g);
    FWorld w0 = makeWorld(g);
    double bestVal = -1e18;

    // 自由球且白球未落位：摆放未知，别自创角度，直接用裁判候选 id。
    // 时间闸比总 deadline 早 6ms，保证廉价兜底一定有预算跑
    if (!inHandNoCue)
    for (auto* t : targets) {
        double base = std::atan2(t->y - cue->y, t->x - cue->x);
        static const double angs[] = {0, 1.5, -1.5, 3, -3, 5, -5};
        static const double pows[] = {0.45, 0.65, 0.85};
        for (double oa : angs) {
            for (double p : pows) {
                if (elapsedMs() > g_deadlineMs - 6 || g_simCount >= g_simBudget) break;
                double a = base + oa * PI / 180.0;
                g_simCount++;
                FWorld w = w0;
                FRes r = fshoot(w, a, p);
                if (!inLegal(ls, r.firstId) || !r.cueAlive) continue;
                // 对手下一杆越难越好；白球贴库更好
                double opp = nextGeo(g, r.cueX, r.cueY, false);
                double edge = std::min({r.cueX - TABLE_X, TABLE_X + TABLE_W - r.cueX,
                                         r.cueY - TABLE_Y, TABLE_Y + TABLE_H - r.cueY});
                double val = -opp + (edge < g.R * 2.2 ? 120 : 0);
                if (val > bestVal) {
                    bestVal = val; sp.found = true; sp.ang = a; sp.pow = p;
                    sp.potRed = false;
                    for (int i = 0; i < r.nPotted; i++) {
                        Ball* pb = g.findById(r.potted[i]);
                        if (pb && pb->num == 0 && pb->id != 0) sp.potRed = true;
                    }
                }
            }
            if (elapsedMs() > g_deadlineMs - 6 || g_simCount >= g_simBudget) break;
        }
        if (elapsedMs() > g_deadlineMs - 6 || g_simCount >= g_simBudget) break;
    }

    // 预算耗尽的廉价兜底：逐球直射一杆验证首触，合法即用。
    // 斯诺克不走此路径（v4 实测裁判候选 id 在斯诺克更好）
    bool snkMode = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6);
    if (!sp.found && !snkMode) {
        for (auto* t : targets) {
            if (elapsedMs() > g_deadlineMs - 1) break;
            double a = std::atan2(t->y - cue->y, t->x - cue->x);
            g_simCount++;
            FWorld w = w0;
            FRes r = fshoot(w, a, 0.5);
            if (inLegal(ls, r.firstId) && r.cueAlive) {
                sp.found = true; sp.ang = a; sp.pow = 0.5;
                break;
            }
        }
    }

    // 兜底：用裁判候选 id（v4 实测此路径斯诺克最好）
    if (!sp.found || inHandNoCue) {
        for (auto& ci : st.cands)
            if (ci.pocket.empty()) { sp.found = true; sp.useId = ci.id; break; }
        if (sp.useId.empty())
            for (auto& ci : st.cands) { sp.found = true; sp.useId = ci.id; break; }
        if (!sp.useId.empty()) return sp;
    }

    // 被完全斯诺克时：尝试翻库解球（镜像点瞄准，快速物理验证首触）。
    // 同样跳过斯诺克，保持 v4 行为
    if (!sp.found && !snkMode) {
        const double mx0 = TABLE_X + g.R, mx1 = TABLE_X + TABLE_W - g.R;
        const double my0 = TABLE_Y + g.R, my1 = TABLE_Y + TABLE_H - g.R;
        for (auto* t : targets) {
            if (elapsedMs() > g_deadlineMs - 1) break;
            const double mir[4][2] = {
                {2 * mx0 - t->x, t->y}, {2 * mx1 - t->x, t->y},
                {t->x, 2 * my0 - t->y}, {t->x, 2 * my1 - t->y}
            };
            for (int k = 0; k < 4 && !sp.found; k++) {
                double a = std::atan2(mir[k][1] - cue->y, mir[k][0] - cue->x);
                for (double p : {0.5, 0.75}) {
                    g_simCount++;
                    FWorld w = w0;
                    FRes r = fshoot(w, a, p);
                    if (inLegal(ls, r.firstId) && r.cueAlive) {
                        sp.found = true; sp.ang = a; sp.pow = p;
                        break;
                    }
                    if (elapsedMs() > g_deadlineMs - 1) break;
                }
            }
            if (sp.found) break;
        }
    }

    // 自由球未落位：只能借裁判候选 id（自带摆放点），优先安全球再第一候选。
    // 其余情况不再用 id：裁判安全候选无路径检测，首触犯规率高
    if (inHandNoCue) {
        for (auto& ci : st.cands)
            if (ci.pocket.empty()) { sp.found = true; sp.useId = ci.id; break; }
        if (sp.useId.empty())
            for (auto& ci : st.cands) { sp.found = true; sp.useId = ci.id; break; }
        if (!sp.useId.empty()) return sp;
    }
    if (!sp.found && !targets.empty()) {
        Ball* t = targets[0];
        sp.found = true;
        sp.ang = std::atan2(t->y - cue->y, t->x - cue->x);
        sp.pow = 0.5;
    }
    return sp;
}

// ---------------------------------------------------------------- 主决策
// 跨杆跟踪（DLL 内静态）：八球分组判定
struct Tracker {
    bool inGame = false;
    int group = -1;              // 我方分组：0 全色 / 1 花色 / -1 未知
    std::vector<int> prevPotted;
    bool lastOurPot = false;     // 上一杆我方是否预测进球
    // 斯诺克：target 字段滞后一杆，不可信。用本地状态机推导 ballOn：
    //   红球数减少 + 我上一杆瞄红且预期进球 → 我方进了红 → 这杆打彩
    //   其余情形（脱靶换人/进彩回摆/对手回合）→ 有红打红，无红按最小彩球
    bool snkLastAimRed = false;
    bool snkLastPotExp = false;
    int prevReds = -1;
};
Tracker g_trk;

const char* decide(const char* stateJson, std::string& out) {
    State st = parseState(stateJson);
    Mode md = modeFromName(st.game);
    bool snooker = (md == M_SNOOKER || md == M_SNOOKER6);

    double cueX = st.cue.size() == 2 ? st.cue[0] : TABLE_X + TABLE_W * 0.22;
    double cueY = st.cue.size() == 2 ? st.cue[1] : TABLE_Y + TABLE_H / 2;
    bool haveCue = st.cue.size() == 2;
    Game g = buildGame(st, md, cueX, cueY, haveCue);

    // State 结构不含 players，从原始 JSON 解析双方分数（轮转收官需要）
    {
        JVal root = JParser(st.raw.c_str()).parse();
        const JVal& pl = root["players"];
        if (pl.isArr() && pl.size() >= 2) {
            g.players[0].score = (int)pl[0][1].n();
            g.players[1].score = (int)pl[1][1].n();
        }
    }

    // 八球分组：state 不暴露分组（players 恒 "-"、open 不可靠），
    // 且裁判候选可能包含非法目标。用 DLL 内跨杆跟踪：
    //   开球重置；比较 potted 增量判断上一杆谁进了什么球来锁定分组
    if (md == M_8BALL) {
        if (st.breakShot || !g_trk.inGame) {
            g_trk.inGame = true; g_trk.group = -1;
            g_trk.prevPotted = st.potted;
            g_trk.lastOurPot = false;
        } else {
            std::vector<int> diff;
            for (int n : st.potted)
                if (std::find(g_trk.prevPotted.begin(), g_trk.prevPotted.end(), n)
                    == g_trk.prevPotted.end())
                    diff.push_back(n);
            if (g_trk.group < 0 && !diff.empty()) {
                int t = -1;
                for (int n : diff) if (n != 8) { t = typeOfNum(n); break; }
                if (t >= 0) g_trk.group = g_trk.lastOurPot ? t : 1 - t;
            }
            g_trk.prevPotted = st.potted;
        }
        if (g_trk.group >= 0) {
            g.players[g.current].group = g_trk.group;
            g.players[1 - g.current].group = 1 - g_trk.group;
            g.openTable = false;
        } else {
            g.players[0].group = g.players[1].group = -1;
            g.openTable = true;   // 未分组：任何非黑八都合法
        }
    } else {
        g_trk.inGame = false;
    }

    if (st.breakShot) return doBreak(g, out);

    // ---- 候选来源：裁判给的候选（自由球时自带摆放点 cueX/cueY），
    //      但必须按本地重建的合法目标过滤（裁判候选可能含非法球）
    struct Eval {
        Cand c; double score; bool useId;
    };
    std::vector<Eval> scored;
    std::vector<std::pair<Cand, bool>> cands;   // second = 是否组合球
    bool inHandNoCue = st.inHand && !haveCue;

    for (auto& ci : st.cands) {
        Cand c;
        if (!candFromInfo(st, ci, cueX, cueY, c)) continue;   // pocket 为空 = 安全球
        const BallInfo* tb = ballInfo(st, ci.target);
        double objDist = hypot2(POCKETS[c.pocketIdx].x - tb->x, POCKETS[c.pocketIdx].y - tb->y);
        double cueDist = hypot2(c.cueX - tb->x, c.cueY - tb->y);
        c.score = 1100 - ci.cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
        if (!POCKETS[c.pocketIdx].corner) c.score -= 14;
        cands.push_back({c, false});
    }
    if (st.inHand && haveCue) {
        auto own = buildCandidates(g);
        for (auto& c : own) { c.id.clear(); cands.push_back({c, false}); }
    }
    if (cands.empty())
        for (auto& c : buildCandidates(g)) cands.push_back({c, false});

    // 合法性过滤
    {
        LegalSet ls0 = legalSetOf(g);
        std::vector<std::pair<Cand, bool>> filt;
        for (auto& cb : cands)
            if (inLegal(ls0, cb.first.targetId)) filt.push_back(cb);
        cands.swap(filt);
        if (cands.empty())
            for (auto& c : buildCandidates(g)) cands.push_back({c, false});
    }

    // 组合球候选（传击）：几何生成，后续同样走校准+稳健性验证。
    // 斯诺克禁用：传击目标球型可能与当前 ballOn 冲突，进错球即犯规
    if (!inHandNoCue && !snooker) {
        for (auto& c : comboCandidates(g)) { c.id.clear(); cands.push_back({c, true}); }
    }
    std::sort(cands.begin(), cands.end(),
              [](const std::pair<Cand, bool>& a, const std::pair<Cand, bool>& b) {
                  return a.first.score > b.first.score;
              });

    int tried = 0;

    for (auto& cb : cands) {
        Cand& c = cb.first;
        bool isCombo = cb.second;
        if (c.isSafety || c.isBreak) continue;
        // 给安全球搜索预留预算，避免无球可进时只能盲选裁判候选
        double reserve = snooker ? 0.0 : 5.0;
        if (tried >= 12 || elapsedMs() > g_deadlineMs - reserve ||
            g_simCount > g_simBudget - 60) break;
        tried++;

        // 自由球：把白球摆到该候选的摆放点再校准
        Game gg = g;
        if (c.hasCue && inHandNoCue) {
            Ball* cu = gg.cueBall();
            if (cu) { cu->x = c.cueX; cu->y = c.cueY; cu->vx = cu->vy = 0; }
        }
        FWorld base = makeWorld(gg);
        LegalSet ls = legalSetOf(gg);

        const BallInfo* tb = ballInfo(st, c.targetId);
        bool shootingEight = tb && tb->num == 8;
        int ownLeft = 0;
        if (md == M_8BALL) {
            int grp = g.players[g.current].group;
            if (grp >= 0)
                for (auto& b : gg.balls)
                    if (b.active && b.id != 0 && typeOfNum(b.num) == grp && b.num != 8) ownLeft++;
        }

        if (!calibrate(base, ls, c, isCombo ? 4 : 8)) continue;

        FRes r;
        if (!shotWorks(base, ls, c.targetId, c.angle, c.power, &r)) continue;

        // 黑八事故检查
        bool potted8 = false;
        for (int i = 0; i < r.nPotted; i++) {
            Ball* b = gg.findById(r.potted[i]);
            if (b && b->num == 8) potted8 = true;
        }
        if (md == M_8BALL && potted8 && !shootingEight) continue;   // 提前进黑八=输
        if (md == M_8BALL && shootingEight && ownLeft > 0) continue;
        // 八球：误进对方组的候选直接弃用（送回合甚至判负）
        if (md == M_8BALL && g.players[g.current].group >= 0) {
            bool wrongPot = false;
            for (int i = 0; i < r.nPotted; i++) {
                Ball* b = gg.findById(r.potted[i]);
                if (b && b->id != 0 && b->num != 8 &&
                    typeOfNum(b->num) != g.players[g.current].group) wrongPot = true;
            }
            if (wrongPot) continue;
        }

        int rob = robustness(base, ls, c);

        // ---- 打分
        int nPot = 0;
        std::vector<int> pnums;
        for (int i = 0; i < r.nPotted; i++) {
            Ball* b = gg.findById(r.potted[i]);
            if (!b) continue;
            if (b->id == 0) continue;
            nPot++; pnums.push_back(b->num);
        }
        // 组合球风险高（乱走位/易送机会），基础分低于直线球
        double val = (isCombo ? 430 : 700) + rob * 150 + std::max(0, nPot - 1) * 120;

        if (md == M_9BALL)  { for (int n : pnums) if (n == 9)  val += 60000; }
        if (md == M_10BALL) { for (int n : pnums) if (n == 10) val += 60000; }
        if (md == M_8BALL && shootingEight) val += 60000;           // 合法黑八=赢
        if (md == M_ROTATION) {
            int pts = 0;
            for (int n : pnums) pts += n;
            val += pts * 45;
            if (g.players[g.current].score + pts >= 61) val += 60000;  // 本杆到 61 = 赢
        }
        if (snooker) {
            int pv = tb ? (tb->type == 'R' ? 1 : tb->num) : 1;
            val += pv * 35;
            for (int n : pnums) if (n > 1) val += n * 10;
        }

        // 走位一阶：进球后白球停点对自己下一杆的价值
        int pn = tb ? tb->num : -1;
        val += 0.45 * nextGeo(gg, r.cueX, r.cueY, true, pn);
        // 白球别停在贴球/袋口危险位
        double danger = 0;
        for (int i = 0; i < base.n; i++) {
            if (base.b[i].id == 0 || !base.b[i].active) continue;
            if (hypot2(base.b[i].x - r.cueX, base.b[i].y - r.cueY) < g.R * 1.6) danger += 60;
        }
        for (int i = 0; i < 6; i++)
            if (hypot2(POCKETS[i].x - r.cueX, POCKETS[i].y - r.cueY) <
                pocketCapture(POCKETS[i]) + 2.2 * g.R) { danger += 130; break; }
        val -= danger;

        scored.push_back({c, val, inHandNoCue && !c.id.empty()});

        // 已找到又稳又走位好的杆，提前收工省时间
        if (rob == 4 && val > 1700 && elapsedMs() > 14) break;
    }

    if (!scored.empty()) {
        std::sort(scored.begin(), scored.end(), [](const Eval& a, const Eval& b) {
            return a.score > b.score;
        });

        // ---- 二阶走位验证：真的打完这杆并用 resolveShot 结算，
        //      再校准下一杆。能连续进攻的候选显著加分。
        int refine = (int)scored.size() < 3 ? (int)scored.size() : 3;
        for (int i = 0; i < refine; i++) {
            if (g_simCount > 320 || elapsedMs() > g_deadlineMs - 4) break;
            Game g3 = g;
            if (inHandNoCue && scored[i].c.hasCue) {
                Ball* cu = g3.cueBall();
                if (cu) { cu->x = scored[i].c.cueX; cu->y = scored[i].c.cueY; cu->vx = cu->vy = 0; }
            }
            g_simCount++;
            FWorld w3 = makeWorld(g3);
            FRes r3 = fshoot(w3, scored[i].c.angle, scored[i].c.power);
            applyFRes(g3, w3, r3);
            resolveShot(g3);
            if (g3.over) {
                scored[i].score += (g3.winner == g.current) ? 60000.0 : -60000.0;
                continue;
            }
            if (g3.current != g.current) continue;   // 没连上，不评估
            auto nc = buildCandidates(g3);
            std::sort(nc.begin(), nc.end(), [](const Cand& a, const Cand& b) {
                return a.score > b.score;
            });
            FWorld w4 = makeWorld(g3);
            LegalSet ls4 = legalSetOf(g3);
            int ok2 = 0, tr2 = 0;
            for (auto& n : nc) {
                if (n.isSafety || n.isBreak) continue;
                if (tr2 >= 2 || g_simCount > 450 || elapsedMs() > g_deadlineMs - 2) break;
                tr2++;
                if (calibrate(w4, ls4, n)) ok2++;
            }
            if (ok2 == 2) scored[i].score += 520;
            else if (ok2 == 1) scored[i].score += 240;
            else scored[i].score -= 90;
        }
        std::sort(scored.begin(), scored.end(), [](const Eval& a, const Eval& b) {
            return a.score > b.score;
        });

        const Eval& e = scored[0];
        char buf[160];
        if (e.useId) {
            // 自由球：id 携带摆放点；引擎按几何角打，故只覆盖力度
            std::snprintf(buf, sizeof buf,
                          "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"calc\"}",
                          e.c.id.c_str(), e.c.power * 100.0);
        } else {
            std::snprintf(buf, sizeof buf,
                          "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"calc\"}",
                          e.c.angle * 180.0 / PI, e.c.power * 100.0);
        }
        g_trk.lastOurPot = true;
        if (snooker) {
            const BallInfo* cb = ballInfo(st, e.c.targetId);
            g_trk.snkLastAimRed = cb && cb->type == 'R';
            g_trk.snkLastPotExp = true;
        }
        out = buf;
        return out.c_str();
    }

    // ---- 没有可校准的进球：安全球
    SafetyPick sp = doSafety(g, st, inHandNoCue);
    g_trk.lastOurPot = false;
    if (snooker) {
        // 安全球误进红球同样触发 红→彩 轮转
        g_trk.snkLastPotExp = sp.potRed;
        if (sp.potRed) g_trk.snkLastAimRed = true;
    }
    char buf[160];
    if (!sp.useId.empty()) {
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"reason\":\"safety-id\"}", sp.useId.c_str());
    } else {
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"safety\"}",
                      sp.ang * 180.0 / PI, sp.pow * 100.0);
    }
    out = buf;
    return out.c_str();
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    g_t0 = Clock::now();
    g_simCount = 0;
    debugLog(stateJson);

    // 自适应预算：上一杆若接近超时，收紧；很富余则放宽
    static double lastMs = 0;
    if (lastMs > g_deadlineMs * 0.9 && g_simBudget > 200) g_simBudget -= 40;
    else if (lastMs < g_deadlineMs * 0.4 && g_simBudget < 900) g_simBudget += 20;

    const char* r = decide(stateJson, out);
    debugLogDec(r);
    lastMs = elapsedMs();
    return r;
}
