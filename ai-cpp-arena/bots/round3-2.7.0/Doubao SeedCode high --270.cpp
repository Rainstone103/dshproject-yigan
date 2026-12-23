// algo.cpp — 一杆清台 AI 算法
// 策略：
//   1. 用引擎物理把每个候选杆真打一遍（simulateShot），只留「目标进 + 白球不进 + 首触合法」的
//   2. 几何候选不进时，用 calibrateCandidate 数值搜索角度/力度
//   3. 都不进时打安全球（先碰合法目标、白球不掉袋），避免送自由球
//   4. 八球：自己组没清完绝不碰黑八
//   5. 自由球：直接选引擎候选（含白球摆放位置）
//   6. 斯诺克：靠红球计数历史推断 红/彩 交替

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>

using namespace yigan;

// ---------------------------------------------------------------- 工具
static Mode modeFromName(const std::string& s) {
    if (s.find("九球") != std::string::npos) return M_9BALL;
    if (s.find("十球") != std::string::npos) return M_10BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    if (s.find("斯诺克") != std::string::npos) {
        if (s.find("6") != std::string::npos) return M_SNOOKER6;
        return M_SNOOKER;
    }
    return M_8BALL;
}

static BallType typeFromChar(char c) {
    switch (c) {
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
        default:  return CUE;
    }
}

// 袋口名 -> POCKETS 下标
static int pocketIdxOf(const std::string& name) {
    bool top = name.find("上") != std::string::npos;
    if (name.find("左") != std::string::npos) return top ? 0 : 3;
    if (name.find("右") != std::string::npos) return top ? 2 : 5;
    return top ? 1 : 4;
}

// 从解析后的 State 重建引擎 Game（用于本地模拟）
static Game buildGame(const State& st, const JVal& root) {
    Game g;
    g.mode = modeFromName(st.game);
    g.R = st.R;
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.players[0].name = "我方";
    g.players[1].name = "对手";

    const JVal& pl = root["players"];
    if (pl.isArr() && pl.size() >= 2) {
        for (int i = 0; i < 2; i++) {
            const JVal& e = pl[i];
            if (!e.isArr() || e.size() < 3) continue;
            g.players[i].score = (int)e[1].n();
            std::string grp = e[2].s();
            if (grp == "S") g.players[i].group = 0;
            else if (grp == "T") g.players[i].group = 1;
            else if (e[2].isNum()) g.players[i].group = (int)e[2].n();
            else g.players[i].group = -1;
        }
    }

    for (auto& b : st.balls) {
        Ball bb;
        bb.id = b.id; bb.num = b.num;
        bb.type = typeFromChar(b.type);
        bb.x = b.x; bb.y = b.y;
        bb.active = true;
        if (bb.type == COLOR) bb.value = b.num;
        g.balls.push_back(bb);
    }
    return g;
}

// 一杆是否「干净进球」：目标进 + 白球不进 + 首触合法
static bool shotOK(Game& g, double angle, double power, int targetId) {
    SimResult r = simulateShot(g, angle, power, targetId);
    return r.targetPotted && !r.cuePotted && r.firstLegal;
}

// ---------------------------------------------------------------- 主决策
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;

    State st = parseState(stateJson);
    JVal root = JParser(st.raw.c_str()).parse();
    Game g = buildGame(st, root);

    Ball* cueB = g.cueBall();
    if (!cueB) { out = "{\"angle\":0,\"power\":30}"; return out.c_str(); }

    // 斯诺克红/彩交替推断：直接看 cands 里第一个候选的目标类型（引擎已算好）
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        int redsNow = 0;
        for (auto& b : g.balls) if (b.active && b.type == RED) redsNow++;
        g.redsLeft = redsNow;
        // 输入字段 target=0 表示红球，target>=2 表示彩球分值
        g.ballOn = (redsNow > 0) ? "red" : "last-color";
        for (auto& ci : st.cands) {
            if (ci.pocket.empty()) continue;
            if (ci.target == 0)      { g.ballOn = "red"; break; }
            else                     { g.ballOn = (redsNow > 0) ? "color" : "last-color"; break; }
        }
        if (redsNow == 0) g.ballOn = "last-color";
    }

    // 开球：朝最近的球大力打（斯诺克开球朝红球堆中心）
    if (st.breakShot) {
        Ball* tgt = nullptr;
        double bd = 1e18;
        if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
            // 斯诺克开球：模拟多个候选角度，选能 firstContact=RED 的
            double sx = 0, sy = 0; int n = 0;
            for (auto& b : g.balls)
                if (b.active && b.type == RED) { sx += b.x; sy += b.y; n++; }
            if (n > 0) {
                sx /= n; sy /= n;
                double baseA = std::atan2(sy - cueB->y, sx - cueB->x);
                // 试 5 个角度（base ± 5°），选 firstLegal 的
                bool found = false;
                for (double off = 0.0; off <= 0.12; off += 0.04) {
                    for (double sgn : {-1.0, 1.0, 0.0}) {
                        if (sgn == 0 && off > 0) continue;
                        double a = baseA + off * sgn;
                        SimResult r = simulateShot(g, a, 0.95, -1);
                        if (r.firstLegal && !r.cuePotted) {
                            char buf[180];
                            std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":95,\"reason\":\"break-snk-ok\"}",
                                           a * 180.0 / PI);
                            out = buf; return out.c_str();
                        }
                    }
                }
                // fallback：中心角度
                char buf[180];
                std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":95,\"reason\":\"break-snk\"}",
                               baseA * 180.0 / PI);
                out = buf; return out.c_str();
            }
        }
        for (auto& b : g.balls) {
            if (!b.active || b.id == 0) continue;
            double d = std::hypot(b.x - cueB->x, b.y - cueB->y);
            if (d < bd) { bd = d; tgt = &b; }
        }
        if (tgt) {
            double a = std::atan2(tgt->y - cueB->y, tgt->x - cueB->x);
            char buf[180];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":95,\"reason\":\"break\"}",
                           a * 180.0 / PI);
            out = buf; return out.c_str();
        }
    }

    // 八球：自己组没清完 -> 不碰黑八
    bool avoidEight = false;
    if (g.mode == M_8BALL) {
        Player& p = g.players[g.current];
        if (p.group >= 0) {
            int left = 0;
            for (auto& b : g.balls)
                if (b.active && b.id != 0 && typeOfNum(b.num) == p.group) left++;
            avoidEight = left > 0;
        }
    }

    // 把输入候选转成引擎 Cand（重算绝对瞄准角），只取前若干个（评分最高）
    // 注意：输入 cands 的 target 字段是「球号 num」，不是 id
    struct EC { Cand c; bool eight; };
    std::vector<EC> list;
    int picked = 0;
    for (auto& ci : st.cands) {
        if (ci.pocket.empty()) continue;   // 引擎附带的安全球候选
        // 按 num 找目标球（斯诺克红球 num=0，多个红球都匹配）
        Ball* t = nullptr;
        for (auto& b : g.balls) {
            if (!b.active || b.id == 0) continue;
            if (b.num == ci.target) { t = &b; break; }
        }
        if (!t) continue;
        int pi = pocketIdxOf(ci.pocket);
        const Pocket& pk = POCKETS[pi];
        double R = g.R;
        Vec od = normv(pk.x - t->x, pk.y - t->y);
        double gx = t->x - od.x * 2 * R;    // 幽灵球中心
        double gy = t->y - od.y * 2 * R;
        Cand c;
        c.id = ci.id;
        c.targetId = t->id;
        c.targetNum = t->num;
        c.pocketIdx = pi;
        c.cutDeg = ci.cutDeg;
        c.power = clampd(ci.powerPct / 100.0, 0.22, 0.95);
        c.angle = std::atan2(gy - cueB->y, gx - cueB->x);
        c.cueX = cueB->x; c.cueY = cueB->y; c.hasCue = true;
        list.push_back({c, t->num == 8});
        if (++picked >= 6) break;            // 只取前 6 个
    }

    auto emitAngle = [&](double angRad, double pw01, const char* reason) {
        char buf[220];
        double deg = angRad * 180.0 / PI;
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"%s\"}",
                      deg, pw01 * 100.0, reason);
        out = buf;
    };
    auto emitId = [&](const std::string& id, double pw01) {
        char buf[220];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f}",
                      id.c_str(), pw01 * 100.0);
        out = buf;
    };

    // 1) 先用原始几何候选试，能进就直接用（斯诺克也尝试）
    bool isSnk = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6);
    for (auto& e : list) {
        if (avoidEight && e.eight) continue;
        if (shotOK(g, e.c.angle, e.c.power, e.c.targetId)) {
            // 自由球：让引擎用候选自带的白球摆放位置
            if (st.inHand && e.c.hasCue) emitId(e.c.id, e.c.power);
            else                         emitAngle(e.c.angle, e.c.power, "pot");
            return out.c_str();
        }
    }

    // 2) 校准候选（数值搜索角度/力度，范围小一点省时间）
    int calibBudget = isSnk ? 1 : 3;
    for (auto& e : list) {
        if (calibBudget-- <= 0) break;
        if (avoidEight && e.eight) continue;
        Cand c = e.c;
        if (calibrateCandidate(g, c, 0.5, 0.15) &&
            shotOK(g, c.angle, c.power, c.targetId)) {
            if (st.inHand && c.hasCue) emitId(c.id, c.power);
            else                       emitAngle(c.angle, c.power, "calib");
            return out.c_str();
        }
    }

    // 3) 安全球：朝最近的合法目标球打，保证先碰它、白球不掉袋
    auto legal = legalTargets(g);
    Ball* lt = nullptr;
    double bestD = 1e18, bestAng = 0;
    for (auto* t : legal) {
        double d = std::hypot(t->x - cueB->x, t->y - cueB->y);
        if (d < bestD) {
            bestD = d; lt = t;
            bestAng = std::atan2(t->y - cueB->y, t->x - cueB->x);
        }
    }
    if (lt) {
        for (double pw : {0.50, 0.35, 0.65, 0.80}) {
            SimResult r = simulateShot(g, bestAng, pw, -1);
            if (r.firstLegal && !r.cuePotted) {
                emitAngle(bestAng, pw, "safety");
                return out.c_str();
            }
        }
        emitAngle(bestAng, 0.45, "safety-fb");
        return out.c_str();
    }

    out = "{\"angle\":0,\"power\":40}";
    return out.c_str();
}
