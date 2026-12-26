// algo.cpp — 强力台球AI算法
// 核心策略：
// 1. 校准前4个候选，选择能进球的
// 2. 平衡速度和命中率
// 3. 八球防黑八

#include "player_api.h"
#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>

using namespace yigan;

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    
    State st = parseState(stateJson);
    
    // 没有候选
    if (st.cands.empty()) {
        double ang = 0;
        if (st.cue.size() == 2 && !st.balls.empty()) {
            for (auto& b : st.balls) {
                if (b.id != 0) {
                    ang = angleDeg(st.cue[0], st.cue[1], b.x, b.y);
                    break;
                }
            }
        }
        char buf[128];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":50}", ang);
        out = buf;
        return out.c_str();
    }
    
    // 构建游戏状态
    Game g;
    if (st.game.find("八球") != std::string::npos) g.mode = M_8BALL;
    else if (st.game.find("九球") != std::string::npos) g.mode = M_9BALL;
    else if (st.game.find("十球") != std::string::npos) g.mode = M_10BALL;
    else if (st.game.find("轮转") != std::string::npos) g.mode = M_ROTATION;
    else if (st.game.find("6") != std::string::npos) g.mode = M_SNOOKER6;
    else g.mode = M_SNOOKER;
    
    g.R = st.R;
    
    for (auto& b : st.balls) {
        Ball ball;
        ball.id = b.id;
        ball.num = b.num;
        ball.x = b.x;
        ball.y = b.y;
        ball.active = true;
        switch (b.type) {
            case 'Q': ball.type = CUE; break;
            case 'S': ball.type = SOLID; break;
            case 'T': ball.type = STRIPE; break;
            case 'E': ball.type = EIGHT; break;
            case 'R': ball.type = RED; break;
            case 'C': ball.type = COLOR; break;
            default: ball.type = SOLID;
        }
        g.balls.push_back(ball);
    }
    
    for (int pid : st.potted) {
        for (auto& b : g.balls) {
            if (b.num == pid) {
                b.active = false;
                break;
            }
        }
    }
    
    bool is8Ball = (st.game.find("八球") != std::string::npos);
    
    // 八球：检查是否还有非黑八球
    int remainNonEight = 0;
    if (is8Ball && !st.openTable && !st.breakShot) {
        for (auto& b : g.balls) {
            if (b.active && b.id != 0 && b.num != 8) remainNonEight++;
        }
    }
    
    // 评估候选
    struct Eval {
        const CandInfo* info;
        double power;
        double score;
    };
    
    std::vector<Eval> evals;
    
    int maxCands = std::min((int)st.cands.size(), 4);
    
    for (int i = 0; i < maxCands; i++) {
        auto& ci = st.cands[i];
        
        Ball* target = g.findById(ci.target);
        if (!target) continue;
        
        // 八球：避免提前打黑八
        if (is8Ball && !st.openTable && !st.breakShot) {
            if (target->num == 8 && remainNonEight > 0) {
                continue;
            }
        }
        
        // 计算角度
        int pocketIdx = ci.pocketIdx;
        if (pocketIdx < 0 || pocketIdx >= 6) pocketIdx = 0;
        const Pocket& pocket = POCKETS[pocketIdx];
        
        double R = g.R;
        Vec objDir = normv(pocket.x - target->x, pocket.y - target->y);
        double gx = target->x - objDir.x * 2 * R;
        double gy = target->y - objDir.y * 2 * R;
        
        double cueX = st.cue.size() == 2 ? st.cue[0] : ci.cueX;
        double cueY = st.cue.size() == 2 ? st.cue[1] : ci.cueY;
        
        Cand c;
        c.id = ci.id;
        c.targetId = ci.target;
        c.targetNum = ci.target;
        c.pocketIdx = ci.pocketIdx;
        c.cutDeg = ci.cutDeg;
        c.power = ci.powerPct / 100.0;
        c.cueX = cueX;
        c.cueY = cueY;
        c.hasCue = true;
        c.angle = std::atan2(gy - cueY, gx - cueX);
        
        // 校准
        calibrateCandidate(g, c, 0.5, 0.25);
        
        // 模拟验证
        SimResult r = simulateShot(g, c.angle, c.power, c.targetId);
        
        double score = 0;
        if (r.foul || r.cuePotted) {
            score = -500;
        } else if (r.targetPotted) {
            score = 500 - c.cutDeg * 2;
            // 八球黑八处理
            if (is8Ball && target->num == 8) {
                score = (remainNonEight == 0) ? 10000 : -10000;
            }
        } else {
            score = -c.cutDeg;
        }
        
        evals.push_back({&ci, c.power * 100, score});
    }
    
    // 选择最佳
    const CandInfo* best = nullptr;
    double bestPower = 50;
    double bestScore = -1e18;
    
    for (auto& e : evals) {
        if (e.score > bestScore) {
            bestScore = e.score;
            best = e.info;
            bestPower = e.power;
        }
    }
    
    if (!best) {
        best = &st.cands[0];
        bestPower = best->powerPct;
    }
    
    char buf[128];
    std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f}", best->id.c_str(), bestPower);
    out = buf;
    return out.c_str();
}
