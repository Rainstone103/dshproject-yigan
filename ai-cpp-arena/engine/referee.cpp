// referee.cpp — 本地裁判：把你的算法和内置基准对打，看胜率
//
// 用法：
//     referee.exe algorithm.dll                     默认：6 种模式各打 20 局
//     referee.exe algorithm.dll --games 100         每模式 100 局
//     referee.exe algorithm.dll --mode 8ball        只打八球
//     referee.exe algorithm.dll --vs baseline       对手 = 内置基准（默认）
//     referee.exe algorithm.dll --vs self           自己打自己（检查稳定性）
//     referee.exe algorithm.dll --verbose           打印每一杆
//
// 输出：每种模式的胜负、总胜率、平均每杆耗时。
#include "player_api.h"

#include <windows.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace yigan;

// ---------------------------------------------------------------- 插件加载
typedef const char* (*DecideFn)(const char*);

struct Plugin {
    HMODULE lib = nullptr;
    DecideFn decide = nullptr;
    std::string name;
    double totalMs = 0;
    int calls = 0;

    bool load(const char* path) {
        lib = LoadLibraryA(path);
        if (!lib) { printf("加载失败 %s (错误 %lu)\n", path, GetLastError()); return false; }
        decide = (DecideFn)GetProcAddress(lib, "yigan_decide");
        if (!decide) { printf("缺少导出函数 yigan_decide\n"); return false; }
        name = path;
        return true;
    }
};

// ---------------------------------------------------------------- 基准算法
// 一个中等水平的对手：优先选评分最高的候选，带一点随机扰动。
static const char* baselineDecide(const char* stateJson) {
    static std::string out;
    State st = parseState(stateJson);

    if (st.cands.empty()) {
        // 没有候选：朝最近的球打过去
        double bestD = 1e18; double ang = 0;
        if (st.cue.size() == 2) {
            for (auto& b : st.balls) {
                if (b.id == 0) continue;
                double d = hypot2(b.x - st.cue[0], b.y - st.cue[1]);
                if (d < bestD) { bestD = d; ang = angleDeg(st.cue[0], st.cue[1], b.x, b.y); }
            }
        }
        char buf[128];
        snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":55,\"reason\":\"fallback\"}", ang);
        out = buf;
        return out.c_str();
    }

    // 基准 = 「选前 2 个候选，带 20% 概率失误」。
    // 这是及格线：比它强说明算法有真实水平，比它弱说明还需要改进。
    size_t pool = st.cands.size() < 2 ? st.cands.size() : 2;
    size_t pick = 0;
    unsigned h = 2166136261u;
    for (auto& b : st.balls) { h = (h ^ (unsigned)(b.x * 7 + b.y * 13)) * 16777619u; }
    // 20% 概率选次优
    pick = (h % 100 < 20 && pool > 1) ? 1 : 0;

    const CandInfo& c = st.cands[pick];
    char buf[192];
    snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.0f,\"reason\":\"baseline\"}",
             c.id.c_str(), c.powerPct);
    out = buf;
    return out.c_str();
}

// ---- 拔高基准：阶跃 Step5 算法静态编进本 exe ----
extern "C" const char* step5Decide(const char* stateJson);
static const char* (*gOpponent)(const char*) = baselineDecide;
static const char* gOpponentName = "内置基准";
static bool gSelfPlay = false;
// ---------------------------------------------------------------- 对局
struct MatchResult { int win = 0, lose = 0, draw = 0; };

// 把局面序列化成协议 JSON（与真机 stateForModel 的字段对齐）
static std::string makeStateJson(Game& g, const std::vector<Cand>& cands, int seat) {
    std::string s;
    char buf[256];
    s += "{\"game\":\""; s += modeName(g.mode); s += "\",";
    s += "\"ballFmt\":\"[id,num,type,x,y]\",";
    s += "\"candFmt\":\"[id,target,pocket,cutDeg,powerPct,cueX,cueY]\",";
    s += "\"you\":\""; s += g.players[seat].name; s += "\",";
    s += "\"target\":\""; s += g.ballOn; s += "\",";
    s += "\"table\":[50,50,900,450],";
    s += "\"R\":"; snprintf(buf, sizeof buf, "%.1f", g.R); s += buf; s += ",";

    Ball* cue = g.cueBall();
    if (cue) {
        snprintf(buf, sizeof buf, "\"cue\":[%d,%d],", (int)cue->x, (int)cue->y);
        s += buf;
    } else s += "\"cue\":null,";

    s += "\"balls\":[";
    bool first = true;
    for (auto& b : g.balls) {
        if (!b.active) continue;
        if (!first) s += ",";
        first = false;
        snprintf(buf, sizeof buf, "[%d,%d,\"%s\",%d,%d]",
                 b.id, b.num, typeShort(b.type), (int)b.x, (int)b.y);
        s += buf;
    }
    s += "],";

    s += "\"potted\":[";
    first = true;
    for (auto& b : g.balls) {
        if (b.active || b.id == 0) continue;
        if (!first) s += ",";
        first = false;
        s += std::to_string(b.num);
    }
    s += "],";

    s += "\"pockets\":[";
    for (int i = 0; i < 6; i++) {
        if (i) s += ",";
        snprintf(buf, sizeof buf, "[\"%s\",%d,%d]", POCKETS[i].id, (int)POCKETS[i].x, (int)POCKETS[i].y);
        s += buf;
    }
    s += "],";

    s += "\"players\":[[\"";
    s += g.players[0].name; s += "\",0,\"-\",0,2],[\"";
    s += g.players[1].name; s += "\",0,\"-\",0,2]],";

    snprintf(buf, sizeof buf, "\"current\":%d,", g.current); s += buf;
    s += "\"phase\":\"aim\",";
    snprintf(buf, sizeof buf, "\"break\":%s,", g.breakShot ? "true" : "false"); s += buf;
    snprintf(buf, sizeof buf, "\"open\":%s,", g.openTable ? "true" : "false"); s += buf;
    snprintf(buf, sizeof buf, "\"inHand\":%s,", g.ballInHand ? "true" : "false"); s += buf;
    s += "\"physics\":{\"friction\":470,\"cushion\":0.79,\"ballE\":0.945,\"capture\":0.82,\"contain\":0.9},";

    s += "\"cands\":[";
    for (size_t i = 0; i < cands.size(); i++) {
        if (i) s += ",";
        const Cand& c = cands[i];
        const char* pn = (c.pocketIdx >= 0 && c.pocketIdx < 6) ? POCKETS[c.pocketIdx].name : "";
        snprintf(buf, sizeof buf, "[\"%s\",%d,\"%s\",%.1f,%.0f,%d,%d]",
                 c.id.c_str(), c.targetNum, pn, c.cutDeg, c.power * 100,
                 (int)c.cueX, (int)c.cueY);
        s += buf;
    }
    s += "]";
    s += "}";
    return s;
}

// 解析决策 JSON
struct Decision {
    bool hasId = false;
    std::string id;
    bool hasAngle = false;
    double angle = 0;
    bool hasPower = false;
    double power = 0.5;
};

static Decision parseDecision(const char* json) {
    Decision d;
    JParser jp(json);
    JVal v = jp.parse();
    if (!v.isObj()) return d;
    if (v["id"].isStr() && !v["id"].s().empty()) { d.hasId = true; d.id = v["id"].s(); }
    if (v["angle"].isNum()) { d.hasAngle = true; d.angle = v["angle"].n(); }
    if (v["power"].isNum()) {
        d.hasPower = true;
        double p = v["power"].n();
        d.power = p > 1.0 ? p / 100.0 : p;
    }
    return d;
}

// 打一局：seat 用插件，另一座位用 baseline
static int playOne(Game& g, Plugin* plugin, int pluginSeat, bool verbose, int maxShots = 400) {
    int noProgress = 0;      // 连续无人进球的杆数
    int pottedBy[2] = {0, 0};
    for (int shot = 0; shot < maxShots && !g.over; shot++) {
        int shooterNow = g.current;
        std::vector<Cand> cands = buildCandidates(g);
        bool usePlugin = gSelfPlay || (g.current == pluginSeat);

        double angle = 0, power = 0.5;
        const char* raw = nullptr;
        std::string rawStore;

        if (usePlugin && plugin) {
            rawStore = makeStateJson(g, cands, g.current);
            auto t0 = std::chrono::high_resolution_clock::now();
            raw = plugin->decide(rawStore.c_str());
            auto t1 = std::chrono::high_resolution_clock::now();
            plugin->totalMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
            plugin->calls++;
        }
        if (!raw) { rawStore = makeStateJson(g, cands, g.current); raw = gOpponent(rawStore.c_str()); }

        Decision d = parseDecision(raw);
        if (d.hasId) {
            bool found = false;
            for (auto& c : cands) {
                if (c.id == d.id) {
                    angle = c.angle;
                    power = d.hasPower ? d.power : c.power;
                    found = true;
                    break;
                }
            }
            if (!found) {
                // 返回了不存在的候选：当作空杆
                if (verbose) printf("  [%d] 插件返回无效 id=%s\n", shot + 1, d.id.c_str());
                angle = 0; power = 0.3;
            }
        } else if (d.hasAngle) {
            angle = d.angle * PI / 180.0;
            power = d.hasPower ? d.power : 0.5;
        } else {
            if (verbose) printf("  [%d] 插件返回无法解析\n", shot + 1);
            angle = 0; power = 0.3;
        }

        if (verbose)
            printf("  [%2d] P%d %s ang=%.1f pow=%.0f%%\n", shot + 1, g.current + 1,
                   usePlugin ? "插件" : "基准", angle * 180 / PI, power * 100);

        ShotResult r = playShot(g, angle, power);
        if (r.pottedCount > 0) pottedBy[shooterNow] += r.pottedCount;
        if (verbose && r.pottedCount) printf("       入袋 %d 颗\n", r.pottedCount);
        if (r.foul && verbose) printf("       犯规：%s\n", r.foulReason.c_str());
        if (g.over && verbose) printf("       >>> 结束: %s (winner=P%d)\n", r.message.c_str(), g.winner + 1);

        // 僵局：连续 60 杆无人进球，判定本局结束（避免无限拖）
        if (r.pottedCount > 0) noProgress = 0;
        else if (++noProgress >= 60) {
            if (verbose) printf("       [僵局] 连续 60 杆未进球，结束本局\n");
            break;
        }
        if (g.over) break;
    }
    if (!g.over) {
        // 达到杆数上限：按「谁打进更多球」判定（分模式的计分口径）
        if (g.mode == M_ROTATION || g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
            int s0 = g.players[pluginSeat].score, s1 = g.players[1 - pluginSeat].score;
            if (s0 == s1) return -1;
            return s0 > s1 ? pluginSeat : 1 - pluginSeat;
        }
        if (pottedBy[pluginSeat] == pottedBy[1 - pluginSeat]) return -1;
        return pottedBy[pluginSeat] > pottedBy[1 - pluginSeat] ? pluginSeat : 1 - pluginSeat;
    }
    return g.winner;
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(65001);

    if (argc < 2) {
        printf("用法: referee.exe <algorithm.dll> [选项]\n");
        printf("  --games N      每种模式局数（默认 20）\n");
        printf("  --mode NAME    只打一种：8ball 9ball 10ball rotation snooker snooker6\n");
        printf("  --verbose      打印每一杆\n");
        printf("  --vs NAME      对手：baseline 内置基准（默认）/ high 拔高（阶跃 Step5）/ self 自己\n");
    printf("  --offset N     从第 N 局开始（默认 0），用于把大样本拆成小单元\n");
        return 1;
    }

    Plugin plugin;
    if (!plugin.load(argv[1])) return 1;

    int games = 20;
    std::string onlyMode;
    int offset = 0;
    bool verbose = false;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--games") && i + 1 < argc) games = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--mode") && i + 1 < argc) onlyMode = argv[++i];
        else if (!strcmp(argv[i], "--verbose")) verbose = true;
    else if (!strcmp(argv[i], "--offset") && i + 1 < argc) offset = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--vs") && i + 1 < argc) {
            const char* v = argv[++i];
            if (!strcmp(v, "high") || !strcmp(v, "step5")) { gOpponent = step5Decide; gOpponentName = "拔高（阶跃 Step5）"; }
            else if (!strcmp(v, "self")) { gSelfPlay = true; gOpponentName = "自己"; }
            else { gOpponent = baselineDecide; gOpponentName = "内置基准"; }
        }
    }

    struct MEntry { const char* key; const char* name; Mode mode; };
    MEntry all[] = {
        {"8ball",    "经典八球", M_8BALL},
        {"9ball",    "九球",     M_9BALL},
        {"10ball",   "十球",     M_10BALL},
        {"rotation", "轮转追分", M_ROTATION},
        {"snooker",  "斯诺克",   M_SNOOKER},
        {"snooker6", "6红斯诺克", M_SNOOKER6},
    };

    printf("=== 本地裁判 ===\n");
    printf("插件: %s\n每模式 %d 局（从第 %d 局起），对手 = %s\n\n", argv[1], games, offset, gOpponentName);

    int totalWin = 0, totalGames = 0;

    for (auto& e : all) {
        if (!onlyMode.empty() && onlyMode != e.key) continue;

        int win = 0, lose = 0, draw = 0;
        int myShots = 0, totalPotted = 0;
        auto t0 = std::chrono::high_resolution_clock::now();

        for (int i = 0; i < games; i++) {
            Game g = newGame(e.mode);
            // 每局加入随机扰动，避免所有局都是同一个剧本
            srand((unsigned)((i + offset) * 7919 + (int)e.mode * 104729 + 12345));
            // 1) 球堆轻微打散（模拟不同开球结果）
            for (auto& b : g.balls) {
                if (b.id == 0) continue;
                double jx = ((rand() % 200) - 100) * 0.06;
                double jy = ((rand() % 200) - 100) * 0.06;
                b.x = clampd(b.x + jx, TABLE_X + g.R, TABLE_X + TABLE_W - g.R);
                b.y = clampd(b.y + jy, TABLE_Y + g.R, TABLE_Y + TABLE_H - g.R);
            }
            // 2) 去重叠
            for (int k = 0; k < 40; k++)
                for (auto& a : g.balls)
                    for (auto& b : g.balls) {
                        if (&a == &b || !a.active || !b.active) continue;
                        double d = hypot2(a.x - b.x, a.y - b.y);
                        if (d < 2 * g.R && d > 0.01) {
                            double nx = (b.x - a.x) / d, ny = (b.y - a.y) / d;
                            double push = (2 * g.R - d) / 2 + 0.3;
                            a.x -= nx * push; a.y -= ny * push;
                            b.x += nx * push; b.y += ny * push;
                        }
                    }
            // 交替先手，抵消先手优势
            int pluginSeat = i % 2;
            g.current = 0;
            g.players[0].name = pluginSeat == 0 ? "插件" : "基准";
            g.players[1].name = pluginSeat == 1 ? "插件" : "基准";

            int w = playOne(g, &plugin, pluginSeat, verbose && i == 0);
            if (w == pluginSeat) win++;
            else if (w < 0) draw++;
            else lose++;
            totalPotted += 0;
        }

        auto t1 = std::chrono::high_resolution_clock::now();
        double sec = std::chrono::duration<double>(t1 - t0).count();

        int played = win + lose + draw;
        double rate = played ? (win * 100.0 / played) : 0;
        printf("%-10s 胜 %2d 负 %2d 平 %2d   胜率 %5.1f%%   用时 %5.2fs\n",
               e.name, win, lose, draw, rate, sec);
        totalWin += win; totalGames += played;
    }

    printf("\n----------------------------------------\n");
    if (totalGames)
        printf("总胜率: %d/%d = %.1f%%\n", totalWin, totalGames, totalWin * 100.0 / totalGames);
    if (plugin.calls)
        printf("平均每杆: %.3f ms（共 %d 次调用）\n", plugin.totalMs / plugin.calls, plugin.calls);
    printf("\n提示：胜率 > 50%% 说明强于内置基准；< 50%% 需要改进。\n");
    return 0;
}
