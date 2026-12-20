// player_api.h — 算法作者只需要 include 这一个文件
//
// 你实现一个函数：
//     const char* yigan_decide(const char* stateJson);
// 输入是局面 JSON，输出是决策 JSON。
//
// 编译（Windows / MSVC）：
//     cl /LD /utf-8 /O2 /EHsc /std:c++17 algo.cpp /Fe:algorithm.dll
// 编译（Windows / MinGW）：
//     g++ -shared -O2 -std=c++17 -o algorithm.dll algo.cpp
// 编译（Linux / macOS，用于本地调试）：
//     g++ -shared -fPIC -O2 -std=c++17 -o algorithm.so algo.cpp
//
// 决策 JSON 支持三种写法（任选其一）：
//     {"id":"A3"}                        从候选里选（推荐，最稳）
//     {"id":"A3","power":62}             选候选并覆盖力度（0-100 或 0-1）
//     {"angle":45.2,"power":70}          直接给角度（度）与力度
//
// 可选字段：
//     "try": true      要求引擎把这一杆先模拟一遍再回传结果（会消耗沙盒次数）
//     "reason": "..."  说明理由，只用于回放显示
//
// 你可以用这些辅助函数把输入 JSON 解析成结构体：
//     yigan::parseState(stateJson)
// 也可以完全自己解析字符串——输入格式见 RULES.md。
#pragma once

#include "yigan_sim.h"
#include "yigan_engine.h"

#include <string>
#include <vector>
#include <map>

namespace yigan {

// ---------------------------------------------------------------- 极简 JSON
// 只覆盖本协议用到的子集，避免依赖第三方库。
struct JVal;
using JObj = std::map<std::string, JVal>;
using JArr = std::vector<JVal>;

struct JVal {
    enum Kind { NUL, BOOL, NUM, STR, ARR, OBJ } kind = NUL;
    bool b = false;
    double num = 0;
    std::string str;
    JArr arr;
    JObj obj;

    bool isNum() const { return kind == NUM; }
    bool isStr() const { return kind == STR; }
    bool isArr() const { return kind == ARR; }
    bool isObj() const { return kind == OBJ; }
    double n(double def = 0) const { return kind == NUM ? num : def; }
    const std::string& s() const { static std::string e; return kind == STR ? str : e; }

    const JVal& operator[](const std::string& k) const {
        static JVal nul;
        if (kind != OBJ) return nul;
        auto it = obj.find(k);
        return it == obj.end() ? nul : it->second;
    }
    const JVal& operator[](size_t i) const {
        static JVal nul;
        if (kind != ARR || i >= arr.size()) return nul;
        return arr[i];
    }
    size_t size() const { return kind == ARR ? arr.size() : (kind == OBJ ? obj.size() : 0); }
};

class JParser {
public:
    explicit JParser(const char* s) : p(s ? s : "") {}
    JVal parse() {
        skip();
        JVal v = value();
        return v;
    }
private:
    const char* p;
    void skip() { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; }
    JVal value() {
        skip();
        JVal v;
        if (*p == '{') {
            v.kind = JVal::OBJ; p++; skip();
            if (*p == '}') { p++; return v; }
            while (*p) {
                skip();
                if (*p != '"') break;
                std::string k = stringLit(); skip();
                if (*p == ':') p++;
                v.obj[k] = value(); skip();
                if (*p == ',') { p++; continue; }
                if (*p == '}') { p++; break; }
                break;
            }
            return v;
        }
        if (*p == '[') {
            v.kind = JVal::ARR; p++; skip();
            if (*p == ']') { p++; return v; }
            while (*p) {
                v.arr.push_back(value()); skip();
                if (*p == ',') { p++; continue; }
                if (*p == ']') { p++; break; }
                break;
            }
            return v;
        }
        if (*p == '"') { v.kind = JVal::STR; v.str = stringLit(); return v; }
        if (!std::strncmp(p, "true", 4)) { v.kind = JVal::BOOL; v.b = true; p += 4; return v; }
        if (!std::strncmp(p, "false", 5)) { v.kind = JVal::BOOL; v.b = false; p += 5; return v; }
        if (!std::strncmp(p, "null", 4)) { p += 4; return v; }
        // 数字
        {
            const char* q = p;
            if (*q == '-' || *q == '+') q++;
            bool any = false;
            while ((*q >= '0' && *q <= '9')) { q++; any = true; }
            if (*q == '.') { q++; while (*q >= '0' && *q <= '9') { q++; any = true; } }
            if (*q == 'e' || *q == 'E') {
                q++; if (*q == '-' || *q == '+') q++;
                while (*q >= '0' && *q <= '9') q++;
            }
            if (any) { v.kind = JVal::NUM; v.num = std::atof(p); p = q; return v; }
        }
        p++;
        return v;
    }
    std::string stringLit() {
        std::string out;
        if (*p != '"') return out;
        p++;
        while (*p && *p != '"') {
            if (*p == '\\') {
                p++;
                switch (*p) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'u': {
                        // 简化：跳过 4 位十六进制，输出 '?'
                        for (int i = 0; i < 4 && p[1]; i++) p++;
                        out += '?';
                        break;
                    }
                    default: out += *p; break;
                }
                p++;
            } else out += *p++;
        }
        if (*p == '"') p++;
        return out;
    }
};

// ---------------------------------------------------------------- 解析后的局面
struct BallInfo {
    int id = 0, num = 0;
    char type = '?';
    double x = 0, y = 0;
};

struct CandInfo {
    std::string id;
    int target = 0;
    int pocketIdx = -1;
    std::string pocket;      // 袋口名
    double cutDeg = 0;
    double powerPct = 50;
    double cueX = 0, cueY = 0;
};

struct State {
    std::string game;              // "经典八球" 等
    std::string you;
    std::string target;            // 目标球描述
    std::vector<BallInfo> balls;
    std::vector<CandInfo> cands;
    std::vector<double> cue;       // [x,y] 或空
    std::vector<double> pockets;   // 扁平 [x,y,x,y,...]
    std::vector<int> potted;
    int current = 0;
    std::string phase;
    bool breakShot = false, openTable = false, inHand = false;
    double R = 11.2;
    double table[4] = {TABLE_X, TABLE_Y, TABLE_W, TABLE_H};
    std::string raw;               // 原始 JSON，可直接自己解析
};

inline State parseState(const char* json) {
    State st;
    st.raw = json ? json : "{}";
    JParser jp(json);
    JVal root = jp.parse();
    if (!root.isObj()) return st;

    st.game = root["game"].s();
    st.you = root["you"].s();
    st.target = root["target"].s();
    st.current = (int)root["current"].n();
    st.phase = root["phase"].s();
    st.breakShot = root["break"].kind == JVal::BOOL ? root["break"].b : false;
    st.openTable = root["open"].kind == JVal::BOOL ? root["open"].b : false;
    st.inHand = root["inHand"].kind == JVal::BOOL ? root["inHand"].b : false;
    st.R = root["R"].n(11.2);

    if (root["table"].isArr() && root["table"].size() == 4)
        for (int i = 0; i < 4; i++) st.table[i] = root["table"][(size_t)i].n();

    if (root["cue"].isArr() && root["cue"].size() == 2) {
        st.cue.push_back(root["cue"][0].n());
        st.cue.push_back(root["cue"][1].n());
    }

    if (root["pockets"].isArr()) {
        for (size_t i = 0; i < root["pockets"].size(); i++) {
            const JVal& pk = root["pockets"][i];
            if (pk.isArr() && pk.size() >= 3) {
                st.pockets.push_back(pk[1].n());
                st.pockets.push_back(pk[2].n());
            }
        }
    }

    if (root["balls"].isArr()) {
        for (size_t i = 0; i < root["balls"].size(); i++) {
            const JVal& b = root["balls"][i];
            if (!b.isArr() || b.size() < 5) continue;
            BallInfo bi;
            bi.id = (int)b[0].n();
            bi.num = (int)b[1].n();
            bi.type = b[2].s().empty() ? '?' : b[2].s()[0];
            bi.x = b[3].n();
            bi.y = b[4].n();
            st.balls.push_back(bi);
        }
    }

    if (root["potted"].isArr())
        for (size_t i = 0; i < root["potted"].size(); i++)
            st.potted.push_back((int)root["potted"][i].n());

    if (root["cands"].isArr()) {
        for (size_t i = 0; i < root["cands"].size(); i++) {
            const JVal& c = root["cands"][i];
            if (!c.isArr() || c.size() < 7) continue;
            CandInfo ci;
            ci.id = c[0].s();
            ci.target = (int)c[1].n();
            ci.pocket = c[2].s();
            ci.cutDeg = c[3].n();
            ci.powerPct = c[4].n();
            ci.cueX = c[5].n();
            ci.cueY = c[6].n();
            st.cands.push_back(ci);
        }
    }
    return st;
}

// 找球
inline const BallInfo* findBall(const State& st, int id) {
    for (auto& b : st.balls) if (b.id == id) return &b;
    return nullptr;
}
inline const CandInfo* findCand(const State& st, const std::string& id) {
    for (auto& c : st.cands) if (c.id == id) return &c;
    return nullptr;
}

// 角度辅助：从 (x1,y1) 到 (x2,y2) 的角度（度，0 = 向右，顺时针为正，与屏幕坐标一致）
inline double angleDeg(double x1, double y1, double x2, double y2) {
    return std::atan2(y2 - y1, x2 - x1) * 180.0 / PI;
}

}  // namespace yigan

// ================================================================
//  你的实现放在这里
// ================================================================
// 输入：局面 JSON（UTF-8，以 \0 结尾）
// 输出：决策 JSON 字符串。必须指向一块在下次调用前一直有效的内存
//       （推荐 static std::string，或返回 strdup 的指针）
//
// 示例实现见 algo_template.cpp。
