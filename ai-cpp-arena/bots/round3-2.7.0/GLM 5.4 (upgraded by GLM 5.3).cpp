// algo.cpp — 一杆清台 C++ 台球算法
// 策略：自建候选(几何+路径检测) -> 快速模拟校准(角度/力度) -> 评估进球后走位 -> 选最优；无进球球则打安全球
// 最新版兼容：
//   - 三球 / 六球：规则同九球（先碰最小号，进 3/6 号获胜），显式分支处理
//   - 自由球（ball-in-hand）：原生处理 —— 白球不在台面时自己搜索摆位并返回 {"cue":[x,y]}；
//     白球已摆好时同时验证「候选 id 路径」（把白球放到候选 cueX/cueY 上重建角度实弹验证）
//     与「当前白球位置的原始角度路径」，取更优者
//   - 新版 state 携带 legal 字段（合法目标球号），优先采用，不盲信候选/自己的分组推断
// 稳健性原则：候选角度一律重建后用内置物理实弹验证 + 角度/球位抖动压力测试，不无条件信任几何解
#include "player_api.h"

#include <chrono>
#include <set>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

using namespace yigan;

namespace {

using Clock = std::chrono::steady_clock;
Clock::time_point g_t0;
double elapsedMs() { return std::chrono::duration<double, std::milli>(Clock::now() - g_t0).count(); }
bool g_debug = false;

// 八球分组跟踪
std::set<int> g_lastBalls; bool g_haveLast = false; bool g_lastOpen = true; int g_group = -1;
Game g_lastGame; double g_lastAng = 0, g_lastPow = 0; bool g_lastValid = false; bool g_lastWasPot = false;
std::vector<int> g_lastPotted;
Game g_exact; bool g_haveExact = false;
int g_safeStreak = 0;
int fastShoot(Game& t, double angle, double power, int targetId);

// 精确局面对账（取整坐标）是否一致
bool exactMatches(Game& e, const State& st) {
    for (auto& b : st.balls) {
        Ball* x = e.findById(b.id);
        if (!x || !x->active) return false;
        if ((int)x->x != (int)b.x || (int)x->y != (int)b.y) return false;
    }
    for (auto& x : e.balls) {
        if (x.id == 0 || !x.active) continue;
        bool found = false;
        for (auto& b : st.balls) if (b.id == x.id) { found = true; break; }
        if (!found) return false;
    }
    return true;
}
void copyExact(Game& g, Game& e) {
    for (auto& b : g.balls) { Ball* x = e.findById(b.id); if (x) { b.x = x->x; b.y = x->y; } }
}

// UTF-8 关键字："三球"=E4 B8 89 E7 90 83，"六球"=E5 85 AD E7 90 83
bool gameIs3Ball(const std::string& s) { return s.find("\xE4\xB8\x89\xE7\x90\x83") != std::string::npos; }
bool gameIs6Ball(const std::string& s) { return s.find("\xE5\x85\xAD\xE7\x90\x83") != std::string::npos; }

Mode modeFrom(const std::string& s) {
    // ---- 三球 / 六球（最新版模式）：规则同九球，内部映射为 M_9BALL，胜负关键球号在 Ctx::winKey 中显式区分 ----
    if (gameIs3Ball(s)) return M_9BALL;
    if (gameIs6Ball(s)) return M_9BALL;
    if (s.find("\xE5\x85\xAB\xE7\x90\x83") != std::string::npos) return M_8BALL;   // 八球
    if (s.find("\xE4\xB9\x9D\xE7\x90\x83") != std::string::npos) return M_9BALL;   // 九球
    if (s.find("\xE5\x8D\x81\xE7\x90\x83") != std::string::npos) return M_10BALL;  // 十球
    if (s.find("\xE8\xBD\xAE\xE8\xBD\xAC") != std::string::npos) return M_ROTATION;
    if (s.find("\xE6\x96\xAF\xE8\xAF\xBA\xE5\x85\x8B") != std::string::npos) return s.find('6') != std::string::npos ? M_SNOOKER6 : M_SNOOKER;
    return M_8BALL;
}
bool isSnooker(Mode m) { return m == M_SNOOKER || m == M_SNOOKER6; }

BallType typeFrom(char c) {
    switch (c) {
        case 'S': return SOLID; case 'T': return STRIPE; case 'E': return EIGHT;
        case 'Q': return CUE;   case 'R': return RED;    case 'C': return COLOR;
    }
    return SOLID;
}

struct Ctx {
    Game g;
    std::set<int> legal; int myGroup = -1;
    bool ballOnRed = true;
    int myScore = 0;
    int winKey = 9;        // 九球=9 十球=10 三球=3 六球=6（打进即获胜）
    bool small36 = false;  // 显式标记：三球 / 六球模式
};

void buildCtx(const State& st, Ctx& cx) {
    Game& g = cx.g;
    g.mode = modeFrom(st.game);
    g.R = st.R > 0 ? st.R : 11.2;
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    for (auto& b : st.balls) {
        Ball nb; nb.id = b.id; nb.num = b.num; nb.type = typeFrom(b.type);
        nb.x = b.x; nb.y = b.y; nb.active = true;
        if (nb.type == COLOR) nb.value = nb.num;
        g.balls.push_back(nb);
    }
    if (!g.findById(0) && !st.cands.empty()) {
        Ball c; c.id = 0; c.type = CUE; c.x = st.cands[0].cueX; c.y = st.cands[0].cueY;
        g.balls.push_back(c);
    }
    g.players[0].name = "P0"; g.players[1].name = "P1";

    // 三球/六球显式分支：胜利关键球号
    if (gameIs3Ball(st.game)) { cx.winKey = 3; cx.small36 = true; }
    else if (gameIs6Ball(st.game)) { cx.winKey = 6; cx.small36 = true; }
    else if (g.mode == M_10BALL) cx.winKey = 10;
    else cx.winKey = 9;

    // 用精确坐标替换取整坐标：开球时用标准摆球，之后用上一杆模拟预测的精确局面对账
    if (st.breakShot && !cx.small36) {   // 三球/六球摆球（rackSmall）本地引擎没有，直接用 JSON 坐标
        Game ng = newGame(g.mode);
        if (exactMatches(ng, st)) copyExact(g, ng);
        g_haveExact = false;
    } else if (g_haveExact && exactMatches(g_exact, st)) {
        copyExact(g, g_exact);
    }
    g_exact = Game(); g_haveExact = false;

    // 八球分组：JSON 不带分组信息，cands 也不按分组过滤，只能自己跟踪
    if (g.mode == M_8BALL) {
        std::set<int> cur;
        for (auto& b : g.balls) if (b.id != 0 && b.active) cur.insert(b.id);
        if (st.breakShot || !g_haveLast) { g_group = -1; g_lastOpen = true; }
        else if (g_lastOpen && !st.openTable) {
            std::vector<int> myPotted;
            if (g_lastValid && g_lastWasPot) myPotted = g_lastPotted;
            std::vector<int> other;
            for (int id : g_lastBalls) if (!cur.count(id)) {
                bool mine = false; for (int m : myPotted) if (m == id) mine = true;
                if (!mine) other.push_back(id);
            }
            if (!myPotted.empty() && !cur.count(myPotted[0])) {
                Ball* b = g_lastGame.findById(myPotted[0]);
                if (b && b->num != 8) g_group = typeOfNum(b->num);
            } else if (!other.empty()) {
                int sol = 0, str = 0;
                for (int id : other) { Ball* b = g_lastGame.findById(id); if (b && b->num != 8) { if (b->num < 8) sol++; else str++; } }
                if (sol || str) g_group = (sol >= str) ? 1 : 0;
            }
        }
        g_lastBalls = cur; g_haveLast = true; g_lastOpen = st.openTable;
        cx.myGroup = st.openTable ? -1 : g_group;
        // 分桌后裁判候选只含我方组的球：用候选目标球类型纠错分组推断（比进球跟踪可靠）
        if (!st.openTable && !st.cands.empty()) {
            int grp = -1;
            for (auto& c : st.cands) {
                if (c.target <= 0 || c.target == 8) continue;
                int ty = typeOfNum(c.target);
                if (grp < 0) grp = ty;
                else if (grp != ty) { grp = -2; break; }   // 混合目标，不可判断
            }
            if (grp >= 0) { g_group = grp; cx.myGroup = grp; }
        }
        g.players[st.current].group = cx.myGroup;
        g.players[1 - st.current].group = cx.myGroup < 0 ? -1 : 1 - cx.myGroup;
    }
    if (isSnooker(g.mode)) {
        bool isColor = st.target.find("color") != std::string::npos;
        for (char ch : st.target) if (ch >= '0' && ch <= '9') isColor = true;
        bool haveInfo = st.target.find("red") != std::string::npos || isColor;
        if (!haveInfo) {
            bool anyRed = false, anyColor = false;
            for (auto& c : st.cands) {
                Ball* b = g.findById(c.target); if (!b) continue;
                if (b->type == RED) anyRed = true; else if (b->type == COLOR) anyColor = true;
            }
            if (anyRed && !anyColor) isColor = false; else if (anyColor && !anyRed) isColor = true;
        }
        cx.ballOnRed = !isColor;
        int reds = 0; for (auto& b : g.balls) if (b.active && b.type == RED) reds++;
        g.redsLeft = reds;
        if (reds == 0) g.ballOn = "last-color";
        else g.ballOn = cx.ballOnRed ? "red" : "color";
    }
    // 合法目标集合：按规则自己算（裁判给的 cands 不按分组/阶段过滤，不可信）
    for (auto* b : legalTargets(g)) cx.legal.insert(b->id);
    JParser jp(st.raw.c_str());
    JVal root = jp.parse();
    // 最新版 state 带 legal 字段（合法目标球号列表）——权威来源，优先采用
    const JVal& lg = root["legal"];
    if (lg.isArr() && lg.size() > 0) {
        std::set<int> nums;
        for (size_t i = 0; i < lg.size(); i++) nums.insert((int)lg[i].n());
        std::set<int> auth;
        for (auto& b : g.balls)
            if (b.id != 0 && b.active && nums.count(b.num)) auth.insert(b.id);
        if (!auth.empty()) cx.legal = auth;
    }
    const JVal& pl = root["players"];
    if (pl.isArr() && pl.size() > (size_t)st.current) cx.myScore = (int)pl[(size_t)st.current][1].n();
}

// ------------------------------------------------------------- 快速模拟
int fastShoot(Game& t, double angle, double power, int targetId) {
    Ball* cue = t.cueBall();
    if (!cue) return 0;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    power = clampd(power, 0.1, 1.0);
    double speed = 230 + power * 1270;
    cue->vx = std::cos(angle) * speed;
    cue->vy = std::sin(angle) * speed;
    for (int steps = 0; steps < STEP_CAP; steps++) {
        bool moving = false;
        for (auto& b : t.balls) {
            if (!b.active) continue;
            if (std::fabs(b.vx) + std::fabs(b.vy) > REST_SPEED) { moving = true; break; }
        }
        if (!moving) break;
        simulateStep(t, DT);
        if (targetId >= 0) {
            Ball* tb = t.findById(targetId);
            if (!tb) return 0;
            if (!tb->active) { /* 已进袋，继续跑完检查白球 */ }
            else if (t.firstContact && std::fabs(tb->vx) + std::fabs(tb->vy) < REST_SPEED) return 0;  // 碰到了但没进
            else if (t.firstContact && t.firstContact != tb) return 0;                                // 先碰了别的球
        }
    }
    for (auto& b : t.balls) if (b.active) { b.vx = b.vy = 0; }
    return 1;
}

std::vector<Ball*> activeObj(Game& t) {
    std::vector<Ball*> v;
    for (auto& b : t.balls) if (b.active && b.id != 0) v.push_back(&b);
    return v;
}

// 进球后下一条的合法目标
std::vector<Ball*> nextTargets(Game& t, const Ctx& cx, const std::vector<Ball*>& potted) {
    std::vector<Ball*> out, all = activeObj(t);
    Mode m = t.mode;
    // 九球/十球/三球/六球/轮转：始终先碰号码最小的球（三球/六球内部映射为 M_9BALL）
    if (m == M_9BALL || m == M_10BALL || m == M_ROTATION) {
        Ball* low = nullptr;
        for (auto* b : all) if (!low || b->num < low->num) low = b;
        if (low) out.push_back(low);
        return out;
    }
    if (m == M_8BALL) {
        int grp = cx.myGroup;
        if (cx.g.openTable) {
            for (auto* b : potted) if (b->num != 8) { grp = typeOfNum(b->num); break; }
        }
        if (grp < 0) { for (auto* b : all) if (b->num != 8) out.push_back(b); }
        else {
            for (auto* b : all) if (b->num != 8 && typeOfNum(b->num) == grp) out.push_back(b);
            if (out.empty()) for (auto* b : all) if (b->num == 8) out.push_back(b);
        }
        return out;
    }
    bool pottedRed = false, pottedColor = false;
    for (auto* b : potted) { if (b->type == RED) pottedRed = true; else if (b->type == COLOR) pottedColor = true; }
    if (cx.ballOnRed) {
        if (pottedRed) for (auto* b : all) if (b->type == COLOR) out.push_back(b);
    } else {
        if (pottedColor) {
            for (auto* b : all) if (b->type == RED) out.push_back(b);
            if (out.empty()) for (auto* b : all) if (b->type == COLOR) out.push_back(b);
        }
    }
    return out;
}

// 对手下一条的目标（用于安全球评估）
std::vector<Ball*> oppTargets(Game& t, const Ctx& cx) {
    std::vector<Ball*> out, all = activeObj(t);
    Mode m = t.mode;
    if (m == M_9BALL || m == M_10BALL || m == M_ROTATION) return nextTargets(t, cx, all);
    if (m == M_8BALL) {
        int grp = cx.g.openTable ? -1 : (cx.myGroup < 0 ? -1 : 1 - cx.myGroup);
        if (grp < 0) { for (auto* b : all) if (b->num != 8) out.push_back(b); }
        else {
            for (auto* b : all) if (b->num != 8 && typeOfNum(b->num) == grp) out.push_back(b);
            if (out.empty()) for (auto* b : all) if (b->num == 8) out.push_back(b);
        }
        return out;
    }
    if (cx.ballOnRed) { for (auto* b : all) if (b->type == COLOR) out.push_back(b); }
    else {
        for (auto* b : all) if (b->type == RED) out.push_back(b);
        if (out.empty()) for (auto* b : all) if (b->type == COLOR) out.push_back(b);
    }
    return out;
}

struct Option {
    double angle = 0, power = 0.5, score = -1e9;
    bool usable = false, win = false;
    int robust = 0;
};

// 对跑完的局面积分（t 为击球后局面）
void scoreResult(const Game& g, const Ctx& cx, Game& t, Option& o) {
    std::vector<Ball*> potted; bool cuePotted = false;
    for (int id : t.pottedThisShot) {
        if (id == 0) { cuePotted = true; continue; }
        Ball* b = t.findById(id); if (b) potted.push_back(b);
    }
    Ball* first = t.firstContact;
    bool legalContact = first && cx.legal.count(first->id) > 0;
    o.usable = false; o.win = false;
    if (cuePotted || !first || !legalContact) {
        o.score = -1e6 + (first ? 1000 : 0) + (legalContact ? 500 : 0) + (cuePotted ? 0 : 2000);
        return;
    }
    int pts = 0; bool eightPotted = false;
    for (auto* b : potted) {
        if (g.mode == M_8BALL) { if (b->num == 8) eightPotted = true; else pts++; }
        else if (g.mode == M_ROTATION) pts += b->num;
        else if (isSnooker(g.mode)) pts += (b->type == RED ? 1 : b->value);
        else pts++;
    }
    if (g.mode == M_8BALL && eightPotted) {
        // 黑八只有在「我方组其他球已清完」时入袋才是胜利；提前入袋 = 判负。
        // 注意本引擎 typeOfNum(8)=花色，花色组的合法集会包含黑八，不能据此判胜。
        bool cleared = true;
        for (auto& b : g.balls) {
            if (b.id == 0 || !b.active || b.num == 8) continue;
            if (cx.legal.count(b.id)) { cleared = false; break; }
        }
        if (cleared && !cuePotted) { o.win = true; o.score = 1e9; o.usable = true; return; }
        if (g.breakShot) { /* 开球进黑八会回摆，不判负 */ }
        else { o.score = -2e9; return; }
    }
    // 九球/十球/三球/六球：关键球（9/10/3/6，由 Ctx::winKey 显式给出）入袋即获胜
    if (g.mode == M_9BALL || g.mode == M_10BALL) {
        for (auto* b : potted) if (b->num == cx.winKey) { o.win = true; o.score = 1e9; o.usable = true; return; }
    }
    if (g.mode == M_ROTATION && cx.myScore + pts >= 61) { o.win = true; o.score = 1e9; o.usable = true; return; }

    o.usable = true;
    double score;
    if (pts > 0) {
        if (isSnooker(g.mode))
            for (int id : t.pottedThisShot) { Ball* b = t.findById(id); if (b && b->type == COLOR) respot(t, b); }
        double W = (g.mode == M_ROTATION) ? 6 : (isSnooker(g.mode) ? 10 : 60);
        score = 1000 + pts * W;
        Ball* cue = t.cueBall();
        auto targets = nextTargets(t, cx, potted);
        double best = 0; int count = 0;
        if (cue) {
            for (auto* tg : targets) {
                for (auto& p : POCKETS) {
                    if (hypot2(p.x - tg->x, p.y - tg->y) < 2 * t.R) continue;
                    Cand c;
                    if (potCandidate(t, cue, tg, p, cue->x, cue->y, c)) {
                        count++; if (c.score > best) best = c.score;
                    }
                }
            }
        }
        if (count) score += 500 + best + 40 * std::min(count, 6);
        else score -= 300;
    } else {
        Ball* cue = t.cueBall();
        auto opp = oppTargets(t, cx);
        double minD = 1e9; bool allBlocked = !opp.empty();
        if (cue) {
            for (auto* tg : opp) {
                double d = hypot2(tg->x - cue->x, tg->y - cue->y);
                if (d < minD) minD = d;
                if (pathClear(t, cue->x, cue->y, tg->x, tg->y, cue, tg, 2 * t.R - 0.5)) allBlocked = false;
            }
        }
        score = 100 + (cue ? std::min(minD, 700.0) * 0.6 + (allBlocked ? 400 : 0) : 0);
    }
    score -= o.power * 40;
    o.score = score;
}

// 完整模拟并打分。requirePot: 目标必须进袋
bool evaluate(const Game& g, const Ctx& cx, double angle, double power, int targetId,
              bool requirePot, Option& o) {
    Game t = g;
    o.angle = angle; o.power = power;
    if (fastShoot(t, angle, power, requirePot ? targetId : -1) == 0) { o.usable = false; o.score = -1e5; return false; }
    scoreResult(g, cx, t, o);
    return o.usable;
}

// 数值校准：搜索真正能进球的角度/力度（低力度优先，离散误差小）
bool calibrate(Game& g, const Ctx& cx, const Cand& c, double& outA, double& outP, Option& best) {
    Ball* cue = g.cueBall();
    Ball* tg = g.findById(c.targetId);
    if (!cue || !tg) return false;
    const Pocket& pk = POCKETS[c.pocketIdx >= 0 && c.pocketIdx < 6 ? c.pocketIdx : 0];
    double cueDist = hypot2(tg->x - cue->x, tg->y - cue->y);
    double objDist = hypot2(pk.x - tg->x, pk.y - tg->y);
    double need = (std::sqrt(2.0 * FRICTION * (cueDist + objDist * 0.6 + 60)) - 230) / 1270.0 / std::max(0.35, std::cos(c.cutDeg * PI / 180.0));
    double pw[7] = { clampd(need * 1.15, 0.12, 0.95), clampd(need * 1.4, 0.12, 0.95), clampd(need * 1.8, 0.12, 0.95),
                     clampd(c.power, 0.12, 0.95), 0.5, 0.65, 0.8 };
    Option o;
    for (double p : pw) {
        if (evaluate(g, cx, c.angle, p, c.targetId, true, o) && o.usable) { outA = c.angle; outP = p; best = o; return true; }
    }
    const double step = 0.15 * PI / 180.0;
    for (int ring = 1; ring <= (g_safeStreak >= 3 ? 6 : 3); ring++) {
        for (int sign = -1; sign <= 1; sign += 2) {
            double a = c.angle + sign * ring * step;
            for (int i = 0; i < 3; i++) {
                if (evaluate(g, cx, a, pw[i], c.targetId, true, o) && o.usable && !o.win) { outA = a; outP = pw[i]; best = o; return true; }
            }
        }
    }
    return false;
}

// 稳健性：角度微扰 + 球位扰动（输入坐标是取整的）下仍能进球的次数
Game jitter(const Game& g, int v) {
    Game j = g;
    for (auto& b : j.balls) {
        if (!b.active) continue;
        if (v == 0) { b.x += ((b.id * 37) % 7) / 7.0; b.y += ((b.id * 53) % 7) / 7.0; }
        else { b.x += 0.5; b.y += ((b.id * 29) % 5) / 5.0; }
    }
    return j;
}
int robustness(const Game& g, const Ctx& cx, int targetId, double a, double p) {
    int ok = 0; Option o;
    for (double d : {-0.2, 0.2})
        if (evaluate(g, cx, a + d * PI / 180.0, p, targetId, true, o) && o.usable) ok++;
    for (int v = 0; v < 2; v++) {
        Game j = jitter(g, v);
        if (evaluate(j, cx, a, p, targetId, true, o) && o.usable) ok++;
    }
    return ok;
}
// 安全球稳健性：球位扰动下首触仍合法的次数
int safetyRobust(const Game& g, const Ctx& cx, double a, double p) {
    int ok = 0; Option o;
    for (int v = 0; v < 2; v++) {
        Game j = jitter(g, v);
        if (evaluate(j, cx, a, p, -1, false, o) && o.usable) ok++;
    }
    return ok;
}

const char* fmt(char* buf, const Option& o, const char* rs) {
    std::snprintf(buf, 160, "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"%s\"}", o.angle * 180.0 / PI, o.power * 100, rs);
    return buf;
}

// ============================ 自由球（ball-in-hand）工具 ============================

// 摆位合法性：比引擎 validCuePosition 略保守（边距 +3、球距 2R+2.5、袋口 mouth+R+2.5）
bool validPlace(const Game& g, double x, double y) {
    double R = g.R;
    if (x < TABLE_X + R + 3 || x > TABLE_X + TABLE_W - R - 3) return false;
    if (y < TABLE_Y + R + 3 || y > TABLE_Y + TABLE_H - R - 3) return false;
    for (auto& b : g.balls)
        if (b.active && b.id != 0 && hypot2(b.x - x, b.y - y) < 2 * R + 2.5) return false;
    for (auto& p : POCKETS)
        if (hypot2(p.x - x, p.y - y) < pocketMouth(p) + R + 2.5) return false;
    return true;
}

// 候选的 pocket 字段 -> POCKETS 下标（兼容中文名 "左上角袋" 与短名 "tl" 两种格式）
int pocketByName(const std::string& n) {
    if (n.empty() || n == "-") return -1;
    for (int i = 0; i < 6; i++) {
        if (n == POCKETS[i].name) return i;
        if (n == POCKETS[i].id) return i;
    }
    return -1;
}

// 把白球摆到 (x,y) 并按直线进球线路评估（三/六/九/十球及各模式的通用自由球验证）
// 成功时 o 为验证过的击球选项，返回综合分；失败返回 -1e18
double evalPlacement(Game& gg, const Ctx& cx, Ball* tg, int pocketIdx, double x, double y, Option& o) {
    Ball* cue = gg.cueBall();
    if (!cue || !tg) return -1e18;
    cue->x = x; cue->y = y; cue->vx = cue->vy = 0; cue->active = true;
    const Pocket& pk = POCKETS[pocketIdx];
    Vec od = normv(pk.x - tg->x, pk.y - tg->y);
    double gx = tg->x - od.x * 2 * gg.R, gy = tg->y - od.y * 2 * gg.R;
    double ang = std::atan2(gy - y, gx - x);
    double cueDist = hypot2(gx - x, gy - y);
    double objDist = hypot2(pk.x - tg->x, pk.y - tg->y);
    // 白球到目标线路被其他球挡住则作废（含目标球自身以外的所有球）
    if (!pathClear(gg, x, y, gx, gy, cue, tg, 2 * gg.R - 0.5)) return -1e18;
    if (!pathClear(gg, tg->x, tg->y, pk.x, pk.y, tg, cue, 2 * gg.R - 0.5)) return -1e18;
    double need = (std::sqrt(2.0 * FRICTION * (cueDist + objDist + 80)) - 230) / 1270.0;
    double pws[4] = { clampd(need * 1.2, 0.18, 0.92), clampd(need * 1.55, 0.2, 0.92),
                      clampd(need * 1.95, 0.22, 0.95), 0.5 };
    double bestS = -1e18; Option bo;
    for (double p : pws) {
        Option cur;
        if (!evaluate(gg, cx, ang, p, tg->id, true, cur) || !cur.usable) continue;
        if (cur.win) { o = cur; o.power = clampd(p, 0.2, 0.95); return 1e9 + 100; }
        int rb = robustness(gg, cx, tg->id, ang, p);
        double s = cur.score + rb * 80 - (rb == 0 ? 3000 : 0) - p * 30;   // 低力度优先：离散物理误差小
        if (s > bestS) { bestS = s; bo = cur; bo.power = clampd(p, 0.2, 0.95); bo.robust = rb; }
    }
    if (bestS > -1e17) { o = bo; }
    return bestS;
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    g_t0 = Clock::now();
    g_debug = std::getenv("YG_DEBUG") != nullptr;
    char buf[256];

    State st = parseState(stateJson);
    Ctx cx; buildCtx(st, cx);
    Game& g = cx.g;

    bool haveCueBall = false;
    for (auto& b : g.balls) if (b.id == 0 && b.active) haveCueBall = true;

    // ===================== 自由球阶段 A：白球不在台面（inHand 且无白球）=====================
    // 最新版协议：此时返回 {"cue":[x,y]} 由引擎摆位（原生自由球处理），随后会再次调用来出杆。
    // 自己搜索「直线进球」摆位（进球率最高、对物理误差最不敏感），候选自带的摆位也一并实弹验证。
    if (st.inHand && !haveCueBall) {
        struct FB { double x, y, score; int candIdx; };   // candIdx>=0 表示该摆位来自候选
        FB best{0, 0, -1e18, -1};
        Option bestO; bestO.power = 0.5;

        // 1) 自己搜索：每个合法目标 x 每个袋口，沿「目标->袋口」反向延长线上取摆位（直线进球）
        std::vector<Ball*> targets;
        for (auto& b : g.balls) if (b.active && b.id != 0 && cx.legal.count(b.id)) targets.push_back(&b);
        int sims = 0;
        for (auto* tg : targets) {
            for (int pi = 0; pi < 6; pi++) {
                const Pocket& pk = POCKETS[pi];
                if (hypot2(pk.x - tg->x, pk.y - tg->y) < 2 * g.R) continue;
                Vec od = normv(pk.x - tg->x, pk.y - tg->y);
                double gx = tg->x - od.x * 2 * g.R, gy = tg->y - od.y * 2 * g.R;
                const double backs[7] = {70, 110, 155, 205, 260, 330, 420};
                for (double bk : backs) {
                    double px = gx - od.x * bk, py = gy - od.y * bk;
                    if (!validPlace(g, px, py)) continue;
                    // 摆位不能压在白球->目标的延长线路之外：validPlace 已保证不压球
                    Option o;
                    double s = evalPlacement(g, cx, tg, pi, px, py, o);
                    sims++;
                    if (s > best.score) {
                        best = {px, py, s, -1}; bestO = o;
                        if (s > 1e9) break;   // 直接赢球的摆位，立刻采用
                    }
                    if (elapsedMs() > 600 || sims > 90) break;
                }
                if (best.score > 1e9 || elapsedMs() > 600 || sims > 90) break;
            }
            if (best.score > 1e9 || elapsedMs() > 600 || sims > 90) break;
        }

        // 2) 候选自带的摆位：候选角度不可信，按袋口/目标重建直线线路后同样实弹验证
        for (size_t ci = 0; ci < st.cands.size(); ci++) {
            const CandInfo& c = st.cands[ci];
            int pi = pocketByName(c.pocket);
            if (pi < 0) continue;
            // 候选 target 字段是球号（新协议）；按球号找球（斯诺克红球可能多颗匹配，逐颗试）
            std::vector<Ball*> cands_tg;
            for (auto& b : g.balls) if (b.active && b.id != 0 && b.num == c.target) cands_tg.push_back(&b);
            if (cands_tg.empty()) continue;
            if (!validPlace(g, c.cueX, c.cueY)) continue;
            for (auto* tg : cands_tg) {
                if (!cx.legal.count(tg->id)) continue;
                Option o;
                double s = evalPlacement(g, cx, tg, pi, c.cueX, c.cueY, o);
                if (s > best.score) { best = {c.cueX, c.cueY, s, (int)ci}; bestO = o; }
            }
            if (best.score > 1e9 || elapsedMs() > 750) break;
        }

        // 3) 兜底：一个没验证出进球的摆位也照常给（宁可选个中台位置），引擎会再给出杆机会
        if (best.score < -1e17) {
            double bx = TABLE_X + TABLE_W * 0.3, by = TABLE_Y + TABLE_H * 0.5;
            for (int t = 0; t < 200 && !validPlace(g, bx, by); t++) { bx -= 12; if (bx < TABLE_X + 40) { bx = TABLE_X + TABLE_W * 0.3; by += 15; } }
            best = {bx, by, -100, -1};
        }

        // 返回：新版引擎取 "cue"（原生摆位）；旧引擎忽略未知字段、按 "id" 用候选自带摆位
        std::string idStr = "A1";
        if (best.candIdx >= 0) idStr = st.cands[(size_t)best.candIdx].id;
        std::snprintf(buf, sizeof buf,
                      "{\"id\":\"%s\",\"cue\":[%.0f,%.0f],\"power\":%.0f,\"reason\":\"freeball-place\"}",
                      idStr.c_str(), best.x, best.y, bestO.power * 100);
        out = buf;
        g_lastValid = false;
        return out.c_str();
    }

    Ball* cue = g.cueBall();

    // 记录本杆，供下一条推断分组 / 精确坐标
    auto record = [&](double a, double p, bool pot) {
        g_lastGame = g; g_lastAng = a; g_lastPow = p; g_lastValid = true; g_lastWasPot = pot;
        g_lastPotted.clear();
        Game t = g; fastShoot(t, a, p, -1);
        for (int id : t.pottedThisShot) if (id != 0) g_lastPotted.push_back(id);
        g_exact = t; g_haveExact = true;
    };

    // 无候选/无白球：朝最近的球轻接
    if (st.cands.empty() || !cue) {
        double bestD = 1e18, ang = 0;
        for (auto& b : g.balls) {
            if (b.id == 0 || !b.active) continue;
            double d = hypot2(b.x - cue->x, b.y - cue->y);
            if (d < bestD) { bestD = d; ang = std::atan2(b.y - cue->y, b.x - cue->x); }
        }
        std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":40,\"reason\":\"fallback\"}", ang * 180.0 / PI);
        out = buf; return out.c_str();
    }

    // 开球：搜索不犯规、进球多的开球方式
    if (st.breakShot) {
        Ball* apex = nullptr;
        for (auto& b : g.balls) if (b.id != 0 && b.active) { apex = &b; break; }
        if (apex) {
            double base = std::atan2(apex->y - cue->y, apex->x - cue->x);
            Option best; bool have = false;
            for (double da : {-0.5, 0.0, 0.5}) {
                for (double p : {1.0, 0.92, 0.84}) {
                    Option o;
                    if (!evaluate(g, cx, base + da * PI / 180.0, p, -1, false, o) || !o.usable) continue;
                    if (!have || o.score > best.score) { best = o; have = true; }
                }
            }
            if (have) { record(best.angle, best.power, false); g_safeStreak = 0; out = fmt(buf, best, "break"); return out.c_str(); }
        }
        g_lastValid = false;
        out = "{\"id\":\"A1\"}"; return out.c_str();
    }

    // ===================== 自由球阶段 B：白球已摆好，候选带各自摆位（cueX/cueY）=====================
    // 新版引擎：返回 id 时白球会放到该候选摆位并执行其角度（力度可用 power 覆盖）；
    //          返回 angle 时按当前白球位置执行。两条路径都实弹验证后取更优。
    struct IdOpt { std::string id; double score = -1e18; double power = 0.5; bool win = false; };
    IdOpt bestId;
    if (st.inHand && cue) {
        for (auto& c : st.cands) {
            int pi = pocketByName(c.pocket);
            if (pi < 0) continue;   // 安全球/开球候选角度无法重建，跳过 id 路径
            std::vector<Ball*> tgs;
            for (auto& b : g.balls) if (b.active && b.id != 0 && b.num == c.target) tgs.push_back(&b);
            bool anyLegal = false;
            for (auto* t : tgs) if (cx.legal.count(t->id)) anyLegal = true;
            if (!anyLegal) continue;
            Game gg = g;
            Ball* gc = gg.cueBall();
            gc->x = c.cueX; gc->y = c.cueY; gc->vx = gc->vy = 0;
            for (auto* tb : tgs) {
                if (!cx.legal.count(tb->id)) continue;
                Ball* tg = gg.findById(tb->id);
                // 候选角度不可信：按目标+袋口重建几何直线
                Vec od = normv(POCKETS[pi].x - tg->x, POCKETS[pi].y - tg->y);
                double gx = tg->x - od.x * 2 * gg.R, gy = tg->y - od.y * 2 * gg.R;
                double ang = std::atan2(gy - gc->y, gx - gc->x);
                double cp = clampd(c.powerPct > 1.5 ? c.powerPct / 100.0 : (c.powerPct > 0 ? c.powerPct : 0.5), 0.18, 0.95);
                double pws[3] = {cp, clampd(cp * 0.75, 0.18, 0.95), clampd(cp * 1.3, 0.18, 0.95)};
                for (double p : pws) {
                    Option o;
                    if (!evaluate(gg, cx, ang, p, tg->id, true, o) || !o.usable) continue;
                    int rb = o.win ? 4 : robustness(gg, cx, tg->id, ang, p);
                    double s = o.score + rb * 60 - (rb == 0 ? 3000 : 0);
                    if (o.win) s = 1e9 + 100;
                    if (s > bestId.score) { bestId.score = s; bestId.id = c.id; bestId.power = p; bestId.win = o.win; }
                }
            }
            if (bestId.win || elapsedMs() > 500) break;
        }
    }

    // 自建候选（带路径检测），按评分从高到低校准
    std::vector<Cand> mine = buildCandidates(g);
    // 黑八风险：黑八在台且我方组未清完时，避免任何可能把它带进袋的杆
    //（本引擎里花色组合法集含黑八，所以不能只看 legal）
    bool eightDanger = false, eightIsWin = true;
    if (g.mode == M_8BALL)
        for (auto& b : g.balls) {
            if (b.num == 8 && b.active) eightDanger = true;
            if (b.id != 0 && b.active && b.num != 8 && cx.legal.count(b.id)) eightIsWin = false;
        }
    if (g.mode == M_8BALL && !eightDanger) eightIsWin = true;
    std::vector<Option> opts;
    Option bestFoul; bool haveFoul = false;
    int potTried = 0, calibOk = 0, nPotCands = 0;

    for (auto& c : mine) {
        if (c.isSafety) continue;
        // 未清完时不要校准以黑八为目标的杆（浪费预算且有风险）
        if (g.mode == M_8BALL && !eightIsWin) {
            Ball* tb = g.findById(c.targetId);
            if (tb && tb->num == 8) continue;
        }
        nPotCands++;
        if (potTried >= 1 && elapsedMs() > (g_safeStreak >= 3 ? 40.0 : 35.0)) break;
        if (potTried >= (g_safeStreak >= 3 ? 8 : 6)) break;
        potTried++;
        double a, p; Option o;
        if (!calibrate(g, cx, c, a, p, o)) continue;
        calibOk++;
        if (o.win) { opts.push_back(o); continue; }
        o.robust = robustness(g, cx, c.targetId, a, p);
        if (eightDanger && o.robust < 2) continue;   // 黑八还在台上：宁可不冒进球带动黑八的风险
        o.score += o.robust * 40 - (o.robust == 0 ? 400 : 0);
        opts.push_back(o);
    }

    const Option* best = nullptr;
    for (auto& o : opts) if (o.usable && (!best || o.score > best->score)) best = &o;

    if (!best) {
        // 安全球：朝合法目标球打，力度刚好够碰到；尝试不同撞击点让白球远离对手目标
        double bestScore = -1e9;
        for (auto& c : mine) {
            if (!c.isSafety) continue;
            Ball* tg = g.findById(c.targetId); if (!tg) continue;
            if (!pathClear(g, cue->x, cue->y, tg->x, tg->y, cue, tg, 2 * g.R - 0.5)) continue;
            double d = hypot2(tg->x - cue->x, tg->y - cue->y);
            double need = (std::sqrt(2.0 * FRICTION * (d + 40)) - 230) / 1270.0;
            double pw = clampd(need * 1.3, 0.15, 0.7);
            double a1 = std::asin(std::min(1.0, 0.55 * 2 * g.R / d)), a2 = std::asin(std::min(1.0, 0.85 * 2 * g.R / d));
            for (double da : {0.0, a1, -a1, a2, -a2}) {
                double ang = c.angle + da;
                // 偏角后仍需能碰到目标球
                if (da != 0.0) {
                    double px = cue->x + std::cos(ang) * d, py = cue->y + std::sin(ang) * d;
                    if (hypot2(px - tg->x, py - tg->y) >= 2 * g.R - 1.0) continue;
                }
                Option o;
                if (evaluate(g, cx, ang, pw, c.targetId, false, o)) {
                    if (o.usable) {
                        Option s = o;
                        s.robust = safetyRobust(g, cx, ang, pw);
                        s.score = o.score + s.robust * 300 - ((eightDanger && s.robust < 2) ? 2000 : 0);
                        if (s.score > bestScore) { opts.push_back(s); bestScore = s.score; }
                    }
                } else if (!haveFoul || o.score > bestFoul.score) { bestFoul = o; haveFoul = true; }
                if (elapsedMs() > 35) break;
            }
            if (elapsedMs() > 35) break;
        }
        for (auto& o : opts) if (o.usable && (!best || o.score > best->score)) best = &o;
    }

    if (g_debug) {
        static int dumpN = 0;
        if (dumpN < 8) { FILE* df = std::fopen(("ystate" + std::to_string(dumpN++) + ".json").c_str(), "w"); if (df) { std::fputs(stateJson, df); std::fclose(df); } }
        FILE* f = std::fopen("ydebug.log", "a");
        if (f) {
            std::fprintf(f, "t=%.1fms cands=%zu potcands=%d tried=%d calibOk=%d opts=%zu best=%s idBest=%.0f inHand=%d cue=(%.0f,%.0f) open=%d legal:",
                         elapsedMs(), mine.size(), nPotCands, potTried, calibOk, opts.size(), best ? "yes" : "no", bestId.score, (int)st.inHand, cue->x, cue->y, (int)st.openTable);
            for (int id : cx.legal) { Ball* b = g.findById(id); if (b) std::fprintf(f, " %d/%d", id, b->num); }
            if (best) {
                Game t = g; fastShoot(t, best->angle, best->power, -1);
                std::fprintf(f, " | shot ang=%.1f pow=%.0f first=%d potted:", best->angle * 180 / PI, best->power * 100, t.firstContact ? t.firstContact->num : -1);
                for (int id : t.pottedThisShot) std::fprintf(f, " %d", id);
            }
            std::fprintf(f, "\n");
            std::fclose(f);
        }
    }

    // ===================== 最终决策 =====================
    // 自由球阶段 B：候选 id 路径（已实弹验证 + 稳健性）与当前白球的 angle 路径比较。
    // id 路径需要明显优势才采用（angle 路径完全由自己控制，且白球已按自己的意图摆好）。
    if (st.inHand && best && bestId.score > -1e17) {
        double angScore = best->win ? 1e9 + 200 : best->score;
        if (bestId.score > angScore + 150) {
            // 角度由引擎候选决定，无法精确预测结果，放弃本杆对账记录
            g_lastValid = false; g_haveExact = false;
            std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"freeball-id\"}",
                         bestId.id.c_str(), clampd(bestId.power, 0.2, 0.95) * 100);
            g_safeStreak = bestId.win ? 0 : g_safeStreak + 1;
            out = buf; return out.c_str();
        }
    }

    if (best) {
        const char* rs = best->win ? "win" : (best->score >= 900 ? "pot" : "safe");
        g_safeStreak = (best->win || best->score >= 900) ? 0 : g_safeStreak + 1;
        record(best->angle, best->power, best->win || best->score >= 900);
        out = fmt(buf, *best, rs); return out.c_str();
    }
    // 自由球阶段 B 但 angle 路径没有可用方案：降级用已验证的候选 id
    if (st.inHand && bestId.score > -1e17) {
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"freeball-id-fallback\"}",
                     bestId.id.c_str(), clampd(bestId.power, 0.2, 0.95) * 100);
        g_safeStreak++;
        out = buf; return out.c_str();
    }
    if (haveFoul) {
        record(bestFoul.angle, bestFoul.power, false);
        out = fmt(buf, bestFoul, "leastbad"); return out.c_str();
    }
    g_lastValid = false;
    out = "{\"id\":\"A1\"}";
    return out.c_str();
}
