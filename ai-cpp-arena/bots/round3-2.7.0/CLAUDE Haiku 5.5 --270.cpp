// algo.cpp — 台球算法（校准 + 模拟验证 版）
//
// 思路：
//   1. 对前几个候选杆做数值校准（calibrateCandidate），把几何候选修正为真能进的参数；
//   2. 用引擎模拟验证，只选「目标球进袋、白球不落袋」的杆；
//   3. 九球/十球强制先打最小号球；八球未清台时绝不打黑八；
//   4. 都没有可进球时，退回安全球（pocket 为空的候选），最后才用原始 A1。
//
// 只依赖 player_api.h（引擎只读）。

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <chrono>

using namespace yigan;

namespace {

Mode modeOf(const std::string& g) {
    if (g.find("九") != std::string::npos && g.find("十") == std::string::npos) return M_9BALL;
    if (g.find("十") != std::string::npos) return M_10BALL;
    if (g.find("轮转") != std::string::npos) return M_ROTATION;
    if (g.find("6") != std::string::npos) return M_SNOOKER6;
    if (g.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

BallType typeOfChar(char t) {
    switch (t) {
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'Q': return CUE;
        case 'R': return RED;
        case 'C': return COLOR;
        default:  return SOLID;
    }
}

// 由解析后的局面构造引擎 Game（自由球时白球放在候选给出的位置）
Game buildGame(const State& st, double cueX, double cueY, bool moveCue) {
    Game g;
    g.mode = modeOf(st.game);
    g.R = st.R;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    for (auto& b : st.balls) {
        Ball bb;
        bb.id = b.id;
        bb.num = b.num;
        bb.type = typeOfChar(b.type);
        bb.x = b.x;
        bb.y = b.y;
        bb.value = (b.type == 'R') ? 1 : b.num;
        bb.active = true;
        if (b.id == 0 && moveCue) { bb.x = cueX; bb.y = cueY; }
        g.balls.push_back(bb);
    }
    return g;
}

// 候选的目标球编号（按 id 查）
int targetNumOf(const State& st, int targetId) {
    for (auto& b : st.balls) if (b.id == targetId) return b.num;
    return -1;
}

// 当前台面最小号球（九球/十球用）
int minNumOnTable(const State& st) {
    int m = 1000;
    for (auto& b : st.balls) {
        if (b.id == 0) continue;
        if (b.num > 0 && b.num < m) m = b.num;
    }
    return m;
}

bool anyFullOrStripe(const State& st) {
    for (auto& b : st.balls)
        if (b.type == 'S' || b.type == 'T') return true;
    return false;
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    State st = parseState(stateJson);

    if (st.cands.empty()) {
        double bestD = 1e18, ang = 0;
        if (st.cue.size() == 2) {
            for (auto& b : st.balls) {
                if (b.id == 0) continue;
                double d = std::hypot(b.x - st.cue[0], b.y - st.cue[1]);
                if (d < bestD) { bestD = d; ang = angleDeg(st.cue[0], st.cue[1], b.x, b.y); }
            }
        }
        char buf[128];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":50,\"reason\":\"no-cands\"}", ang);
        out = buf;
        return out.c_str();
    }

    Mode mode = modeOf(st.game);
    bool ordered = (mode == M_9BALL || mode == M_10BALL);
    int minNum = minNumOnTable(st);

    // 八球：未清台（台面仍有 S/T 球）时禁止打黑八
    bool eightBanned = (mode == M_8BALL) && !st.breakShot && anyFullOrStripe(st);

    // 候选过滤：去掉非法目标（黑八/非最小号）
    std::vector<CandInfo> pool;
    for (auto& c : st.cands) {
        int num = targetNumOf(st, c.target);
        if (eightBanned && num == 8) continue;
        if (ordered && num != minNum && !c.pocket.empty() && num > 0) continue;
        pool.push_back(c);
    }
    if (pool.empty()) pool = st.cands;

    // 逐个候选：校准 + 模拟验证，取第一个能干净进球的
    // 斯诺克：引擎候选已按红/彩顺序和分值排好，直接用 A1，避免犯规


    auto t0 = std::chrono::steady_clock::now();
    auto elapsedMs = [&]() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };

    int checked = 0;
    for (auto& c : pool) {
        if (elapsedMs() > 20.0) break;   // 时间预算，保证单杆远低于 50 ms
        if (checked >= 7) break;
        if (c.pocket.empty()) continue;   // 安全球留到后面
        checked++;

        Game g = buildGame(st, c.cueX, c.cueY, true);
        Cand cd;
        cd.id = c.id;
        cd.targetId = c.target;
        cd.targetNum = targetNumOf(st, c.target);
        cd.angle = c.cutDeg;  // 占位，下面用几何重算
        // 几何角度：从白球指向目标球
        Ball* cue = g.cueBall();
        Ball* tb = g.findById(c.target);
        if (!cue || !tb) continue;
        // 瞄准袋口：幽灵球 = 目标球沿「袋口→目标球」方向后退 2R
        double px = 0, py = 0;
        for (auto& p : POCKETS) if (c.pocket == p.name) { px = p.x; py = p.y; }
        if (px == 0 && py == 0) { cd.angle = std::atan2(tb->y - cue->y, tb->x - cue->x); }
        else {
            double dx = tb->x - px, dy = tb->y - py;
            double L = std::hypot(dx, dy);
            if (L < 1e-6) continue;
            double gx = tb->x + dx / L * 2 * g.R;
            double gy = tb->y + dy / L * 2 * g.R;
            cd.angle = std::atan2(gy - cue->y, gx - cue->x);
        }
        cd.power = c.powerPct > 1.0 ? c.powerPct / 100.0 : c.powerPct;
        if (cd.power < 0.6) cd.power = 0.6;   // 低力度在引擎里进不了袋，直接抬到可用区间
        cd.hasCue = true;
        cd.cueX = cue->x; cd.cueY = cue->y;

        // 先看原始参数，否则数值校准
        bool ok = candidateWorks(g, cd) || calibrateCandidate(g, cd, 1.2, 0.15);
        if (!ok) continue;

        // 再确认一次：目标进、白球不落袋
        SimResult r = simulateShot(g, cd.angle, cd.power, cd.targetId);
        if (!r.targetPotted || r.cuePotted) continue;

        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"calibrated-%s\"}",
                      cd.angle * 180.0 / PI, cd.power * 100.0, c.id.c_str());
        out = buf;
        return out.c_str();
    }

    // 没有可验证的进球：安全球（pocket 为空）
    for (auto& c : pool) {
        if (!c.pocket.empty()) continue;
        char buf[192];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"safety\"}",
                      c.id.c_str(), c.powerPct);
        out = buf;
        return out.c_str();
    }

    // 兜底：选池中第一个候选
    char buf[192];
    std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"fallback\"}",
                  pool[0].id.c_str(), pool[0].powerPct);
    out = buf;
    return out.c_str();
}
