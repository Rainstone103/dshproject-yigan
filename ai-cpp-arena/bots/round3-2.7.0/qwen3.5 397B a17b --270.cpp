// algo.cpp - 强大的台球 AI 算法
// 编译：C:\msys64\mingw64\bin\g++.exe -shared -O2 -std=c++17 algo.cpp -o algorithm.dll

#include "player_api.h"
#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>

using namespace yigan;

static std::string g_out;

inline double dist(double x1, double y1, double x2, double y2) {
    return std::hypot(x2 - x1, y2 - y1);
}

inline double angleTo(double x1, double y1, double x2, double y2) {
    return std::atan2(y2 - y1, x2 - x1) * 180.0 / PI;
}

struct EvalCand {
    std::string id;
    double cutDeg;
    double powerPct;
    double confidence;
    double score;
};

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    State st = parseState(stateJson);
    char buf[256];

    // 开球处理
    if (st.breakShot) {
        if (!st.cands.empty()) {
            std::snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"break\"}",
                          st.cands[0].id.c_str(), 95.0);
            g_out = buf;
            return g_out.c_str();
        }
    }

    // 自由球处理
    if (st.inHand && !st.cands.empty()) {
        std::snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"free-ball\"}",
                      st.cands[0].id.c_str(), st.cands[0].powerPct);
        g_out = buf;
        return g_out.c_str();
    }

    // 没有候选
    if (st.cands.empty()) {
        if (st.cue.size() == 2) {
            double bestD = 1e18, ang = 0;
            for (const auto& b : st.balls) {
                if (b.id == 0) continue;
                double d = dist(st.cue[0], st.cue[1], b.x, b.y);
                if (d < bestD) { bestD = d; ang = angleTo(st.cue[0], st.cue[1], b.x, b.y); }
            }
            std::snprintf(buf, sizeof(buf), "{\"angle\":%.2f,\"power\":50,\"reason\":\"no-cands\"}", ang);
            g_out = buf;
            return g_out.c_str();
        }
        g_out = "{\"angle\":0,\"power\":50}";
        return g_out.c_str();
    }

    // 评估候选
    std::vector<EvalCand> evals;
    for (const auto& c : st.cands) {
        EvalCand e;
        e.id = c.id;
        e.cutDeg = c.cutDeg;
        e.powerPct = c.powerPct;
        // 进球置信度：切角越小越高
        e.confidence = 0.9 - e.cutDeg * 0.008;
        if (e.confidence < 0.3) e.confidence = 0.3;
        // 综合评分
        e.score = e.confidence * 100.0 - e.cutDeg * 0.5;
        evals.push_back(e);
    }

    // 排序
    std::sort(evals.begin(), evals.end(), [](const EvalCand& a, const EvalCand& b) {
        return a.score > b.score;
    });

    // 选择最佳
    const EvalCand& best = evals[0];
    double power = best.powerPct;
    
    // 力度调整：大切角加力
    if (best.cutDeg > 50) power = std::min(power * 1.1, 95.0);
    if (best.cutDeg < 20) power = std::max(power * 0.9, 35.0);

    std::snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"smart\"}",
                  best.id.c_str(), power);
    g_out = buf;
    return g_out.c_str();
}
