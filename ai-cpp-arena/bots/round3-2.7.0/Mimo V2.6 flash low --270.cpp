// algo.cpp — 一杆清台 C++ 算法（完整实现）
//
// 策略概览：
//   1. 从局面 JSON 重建本地 Game（8 球分组 / 斯诺克目标球由候选与 target 字段推断）
//   2. 候选杆瞄准角由幽灵球几何重算（局面里只有切角没有角度）
//   3. 物理模型解析计算“目标球停在袋口”的力度（袋口有快速通过机制，必须慢），
//      再做数值校准并用 ±0.8px 扰动验证鲁棒性
//   4. 校准成功的候选用引擎完整模拟结算，按“进球 + 下一杆走位”打分选优
//   5. 没有可进球时选安全球：首触合法、白球不落袋、压低对手下一杆质量
//
// 编译：build.bat    自测：referee.exe algorithm.dll --games 20

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>

using namespace yigan;

namespace my {

// ================================================================ 基础工具
struct CandShot {
    int idx = -1;
    std::string id;
    int targetId = -1;
    int targetNum = 0;
    char targetType = '?';
    int pocketIdx = -1;      // -1 = 安全球
    double angle = 0;        // 瞄准角（弧度）
    double cutDeg = 0;
    double power = 0.5;
    double ghostDist = 0;    // 白球 -> 幽灵球 距离
    double objDist = 0;      // 目标球 -> 袋心 距离
};

inline BallType typeFromChar(char c) {
    switch (c) {
        case 'Q': return CUE;
        case 'S': return SOLID;
        case 'T': return STRIPE;
        case 'E': return EIGHT;
        case 'R': return RED;
        case 'C': return COLOR;
    }
    return CUE;
}

inline int pocketIndexByName(const std::string& name) {
    for (int i = 0; i < 6; i++)
        if (name == POCKETS[i].name) return i;
    return -1;
}

inline int modeFromName(const std::string& s) {
    if (s.find("6") != std::string::npos && s.find("红") != std::string::npos) return M_SNOOKER6;
    if (s.find("斯诺克") != std::string::npos) return M_SNOOKER;
    if (s.find("八球") != std::string::npos) return M_8BALL;
    if (s.find("十球") != std::string::npos) return M_10BALL;
    if (s.find("九球") != std::string::npos) return M_9BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    return M_8BALL;
}

// ================================================================ 局面重建
struct World {
    State st;
    Game g;
    int mode = M_8BALL;
    bool is8 = false, is9 = false, is10 = false, isRot = false, isSnk = false;
};

// 8 球分组：候选 target 是「球号 num」。桌面不开放时候选目标的花色即我方分组
inline int inferGroup(const State& st) {
    if (st.openTable) return -1;
    bool hasS = false, hasT = false;
    for (auto& c : st.cands) {
        int num = c.target;
        if (num >= 1 && num <= 7) hasS = true;
        else if (num >= 9) hasT = true;
    }
    if (hasS && !hasT) return 0;
    if (hasT && !hasS) return 1;
    // 候选只剩黑八：我方球已清完，按台面剩余判断
    int ns = 0, nt = 0;
    for (auto& b : st.balls) {
        if (b.id == 0 || b.num == 8) continue;
        if (b.num <= 7) ns++; else nt++;
    }
    if (ns == 0 && nt > 0) return 0;
    if (nt == 0 && ns > 0) return 1;
    return -1;
}

// 斯诺克目标球：进球候选（pocket 非空）全部来自合法目标，用它们推断最可靠
// （安全球候选的目标可能与阶段无关，不能用）；否则回退 target 字段。
inline std::string inferBallOn(const State& st) {
    bool hasR = false, hasC = false;
    for (auto& c : st.cands) {
        if (c.pocket.empty()) continue;            // 跳过安全球候选
        if (c.target == 0) hasR = true;            // 斯诺克红球球号 = 0
        else hasC = true;                          // 彩球球号 2~7
    }
    if (hasR && !hasC) return "red";
    if (hasC && !hasR) return "color";
    bool snk = st.game.find("斯诺克") != std::string::npos;
    if (snk && (st.target == "red" || st.target == "color")) return st.target;
    for (auto& b : st.balls) if (b.type == 'R') return "red";
    return "color";
}

inline void buildWorld(const State& st, World& w) {
    w.st = st;
    w.mode = modeFromName(st.game);
    w.is8 = w.mode == M_8BALL;
    w.is9 = w.mode == M_9BALL;
    w.is10 = w.mode == M_10BALL;
    w.isRot = w.mode == M_ROTATION;
    w.isSnk = w.mode == M_SNOOKER || w.mode == M_SNOOKER6;

    Game& g = w.g;
    g = Game();
    g.mode = (Mode)w.mode;
    g.R = st.R > 0 ? st.R : 11.2;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = false;
    g.current = st.current;
    g.over = false;
    g.winner = -1;

    if (w.isSnk) {
        g.ballOn = inferBallOn(st);
        int reds = 0;
        for (auto& b : st.balls) if (b.type == 'R') reds++;
        g.redsLeft = reds;
    }

    for (auto& bi : st.balls) {
        Ball b;
        b.id = bi.id;
        b.num = bi.num;
        b.type = typeFromChar(bi.type);
        b.x = bi.x;
        b.y = bi.y;
        b.vx = b.vy = 0;
        b.active = true;
        b.value = (b.type == COLOR) ? b.num : 0;
        g.balls.push_back(b);
    }

    g.players[0].group = -1;
    g.players[1].group = -1;

    if (w.is8) {
        int grp = inferGroup(st);
        if (grp >= 0) {
            g.players[g.current].group = grp;
            g.players[1 - g.current].group = 1 - grp;
            g.openTable = false;
        } else {
            g.openTable = true;
        }
    }
}

// ================================================================ 候选重建
// 局面候选的 target 是「球号 num」而不是 id（斯诺克红球 num=0，按 id 会解析成白球！）。
// 进球候选：同号多球（斯诺克红球）用切角几何消歧；
// 安全球候选：同号多球全部展开，由模拟的首触合法性筛选。
inline void buildCands(const World& w, std::vector<CandShot>& out) {
    const State& st = w.st;
    out.clear();
    for (size_t i = 0; i < st.cands.size(); i++) {
        const CandInfo& ci = st.cands[i];

        std::vector<const BallInfo*> match;
        for (auto& b : st.balls)
            if (b.id != 0 && b.num == ci.target) match.push_back(&b);
        if (match.empty()) continue;

        double ox = (ci.cueX != 0 || ci.cueY != 0) ? ci.cueX : st.cue[0];
        double oy = (ci.cueX != 0 || ci.cueY != 0) ? ci.cueY : st.cue[1];

        if (ci.pocket.empty()) {
            // 安全球：直瞄目标球，同号多球全部展开
            for (auto* tb : match) {
                CandShot c;
                c.idx = (int)i;
                c.id = ci.id;
                c.targetId = tb->id;
                c.targetNum = tb->num;
                c.targetType = tb->type;
                c.cutDeg = ci.cutDeg;
                c.pocketIdx = -1;
                c.angle = std::atan2(tb->y - st.cue[1], tb->x - st.cue[0]);
                c.power = 0.42;
                c.ghostDist = std::hypot(tb->x - st.cue[0], tb->y - st.cue[1]);
                c.objDist = 0;
                out.push_back(c);
            }
            continue;
        }

        int pi = pocketIndexByName(ci.pocket);
        if (pi < 0) continue;
        const Pocket& p = POCKETS[pi];

        // 同号多球时按切角消歧：幽灵球几何算出的切角应与候选给的 cutDeg 一致
        const BallInfo* tb = match[0];
        double bestErr = 1e9;
        for (auto* b : match) {
            double dx = p.x - b->x, dy = p.y - b->y;
            double L = std::hypot(dx, dy);
            if (L < 1e-6) continue;
            double gx = b->x - dx / L * 2 * w.g.R;
            double gy = b->y - dy / L * 2 * w.g.R;
            double aCue = std::atan2(gy - oy, gx - ox);
            double aObj = std::atan2(dy, dx);
            double cut = std::fabs(aCue - aObj) * 180.0 / PI;
            if (cut > 180.0) cut = 360.0 - cut;
            double err = std::fabs(cut - ci.cutDeg);
            if (err < bestErr) { bestErr = err; tb = b; }
        }

        CandShot c;
        c.idx = (int)i;
        c.id = ci.id;
        c.targetId = tb->id;
        c.targetNum = tb->num;
        c.targetType = tb->type;
        c.cutDeg = ci.cutDeg;
        c.pocketIdx = pi;
        double dx = p.x - tb->x, dy = p.y - tb->y;
        double L = std::hypot(dx, dy);
        if (L < 1e-6) continue;
        double gx = tb->x - dx / L * 2 * w.g.R;
        double gy = tb->y - dy / L * 2 * w.g.R;
        c.angle = std::atan2(gy - oy, gx - ox);
        c.power = ci.powerPct / 100.0;
        c.ghostDist = std::hypot(gx - ox, gy - oy);
        c.objDist = L;
        out.push_back(c);
    }
}

// ================================================================ 模拟工具
struct SimAux {
    bool targetPotted = false;
    bool eightPotted = false;
    int pottedCount = 0;
    std::vector<int> pottedNums;
    double cueX = 0, cueY = 0;
    bool cueAlive = true;
};

inline int g_sims = 0;   // 本杆累计模拟次数（时间预算控制）

inline void playIt(Game g, double angle, double power, Game& out, ShotResult& sr) {
    g_sims++;
    sr = playShot(g, angle, power);
    out = g;
}

inline void fillAux(const World& w, const Game& after, SimAux& aux) {
    aux.pottedCount = (int)after.pottedThisShot.size();
    aux.pottedNums.clear();
    aux.targetPotted = false;
    aux.eightPotted = false;
    for (int id : after.pottedThisShot) {
        if (id == 0) continue;
        for (auto& b : after.balls) {
            if (b.id == id) {
                aux.pottedNums.push_back(b.num);
                if (b.num == 8) aux.eightPotted = true;
                break;
            }
        }
    }
    (void)w;
    aux.cueAlive = true;
    aux.cueX = aux.cueY = 0;
    for (auto& b : after.balls)
        if (b.id == 0) { aux.cueX = b.x; aux.cueY = b.y; aux.cueAlive = b.active; break; }
}

// 八球：本杆是否把黑八误打进（提前黑八 = 判负）
inline bool earlyEight(const World& w, const Game& after, int targetId) {
    if (!w.is8) return false;
    for (int id : after.pottedThisShot) {
        if (id == 0) continue;
        for (auto& b : after.balls)
            if (b.id == id && b.num == 8 && id != targetId) return true;
    }
    return false;
}

// ================================================================ 力度解析
// 目标球必须慢速进袋（快速通过机制）。反推：
//   目标球接触速度 v0 = sqrt(2a(D - dStop))，a = FRICTION
//   白球触球速度 vC = v0 / (恢复系数 × cos(切角))
//   出杆速度 vInit = sqrt(vC² + 2a·L)，power = (vInit - 230)/1270
inline double estimatePower(double ghostDist, double objDist, double cutDeg) {
    double a = FRICTION;
    double dStop = objDist * 0.10;
    if (dStop < 6.0) dStop = 6.0;
    if (dStop > 24.0) dStop = 24.0;
    if (dStop > objDist - 4.0) dStop = std::max(4.0, objDist - 4.0);

    double v0 = std::sqrt(2.0 * a * std::max(1.0, objDist - dStop));
    double cc = std::cos(cutDeg * PI / 180.0);
    if (cc < 0.15) cc = 0.15;
    double vC = v0 / (BALL_E * cc);
    double vInit = std::sqrt(vC * vC + 2.0 * a * std::max(0.0, ghostDist));
    double p = (vInit - 230.0) / 1270.0;
    if (p < 0.10) p = 0.10;
    if (p > 0.95) p = 0.95;
    return p;
}

// ================================================================ 单杆验证
// 用 (angle, power) 打一遍：必须干净进球，并对 ±0.8px 位置扰动鲁棒。
inline bool tryShot(const World& w, double angle, double power, int targetId,
                    Game& after, ShotResult& sr, SimAux& aux) {
    Game t; ShotResult r;
    playIt(w.g, angle, power, t, r);
    fillAux(w, t, aux);
    if (r.foul) return false;
    if (!aux.cueAlive) return false;
    if (earlyEight(w, t, targetId)) return false;
    if (targetId >= 0) {
        bool in = false;
        for (int id : t.pottedThisShot) if (id == targetId) in = true;
        if (!in) return false;
    }
    // 鲁棒性：单次位置扰动（模拟状态取整误差）后依然干净进球
    {
        Game g2 = w.g;
        for (auto& b : g2.balls) {
            if (b.id == 0) { b.x += 0.5; b.y -= 0.5; }
            else if (b.id == targetId) { b.x -= 0.5; b.y -= 0.5; }
        }
        Game t2; ShotResult r2;
        playIt(g2, angle, power, t2, r2);
        if (r2.foul) return false;
        bool cueOk = false;
        for (auto& b : t2.balls) if (b.id == 0 && b.active) cueOk = true;
        if (!cueOk) return false;
        bool in = false;
        for (int id : t2.pottedThisShot) if (id == targetId) in = true;
        if (!in) return false;
        if (earlyEight(w, t2, targetId)) return false;
    }
    after = t;
    sr = r;
    return true;
}

struct CalibResult {
    bool ok = false;
    double angle = 0, power = 0.5;
};

// 数值校准：实测力度窗口极窄（约 ±0.01~0.02）而角度容忍度大（±2°），
// 因此按“力度细步进优先、小角度偏移穿插”的顺序搜索。
inline bool calibrate(const World& w, const CandShot& c, CalibResult& res, int budget) {
    res.ok = false;
    if (c.pocketIdx < 0) return false;
    double p0 = estimatePower(c.ghostDist, c.objDist, c.cutDeg);

    static const double seqA[] = {0, 0, 0, 0, 0, 0, 0, 0.3, -0.3, 0, 0, 0.8, -0.8,
                                  0, 0, 1.6, -1.6, 0, 0, 0, 0};
    static const double seqP[] = {0, -0.008, 0.008, -0.016, 0.016, -0.026, 0.026, 0, 0,
                                  -0.038, 0.038, 0, 0, -0.052, 0.052, 0, 0,
                                  -0.070, 0.070, -0.090, 0.090};
    const int N = (int)(sizeof(seqA) / sizeof(seqA[0]));

    Game after; ShotResult sr; SimAux aux;
    for (int k = 0; k < N; k++) {
        if (g_sims >= budget) return false;
        double a = c.angle + seqA[k] * PI / 180.0;
        double pw = p0 + seqP[k];
        if (pw < 0.10 || pw > 0.96) continue;
        if (tryShot(w, a, pw, c.targetId, after, sr, aux)) {
            res.ok = true;
            res.angle = a;
            res.power = pw;
            return true;
        }
    }
    return false;
}

// ================================================================ 走位评估
// 复刻引擎 potCandidate 几何评分：台面上“最容易进球的那一杆”的分数
inline double bestPotQuality(Game& g, double cx, double cy) {
    Ball* cue = g.cueBall();
    if (!cue) return 0;
    double R = g.R;
    double savedX = cue->x, savedY = cue->y;
    cue->x = cx; cue->y = cy;

    double best = 0;
    auto targets = legalTargets(g);
    for (auto* t : targets) {
        for (auto& p : POCKETS) {
            if (hypot2(p.x - t->x, p.y - t->y) < 2 * R) continue;
            Cand c;
            if (potCandidate(g, cue, t, p, cx, cy, c) && c.score > best) best = c.score;
        }
    }
    cue->x = savedX; cue->y = savedY;
    return best;
}

// 下一杆质量：我继续打则越高越好，对手打则越低越好
inline double nextQuality(const Game& after, const ShotResult& sr) {
    Game t = after;
    Ball* cue = t.cueBall();
    double q = cue ? bestPotQuality(t, cue->x, cue->y) : 0;
    return sr.continueTurn ? q : -q * 0.85;
}

inline double cueSafetyPenalty(Game& after) {
    Ball* cue = after.cueBall();
    if (!cue) return -500;
    double pen = 0;
    double dm = std::min(std::min(cue->x - TABLE_X, TABLE_X + TABLE_W - cue->x),
                         std::min(cue->y - TABLE_Y, TABLE_Y + TABLE_H - cue->y));
    if (dm < 16) pen -= (16 - dm) * 8;              // 贴库
    for (auto& b : after.balls) {
        if (b.id == 0 || !b.active) continue;
        if (hypot2(b.x - cue->x, b.y - cue->y) < 2.4 * after.R) { pen -= 60; break; }
    }
    return pen;
}

// ================================================================ 决策主体
inline std::string decide(const char* stateJson) {
    State st = parseState(stateJson);
    World w;
    buildWorld(st, w);
    g_sims = 0;

    char buf[320];

    if (st.cands.empty() || st.cue.size() != 2) {
        double bestD = 1e18, ang = 0;
        if (st.cue.size() == 2) {
            for (auto& b : st.balls) {
                if (b.id == 0) continue;
                double d = std::hypot(b.x - st.cue[0], b.y - st.cue[1]);
                if (d < bestD) { bestD = d; ang = angleDeg(st.cue[0], st.cue[1], b.x, b.y); }
            }
        }
        std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":42,\"reason\":\"no-cands\"}", ang);
        return buf;
    }

    std::vector<CandShot> cands;
    buildCands(w, cands);
    if (cands.empty()) {
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\"}", st.cands[0].id.c_str());
        return buf;
    }

    // ---------- 开球 ----------
    if (st.breakShot) {
        std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":93,\"reason\":\"break\"}",
                      cands[0].angle * 180.0 / PI);
        return buf;
    }

    // ---------- 8 球：我方球没清完绝不碰黑八 ----------
    auto eightAllowed = [&]() {
        if (!w.is8) return true;
        if (w.g.openTable) return false;
        int grp = w.g.players[w.g.current].group;
        if (grp < 0) return false;
        for (auto& b : w.g.balls)
            if (b.active && b.id != 0 && b.num != 8 && typeOfNum(b.num) == grp) return false;
        return true;
    };

    // ---------- 校准进球候选 ----------
    struct CandEval { int ci; double angle, power; };
    std::vector<CandEval> okShots;

    const int K = 4;
    const int TOTAL_BUDGET = 32;       // 全局模拟预算（控制单杆耗时 < 50ms）
    const int PER_CAND = 7;            // 单候选校准预算

    for (int i = 0; i < (int)cands.size() && (int)okShots.size() < K; i++) {
        const CandShot& c = cands[i];
        if (c.pocketIdx < 0) continue;
        if (w.is8 && c.targetNum == 8 && !eightAllowed()) continue;
        CalibResult cr;
        int cap = std::min(TOTAL_BUDGET, g_sims + PER_CAND);
        if (calibrate(w, c, cr, cap)) {
            okShots.push_back({i, cr.angle, cr.power});
        }
        if (g_sims >= TOTAL_BUDGET) break;
    }

    // ---------- 打分选优 ----------
    double bestScore = -1e18;
    CandEval best{-1, 0, 0.5};

    for (auto& e : okShots) {
        const CandShot& c = cands[e.ci];
        Game after; ShotResult sr; SimAux aux;
        playIt(w.g, e.angle, e.power, after, sr);
        fillAux(w, after, aux);
        if (sr.foul || !aux.cueAlive) continue;

        double sc = 1000.0;

        if (w.isRot) {
            int pts = 0;
            for (int n : aux.pottedNums) pts += n;
            sc += pts * 12;
        }
        if ((w.is9 || w.is10) && sr.win && sr.winner == w.g.current) sc += 100000;
        if (w.is8 && sr.win) sc += (sr.winner == w.g.current) ? 100000 : -100000;
        if (w.is8 && w.g.openTable && !after.openTable) {
            int grp = after.players[after.current].group;
            if (grp >= 0) {
                int mine = 0, opps = 0;
                for (auto& b : after.balls) {
                    if (b.id == 0 || b.num == 8) continue;
                    if (typeOfNum(b.num) == grp) mine++;
                    else opps++;
                }
                sc += (opps - mine) * 25;       // 我方组球更少 = 更好清
            }
        }
        sc += nextQuality(after, sr) * 1.6;
        sc += cueSafetyPenalty(after);
        if (w.isSnk && c.targetType == 'C') sc += c.targetNum * 8;

        if (sc > bestScore) { bestScore = sc; best = e; }
    }

    if (best.ci >= 0) {
        const CandShot& c = cands[best.ci];
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.4f,\"power\":%.2f,\"reason\":\"pot %s\"}",
                      best.angle * 180.0 / PI, best.power * 100.0, c.id.c_str());
        return buf;
    }

    // ---------- 没有可进球：安全球 ----------
    double safeBest = -1e18;
    double safeAngle = cands[0].angle, safePower = 0.42;
    std::string safeId = cands[0].id;
    bool safeFound = false;

    int safeLimit = (int)std::min<size_t>(cands.size(), 6);
    for (int i = 0; i < safeLimit; i++) {
        const CandShot& c = cands[i];
        static const double pws[] = {0.34, 0.42, 0.52};
        for (double pw : pws) {
            if (g_sims > TOTAL_BUDGET + 6) break;
            Game after; ShotResult sr; SimAux aux;
            playIt(w.g, c.angle, pw, after, sr);
            fillAux(w, after, aux);
            if (sr.foul || !aux.cueAlive) continue;

            double sc = 0;
            Game t = after;
            Ball* cue = t.cueBall();
            double oppQ = cue ? bestPotQuality(t, cue->x, cue->y) : 0;
            sc -= oppQ * 1.4;
            sc += cueSafetyPenalty(after);
            if (cue) {
                double minDist = 1e18;
                for (auto& b : after.balls) {
                    if (b.id == 0 || !b.active) continue;
                    minDist = std::min(minDist, hypot2(b.x - cue->x, b.y - cue->y));
                }
                sc += std::min(minDist, 300.0) * 0.3;
            }
            if (aux.pottedCount > 0) sc += 300;     // 意外进球也是好事

            if (sc > safeBest) {
                safeBest = sc;
                safeAngle = c.angle;
                safePower = pw;
                safeId = c.id;
                safeFound = true;
            }
        }
        if (safeFound && i >= 2) break;
    }

    if (safeFound) {
        std::snprintf(buf, sizeof buf,
                      "{\"angle\":%.4f,\"power\":%.2f,\"reason\":\"safe %s\"}",
                      safeAngle * 180.0 / PI, safePower * 100.0, safeId.c_str());
        return buf;
    }

    // 兜底：轻推第一个候选
    std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":40,\"reason\":\"fallback\"}",
                  cands[0].angle * 180.0 / PI);
    return buf;
}

}  // namespace my

// ================================================================
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    out = my::decide(stateJson);
    return out.c_str();
}
