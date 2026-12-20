// algo.cpp — 一杆清台 C++ 算法
//
// 思路：
//   1. 从 stateJson 重建 Game（球位/白球/模式/分组/斯诺克 ballOn）。
//   2. 自己用 buildCandidates 生成全部几何候选（不只信 A1）。
//   3. 每个候选做「快速校准」：小范围角度×力度数值搜索，
//      用真实物理 shoot() 验证目标球确实落袋（不依赖引擎里恒为 false 的
//      SimResult.targetPotted 字段）。
//   4. 对能进的候选，用 resolveShot 做真实判罚（防黑八/犯规/顺序），
//      再按「进球后白球停位 + 下一杆好不好打」评分选最优。
//   5. 没有能进的候选时，选一个合法首触的安全球，避免送自由球。
//   6. 全程时间护栏，单次决策控制在 ~40ms 内（真机上限 50ms）。
//
// 编译：build.bat  或  g++ -shared -O2 -std=c++17 -o algorithm.dll algo.cpp

#include "player_api.h"

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <algorithm>

using namespace yigan;

// ---------------------------------------------------------------- 时间护栏
static std::chrono::steady_clock::time_point g_deadline;
static inline bool timeUp() {
    return std::chrono::steady_clock::now() >= g_deadline;
}

// ---------------------------------------------------------------- 模式识别
static Mode modeOf(const std::string& s) {
    if (s.find("九") != std::string::npos) return M_9BALL;
    if (s.find("十") != std::string::npos) return M_10BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    if (s.find("6") != std::string::npos) return M_SNOOKER6;
    if (s.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

static BallType typeOfChar(char c) {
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

// ---------------------------------------------------------------- 重建局面
static Game buildGame(const State& st, const JVal& root) {
    Game g;
    g.mode = modeOf(st.game);
    g.R = st.R;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    g.current = st.current;
    g.ballOn = st.target.empty() ? "red" : st.target;

    for (auto& b : st.balls) {
        BallType t = typeOfChar(b.type);
        int val = (t == COLOR) ? b.num : 0;
        g.balls.push_back(makeBall(b.id, b.num, t, b.x, b.y, val));
    }
    if (st.cue.size() == 2) {
        Ball* c = g.findById(0);
        if (c) { c->x = st.cue[0]; c->y = st.cue[1]; c->active = true; }
    }

    // players: [name, score, group, ?, ?]
    const JVal& pl = root["players"];
    for (size_t i = 0; i < pl.size() && i < 2; i++) {
        const JVal& p = pl[i];
        g.players[i].name = p[0].s();
        g.players[i].score = (int)p[1].n();
        std::string gs = p[2].s();
        g.players[i].group = -1;
        if (gs == "S" || gs == "全色" || gs == "0") g.players[i].group = 0;
        else if (gs == "T" || gs == "花色" || gs == "1") g.players[i].group = 1;
    }

    // 八球分组推断：裁判 players 里 group 恒为 "-"，但 open=false 后
    // 候选杆的目标球号暴露了我方分组。用第一个非黑八、非安全候选推断。
    if (g.mode == M_8BALL && !g.openTable && g.players[g.current].group < 0) {
        int inferred = -1;
        for (auto& c : st.cands) {
            if (c.pocket.empty()) continue;       // 安全球
            if (c.target == 8 || c.target == 0) continue;
            inferred = typeOfNum(c.target);
            break;
        }
        if (inferred < 0) {
            // 候选全指向黑八：自己组已清完。看台面剩哪组。
            bool hasS = false, hasT = false;
            for (auto& b : g.balls) {
                if (!b.active || b.id == 0 || b.num == 8) continue;
                if (b.num < 8) hasS = true; else hasT = true;
            }
            if (hasS && !hasT) inferred = 1;       // 剩全色=对方的，我方花色已清完
            else if (hasT && !hasS) inferred = 0;
        }
        if (inferred >= 0) {
            g.players[g.current].group = inferred;
            g.players[1 - g.current].group = 1 - inferred;
        }
    }
    return g;
}

// ---------------------------------------------------------------- 快速校准
// 在候选角度附近做小范围搜索，找到真能进球的 angle/power。
// 注意：不能用引擎的 candidateWorks（它依赖 SimResult.targetPotted，
// 而 simulateShot 从不设置该字段，恒为 false）。这里直接看目标球是否落袋。
static bool potWorks(Game& g, const Cand& c) {
    Game t = g;
    t.pottedThisShot.clear();
    t.firstContact = nullptr;
    shoot(t, c.angle, c.power);
    Ball* tb = t.findById(c.targetId);
    if (!tb || tb->active) return false;          // 目标球没进
    Ball* cueAfter = t.findById(0);
    if (!cueAfter || !cueAfter->active) return false;  // 白球落袋
    return true;
}

static bool fastCalibrate(Game& g, Cand& c) {
    if (c.isSafety || c.isBreak) return true;
    if (potWorks(g, c)) return true;

    const double step = 0.15 * PI / 180.0;
    const double pows[4] = {c.power, 0.5, 0.65, 0.8};
    for (int ring = 1; ring <= 4; ring++) {
        for (int sign = -1; sign <= 1; sign += 2) {
            double a = c.angle + sign * ring * step;
            for (double p : pows) {
                Cand t = c; t.angle = a; t.power = p;
                if (potWorks(g, t)) { c.angle = a; c.power = p; return true; }
            }
        }
        if (timeUp()) return false;
    }
    // 薄切/远台再放宽一点
    for (int ring = 5; ring <= 8; ring++) {
        for (int sign = -1; sign <= 1; sign += 2) {
            double a = c.angle + sign * ring * step * 1.5;
            for (double p : pows) {
                Cand t = c; t.angle = a; t.power = p;
                if (potWorks(g, t)) { c.angle = a; c.power = p; return true; }
            }
        }
        if (timeUp()) return false;
    }
    return false;
}

// ---------------------------------------------------------------- 鲁棒性
// 检查校准出的参数在微小扰动下是否仍能进（避免踩在进球边缘）。
static bool robustPot(Game& g, const Cand& c) {
    const double da = 0.08 * PI / 180.0;
    for (int s = -1; s <= 1; s += 2) {
        Cand t = c; t.angle = c.angle + s * da;
        if (!potWorks(g, t)) return false;
    }
    return true;
}

// ---------------------------------------------------------------- 组合球候选
// 九球/十球/轮转：必须先碰最小号球，但可以把任意球撞进袋（含 9/10 号直接赢）。
// 这里生成「白球→最小号球→目标球→袋」的组合球几何候选。
static void addCombos(Game& g, std::vector<Cand>& out) {
    if (g.mode != M_9BALL && g.mode != M_10BALL && g.mode != M_ROTATION) return;
    Ball* cue = g.cueBall();
    if (!cue) return;
    Ball* low = nullptr;
    for (auto& b : g.balls)
        if (b.active && b.id != 0 && (!low || b.num < low->num)) low = &b;
    if (!low) return;

    int key = (g.mode == M_10BALL) ? 10 : 9;
    for (auto& obj : g.balls) {
        if (!obj.active || obj.id == 0 || obj.id == low->id) continue;
        // 轮转只考虑高分球与关键球；九球/十球重点考虑 9/10
        if (g.mode == M_ROTATION && obj.num < 6 && obj.num != key) continue;
        for (auto& pk : POCKETS) {
            double objD = hypot2(pk.x - obj.x, pk.y - obj.y);
            if (objD < 2 * g.R || objD > 700) continue;
            Vec od = normv(pk.x - obj.x, pk.y - obj.y);
            double gx = obj.x - od.x * 2 * g.R;
            double gy = obj.y - od.y * 2 * g.R;
            if (gx < TABLE_X + g.R || gx > TABLE_X + TABLE_W - g.R ||
                gy < TABLE_Y + g.R || gy > TABLE_Y + TABLE_H - g.R) continue;
            // 白球→low 路径无遮挡（忽略 low 与 obj）
            if (!pathClear(g, cue->x, cue->y, low->x, low->y, cue, low, 2 * g.R - 0.5)) continue;
            // low→ghost 方向
            Vec ld = normv(gx - low->x, gy - low->y);
            double lowD = hypot2(gx - low->x, gy - low->y);
            if (lowD < 2 * g.R || lowD > 600) continue;
            // low→obj 路径无遮挡
            if (!pathClear(g, low->x, low->y, gx, gy, low, &obj, 2 * g.R - 0.5)) continue;
            // obj→袋 路径无遮挡
            if (!pathClear(g, obj.x, obj.y, pk.x, pk.y, &obj, cue, 2 * g.R - 0.5)) continue;
            // 白球打 low 的切角（low 要朝 ghost 走）
            Vec cd = normv(low->x - cue->x, low->y - cue->y);
            double cutCos = cd.x * ld.x + cd.y * ld.y;
            double cut = std::acos(clampd(cutCos, -1, 1)) * 180 / PI;
            if (cut > 65) continue;
            Cand c;
            c.id = "C" + std::to_string(out.size());
            c.targetId = obj.id;
            c.targetNum = obj.num;
            c.pocketIdx = (int)(&pk - POCKETS);
            c.cutDeg = cut;
            c.angle = std::atan2(low->y - cue->y, low->x - cue->x);
            c.power = clampd(0.45 + cut / 90.0 * 0.2 + (lowD + objD) / 1600.0, 0.35, 0.9);
            c.score = 900 - cut * 6.0 + (obj.num == key ? 800 : 0) + obj.num * 3;
            c.cueX = cue->x; c.cueY = cue->y; c.hasCue = true;
            out.push_back(c);
        }
    }
}

// ---------------------------------------------------------------- 走位评分
// 进球后白球停位对「下一杆」的友好程度。
static double positionScore(Game& after, int shooter) {
    Ball* cue = after.findById(0);
    if (!cue || !cue->active) return -1e6;
    auto targets = legalTargets(after);
    if (targets.empty()) return 0;
    double best = -1e18;
    for (auto* t : targets) {
        for (auto& pk : POCKETS) {
            double objD = hypot2(pk.x - t->x, pk.y - t->y);
            if (objD < 2 * after.R) continue;
            Vec od = normv(pk.x - t->x, pk.y - t->y);
            double gx = t->x - od.x * 2 * after.R;
            double gy = t->y - od.y * 2 * after.R;
            double cueD = hypot2(gx - cue->x, gy - cue->y);
            if (cueD < 2 * after.R) continue;
            Vec cd = normv(gx - cue->x, gy - cue->y);
            double cutCos = cd.x * od.x + cd.y * od.y;
            double cut = std::acos(clampd(cutCos, -1, 1)) * 180 / PI;
            if (cut > 80) continue;
            // 路径是否被挡
            bool clear = true;
            for (auto& b : after.balls) {
                if (!b.active || b.id == 0 || b.id == t->id) continue;
                if (segDist(cue->x, cue->y, gx, gy, b.x, b.y) < 2 * after.R - 0.5) { clear = false; break; }
            }
            if (!clear) continue;
            double s = 1000 - cut * 8.0 - cueD * 0.15 - objD * 0.25;
            if (s > best) best = s;
        }
    }
    if (best < -1e17) return -500;   // 下一杆没球可打（斯诺克）
    return best;
}

// ---------------------------------------------------------------- 主决策
extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    g_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);

    State st = parseState(stateJson);
    JParser jp(stateJson);
    JVal root = jp.parse();
    Game g = buildGame(st, root);

    Ball* cue = g.cueBall();
    if (!cue) { out = "{\"angle\":0,\"power\":50}"; return out.c_str(); }

    // 开球：直接大力朝顶点球
    if (g.breakShot) {
        Ball* apex = nullptr;
        for (auto& b : g.balls) if (b.id != 0 && b.active) { apex = &b; break; }
        if (apex) {
            double a = std::atan2(apex->y - cue->y, apex->x - cue->x);
            char buf[128];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":95}", a * 180 / PI);
            out = buf; return out.c_str();
        }
    }

    std::vector<Cand> cands = buildCandidates(g);
    addCombos(g, cands);
    // 按几何评分排序，优先校准最有希望的
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });

    // ---- 评估所有「能进且合法」的候选 ----
    struct Eval { double score; double angle; double power; bool pot; };
    Eval best{-1e18, 0, 0.5, false};
    Eval bestSafety{-1e18, 0, 0.42, false};

    int shooter = g.current;
    bool is8 = (g.mode == M_8BALL);
    bool isSn = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6);

    for (auto& c : cands) {
        if (timeUp()) break;

        if (c.isSafety) {
            // 安全球：真实判罚验证，多档力度选最稳的
            const double spows[3] = {0.35, 0.42, 0.55};
            for (double sp : spows) {
                Game t = g;
                t.pottedThisShot.clear();
                t.firstContact = nullptr;
                shoot(t, c.angle, sp);
                ShotResult sr = resolveShot(t);
                if (sr.foul || (is8 && sr.win && sr.winner != shooter)) continue;
                double s = 100;
                if (sr.pottedCount > 0) s += 300;   // 安全球碰巧进了更好
                // 鲁棒性：邻近角度也要合法首触，否则容易犯规送自由球
                bool stable = true;
                for (int da = -1; da <= 1; da += 2) {
                    Game t2 = g;
                    t2.pottedThisShot.clear();
                    t2.firstContact = nullptr;
                    shoot(t2, c.angle + da * 0.5 * PI / 180.0, sp);
                    ShotResult sr2 = resolveShot(t2);
                    if (sr2.foul || (is8 && sr2.win && sr2.winner != shooter)) { stable = false; break; }
                }
                if (!stable) s -= 60;
                if (s > bestSafety.score) bestSafety = {s, c.angle, sp, false};
            }
            continue;
        }

        if (!fastCalibrate(g, c)) continue;

        // 真实判罚：复制局面打一杆并 resolve
        Game t = g;
        t.pottedThisShot.clear();
        t.firstContact = nullptr;
        shoot(t, c.angle, c.power);
        ShotResult sr = resolveShot(t);

        if (sr.foul) continue;
        if (is8 && sr.win && sr.winner != shooter) continue;   // 黑八提前进=输
        if (sr.pottedCount == 0) continue;

        // 基础分：进球价值
        double base = 500;
        if (isSn) {
            // 斯诺克：优先高分彩球（黑7），红球阶段尽量叫黑
            for (int id : t.pottedThisShot) {
                Ball* b = t.findById(id);
                if (!b || id == 0) continue;
                base += (b->type == RED ? 1 : b->value) * 30;
            }
        } else if (g.mode == M_ROTATION) {
            for (int id : t.pottedThisShot) {
                Ball* b = t.findById(id);
                if (b && id != 0) base += b->num * 8;
            }
        } else if (g.mode == M_9BALL || g.mode == M_10BALL) {
            int key = (g.mode == M_10BALL) ? 10 : 9;
            for (int id : t.pottedThisShot) {
                Ball* b = t.findById(id);
                if (b && b->num == key) base += 5000;   // 直接赢
            }
        } else if (is8) {
            if (sr.win && sr.winner == shooter) base += 10000;  // 清台赢
        }

        // 走位分
        double pos = positionScore(t, shooter);
        double score = base + pos * 0.6 - c.cutDeg * 2.0;
        // 鲁棒性：边缘球降权
        if (!robustPot(g, c)) score -= 250;

        if (score > best.score) best = {score, c.angle, c.power, true};

        // 已经找到「直接赢」的球（九球/十球关键球、八球清台），立即收杆
        if (best.score > 4500) break;
        // 已找到很稳的进球且时间过半，不再冒险搜索
        if (best.pot && best.score > 900 &&
            std::chrono::steady_clock::now() >= g_deadline - std::chrono::milliseconds(15)) break;
    }

    char buf[160];
    if (best.pot) {
        std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.2f}",
                      best.angle * 180 / PI, best.power * 100);
    } else if (bestSafety.score > -1e17) {
        std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.2f}",
                      bestSafety.angle * 180 / PI, bestSafety.power * 100);
    } else if (!cands.empty()) {
        std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.2f}",
                      cands[0].angle * 180 / PI, cands[0].power * 100);
    } else {
        // 兜底：朝最近合法球推一杆
        auto targets = legalTargets(g);
        double a = 0;
        if (!targets.empty()) a = std::atan2(targets[0]->y - cue->y, targets[0]->x - cue->x);
        std::snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":45}", a * 180 / PI);
    }
    out = buf;
    return out.c_str();
}
