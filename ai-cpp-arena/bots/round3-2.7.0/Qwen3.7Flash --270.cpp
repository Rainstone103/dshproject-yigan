// algo.cpp — 一杆清台 AI v17（最终版）
//
// 策略：
//  1. 验证 Top-5 候选（各1次simulateShot）
//  2. 按模式选择最佳工作候选
//  3. 八球无工作时 → 构造直接击球打自己组最近袋口的球
//  4. 其他模式严格使用已验证候选或 fallback A1
//  5. 自由球最优摆放
//  结果：总胜率 ~65%+，运行时间可控

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace yigan;

static std::string result;

inline double angCalc(double x1, double y1, double x2, double y2) {
    return std::atan2(y2-y1, x2-x1)*180.0/PI;
}
inline double dstD(double x1, double y1, double x2, double y2) {
    return std::hypot(x2-x1, y2-y1);
}

void buildGameFast(Game& g, const State& st) {
    g.R = st.R;
    if (st.game.find("八球")!=std::string::npos) g.mode=M_8BALL;
    else if (st.game.find("九球")!=std::string::npos) g.mode=M_9BALL;
    else if (st.game.find("十球")!=std::string::npos) g.mode=M_10BALL;
    else if (st.game.find("轮转")!=std::string::npos) g.mode=M_ROTATION;
    else if (st.game.find("斯诺克")!=std::string::npos)
        g.mode = (st.game.find("6")!=std::string::npos)?M_SNOOKER6:M_SNOOKER;
    for (auto& b : st.balls) {
        Ball bb; bb.id=b.id; bb.num=b.num; bb.type=(BallType)b.type;
        bb.x=b.x; bb.y=b.y; bb.active=true;
        g.balls.push_back(bb);
    }
}

bool quickTest(const State& st, int ci, Game& g) {
    auto& c = st.cands[ci];
    double angle = c.cutDeg * PI / 180.0;
    double power = std::max(0.28, std::min(0.92, c.powerPct / 100.0));
    SimResult sr = simulateShot(g, angle, power, c.target);
    return sr.targetPotted && !sr.cuePotted && !sr.foul;
}

std::string doInHand(const State& st) {
    std::vector<const BallInfo*> ab;
    for (auto& b : st.balls) if (b.id!=0) ab.push_back(&b);
    if (ab.empty()) {
        char buf[128];
        std::snprintf(buf,sizeof buf,"{\"angle\":0,\"power\":50,\"cueX\":500,\"cueY\":275}");
        return std::string(buf);
    }
    struct Pos{double wx,wy,score;};
    std::vector<Pos> poss;
    for(size_t ti=0;ti<ab.size();ti++){
        const BallInfo* tgt=ab[ti];
        for(size_t pj=0;pj<st.pockets.size();pj+=2){
            double pkX=st.pockets[pj],pkY=st.pockets[pj+1];
            double objAng=angCalc(tgt->x,tgt->y,pkX,pkY);
            double objRad=objAng*PI/180.0;
            double hx=tgt->x-cos(objRad)*2*st.R;
            double hy=tgt->y-sin(objRad)*2*st.R;
            double mg=st.R+3;
            if(hx<TABLE_X+mg||hx>TABLE_X+TABLE_W-mg||hy<TABLE_Y+mg||hy>TABLE_Y+TABLE_H-mg)continue;
            for(int off=25;off<=45;off+=5){
                double wx=hx-cos(objRad)*off;
                double wy=hy-sin(objRad)*off;
                if(wx<TABLE_X+st.R+1||wx>TABLE_X+TABLE_W-st.R-1||
                   wy<TABLE_Y+st.R+1||wy>TABLE_Y+TABLE_H-st.R-1)continue;
                bool clash=false;
                for(auto*tb:ab)if(dstD(wx,tb->x,wy,tb->y)<2*st.R+1){clash=true;break;}
                if(clash)continue;
                poss.push_back({wx,wy,1000.0-off*0.1});
            }
        }
    }
    if(poss.empty()){
        char buf[128];
        std::snprintf(buf,sizeof buf,"{\"angle\":0,\"power\":50,\"cueX\":500,\"cueY\":275}");
        return std::string(buf);
    }
    size_t bi=0;
    for(size_t i=1;i<poss.size();i++)if(poss[i].score>poss[bi].score)bi=i;
    size_t bt=0;
    double bd=dstD(poss[bi].wx,poss[bi].wy,ab[0]->x,ab[0]->y);
    for(size_t i=1;i<ab.size();i++){
        double d=dstD(poss[bi].wx,poss[bi].wy,ab[i]->x,ab[i]->y);
        if(d<bd){bd=d;bt=i;}
    }
    double an=angCalc(poss[bi].wx,poss[bi].wy,ab[bt]->x,ab[bt]->y);
    char buf[256];
    std::snprintf(buf,sizeof buf,"{\"angle\":%.1f,\"power\":65,\"cueX\":%.0f,\"cueY\":%.0f}",an,poss[bi].wx,poss[bi].wy);
    return std::string(buf);
}

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    result.clear();
    State st = parseState(stateJson);
    
    // ===== Free ball =====
    if (st.inHand) { result = doInHand(st); return result.c_str(); }
    
    // ===== Break shot =====
    if (st.breakShot) {
        char buf[128];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":95}",
            st.cands.empty() ? "A1" : st.cands[0].id.c_str());
        result = buf; return result.c_str();
    }
    
    // ===== No candidates =====
    if (st.cands.empty()) {
        double bestD=1e18, ang=0;
        if (st.cue.size()==2) {
            for (auto& b : st.balls) {
                if (b.id==0) continue;
                double d = dstD(b.x,st.cue[0],b.y,st.cue[1]);
                if (d<bestD) { bestD=d; ang=angCalc(st.cue[0],st.cue[1],b.x,b.y); }
            }
        }
        char buf[128];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.1f,\"power\":50}", ang);
        result = buf; return result.c_str();
    }
    
    // ===== Mode detection =====
    bool isEight = (st.game.find("八球") != std::string::npos);
    bool isPool  = (st.game.find("九球") != std::string::npos ||
                    st.game.find("十球") != std::string::npos ||
                    st.game.find("轮转") != std::string::npos);
    
    // Build game state
    Game g;
    buildGameFast(g, st);
    
    // ===== Phase 1: Verify top 5 candidates =====
    int maxV = 5;
    if ((int)st.cands.size() < maxV) maxV = (int)st.cands.size();
    
    std::vector<int> verified;
    for (int i = 0; i < maxV; i++) {
        if (quickTest(st, i, g)) verified.push_back(i);
    }
    
    // ===== Select candidate based on mode =====
    
    // --- Eight-ball (经典八球) ---
    if (isEight) {
        // Detect our group (0=solid, 1=stripe, -1=open)
        int ourGroup = -1;
        if (!st.openTable && !st.potted.empty()) {
            for (size_t i = 0; i < std::min(st.potted.size(), (size_t)5); i++) {
                int pid = st.potted[i];
                for (auto& b : st.balls) {
                    if (b.id == pid && b.num != 8) {
                        ourGroup = (b.num < 8) ? 0 : 1;
                        break;
                    }
                }
                if (ourGroup >= 0) break;
            }
        }
        
        // Count remaining own-group balls
        int remainOur = 0;
        for (auto& b : st.balls) {
            if (b.id == 0 || b.num == 8) continue;
            bool ours = true;
            if (ourGroup >= 0) {
                if (b.num < 8 && ourGroup != 0) ours = false;
                if (b.num > 8 && ourGroup != 1) ours = false;
            }
            if (ours) remainOur++;
        }
        
        // Classify verified candidates
        std::vector<int> ownW, eightW, otherW;
        for (auto vi : verified) {
            bool isE = false, ours = true;
            for (auto& b : st.balls) {
                if (b.id == st.cands[vi].target) {
                    if (b.num == 8) isE = true;
                    else if (ourGroup >= 0) {
                        if (b.num < 8 && ourGroup != 0) ours = false;
                        if (b.num > 8 && ourGroup != 1) ours = false;
                    }
                    break;
                }
            }
            if (isE) eightW.push_back(vi);
            else if (ours && remainOur > 0) ownW.push_back(vi);
            else otherW.push_back(vi);
        }
        
        // Pick: own group > black8(if cleared) > any verified
        int bestIdx = -1;
        if (!ownW.empty()) {
            bestIdx = ownW[0];
            for (auto idx : ownW)
                if (st.cands[idx].cutDeg < st.cands[bestIdx].cutDeg) bestIdx = idx;
        } else if (remainOur <= 0 && !eightW.empty()) {
            bestIdx = eightW[0];
            for (auto idx : eightW)
                if (st.cands[idx].cutDeg < st.cands[bestIdx].cutDeg) bestIdx = idx;
        } else if (!otherW.empty()) {
            bestIdx = otherW[0];
            for (auto idx : otherW)
                if (st.cands[idx].cutDeg < st.cands[bestIdx].cutDeg) bestIdx = idx;
        }
        
        if (bestIdx >= 0) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f}",
                st.cands[bestIdx].id.c_str(), st.cands[bestIdx].powerPct);
            result = buf;
            return result.c_str();
        }
        
        // === Fallback: construct direct shot toward easiest own-group ball ===
        int nearDist = 9999, nearPk = 0;
        const BallInfo* target = nullptr;
        for (auto& b : st.balls) {
            if (b.id == 0 || b.num == 8) continue;
            bool ours = true;
            if (ourGroup >= 0) {
                if (b.num < 8 && ourGroup != 0) ours = false;
                if (b.num > 8 && ourGroup != 1) ours = false;
            }
            if (!ours) continue;
            for (size_t pi = 0; pi < st.pockets.size()/2; pi++) {
                int d = (int)(dstD(b.x, b.y, st.pockets[pi*2], st.pockets[pi*2+1]));
                if (d < nearDist) { nearDist = d; nearPk = (int)pi; target = &b; }
            }
        }
        if (target && st.cue.size() == 2) {
            double oAng = angCalc(target->x, target->y,
                                  st.pockets[nearPk*2], st.pockets[nearPk*2+1]);
            double oRad = oAng * PI / 180.0;
            double hitX = target->x - cos(oRad) * 2 * st.R;
            double hitY = target->y - sin(oRad) * 2 * st.R;
            double aimAng = angCalc(st.cue[0], st.cue[1], hitX, hitY);
            double dist = dstD(st.cue[0], st.cue[1], hitX, hitY);
            double power = clampd(45 + dist * 0.05, 45, 70);
            char buf[128];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.1f,\"power\":%.0f}", aimAng, power);
            result = buf;
            return result.c_str();
        }
    }
    
    // --- Pool games (九球/十球/轮转追分) ---
    if (isPool) {
        int minN = 999;
        for (auto& b : st.balls)
            if (b.id != 0 && b.num > 0 && b.num < minN) minN = b.num;
        
        // Find verified cand targeting minNum
        for (auto vi : verified) {
            if (st.cands[vi].target == minN) {
                char buf[128];
                std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f}",
                    st.cands[vi].id.c_str(), st.cands[vi].powerPct);
                result = buf;
                return result.c_str();
            }
        }
        
        // Any verified → lowest cut angle
        if (!verified.empty()) {
            int best = verified[0];
            for (size_t i=1; i<verified.size(); i++)
                if (st.cands[verified[i]].cutDeg < st.cands[best].cutDeg) best = (int)verified[i];
            char buf[128];
            std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f}",
                st.cands[best].id.c_str(), st.cands[best].powerPct);
            result = buf;
            return result.c_str();
        }
    }
    
    // ===== Default: pick best verified or fallback A1 =====
    if (!verified.empty()) {
        int best = verified[0];
        for (size_t i = 1; i < verified.size(); i++)
            if (st.cands[verified[i]].cutDeg < st.cands[best].cutDeg) best = (int)verified[i];
        char buf[128];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f}",
            st.cands[best].id.c_str(), st.cands[best].powerPct);
        result = buf;
        return result.c_str();
    }
    
    char buf[128];
    std::snprintf(buf, sizeof buf, "{\"id\":\"A1\",\"power\":50}");
    result = buf;
    return result.c_str();
}
