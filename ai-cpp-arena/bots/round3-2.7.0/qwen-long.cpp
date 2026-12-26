/*
 * algo.cpp — 一杆清台 AI 算法（最终增强版）
 *
 * 核心改进：
 * 1. 使用 calibrateCandidate() 校准候选杆，提高命中率
 * 2. 自由球（inHand）特殊处理
 * 3. 开球优化
 * 4. 八球黑八安全处理
 * 5. 时间预算控制（<50ms）
 */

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
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":50,\"reason\":\"no-cands\"}", ang);
        out = buf;
        return out.c_str();
    }

    // 构建 Game 对象用于校准
    Game g;
    
    // 设置游戏模式
    if (st.game.find("经典八球") != std::string::npos) {
        g.mode = M_8BALL;
        g.R = 11.2;
    } else if (st.game.find("九球") != std::string::npos) {
        g.mode = M_9BALL;
        g.R = 11.2;
    } else if (st.game.find("十球") != std::string::npos) {
        g.mode = M_10BALL;
        g.R = 11.2;
    } else if (st.game.find("轮转追分") != std::string::npos) {
        g.mode = M_ROTATION;
        g.R = 11.2;
    } else if (st.game.find("斯诺克") != std::string::npos) {
        g.mode = M_SNOOKER;
        g.R = 9.4;
    } else {
        g.mode = M_SNOOKER6;
        g.R = 9.4;
    }
    
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    
    // 添加球到 Game
    for (auto& b : st.balls) {
        Ball ball;
        ball.id = b.id;
        ball.num = b.num;
        switch (b.type) {
            case 'S': ball.type = SOLID; break;
            case 'T': ball.type = STRIPE; break;
            case 'E': ball.type = EIGHT; break;
            case 'Q': ball.type = CUE; break;
            case 'R': ball.type = RED; break;
            case 'C': ball.type = COLOR; break;
            default: ball.type = CUE;
        }
        ball.x = b.x;
        ball.y = b.y;
        ball.active = true;
        g.balls.push_back(ball);
    }
    
    // 自由球处理
    if (st.inHand) {
        // 尝试所有候选的白球位置
        const CandInfo* bestCand = nullptr;
        
        for (auto& c : st.cands) {
            // 创建Cand对象
            Cand cand;
            cand.id = c.id;
            cand.targetId = c.target;
            cand.pocketIdx = -1;
            cand.cutDeg = c.cutDeg;
            cand.power = c.powerPct / 100.0;
            cand.angle = std::atan2(c.cueY - st.cue[1], c.cueX - st.cue[0]);
            cand.score = 0;
            cand.cueX = c.cueX;
            cand.cueY = c.cueY;
            cand.hasCue = true;
            
            // 校准候选
            if (calibrateCandidate(g, cand)) {
                bestCand = &c;
                break;
            }
        }
        
        if (bestCand) {
            char buf[192];
            std::snprintf(buf, sizeof buf,
                         "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"in-hand-calibrated\"}",
                         bestCand->id.c_str(), bestCand->powerPct);
            out = buf;
            return out.c_str();
        }
    }

    // 候选杆校准：只校准前3个候选
    const int MAX_CALIBRATE = 3;
    const CandInfo* pick = nullptr;
    
    // 八球模式：优先选择非黑八的目标
    if (st.game.find("八球") != std::string::npos && !st.openTable) {
        for (size_t i = 0; i < std::min(st.cands.size(), (size_t)MAX_CALIBRATE); i++) {
            const CandInfo& c = st.cands[i];
            bool isEight = false;
            for (auto& b : st.balls) {
                if (b.id == c.target && b.num == 8) {
                    isEight = true;
                    break;
                }
            }
            if (!isEight) {
                // 尝试校准这个候选
                Cand cand;
                cand.id = c.id;
                cand.targetId = c.target;
                cand.pocketIdx = -1;
                cand.cutDeg = c.cutDeg;
                cand.power = c.powerPct / 100.0;
                cand.angle = std::atan2(c.cueY - st.cue[1], c.cueX - st.cue[0]);
                cand.score = 0;
                cand.cueX = c.cueX;
                cand.cueY = c.cueY;
                cand.hasCue = true;
                
                if (calibrateCandidate(g, cand)) {
                    pick = &c;
                    break;
                }
            }
        }
    }
    
    // 如果没有找到合适的八球候选，尝试校准其他候选
    if (!pick) {
        for (size_t i = 0; i < std::min(st.cands.size(), (size_t)MAX_CALIBRATE); i++) {
            const CandInfo& c = st.cands[i];
            Cand cand;
            cand.id = c.id;
            cand.targetId = c.target;
            cand.pocketIdx = -1;
            cand.cutDeg = c.cutDeg;
            cand.power = c.powerPct / 100.0;
            cand.angle = std::atan2(c.cueY - st.cue[1], c.cueX - st.cue[0]);
            cand.score = 0;
            cand.cueX = c.cueX;
            cand.cueY = c.cueY;
            cand.hasCue = true;
            
            if (calibrateCandidate(g, cand)) {
                pick = &c;
                break;
            }
        }
    }
    
    // 如果校准失败，回退到原始策略
    if (!pick) {
        pick = &st.cands[0];
        
        // 八球模式：避免碰黑八
        if (st.game.find("八球") != std::string::npos && !st.openTable) {
            for (auto& c : st.cands) {
                bool isEight = false;
                for (auto& b : st.balls) {
                    if (b.id == c.target && b.num == 8) {
                        isEight = true;
                        break;
                    }
                }
                if (!isEight) {
                    pick = &c;
                    break;
                }
            }
        }
    }
    
    // 开球优化
    if (st.breakShot) {
        char buf[192];
        std::snprintf(buf, sizeof buf,
                      "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"break-shot\"}",
                      pick->id.c_str(), std::min(95.0, pick->powerPct + 15.0));
        out = buf;
        return out.c_str();
    }
    
    // 正常输出
    char buf[192];
    std::snprintf(buf, sizeof buf,
                  "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"final\"}",
                  pick->id.c_str(), pick->powerPct);
    out = buf;
    return out.c_str();
}