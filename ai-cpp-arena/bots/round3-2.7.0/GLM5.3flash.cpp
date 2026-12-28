// algo.cpp — 一杆清台 AI 算法
//
// 策略概要:
//   1. 从局面 JSON 重建本地 Game(与引擎同款物理),一切决策先在本地模拟验证。
//   2. 不信任候选:自己按 legalTargets×6 袋生成几何候选,再用数值搜索
//      (幽灵球角 + 物理推导力度)校准到真实能进,模拟验证后才出手。
//   3. 合法目标从 cands 推断(引擎只为合法目标生成候选),因此对任意模式
//      (八球/九球/十球/轮转/斯诺克/六球/三球…)都能自适应。
//   4. 进球后按「白球落点对下一杆的几何可用度」评分,附带走位。
//   5. 没有可进球时打经过验证的安全球;八球开放球桌时优先拿全色组。
//   6. 自由球:cue 存在时全参数校准;cue 为 null 时按候选摆位做力度搜索,
//      通过 {"id","power"} 输出。
//   7. 单次决策硬预算 < 45 ms。

#include "player_api.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace yigan;

namespace {

// ============================================================ 时间预算
std::chrono::steady_clock::time_point g_t0;
void tic() { g_t0 = std::chrono::steady_clock::now(); }
double elMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now() - g_t0).count();
}
constexpr double HARD_BUDGET_MS = 44.0;

// ============================================================ 小工具
BallType toBType(char c) {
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
bool isSolidNum(int n) { return n >= 1 && n <= 7; }
bool isStripeNum(int n) { return n >= 9 && n <= 15; }
// 引擎口径:typeOfNum(8)=1(黑八计入花色组),复刻同款用于胜负判定
int engineGroupOfNum(int n) { return n < 8 ? 0 : 1; }

double deg(double rad) { return rad * 180.0 / PI; }
double rad(double d) { return d * PI / 180.0; }

// ============================================================ 模拟
struct PottedB { int id, num; BallType type; };
struct SimOut {
    bool hasFirst = false;
    int firstId = -1;
    bool cuePotted = false, cueOn = false;
    double cueX = 0, cueY = 0;
    std::vector<PottedB> potted;  // 按落袋顺序
};

SimOut simShot(const Game& g, double angle, double power, Game* post = nullptr) {
    Game t = g;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    shoot(t, angle, power);
    SimOut o;
    if (t.firstContact) { o.hasFirst = true; o.firstId = t.firstContact->id; }
    for (int id : t.pottedThisShot) {
        if (id == 0) { o.cuePotted = true; continue; }
        Ball* b = t.findById(id);
        if (b) o.potted.push_back({id, b->num, b->type});
    }
    Ball* c = t.findById(0);
    if (c && c->active) { o.cueOn = true; o.cueX = c->x; o.cueY = c->y; }
    if (post) *post = t;
    return o;
}

// ============================================================ 局面上下文
struct Ctx {
    Game g;                    // 重建的对局(current=0 即我方)
    bool is8 = false;          // 八球类(台面有黑八)
    bool seq = false;          // 顺序模式(必须先碰最小号)
    int keyBall = 0;           // 9/10 = 打进即胜;0 = 无
    bool rotation = false;     // 轮转追分(计分制)
    bool snooker = false;      // 斯诺克类
    bool openTable = false;    // 八球:开放
    int myGroup = -1;          // 八球:0 全色 / 1 花色 / -1 未定
    int preLowest = 99;        // 顺序模式:击球前最小号
    bool snookerRedOn = false;
    std::string ballOn;        // 斯诺克
    bool haveCue = false;
    double cueX = 0, cueY = 0;
    bool inHand = false;
    bool breakShot = false;
    double R = 11.2;
    std::vector<int> legalIds; // 合法首触球 id(从 cands 推断 + 兜底)
    int preMyGroupCount = 0;   // 八球:我组口径(含 8 若 group1)击球前计数
};

// 引擎口径的我组在台计数(含黑八当 myGroup==1)
int engineGroupCount(const Game& g, int group) {
    int n = 0;
    for (auto& b : g.balls)
        if (b.active && b.id != 0 && engineGroupOfNum(b.num) == group) n++;
    return n;
}

// 从候选推断合法目标 id 集
// 注意:cands 的 target 字段是「球号 num」不是球 id!
// 斯诺克红球 num=0(id=1..N),八球/九球等 num 唯一。
void inferLegal(Ctx& c, const State& st) {
    std::vector<int> ids;
    auto addByNum = [&](int num) {
        for (auto& b : st.balls) {
            if (b.id == 0) continue;
            if (b.num != num) continue;
            bool dup = false;
            for (int v : ids) if (v == b.id) { dup = true; break; }
            if (!dup) ids.push_back(b.id);
        }
    };
    for (auto& cd : st.cands) addByNum(cd.target);
    // 兜底:无候选时按模式构造
    if (ids.empty()) {
        if (c.is8 && !c.openTable && c.myGroup >= 0) {
            for (auto& b : st.balls) {
                if (b.id == 0) continue;
                if (engineGroupOfNum(b.num) == c.myGroup && (b.num != 8)) ids.push_back(b.id);
            }
            if (ids.empty())
                for (auto& b : st.balls) if (b.num == 8) ids.push_back(b.id);
            // 花色组口径含黑八兜底
            if (ids.empty())
                for (auto& b : st.balls) if (engineGroupOfNum(b.num) == c.myGroup) ids.push_back(b.id);
        } else if (c.seq) {
            int low = 99;
            const BallInfo* lowB = nullptr;
            for (auto& b : st.balls) {
                if (b.id == 0 || b.num == 8) continue;
                if (b.num < low) { low = b.num; lowB = &b; }
            }
            if (lowB) ids.push_back(lowB->id);
        } else if (c.snooker) {
            for (auto& b : st.balls) {
                if (c.snookerRedOn && b.type == 'R') ids.push_back(b.id);
                if (!c.snookerRedOn && b.type == 'C') ids.push_back(b.id);
            }
        } else {
            for (auto& b : st.balls) if (b.id != 0) ids.push_back(b.id);
        }
    }
    c.legalIds = ids;
}

// 斯诺克 target 字段 → ballOn
std::string mapSnookerTarget(const std::string& t) {
    if (t.find("red") != std::string::npos || t.find("红") != std::string::npos) return "red";
    if (t.find("last") != std::string::npos || t.find("最后") != std::string::npos) return "last-color";
    if (t.find("color") != std::string::npos || t.find("彩") != std::string::npos) return "color";
    // 中文彩球名 → 分值
    const char* names[] = {"黄", "绿", "棕", "蓝", "粉", "黑"};
    int vals[] = {2, 3, 4, 5, 6, 7};
    for (int i = 0; i < 6; i++)
        if (!t.empty() && t.find(names[i]) != std::string::npos) return std::to_string(vals[i]);
    const char* en[] = {"yellow", "green", "brown", "blue", "pink", "black"};
    for (int i = 0; i < 6; i++)
        if (t.find(en[i]) != std::string::npos) return std::to_string(vals[i]);
    // 数字?
    bool digit = !t.empty();
    for (char ch : t) if (ch < '0' || ch > '9') digit = false;
    if (digit) return t;
    return "";
}

bool buildCtx(const State& st, Ctx& c) {
    c.R = st.R;
    c.inHand = st.inHand;
    c.breakShot = st.breakShot;
    c.haveCue = st.cue.size() == 2;
    if (c.haveCue) { c.cueX = st.cue[0]; c.cueY = st.cue[1]; }

    Game& g = c.g;
    g.R = st.R;
    bool haveCueBall = false;
    int eightOn = 0, redOn = 0, solidOn = 0, stripeOn = 0;
    for (auto& b : st.balls) {
        Ball nb;
        nb.id = b.id; nb.num = b.num; nb.type = toBType(b.type);
        nb.x = b.x; nb.y = b.y;
        if (nb.type == COLOR) nb.value = b.num;
        if (nb.id == 0) { nb.type = CUE; haveCueBall = true; }
        if (nb.type == EIGHT) eightOn++;
        if (nb.type == RED) redOn++;
        if (isSolidNum(nb.num)) solidOn++;
        if (isStripeNum(nb.num)) stripeOn++;
        g.balls.push_back(nb);
    }
    if (!haveCueBall && c.haveCue) {
        Ball nb; nb.id = 0; nb.num = 0; nb.type = CUE;
        nb.x = c.cueX; nb.y = c.cueY;
        g.balls.insert(g.balls.begin(), nb);
    } else if (!haveCueBall && !c.haveCue) {
        return false;
    }

    // ---------- 模式识别(名字优先,台面数据兜底 → 兼容六球/三球等新模式)
    const std::string& gn = st.game;
    if (gn.find("八球") != std::string::npos) c.is8 = true;
    else if (gn.find("九球") != std::string::npos) { c.seq = true; c.keyBall = 9; }
    else if (gn.find("十球") != std::string::npos) { c.seq = true; c.keyBall = 10; }
    else if (gn.find("轮转") != std::string::npos) { c.seq = true; c.rotation = true; }
    else if (gn.find("斯诺克") != std::string::npos) c.snooker = true;
    else {
        // 数据推断:有黑八+彩球 → 八球类
        if (eightOn > 0 && (solidOn + stripeOn) > 0) c.is8 = true;
        else if (redOn > 0) c.snooker = true;
    }

    // ---------- 八球分组
    if (c.is8) {
        c.openTable = st.openTable || (c.myGroup < 0 && false);
        c.openTable = st.openTable;
        // 从 cands 目标(球号!)推断组别
        int nSolid = 0, nStripe = 0, nEight = 0;
        for (auto& cd : st.cands) {
            const BallInfo* b = nullptr;
            for (auto& bb : st.balls) if (bb.id != 0 && bb.num == cd.target) { b = &bb; break; }
            if (!b) continue;
            if (isSolidNum(b->num)) nSolid++;
            else if (isStripeNum(b->num)) nStripe++;
            else if (b->num == 8) nEight++;
        }
        if (c.openTable) {
            c.myGroup = -1;
        } else if (nSolid > 0 && nStripe == 0) {
            c.myGroup = 0;
        } else if (nStripe > 0 && nSolid == 0 && nEight == 0) {
            c.myGroup = 1;
        } else if (nStripe > 0 && nSolid == 0 && nEight > 0) {
            // 花色口径含黑八:只剩 8 → 已清
            c.myGroup = (stripeOn == 0) ? 1 : (solidOn == 0 ? 0 : 1);
            if (stripeOn == 0 && solidOn == 0) c.myGroup = 0;
        } else if (nSolid == 0 && nStripe == 0 && nEight > 0) {
            // 只瞄黑八 → 我组已清:组别 = 台面上数量为零的组
            if (solidOn == 0 && stripeOn > 0) c.myGroup = 0;
            else if (stripeOn == 0 && solidOn > 0) c.myGroup = 1;
            else if (solidOn == 0 && stripeOn == 0) c.myGroup = 0;
            // 两者都在台却只瞄 8?用 target 字段兜底
            else {
                if (st.target.find("花") != std::string::npos || st.target.find("stripe") != std::string::npos) c.myGroup = 1;
                else c.myGroup = 0;
            }
        } else {
            // 候选同时指向两组且未开放?按开放处理(防误判)
            c.openTable = true;
            c.myGroup = -1;
        }
        c.preMyGroupCount = c.myGroup >= 0 ? engineGroupCount(g, c.myGroup) : 0;
    }

    // ---------- 顺序模式
    if (c.seq) {
        int low = 99;
        for (auto& b : g.balls)
            if (b.active && b.id != 0 && b.num < low) low = b.num;
        c.preLowest = low;
        if (c.keyBall == 0) {
            int maxNum = 0;
            for (auto& b : g.balls) if (b.id != 0 && b.num > maxNum) maxNum = b.num;
            if (maxNum == 9 || maxNum == 10) c.keyBall = maxNum;
        }
    }

    // ---------- 斯诺克
    if (c.snooker) {
        c.ballOn = mapSnookerTarget(st.target);
        if (c.ballOn.empty()) {
            // 从候选推断
            bool anyRed = false, anyColor = false;
            for (auto& cd : st.cands) {
                const BallInfo* b = findBall(st, cd.target);
                if (!b) continue;
                if (b->type == 'R') anyRed = true;
                if (b->type == 'C') anyColor = true;
            }
            if (anyRed && !anyColor) c.ballOn = "red";
            else if (anyColor && !anyRed) c.ballOn = "color";
            else c.ballOn = redOn > 0 ? "red" : "color";
        }
        c.snookerRedOn = (c.ballOn == "red");
    }

    // ---------- 我方为 current(重建局只服务自己的合法性判断)
    g.current = 0;
    g.breakShot = c.breakShot;
    g.openTable = c.is8 ? c.openTable : false;
    g.ballInHand = c.inHand;
    if (c.is8) {
        g.players[0].group = c.myGroup;
        g.players[1].group = c.myGroup >= 0 ? 1 - c.myGroup : -1;
    }
    if (c.snooker) g.ballOn = c.ballOn;

    inferLegal(c, st);
    return true;
}

// ============================================================ 几何候选
struct GeomCand {
    int targetId = -1;
    int targetNum = 0;
    int pocketIdx = -1;
    double angle = 0;      // rad(幽灵球瞄准)
    double power = 0.5;    // 0-1 初始
    double pcalc = 0.5;    // 物理推导力度
    double geo = 0;        // 几何分
    double cutDeg = 0;
    double distCue = 0, distObj = 0;
    double cueX = 0, cueY = 0;   // 该候选对应的白球位(自由球用)
    int srcCand = -1;      // 对应 st.cands 下标(自由球输出 id 用),-1 = 自建
    bool isSafety = false;
};

const Pocket* pocketByName(const std::string& nm) {
    if (nm.empty()) return nullptr;
    for (int i = 0; i < 6; i++) {
        std::string pn(POCKETS[i].name);
        if (nm.find(pn) != std::string::npos || pn.find(nm) != std::string::npos)
            return &POCKETS[i];
    }
    return nullptr;
}

// 物理推导力度:目标球到袋需 v=sqrt(2*F*d),经碰撞传递 e、切角、白球行程反推
// margin: 安全系数(>1 留余量;小 margin = 更柔的杆,袋口捕获窗口更大)
double calcPowerM(double cueDist, double objDist, double cutDeg, double margin) {
    double F = FRICTION;
    double needObj = std::sqrt(2.0 * F * std::max(objDist, 5.0)) * margin;
    double cs = std::cos(rad(std::min(cutDeg, 80.0)));
    if (cs < 0.15) cs = 0.15;
    double needCueAtImpact = needObj / (0.9725 * cs);
    double v0 = std::sqrt(needCueAtImpact * needCueAtImpact + 2.0 * F * cueDist);
    double p = (v0 - 230.0) / 1270.0;
    return clampd(p, 0.26, 0.95);
}
double calcPower(double cueDist, double objDist, double cutDeg) {
    return calcPowerM(cueDist, objDist, cutDeg, 1.18);
}

// 几何进球分(引擎 potCandidate 同款公式)
double potGeomScore(double cutDeg, double cueDist, double objDist, bool corner) {
    double s = 1100.0 - cutDeg * 8.5 - cueDist * 0.18 - objDist * 0.3;
    if (!corner) s -= 14;
    return s;
}

// 为一颗目标球×一袋生成几何候选(引擎 potCandidate 同款几何)
bool makeGeomCand(Game& g, const Ball* cue, const Ball* t, const Pocket& p,
                  double cueX, double cueY, GeomCand& out) {
    double R = g.R;
    Vec objDir = normv(p.x - t->x, p.y - t->y);
    double gx = t->x - objDir.x * 2 * R;
    double gy = t->y - objDir.y * 2 * R;
    double margin = R + 1.5;
    if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
        gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) return false;
    double cueDist = hypot2(gx - cueX, gy - cueY);
    if (cueDist < 2 * R) return false;
    double cutCos = ((gx - cueX) / cueDist) * objDir.x + ((gy - cueY) / cueDist) * objDir.y;
    double cut = std::acos(clampd(cutCos, -1, 1));
    if (cut > 80.0 * PI / 180.0) return false;
    Ball* cueM = const_cast<Ball*>(cue);
    Ball* tM = const_cast<Ball*>(t);
    // 路径余量放宽为 2R+0.7:真实局面有亚像素抖动,擦球路径会变成首触犯规
    if (!pathClear(g, cueX, cueY, gx, gy, cueM, tM, 2 * R + 0.7)) return false;
    if (!pathClear(g, t->x, t->y, p.x, p.y, tM, cueM, 2 * R + 0.7)) return false;

    out.targetId = t->id;
    out.targetNum = t->num;
    out.pocketIdx = (int)(&p - POCKETS);
    out.cutDeg = cut * 180.0 / PI;
    out.angle = std::atan2(gy - cueY, gx - cueX);
    out.cueX = cueX; out.cueY = cueY;
    double objDist = hypot2(p.x - t->x, p.y - t->y);
    out.geo = potGeomScore(out.cutDeg, cueDist, objDist, p.corner);
    out.distCue = cueDist;
    out.distObj = objDist;
    out.pcalc = calcPower(cueDist, objDist, out.cutDeg);
    out.power = out.pcalc;
    return true;
}

// ============================================================ 翻袋候选(借库边)
// 一库翻袋:库边反弹只在法向保留 0.79,切向不变 → 用「压缩镜像点」推导
// 底库翻上袋:V=(Px, yb+(yb-Py)/0.79);侧库翻中袋同理。模拟全权验证。
void bankCandidates(Game& g, Ball* cue, Ball* t, double cueX, double cueY,
                    std::vector<GeomCand>& out) {
    struct Bank { int pocketIdx; int axis; double plane; };  // axis:0=y底 1=y顶 2=x左 3=x右
    std::vector<Bank> banks;
    double yb = TABLE_Y + TABLE_H - g.R, yt = TABLE_Y + g.R;
    double xl = TABLE_X + g.R, xr = TABLE_X + TABLE_W - g.R;
    // 上排袋 ← 底库
    for (int pi = 0; pi < 3; pi++) banks.push_back({pi, 0, yb});
    // 下排袋 ← 顶库
    for (int pi = 3; pi < 6; pi++) banks.push_back({pi, 1, yt});
    // 中袋 ← 左右库
    banks.push_back({1, 2, xl});
    banks.push_back({1, 3, xr});
    banks.push_back({4, 2, xl});
    banks.push_back({4, 3, xr});

    for (auto& bk : banks) {
        const Pocket& p = POCKETS[bk.pocketIdx];
        double vx, vy;
        if (bk.axis == 0) { vx = p.x; vy = bk.plane + (bk.plane - p.y) / CUSHION; }
        else if (bk.axis == 1) { vx = p.x; vy = bk.plane - (p.y - bk.plane) / CUSHION; }
        else if (bk.axis == 2) { vy = p.y; vx = bk.plane - (bk.plane - p.x) / CUSHION; }
        else { vy = p.y; vx = bk.plane + (bk.plane - p.x) / CUSHION; }
        // 白球瞄准的幽灵点:目标球沿 (V-T) 方向出发
        double dV = hypot2(vx - t->x, vy - t->y);
        if (dV < 2 * g.R) continue;
        Vec u = normv(vx - t->x, vy - t->y);
        double gx = t->x - u.x * 2 * g.R;
        double gy = t->y - u.y * 2 * g.R;
        double m = g.R + 1.5;
        if (gx < TABLE_X + m || gx > TABLE_X + TABLE_W - m ||
            gy < TABLE_Y + m || gy > TABLE_Y + TABLE_H - m) continue;
        double cd = hypot2(gx - cueX, gy - cueY);
        if (cd < 2 * g.R) continue;
        // 白球→幽灵 路径
        Ball* cueM = g.findById(0);
        Ball* tM = t;
        if (!pathClear(g, cueX, cueY, gx, gy, cueM, tM, 2 * g.R + 0.7)) continue;
        // 目标→库点→袋 两段路径(库点 = T→V 与反弹面的交点)
        double cx2, cy2;
        if (bk.axis == 0 || bk.axis == 1) {
            double s = (bk.plane - t->y) / (vy - t->y);
            if (s <= 0.02 || s >= 0.98) continue;
            cx2 = t->x + s * (vx - t->x);
            cy2 = bk.plane;
        } else {
            double s = (bk.plane - t->x) / (vx - t->x);
            if (s <= 0.02 || s >= 0.98) continue;
            cy2 = t->y + s * (vy - t->y);
            cx2 = bk.plane;
        }
        if (!pathClear(g, t->x, t->y, cx2, cy2, tM, cueM, 2 * g.R + 0.4)) continue;
        if (!pathClear(g, cx2, cy2, p.x, p.y, cueM, tM, 2 * g.R + 0.4)) continue;
        double cutCos = ((gx - cueX) / cd) * u.x + ((gy - cueY) / cd) * u.y;
        double cut = std::acos(clampd(cutCos, -1, 1)) * 180.0 / PI;
        if (cut > 75.0 * PI / 180.0) continue;
        GeomCand gc;
        gc.targetId = t->id;
        gc.targetNum = t->num;
        gc.pocketIdx = bk.pocketIdx;
        gc.angle = std::atan2(gy - cueY, gx - cueX);
        gc.cutDeg = cut;
        double dist1 = hypot2(cx2 - t->x, cy2 - t->y);
        double dist2 = hypot2(p.x - cx2, p.y - cy2);
        // 等效摩擦距离:反弹后速度只剩 ~sqrt(切向²+0.79²法向²)
        double ux = u.x, uy = u.y;
        double postFrac = std::sqrt(ux * ux + CUSHION * CUSHION * uy * uy);
        if (postFrac < 0.3) postFrac = 0.3;
        double effDist = dist1 + dist2 / (postFrac * postFrac);
        gc.distCue = cd;
        gc.distObj = effDist;
        gc.geo = potGeomScore(cut, cd, effDist, p.corner) - 260;  // 翻袋降权
        gc.pcalc = calcPower(cd, effDist, cut);
        gc.power = gc.pcalc;
        gc.cueX = cueX; gc.cueY = cueY;
        gc.srcCand = -1;
        out.push_back(gc);
    }
}

// ============================================================ 位置评估
// 白球在 (cx,cy) 时对目标球 t 的最佳几何进球分(6 袋取最大)
// valueBonus: 斯诺克彩球按分值加权(打黑球优先)
double bestPotGeomV(Game& g, double cx, double cy, const Ball* t, double valueBonus) {
    double best = -1e18;
    Ball* cue = g.findById(0);
    Ball* tM = const_cast<Ball*>(t);
    for (int i = 0; i < 6; i++) {
        const Pocket& p = POCKETS[i];
        double objD = hypot2(p.x - t->x, p.y - t->y);
        if (objD < 2 * g.R) continue;
        Vec od = normv(p.x - t->x, p.y - t->y);
        double gx = t->x - od.x * 2 * g.R;
        double gy = t->y - od.y * 2 * g.R;
        double m = g.R + 1.5;
        if (gx < TABLE_X + m || gx > TABLE_X + TABLE_W - m ||
            gy < TABLE_Y + m || gy > TABLE_Y + TABLE_H - m) continue;
        double cd = hypot2(gx - cx, gy - cy);
        if (cd < 2 * g.R) continue;
        double cutCos = ((gx - cx) / cd) * od.x + ((gy - cy) / cd) * od.y;
        if (cutCos < std::cos(80.0 * PI / 180.0)) continue;
        if (!pathClear(g, cx, cy, gx, gy, cue, tM, 2 * g.R + 0.4)) continue;
        if (!pathClear(g, t->x, t->y, p.x, p.y, tM, cue, 2 * g.R + 0.4)) continue;
        double cut = std::acos(clampd(cutCos, -1, 1)) * 180.0 / PI;
        double s = potGeomScore(cut, cd, objD, p.corner);
        if (valueBonus > 0 && t->type == COLOR) s += t->value * valueBonus;
        if (s > best) best = s;
    }
    return best;
}
double bestPotGeom(Game& g, double cx, double cy, const Ball* t) {
    return bestPotGeomV(g, cx, cy, t, 0.0);
}

// 一组目标球在白球位 (cx,cy) 的可用度(归一化,含贴墙惩罚)
// valueBonus: 每分值附加几何分(斯诺克彩球用)
double availability(Game& gPost, double cx, double cy,
                    const std::vector<const Ball*>& targets, double valueBonus = 0.0) {
    if (targets.empty()) return 0.0;
    double best = -1e18, second = -1e18;
    for (auto* t : targets) {
        double s = bestPotGeomV(gPost, cx, cy, t, valueBonus);
        if (s > best) { second = best; best = s; }
        else if (s > second) second = s;
    }
    if (best < -1e17) return -0.55;  // 被做斯诺克
    double denom = 1100.0 + (valueBonus > 0 ? 70.0 : 0.0);
    double avail = (best + 0.35 * std::max(second, 0.0)) / denom;
    double m = 2 * gPost.R;
    if (cx < TABLE_X + m || cx > TABLE_X + TABLE_W - m ||
        cy < TABLE_Y + m || cy > TABLE_Y + TABLE_H - m) avail -= 0.15;
    return clampd(avail, -0.6, 1.25);
}

// 按模式取「我方下一杆目标集」(post-shot)
std::vector<const Ball*> myNextTargets(const Game& gPost, const Ctx& c, int assignedGroup) {
    std::vector<const Ball*> v;
    if (c.is8) {
        int grp = assignedGroup >= 0 ? assignedGroup : c.myGroup;
        if (c.openTable && grp < 0) {
            for (auto& b : gPost.balls)
                if (b.active && b.id != 0 && b.num != 8) v.push_back(&b);
            return v;
        }
        if (grp == 0) {
            for (auto& b : gPost.balls) if (b.active && isSolidNum(b.num)) v.push_back(&b);
        } else {
            for (auto& b : gPost.balls) if (b.active && isStripeNum(b.num)) v.push_back(&b);
        }
        if (v.empty())
            for (auto& b : gPost.balls) if (b.active && b.num == 8) v.push_back(&b);
        return v;
    }
    if (c.seq) {
        int low = 99;
        const Ball* lb = nullptr;
        for (auto& b : gPost.balls)
            if (b.active && b.id != 0 && b.num < low) { low = b.num; lb = &b; }
        if (lb) v.push_back(lb);
        return v;
    }
    if (c.snooker) {
        // 我刚打完:red 进 → 下杆彩;color 进 → 下杆红
        bool nextRed = !c.snookerRedOn;
        if (c.snookerRedOn) {
            for (auto& b : gPost.balls) if (b.active && b.type == COLOR) v.push_back(&b);
        } else {
            for (auto& b : gPost.balls) if (b.active && b.type == RED) v.push_back(&b);
        }
        (void)nextRed;
        if (v.empty())
            for (auto& b : gPost.balls) if (b.active && b.id != 0) v.push_back(&b);
        return v;
    }
    // 通用:合法目标
    for (auto& b : gPost.balls) {
        if (!b.active || b.id == 0) continue;
        for (int id : c.legalIds) if (id == b.id) { v.push_back(&b); break; }
    }
    if (v.empty())
        for (auto& b : gPost.balls) if (b.active && b.id != 0) v.push_back(&b);
    return v;
}

// 对手目标集(post-shot)
std::vector<const Ball*> oppTargets(const Game& gPost, const Ctx& c) {
    std::vector<const Ball*> v;
    if (c.is8) {
        if (c.openTable || c.myGroup < 0) {
            for (auto& b : gPost.balls)
                if (b.active && b.id != 0 && b.num != 8) v.push_back(&b);
            return v;
        }
        int og = 1 - c.myGroup;
        if (og == 0) {
            for (auto& b : gPost.balls) if (b.active && isSolidNum(b.num)) v.push_back(&b);
        } else {
            for (auto& b : gPost.balls) if (b.active && isStripeNum(b.num)) v.push_back(&b);
        }
        if (v.empty())
            for (auto& b : gPost.balls) if (b.active && b.num == 8) v.push_back(&b);
        return v;
    }
    if (c.seq) {
        int low = 99;
        const Ball* lb = nullptr;
        for (auto& b : gPost.balls)
            if (b.active && b.id != 0 && b.num < low) { low = b.num; lb = &b; }
        if (lb) v.push_back(lb);
        return v;
    }
    if (c.snooker) {
        for (auto& b : gPost.balls) {
            if (!b.active) continue;
            if (c.snookerRedOn && b.type == RED) v.push_back(&b);
            if (!c.snookerRedOn && b.type == COLOR) v.push_back(&b);
        }
        if (v.empty())
            for (auto& b : gPost.balls) if (b.active && b.id != 0) v.push_back(&b);
        return v;
    }
    for (auto& b : gPost.balls) {
        if (!b.active || b.id == 0) continue;
        for (int id : c.legalIds) if (id == b.id) { v.push_back(&b); break; }
    }
    if (v.empty())
        for (auto& b : gPost.balls) if (b.active && b.id != 0) v.push_back(&b);
    return v;
}

// ============================================================ 一次击球的完整评估
struct EvalResult {
    bool valid = false;
    bool win = false;
    double score = -1e18;
    double angle = 0, power = 0;
};

// 八球:黑八入袋的胜负判定(复刻引擎 resolveShot 口径)
// 返回:1=win, -1=loss(直接判负), 0=黑八没进
int eightOutcome(const Game& gPost, const Ctx& c, const SimOut& s) {
    bool eightPotted = false;
    for (auto& p : s.potted) if (p.num == 8) eightPotted = true;
    if (!eightPotted) return 0;
    if (c.breakShot) return 0;  // 开球黑八回摆,中性
    if (c.openTable || c.myGroup < 0) return -1;
    // 引擎口径:8 入袋后统计我组(花色口径含 8,但 8 已入袋不计)
    int grp = engineGroupOfNum(8);  // 1 — 但应按玩家实际组
    // ownLeft = countGroup(g, shooter, p.group) — 数 active 球
    int ownLeft = 0;
    for (auto& b : gPost.balls)
        if (b.active && b.id != 0 && engineGroupOfNum(b.num) == c.myGroup) ownLeft++;
    if (ownLeft == 0 && !s.cuePotted) return 1;
    return -1;
}

EvalResult evalPotShot(const Ctx& c, double angle, double power, int targetId, Game* gOverride = nullptr) {
    EvalResult e;
    Game post;
    SimOut s = simShot(gOverride ? *gOverride : c.g, angle, power, &post);

    // ---- 通用否决
    if (s.cuePotted) return e;
    if (!s.hasFirst) return e;                      // 空杆
    bool firstLegal = false;
    for (int id : c.legalIds) if (id == s.firstId) { firstLegal = true; break; }
    if (!firstLegal) return e;

    // ---- 八球:首触与黑八
    if (c.is8) {
        int firstNum = 0;
        for (auto& b : post.balls) if (b.id == s.firstId) { firstNum = b.num; break; }
        if (c.openTable && firstNum == 8) return e;   // 开放桌先碰黑八=犯规
        if (!c.openTable && c.myGroup >= 0) {
            // 引擎:ownBefore>0 时首触必须是自己组口径(typeOfNum,8 算花色)
            int ownBefore = c.preMyGroupCount;
            bool pottedObj = false;
            for (auto& p : s.potted) if (p.num != 8) pottedObj = true;
            if (ownBefore > 0 || pottedObj) {
                if (engineGroupOfNum(firstNum) != c.myGroup) return e;
            }
            // ownBefore==0 → 应先碰黑八(首触 8)——黑八必在台,首触若是 8 才合法
            if (ownBefore == 0 && !pottedObj && firstNum != 8) return e;
        }
        int eo = eightOutcome(post, c, s);
        if (eo < 0) return e;                          // 黑八提前入袋=判负,绝不打
        if (eo > 0) { e.valid = true; e.win = true; e.score = 1e6; e.angle = angle; e.power = power; return e; }
        // 必须真的有球进袋(纯接触不构成进球杆)
        if (s.potted.empty()) return e;
        // 开放桌:第一颗进的球决定分组
        int assigned = -1;
        if (c.openTable) {
            for (auto& p : s.potted) {
                if (p.num == 8) continue;
                assigned = engineGroupOfNum(p.num);
                break;
            }
        }
        double sc = 1.0;
        for (auto& p : s.potted) {
            if (p.num == 8) continue;
            int grp = engineGroupOfNum(p.num);
            int myG = assigned >= 0 ? assigned : c.myGroup;
            if (myG >= 0 && grp == myG) sc += 0.18;
            else sc -= 0.13;
        }
        auto tg = myNextTargets(post, c, assigned);
        auto og = oppTargets(post, c);
        double myAv = availability(post, s.cueX, s.cueY, tg);
        double opAv = availability(post, s.cueX, s.cueY, og);
        sc += 0.35 * myAv - 0.10 * opAv;
        e.valid = true; e.score = sc; e.angle = angle; e.power = power;
        return e;
    }

    // ---- 九球/十球/轮转:首触必须是最小号
    if (c.seq) {
        int firstNum = -1;
        for (auto& b : post.balls) if (b.id == s.firstId) { firstNum = b.num; break; }
        if (firstNum != c.preLowest) return e;
        if (c.keyBall > 0) {
            bool keyPotted = false;
            for (auto& p : s.potted) if (p.num == c.keyBall) keyPotted = true;
            if (keyPotted) { e.valid = true; e.win = true; e.score = 1e6; e.angle = angle; e.power = power; return e; }
        }
        // 必须真的有球进袋
        if (s.potted.empty()) return e;
        double sc = 1.0;
        if (c.rotation) {
            int pts = 0;
            for (auto& p : s.potted) pts += p.num;
            sc += pts * 0.05;
        } else {
            sc += 0.06 * (double)s.potted.size();
        }
        auto tg = myNextTargets(post, c, -1);
        auto og = oppTargets(post, c);
        double myAv = availability(post, s.cueX, s.cueY, tg);
        double opAv = availability(post, s.cueX, s.cueY, og);
        sc += 0.35 * myAv - 0.10 * opAv;
        e.valid = true; e.score = sc; e.angle = angle; e.power = power;
        return e;
    }

    // ---- 斯诺克:首触类型
    if (c.snooker) {
        BallType ft = CUE;
        for (auto& b : post.balls) if (b.id == s.firstId) { ft = b.type; break; }
        if (c.snookerRedOn) { if (ft != RED) return e; }
        else { if (ft != COLOR) return e; }
        // 必须真的有球进袋
        if (s.potted.empty()) return e;
        double sc = 1.0;
        double pts = 0;
        for (auto& p : s.potted) pts += (p.type == RED ? 1.0 : (double)std::max(2, p.num));
        sc += pts * 0.09;
        auto tg = myNextTargets(post, c, -1);
        auto og = oppTargets(post, c);
        double myAv = availability(post, s.cueX, s.cueY, tg, 10.0);  // 彩球按分值加权,优先做黑球
        double opAv = availability(post, s.cueX, s.cueY, og);
        sc += 0.35 * myAv - 0.10 * opAv;
        e.valid = true; e.score = sc; e.angle = angle; e.power = power;
        return e;
    }

    // ---- 通用模式
    {
        // 必须真的有球进袋
        if (s.potted.empty()) return e;
        double sc = 1.0 + 0.06 * (double)s.potted.size();
        auto tg = myNextTargets(post, c, -1);
        auto og = oppTargets(post, c);
        double myAv = availability(post, s.cueX, s.cueY, tg);
        double opAv = availability(post, s.cueX, s.cueY, og);
        sc += 0.35 * myAv - 0.10 * opAv;
        e.valid = true; e.score = sc; e.angle = angle; e.power = power;
        return e;
    }
}

// 安全球评估(不进球,做防守)
EvalResult evalSafety(const Ctx& c, double angle, double power) {
    EvalResult e;
    Game post;
    SimOut s = simShot(c.g, angle, power, &post);
    if (s.cuePotted) return e;
    if (!s.hasFirst) return e;
    bool firstLegal = false;
    for (int id : c.legalIds) if (id == s.firstId) { firstLegal = true; break; }
    if (!firstLegal) return e;
    if (c.is8) {
        int firstNum = 0;
        for (auto& b : post.balls) if (b.id == s.firstId) { firstNum = b.num; break; }
        if (c.openTable && firstNum == 8) return e;
        for (auto& p : s.potted) if (p.num == 8) return e;   // 安全球绝不能碰进黑八
        // 分组后首触口径检查(同 evalPotShot)
        if (!c.openTable && c.myGroup >= 0) {
            int ownBefore = c.preMyGroupCount;
            bool pottedObj = false;
            for (auto& p : s.potted) if (p.num != 8) pottedObj = true;
            if (ownBefore > 0 || pottedObj) {
                if (engineGroupOfNum(firstNum) != c.myGroup) return e;
            }
        }
    }
    if (c.seq) {
        int firstNum = -1;
        for (auto& b : post.balls) if (b.id == s.firstId) { firstNum = b.num; break; }
        if (firstNum != c.preLowest) return e;
    }
    if (c.snooker) {
        BallType ft = CUE;
        for (auto& b : post.balls) if (b.id == s.firstId) { ft = b.type; break; }
        if (c.snookerRedOn) { if (ft != RED) return e; }
        else { if (ft != COLOR) return e; }
    }

    // 万一碰巧进了(合法)——按进球算
    if (!s.potted.empty()) {
        EvalResult pe = evalPotShot(c, angle, power, s.potted[0].id);
        if (pe.valid) return pe;
        return e;  // 进了但犯规路径?已过首触检查,理论不会
    }

    auto tg = myNextTargets(post, c, -1);
    auto og = oppTargets(post, c);
    double myAv = availability(post, s.cueX, s.cueY, tg);
    double opAv = availability(post, s.cueX, s.cueY, og);
    e.valid = true;
    e.score = 0.5 - 0.45 * opAv + 0.15 * myAv;
    e.angle = angle; e.power = power;
    return e;
}

// ============================================================ 鲁棒性检验
// 状态 JSON 坐标是整数,真实局面有 ±0.5px 抖动:把白球与目标球按 4 个对角
// 扰动,若这杆在所有角点世界都成立(进球+合法+白球安全),真实命中率才高。
// 返回 0..4 通过的角点数。
int robustCorners(const Ctx& c, double angle, double power, int targetId) {
    const double J = 0.45;
    Game& gcRef = const_cast<Game&>(c.g);
    const Ball* cue0 = gcRef.findById(0);
    const Ball* tgt0 = gcRef.findById(targetId);
    if (!cue0 || !tgt0) return 0;
    double cx = cue0->x, cy = cue0->y, tx = tgt0->x, ty = tgt0->y;
    int ok = 0;
    for (int i = 0; i < 4; i++) {
        double sx = (i & 1) ? J : -J;
        double sy = (i & 2) ? J : -J;
        Game g2 = c.g;
        Ball* c2 = g2.findById(0);
        Ball* t2 = g2.findById(targetId);
        if (!c2 || !t2) continue;
        c2->x = cx + sx; c2->y = cy + sy;
        t2->x = tx + sx; t2->y = ty + sy;
        EvalResult e2 = evalPotShot(c, angle, power, targetId, &g2);
        if (e2.valid && !e2.win) ok++;          // win 场景不算鲁棒性(直接打)
        else if (e2.win) ok++;
    }
    return ok;
}

// ============================================================ 校准搜索
// 在固定白球位下,对一颗目标+一袋做数值搜索;成功返回最优验证结果
struct CalibOut {
    bool found = false;
    double bestScore = -1e18;
    double angle = 0, power = 0;
    int ringTried = 0;
};

CalibOut calibrate(const Ctx& c, const GeomCand& gc, double deadlineMs, int targetIdForEval) {
    CalibOut co;
    (void)targetIdForEval;
    // 力度阶梯:柔杆优先(袋口捕获窗口大),从不同安全系数推导
    double powers[7];
    int np = 0;
    double cand0[7] = {
        calcPowerM(gc.distCue, gc.distObj, gc.cutDeg, 1.10),
        gc.pcalc,
        calcPowerM(gc.distCue, gc.distObj, gc.cutDeg, 1.30),
        calcPowerM(gc.distCue, gc.distObj, gc.cutDeg, 1.45),
        clampd(gc.power, 0.2, 0.95), 0.5, 0.66
    };
    for (int i = 0; i < 7; i++) {
        bool dup = false;
        for (int j = 0; j < np; j++) if (std::fabs(powers[j] - cand0[i]) < 0.015) dup = true;
        if (!dup) powers[np++] = cand0[i];
    }
    // 第一轮:精确幽灵球角 × 力度阶梯(全部试完,挑分最高的)
    for (int i = 0; i < np; i++) {
        EvalResult e = evalPotShot(c, gc.angle, powers[i], gc.targetId);
        if (e.valid && e.score > co.bestScore) {
            co.found = true;
            co.bestScore = e.score;
            co.angle = e.angle; co.power = e.power;
        }
        if (elMs() > deadlineMs) return co;
    }
    if (co.found) return co;
    // 角度环搜索:±0.1°..±0.7°
    const double rings[] = {0.10, -0.10, 0.20, -0.20, 0.30, -0.30,
                            0.45, -0.45, 0.60, -0.60, 0.80, -0.80};
    for (double rdeg : rings) {
        double a = gc.angle + rad(rdeg);
        for (int i = 0; i < 2 && i < np; i++) {
            EvalResult e = evalPotShot(c, a, powers[i], gc.targetId);
            if (e.valid && e.score > co.bestScore) {
                co.found = true;
                co.bestScore = e.score;
                co.angle = e.angle; co.power = e.power;
            }
            if (elMs() > deadlineMs) return co;
        }
        if (co.found) return co;
    }
    return co;
}

// ============================================================ 主决策
struct Decision { double angle = 0, power = 0.5; bool raw = true; std::string id; bool hasId = false; };

Decision decideNormal(Ctx& c, const State& st) {
    Decision d;
    double budgetDeep = 24.0, budgetHard = HARD_BUDGET_MS;

    // ---------- 候选生成
    Ball* cue = c.g.findById(0);
    if (!cue) return d;

    double cueX = c.cueX, cueY = c.cueY;
    bool cueNull = !c.haveCue;
    if (cueNull) { cueX = cue->x; cueY = cue->y; }

    // 白球位置同步到 g(cue 存在时已在 balls 里;cue null 时用引擎摆位)
    auto setCuePos = [&](double x, double y) {
        Ball* cb = c.g.findById(0);
        if (cb) { cb->x = x; cb->y = y; }
        cueX = x; cueY = y;
    };

    std::vector<GeomCand> cands;
    // 1) 自建:legalIds × 6 袋
    for (int tid : c.legalIds) {
        Ball* t = c.g.findById(tid);
        if (!t || !t->active) continue;
        for (int pi = 0; pi < 6; pi++) {
            GeomCand gc;
            if (makeGeomCand(c.g, cue, t, POCKETS[pi], cueX, cueY, gc))
                cands.push_back(gc);
        }
    }
    // 2) 引擎候选(标记 srcCand;自由球摆位可能不同)
    //    cand.target 是球号;同号多球(斯诺克红球)时按袋口+切角匹配出真实目标
    for (size_t i = 0; i < st.cands.size(); i++) {
        const CandInfo& ci = st.cands[i];
        // num → 球(可能多颗)
        std::vector<Ball*> ms;
        for (auto& b : c.g.balls)
            if (b.active && b.id != 0 && b.num == ci.target) ms.push_back(&b);
        if (ms.empty()) continue;
        Ball* t = nullptr;
        if (ms.size() == 1) {
            t = ms[0];
        } else if (!ci.pocket.empty()) {
            // 进球候选:按「袋口+切角」最接近的球
            const Pocket* pk0 = pocketByName(ci.pocket);
            if (pk0) {
                double bd = 1e18;
                for (auto* b : ms) {
                    Vec od = normv(pk0->x - b->x, pk0->y - b->y);
                    double gxx = b->x - od.x * 2 * c.R, gyy = b->y - od.y * 2 * c.R;
                    double cd = hypot2(gxx - ci.cueX, gyy - ci.cueY);
                    if (cd < 2 * c.R) continue;
                    double cutCos = ((gxx - ci.cueX) / cd) * od.x + ((gyy - ci.cueY) / cd) * od.y;
                    double cut = std::acos(clampd(cutCos, -1, 1)) * 180.0 / PI;
                    double dd = std::fabs(cut - ci.cutDeg);
                    if (dd < bd) { bd = dd; t = b; }
                }
            }
            if (!t) t = ms[0];
        } else {
            // 安全候选:离白球最近的
            double bd = 1e18;
            for (auto* b : ms) {
                double dd = hypot2(b->x - ci.cueX, b->y - ci.cueY);
                if (dd < bd) { bd = dd; t = b; }
            }
        }
        double cx = c.haveCue ? c.cueX : ci.cueX;
        double cy = c.haveCue ? c.cueY : ci.cueY;
        const Pocket* pk = pocketByName(ci.pocket);
        if (!pk) {
            // 找最近袋
            double bd = 1e18;
            for (int pi = 0; pi < 6; pi++) {
                double dd = hypot2(POCKETS[pi].x - t->x, POCKETS[pi].y - t->y);
                if (dd < bd) { bd = dd; pk = &POCKETS[pi]; }
            }
        }
        if (ci.pocket.empty()) {
            // 安全球候选
            GeomCand gc;
            gc.targetId = ci.target; gc.targetNum = t->num; gc.pocketIdx = -1;
            gc.angle = std::atan2(t->y - cy, t->x - cx);
            gc.power = clampd(ci.powerPct / 100.0, 0.2, 0.95);
            gc.pcalc = gc.power;
            gc.cueX = cx; gc.cueY = cy;
            gc.srcCand = (int)i;
            gc.isSafety = true;
            gc.geo = 60;  // 排在几何候选后面
            cands.push_back(gc);
            continue;
        }
        GeomCand gc;
        if (makeGeomCand(c.g, cue, t, *pk, cx, cy, gc)) {
            gc.srcCand = (int)i;
            gc.cueX = cx; gc.cueY = cy;
            // 重算力度(需要距离)
            Vec objDir = normv(POCKETS[gc.pocketIdx].x - t->x, POCKETS[gc.pocketIdx].y - t->y);
            double gxx = t->x - objDir.x * 2 * c.R, gyy = t->y - objDir.y * 2 * c.R;
            double cd = hypot2(gxx - cx, gyy - cy);
            double od = hypot2(POCKETS[gc.pocketIdx].x - t->x, POCKETS[gc.pocketIdx].y - t->y);
            gc.pcalc = calcPower(cd, od, gc.cutDeg);
            gc.power = clampd(ci.powerPct / 100.0, 0.2, 0.95);
            cands.push_back(gc);
        }
    }
    if (cands.empty()) return d;

    // 八球:开放桌过滤瞄黑八候选;未清台过滤瞄黑八(提前入袋=判负)
    std::vector<GeomCand> pots, safeties;
    for (auto& gc : cands) {
        if (gc.isSafety) { safeties.push_back(gc); continue; }
        if (gc.targetNum == 8 && c.is8) {
            // 只有「8 入袋即胜」的情况才保留:非开放、我组口径只剩 8
            if (!c.openTable && c.myGroup >= 0 && c.preMyGroupCount == 1) {
                pots.push_back(gc);
            }
            continue;
        }
        pots.push_back(gc);
    }
    std::sort(pots.begin(), pots.end(), [](const GeomCand& a, const GeomCand& b) { return a.geo > b.geo; });
    // 去重(同目标同袋同角)
    {
        std::vector<GeomCand> uniq;
        for (auto& gc : pots) {
            bool dup = false;
            for (auto& u : uniq)
                if (u.targetId == gc.targetId && u.pocketIdx == gc.pocketIdx &&
                    std::fabs(u.angle - gc.angle) < 0.003) { dup = true; break; }
            if (!dup) uniq.push_back(gc);
        }
        pots.swap(uniq);
    }

    // ---------- 白球位策略
    // cue 存在:全部在当前位校准,输出原始角/力
    // cue null(自由球):只能输出 {"id"} / {"id","power"} → 用引擎候选的摆位,
    //   固定其几何角,仅搜力度。
    struct Verified { double score, angle, power; int targetId; int srcCand; };
    std::vector<Verified> verified;

    if (!cueNull) {
        int tried = 0;
        for (auto& gc : pots) {
            if (elMs() > budgetDeep || tried >= 8) break;
            CalibOut co = calibrate(c, gc, budgetDeep, gc.targetId);
            tried++;
            if (co.found) verified.push_back({co.bestScore, co.angle, co.power, gc.targetId, gc.srcCand});
        }

        // 直接进球全失败 → 尝试一库翻袋(解锁僵局)
        if (verified.empty() && elMs() < budgetDeep + 5) {
            std::vector<GeomCand> banks;
            for (int tid : c.legalIds) {
                Ball* t = c.g.findById(tid);
                if (!t || !t->active) continue;
                bankCandidates(c.g, cue, t, cueX, cueY, banks);
            }
            std::sort(banks.begin(), banks.end(),
                      [](const GeomCand& a, const GeomCand& b) { return a.geo > b.geo; });
            int btried = 0;
            for (auto& gc : banks) {
                if (elMs() > budgetDeep + 10 || btried >= 4) break;
                CalibOut co = calibrate(c, gc, budgetDeep + 10, gc.targetId);
                btried++;
                if (co.found) verified.push_back({co.bestScore - 0.05, co.angle, co.power, gc.targetId, -1});
            }
        }

        if (!verified.empty()) {
            // 鲁棒性检验:对分数最高的几个候选做角点扰动测试
            // (真实局面有 ±0.5px 抖动,全角点成立的杆才真正可靠)
            double bestAdj = -1e18;
            double bestA = verified[0].angle, bestP = verified[0].power;
            int nCheck = 0;
            for (size_t i = 0; i < verified.size() && nCheck < 2; i++) {
                if (elMs() > budgetHard - 10) break;
                const Verified& v = verified[i];
                int rk = robustCorners(c, v.angle, v.power, v.targetId);
                double adj = v.score + (rk >= 4 ? 0.45 : (rk == 3 ? 0.0 : -0.45 * (3 - rk)));
                if (adj > bestAdj) { bestAdj = adj; bestA = v.angle; bestP = v.power; }
                nCheck++;
            }
            d.raw = true;
            d.angle = bestA;
            d.power = bestP;
            return d;
        }
    } else {
        // 自由球且 cue null:按候选摆位,固定角,搜力度
        int tried = 0;
        double bestIdScore = -1e18;
        int bestIdIdx = -1;
        double bestIdPower = -1;
        for (auto& gc : pots) {
            if (gc.srcCand < 0) continue;              // 自建候选无 id,跳过
            if (elMs() > budgetDeep || tried >= 10) break;
            tried++;
            setCuePos(gc.cueX, gc.cueY);
            // 力度阶梯(角固定)
            double pp[6];
            int np = 0;
            double base[6] = {gc.pcalc, clampd(gc.pcalc + 0.09, 0.2, 0.95),
                              clampd(gc.pcalc - 0.08, 0.2, 0.95),
                              clampd(gc.power, 0.2, 0.95), 0.5, 0.66};
            for (int i = 0; i < 6; i++) {
                bool dup = false;
                for (int j = 0; j < np; j++) if (std::fabs(pp[j] - base[i]) < 0.015) dup = true;
                if (!dup) pp[np++] = base[i];
            }
            for (int i = 0; i < np; i++) {
                EvalResult e = evalPotShot(c, gc.angle, pp[i], gc.targetId);
                if (e.valid && e.score > bestIdScore) {
                    bestIdScore = e.score;
                    bestIdIdx = gc.srcCand;
                    bestIdPower = pp[i];
                }
                if (elMs() > budgetDeep) break;
            }
        }
        if (bestIdIdx >= 0) {
            d.hasId = true;
            d.id = st.cands[bestIdIdx].id;
            d.raw = false;
            if (bestIdPower > 0) d.power = bestIdPower;
            return d;
        }
        // 全部失败:按摆位几何分挑一个 id
        double bs = -1e18;
        for (auto& gc : pots) {
            if (gc.srcCand < 0) continue;
            Ball* t = c.g.findById(gc.targetId);
            if (!t) continue;
            double s = bestPotGeom(c.g, gc.cueX, gc.cueY, t);
            if (s > bs) { bs = s; bestIdIdx = gc.srcCand; }
        }
        if (bestIdIdx >= 0) {
            d.hasId = true;
            d.id = st.cands[bestIdIdx].id;
            d.raw = false;
            return d;
        }
        // 连几何分都没有 → 返回第一个引擎候选
        if (!st.cands.empty()) {
            d.hasId = true; d.id = st.cands[0].id; d.raw = false;
            return d;
        }
    }

    // ---------- 安全球(cue 存在:原始输出;cue null:id 输出)
    {
        struct SV { double score; double angle, power; int srcCand; double cueX, cueY; };
        std::vector<SV> svs;
        // 构造安全球:瞄向每个合法目标,多档力度(cue 存在时)
        // 预过滤:白球→目标球路径必须真清(余量 2R+0.7),否则擦碰=首触犯规
        if (!cueNull) {
            for (int tid : c.legalIds) {
                Ball* t = c.g.findById(tid);
                if (!t || !t->active) continue;
                if (!pathClear(c.g, cueX, cueY, t->x, t->y, cue, t, 2 * c.R + 0.7)) continue;
                double a = std::atan2(t->y - cueY, t->x - cueX);
                double pw[4] = {0.32, 0.45, 0.6, 0.75};
                for (int i = 0; i < 4; i++) {
                    if (elMs() > budgetHard - 2) break;
                    EvalResult e = evalSafety(c, a, pw[i]);
                    if (e.valid) svs.push_back({e.score, e.angle, e.power, -1, cueX, cueY});
                }
                if (elMs() > budgetHard - 2) break;
            }
        }
        // 引擎安全候选
        for (auto& gc : safeties) {
            if (elMs() > budgetHard - 1) break;
            if (!cueNull) {
                setCuePos(c.cueX, c.cueY);
                EvalResult e = evalSafety(c, gc.angle, gc.power);
                if (e.valid) svs.push_back({e.score + 0.05, e.angle, e.power, gc.srcCand, cueX, cueY});
            } else {
                if (gc.srcCand < 0) continue;
                setCuePos(gc.cueX, gc.cueY);
                EvalResult e = evalSafety(c, gc.angle, gc.power);
                if (e.valid) svs.push_back({e.score, gc.angle, gc.power, gc.srcCand, gc.cueX, gc.cueY});
            }
        }
        if (!svs.empty()) {
            const SV& best = *std::max_element(svs.begin(), svs.end(),
                [](const SV& a, const SV& b) { return a.score < b.score; });
            if (!cueNull) {
                d.raw = true; d.angle = best.angle; d.power = best.power;
            } else {
                d.hasId = true; d.id = st.cands[best.srcCand].id; d.raw = false;
                d.power = best.power;
            }
            return d;
        }
    }

    // ---------- 兜底
    if (!st.cands.empty()) {
        d.hasId = true; d.id = st.cands[0].id; d.raw = false;
        return d;
    }
    // 朝最近合法球推一杆
    double bd = 1e18, ang = 0;
    for (int tid : c.legalIds) {
        Ball* t = c.g.findById(tid);
        if (!t) continue;
        double dd = hypot2(t->x - cueX, t->y - cueY);
        if (dd < bd) { bd = dd; ang = std::atan2(t->y - cueY, t->x - cueX); }
    }
    d.raw = true; d.angle = ang; d.power = 0.5;
    return d;
}

// ============================================================ 开球
Decision decideBreak(Ctx& c, const State& st) {
    Decision d;
    Ball* cue = c.g.findById(0);
    if (!cue) {
        if (!st.cands.empty()) { d.hasId = true; d.id = st.cands[0].id; d.raw = false; }
        return d;
    }
    // 堆顶球 = 台面上第一颗非白球(引擎开球候选即瞄它)
    const Ball* apex = nullptr;
    for (auto& b : c.g.balls) if (b.active && b.id != 0) { apex = &b; break; }
    if (!apex) {
        if (!st.cands.empty()) { d.hasId = true; d.id = st.cands[0].id; d.raw = false; }
        return d;
    }
    double a0 = std::atan2(apex->y - cue->y, apex->x - cue->x);
    double bestScore = -1e18;
    double bestA = a0, bestP = 1.0;
    const double offs[] = {0, 0.7, -0.7, 1.5, -1.5, 2.4, -2.4};
    const double pws[] = {1.0, 0.9};
    for (double od : offs) {
        for (double pw : pws) {
            if (elMs() > 18) break;
            double a = a0 + rad(od);
            Game post;
            SimOut s = simShot(c.g, a, pw, &post);
            if (s.cuePotted || !s.hasFirst) continue;
            double sc = 0;
            bool winNow = false;
            for (auto& p : s.potted) {
                if (c.is8 && p.num == 8) { sc -= 0.3; continue; }  // 回摆
                if (c.seq && c.keyBall > 0 && p.num == c.keyBall) { winNow = true; continue; }
                if (c.rotation) sc += p.num * 0.05;
                else sc += 0.35;
            }
            if (winNow) { bestScore = 1e6; bestA = a; bestP = pw; break; }
            auto og = oppTargets(post, c);
            double opAv = availability(post, s.cueX, s.cueY, og);
            sc -= 0.15 * opAv;
            if (sc > bestScore) { bestScore = sc; bestA = a; bestP = pw; }
        }
        if (bestScore > 1e5) break;
    }
    d.raw = true; d.angle = bestA; d.power = bestP;
    return d;
}

}  // namespace

// ============================================================ 导出入口
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    tic();

    State st = parseState(stateJson ? stateJson : "{}");
    Ctx c;
    char buf[256];

    bool ok = buildCtx(st, c);
    if (!ok) {
        // 极端兜底:朝台面中心推
        out = "{\"angle\":0,\"power\":50,\"reason\":\"no-cue\"}";
        return out.c_str();
    }

    Decision d;
    if (c.breakShot && !st.cands.empty()) {
        d = decideBreak(c, st);
    } else {
        d = decideNormal(c, st);
    }

    if (d.hasId) {
        if (d.power > 0 && d.power <= 1.0) {
            std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.1f}", d.id.c_str(), d.power * 100.0);
        } else {
            std::snprintf(buf, sizeof buf, "{\"id\":\"%s\"}", d.id.c_str());
        }
    } else {
        double pwr = clampd(d.power, 0.1, 1.0) * 100.0;
        double angd = deg(d.angle);
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.1f}", angd, pwr);
    }
    out = buf;
    return out.c_str();
}
