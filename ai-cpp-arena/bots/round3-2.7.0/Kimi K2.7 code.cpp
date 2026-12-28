// algo.cpp — 一杆清台 C++ 算法
// 兼容模式：经典八球、九球、十球、三球、六球、轮转追分、斯诺克、6 红球斯诺克
// 策略：候选评估 + 模拟验证 + 自由球处理 + 安全兜底

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cctype>

using namespace yigan;

// --------------------------------------------------------------------
// 常量与工具
// --------------------------------------------------------------------
static double hypot2_(double x, double y) { return std::sqrt(x * x + y * y); }

static const Pocket* pocketByName(const std::string& name) {
    for (int i = 0; i < 6; ++i) {
        if (POCKETS[i].name == name) return &POCKETS[i];
    }
    return nullptr;
}

static char ballTypeChar(BallType t) {
    switch (t) {
        case CUE: return 'Q';
        case SOLID: return 'S';
        case STRIPE: return 'T';
        case EIGHT: return 'E';
        case RED: return 'R';
        case COLOR: return 'C';
    }
    return '?';
}

static BallType typeFromChar(char c) {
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

// 从 State 构造 Game，用于本地模拟。三球/六球复用九球逻辑（都是打最小号）。
static Game stateToGame(const State& st) {
    Game g;
    if (st.game == "经典八球") g.mode = M_8BALL;
    else if (st.game == "九球") g.mode = M_9BALL;
    else if (st.game == "十球") g.mode = M_10BALL;
    else if (st.game == "轮转追分") g.mode = M_ROTATION;
    else if (st.game == "斯诺克") g.mode = M_SNOOKER;
    else if (st.game == "6 红球斯诺克") g.mode = M_SNOOKER6;
    else if (st.game == "三球" || st.game == "六球") g.mode = M_9BALL;
    else g.mode = M_9BALL;

    g.R = st.R;
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;

    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        g.ballOn = st.target;
        int reds = 0;
        for (auto& b : st.balls) if (b.type == 'R') ++reds;
        g.redsLeft = reds;
    }

    for (auto& bi : st.balls) {
        Ball b;
        b.id = bi.id;
        b.num = bi.num;
        b.type = typeFromChar(bi.type);
        b.x = bi.x;
        b.y = bi.y;
        b.active = true;
        if (b.type == COLOR) b.value = bi.num;  // 斯诺克彩球分值即 num
        g.balls.push_back(b);
    }

    // 解析八球分组（state JSON 中的 group 字段），否则本地模拟会误判先碰对方球
    if (g.mode == M_8BALL) {
        JParser jp(st.raw.c_str());
        JVal root = jp.parse();
        if (root.isObj()) {
            std::string groupStr = root["group"].s();
            if (groupStr == "S") {
                g.players[st.current].group = 0;
                g.players[1 - st.current].group = 1;
            } else if (groupStr == "T") {
                g.players[st.current].group = 1;
                g.players[1 - st.current].group = 0;
            }
        }
    }
    return g;
}

// 计算目标球经袋口的进球角度（弧度）。
static bool candidateAngle(Game& g, int targetId, const std::string& pocketName,
                           double cueX, double cueY, double& outAng, double R) {
    Ball* t = g.findById(targetId);
    const Pocket* p = pocketByName(pocketName);
    if (!t || !p) return false;
    double dx = p->x - t->x;
    double dy = p->y - t->y;
    double len = hypot2_(dx, dy);
    if (len < 1e-9) return false;
    double gx = t->x - (dx / len) * 2.0 * R;
    double gy = t->y - (dy / len) * 2.0 * R;
    outAng = std::atan2(gy - cueY, gx - cueX);
    return true;
}

// 判断目标球是否属于“制胜球”（当前模式打进即可获胜）。
static bool isWinningTarget(const State& st, const BallInfo* target) {
    if (!target) return false;
    if (st.game == "三球") return target->num == 3;
    if (st.game == "六球") return target->num == 6;
    if (st.game == "九球") return target->num == 9;
    if (st.game == "十球") return target->num == 10;
    if (st.game == "经典八球") return target->num == 8;
    return false;
}

// 计算白球终点的位置分：越靠近中心、离袋口越远越好。
static double positionScore(const SimResult& r) {
    if (r.cuePotted) return -5000.0;
    double cx = r.cueEndX, cy = r.cueEndY;
    double cx0 = TABLE_X + TABLE_W * 0.5;
    double cy0 = TABLE_Y + TABLE_H * 0.5;
    double dcenter = hypot2_(cx - cx0, cy - cy0);
    double score = -dcenter * 0.1;
    // 远离袋口
    for (int i = 0; i < 6; ++i) {
        double d = hypot2_(cx - POCKETS[i].x, cy - POCKETS[i].y);
        if (d < 60.0) score -= (60.0 - d) * 0.5;
    }
    return score;
}

// 模拟结果评分
static double scoreResult(const State& st, const BallInfo* target, const SimResult& r, int pottedCount) {
    if (r.cuePotted) return -2000.0;
    if (r.foul) return -1500.0;
    double s = 0.0;
    if (r.targetPotted) {
        s += 1000.0;
        if (pottedCount > 1) s += (pottedCount - 1) * 80.0;
        if (isWinningTarget(st, target)) s += 5000.0;
        // 八球黑八提前判负风险：打进黑八且不是制胜球已在上面过滤（会犯规）
    }
    s += positionScore(r);
    return s;
}

// --------------------------------------------------------------------
// 候选评估
// --------------------------------------------------------------------
struct Eval {
    const CandInfo* info = nullptr;
    bool works = false;
    double power = 0.5;
    double angle = 0.0;
    SimResult res;
    double score = -1e9;
};

static const BallInfo* findBallInfo(const State& st, int id) {
    for (auto& b : st.balls) if (b.id == id) return &b;
    return nullptr;
}

// 对自由球候选，固定原角度，只搜索力度
static Eval evaluateFreeCandidate(Game& g, const State& st, const CandInfo& c) {
    Eval ev;
    ev.info = &c;
    double ang = 0.0;
    if (!candidateAngle(g, c.target, c.pocket, c.cueX, c.cueY, ang, g.R)) return ev;

    // 调整白球位置
    Ball* cue = g.cueBall();
    if (!cue) return ev;
    cue->x = c.cueX;
    cue->y = c.cueY;

    const BallInfo* targetInfo = findBallInfo(st, c.target);

    // 力度候选：候选自身 + 若干常用力度
    double powers[] = { c.powerPct / 100.0, 0.35, 0.50, 0.65, 0.80 };
    double bestS = -1e9;
    for (double p : powers) {
        SimResult r = simulateShot(g, ang, p, c.target);
        int potted = r.pottedCount;
        double s = scoreResult(st, targetInfo, r, potted);
        if (s > bestS) {
            bestS = s;
            ev.power = p;
            ev.res = r;
            ev.works = r.targetPotted && !r.foul && !r.cuePotted;
        }
    }
    ev.angle = ang;
    ev.score = bestS;
    return ev;
}

// 对正常候选：使用 calibrateCandidate 修正角度/力度，再用模拟验证。
// fast=true 时跳过校准，只用候选原始角度和少量力度快速筛选（用于斯诺克等耗时模式）。
static Eval evaluateNormalCandidate(Game& g, const State& st, const CandInfo& c, bool fast) {
    Eval ev;
    ev.info = &c;
    double ang = 0.0;
    if (!candidateAngle(g, c.target, c.pocket, st.cue[0], st.cue[1], ang, g.R)) return ev;

    const BallInfo* targetInfo = findBallInfo(st, c.target);

    Cand cand;
    cand.id = c.id;
    cand.targetId = c.target;
    cand.targetNum = targetInfo ? targetInfo->num : c.target;
    const Pocket* p = pocketByName(c.pocket);
    cand.pocketIdx = p ? (int)(p - POCKETS) : -1;
    cand.angle = ang;
    cand.power = c.powerPct / 100.0;
    cand.cueX = st.cue[0];
    cand.cueY = st.cue[1];
    cand.hasCue = true;
    cand.isSafety = c.pocket == "-" || c.pocket.empty();
    cand.score = 1000.0 - c.cutDeg * 5.0;

    if (fast) {
        double bestS = -1e9;
        SimResult bestR;
        double bestP = cand.power;
        double powers[] = { cand.power, cand.power + 0.08, cand.power - 0.08 };
        for (double pp : powers) {
            double p = clampd(pp, 0.25, 0.95);
            SimResult r = simulateShot(g, cand.angle, p, c.target);
            double s = scoreResult(st, targetInfo, r, r.pottedCount);
            if (s > bestS) { bestS = s; bestR = r; bestP = p; }
        }
        ev.res = bestR;
        ev.power = bestP;
        ev.angle = cand.angle;
        ev.score = bestS;
        ev.works = bestR.targetPotted && !bestR.foul && !bestR.cuePotted;
        return ev;
    }

    // 小范围校准，节省耗时
    if (!calibrateCandidate(g, cand, 0.35, 0.25)) {
        return ev;
    }

    SimResult r = simulateShot(g, cand.angle, cand.power, c.target);
    double s = scoreResult(st, targetInfo, r, r.pottedCount);

    ev.res = r;
    ev.power = cand.power;
    ev.angle = cand.angle;
    ev.score = s;
    ev.works = r.targetPotted && !r.foul && !r.cuePotted;
    return ev;
}

// --------------------------------------------------------------------
// 安全球兜底
// --------------------------------------------------------------------
static std::string safetyShot(const State& st, Game& g) {
    static std::string out;
    Ball* cue = g.cueBall();
    if (!cue || st.cue.size() != 2) {
        out = "{\"angle\":0,\"power\":30,\"reason\":\"fallback\"}";
        return out;
    }

    // 找合法目标中的最近一颗，低杆轻推
    std::vector<const BallInfo*> legal;
    if (st.game == "经典八球") {
        for (auto& b : st.balls) if (b.num != 8) legal.push_back(&b);
    } else if (st.game == "九球" || st.game == "十球" || st.game == "三球" || st.game == "六球" || st.game == "轮转追分") {
        int low = 999;
        for (auto& b : st.balls) if (b.type != 'Q' && b.num < low) low = b.num;
        for (auto& b : st.balls) if (b.num == low) legal.push_back(&b);
    } else if (st.game == "斯诺克" || st.game == "6 红球斯诺克") {
        // 优先当前目标颜色
        for (auto& b : st.balls) {
            if (st.target == "red" && b.type == 'R') legal.push_back(&b);
            else if ((st.target == "color" || st.target == "last-color") && b.type == 'C') legal.push_back(&b);
            else if (!st.target.empty() && std::isdigit(st.target[0]) && b.type == 'C') legal.push_back(&b);
        }
        if (legal.empty()) {
            for (auto& b : st.balls) if (b.type != 'Q') legal.push_back(&b);
        }
    }
    if (legal.empty()) {
        for (auto& b : st.balls) if (b.type != 'Q') legal.push_back(&b);
    }

    double bestS = -1e9, bestAng = 0, bestPow = 0.35;
    for (auto* t : legal) {
        double ang = std::atan2(t->y - cue->y, t->x - cue->x);
        for (double p : {0.25, 0.35, 0.45}) {
            SimResult r = simulateShot(g, ang, p, t->id);
            double s = scoreResult(st, t, r, r.pottedCount);
            if (s > bestS) {
                bestS = s;
                bestAng = ang;
                bestPow = p;
            }
        }
    }
    char buf[128];
    std::snprintf(buf, sizeof(buf),
                  "{\"angle\":%.4f,\"power\":%.0f,\"reason\":\"safety\"}",
                  bestAng * 180.0 / PI, bestPow * 100.0);
    out = buf;
    return out;
}

// --------------------------------------------------------------------
// 主决策
// --------------------------------------------------------------------
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    static thread_local State st;
    st = parseState(stateJson);

    if (st.cands.empty()) {
        // 没有候选时的兜底
        Game g = stateToGame(st);
        out = safetyShot(st, g);
        return out.c_str();
    }

    Game g = stateToGame(st);

    // 八球：若还有非黑八球，则跳过所有目标为黑八的候选
    bool skipEight = false;
    if (st.game == "经典八球") {
        int nonEight = 0;
        for (auto& b : st.balls) if (b.type != 'Q' && b.num != 8) ++nonEight;
        skipEight = (nonEight > 0);
    }

    // 斯诺克候选多、模拟贵，走快速路径；其余模式校准前 4 个候选
    bool snookerMode = (st.game == "斯诺克" || st.game == "6 红球斯诺克");
    // 15 红球模拟太贵，走快速路径；6 红球可以负担校准
    bool fastMode = (st.game == "斯诺克");
    int maxCands = snookerMode ? 3 : 4;
    maxCands = (int)std::min<size_t>(st.cands.size(), (size_t)maxCands);

    std::vector<Eval> evals;
    for (int i = 0; i < maxCands; ++i) {
        const auto& c = st.cands[i];
        if (c.pocket == "-" || c.pocket.empty()) continue;
        // 跳过不合适的黑八候选
        const BallInfo* bt = findBallInfo(st, c.target);
        if (skipEight && bt && bt->num == 8) continue;

        Eval ev;
        if (st.inHand) {
            ev = evaluateFreeCandidate(g, st, c);
        } else {
            ev = evaluateNormalCandidate(g, st, c, fastMode);
        }
        if (ev.info) evals.push_back(ev);
    }

    // 排序：优先能进的制胜球 > 普通进球 > 安全
    std::sort(evals.begin(), evals.end(), [](const Eval& a, const Eval& b) {
        return a.score > b.score;
    });

    // 选择最佳
    const Eval* best = nullptr;
    for (auto& ev : evals) {
        if (ev.score > -500.0) { best = &ev; break; }
    }

    if (best && best->info) {
        const CandInfo& c = *best->info;
        if (st.inHand) {
            // 自由球必须返回候选 id，引擎会同时摆放白球
            char buf[192];
            std::snprintf(buf, sizeof(buf),
                          "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"free\"}",
                          c.id.c_str(), best->power * 100.0);
            out = buf;
            return out.c_str();
        } else {
            // 正常击球返回校准后的角度/力度
            char buf[192];
            std::snprintf(buf, sizeof(buf),
                          "{\"angle\":%.4f,\"power\":%.0f,\"reason\":\"sim\"}",
                          best->angle * 180.0 / PI, best->power * 100.0);
            out = buf;
            return out.c_str();
        }
    }

    // 兜底
    if (st.inHand) {
        // 自由球不能返回 angle/power，必须返回候选 id，让引擎摆放白球
        for (auto& c : st.cands) {
            if (!c.pocket.empty()) {
                char buf[128];
                std::snprintf(buf, sizeof(buf),
                              "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"free-fallback\"}",
                              c.id.c_str(), c.powerPct);
                out = buf;
                return out.c_str();
            }
        }
    }
    out = safetyShot(st, g);
    return out.c_str();
}
