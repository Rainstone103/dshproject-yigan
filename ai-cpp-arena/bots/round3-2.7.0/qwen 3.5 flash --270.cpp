// algo.cpp — 你的 C++ 台球算法
// 稳定版：基于原始模板，只做必要的特殊处理

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>

using namespace yigan;

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    
    State st = parseState(stateJson);
    
    // 没有候选：朝最近的球推一杆，避免空杆
    if (st.cands.empty()) {
        double bestD = 1e18, ang = 0;
        if (st.cue.size() == 2) {
            for (auto& b : st.balls) {
                if (b.id == 0) continue;
                double d = std::hypot(b.x - st.cue[0], b.y - st.cue[1]);
                if (d < bestD) {
                    bestD = d;
                    ang = angleDeg(st.cue[0], st.cue[1], b.x, b.y);
                }
            }
        }
        char buf[128];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":50}", ang);
        out = buf;
        return out.c_str();
    }
    
    // 核心策略：信任候选评分排序，只在必要时做特殊处理
    
    const CandInfo* pick = nullptr;
    
    // 八球特殊处理：还没清完自己的球时，绝对不要碰黑八
    if (st.game.find("八球") != std::string::npos && !st.openTable) {
        int remain = 0;
        for (auto& b : st.balls) {
            if (b.id == 0 || b.num == 8) continue;
            remain++;
        }
        
        if (remain > 0) {
            bool found = false;
            for (auto& c : st.cands) {
                bool isEight = false;
                for (auto& b : st.balls)
                    if (b.id == c.target && b.num == 8) { isEight = true; break; }
                if (!isEight) { 
                    pick = &c; 
                    found = true;
                    break; 
                }
            }
            if (!found) pick = &st.cands[0];
        } else {
            pick = &st.cands[0];
        }
    } else {
        pick = &st.cands[0];
    }
    
    double power = pick->powerPct;
    if (st.breakShot) {
        power = 95;
    }
    
    char buf[192];
    std::snprintf(buf, sizeof buf,
                  "{\"id\":\"%s\",\"power\":%.0f}",
                  pick->id.c_str(), power);
    out = buf;
    return out.c_str();
}
