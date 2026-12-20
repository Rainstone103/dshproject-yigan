// tournament.cpp — 两两对打赛程
//
// 用法：
//     tournament.exe *.dll                       所有 dll 两两对打
//     tournament.exe a.dll b.dll c.dll           指定选手
//     tournament.exe *.dll --games 4             每种模式每组打 4 局（默认 1）
//     tournament.exe *.dll --csv result.csv      导出逐局结果
//
// 赛制（默认）：
//     6 种模式 × 每组对手 × 1 局 = 每对打 6 局
//     5 位选手 => C(5,2)=10 对 => 60 局
//
// 输出：
//     总榜（按胜场排序）
//     每种模式的明细
//     两两对阵矩阵
#include "player_api.h"

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace yigan;

typedef const char* (*DecideFn)(const char*);

struct Bot {
    std::string name;      // 显示名
    std::string path;
    HMODULE lib = nullptr;
    DecideFn decide = nullptr;
    int win = 0, lose = 0, draw = 0;
    double totalMs = 0;
    int calls = 0;
    int potted = 0;        // 总进球数（用于同分排序）
    bool ok = false;
};

static bool loadBot(Bot& b, const std::string& path) {
    b.path = path;
    // 显示名 = 文件名去掉扩展名
    size_t slash = path.find_last_of("\\/");
    std::string fn = slash == std::string::npos ? path : path.substr(slash + 1);
    size_t dot = fn.find_last_of('.');
    b.name = dot == std::string::npos ? fn : fn.substr(0, dot);

    b.lib = LoadLibraryA(path.c_str());
    if (!b.lib) {
        printf("  [跳过] %s 加载失败 (错误 %lu)\n", b.name.c_str(), GetLastError());
        return false;
    }
    b.decide = (DecideFn)GetProcAddress(b.lib, "yigan_decide");
    if (!b.decide) {
        printf("  [跳过] %s 缺少 yigan_decide\n", b.name.c_str());
        return false;
    }
    b.ok = true;
    return true;
}

// ---------------------------------------------------------------- 局面序列化
static std::string makeStateJson(Game& g, const std::vector<Cand>& cands, int seat) {
    std::string s;
    char buf[256];
    s += "{\"game\":\""; s += modeName(g.mode); s += "\",";
    s += "\"ballFmt\":\"[id,num,type,x,y]\",";
    s += "\"candFmt\":\"[id,target,pocket,cutDeg,powerPct,cueX,cueY]\",";
    s += "\"you\":\""; s += g.players[seat].name; s += "\",";
    s += "\"target\":\""; s += g.ballOn; s += "\",";
    s += "\"table\":[50,50,900,450],";
    snprintf(buf, sizeof buf, "\"R\":%.1f,", g.R); s += buf;

    Ball* cue = g.cueBall();
    if (cue) { snprintf(buf, sizeof buf, "\"cue\":[%d,%d],", (int)cue->x, (int)cue->y); s += buf; }
    else s += "\"cue\":null,";

    s += "\"balls\":[";
    bool first = true;
    for (auto& b : g.balls) {
        if (!b.active) continue;
        if (!first) s += ",";
        first = false;
        snprintf(buf, sizeof buf, "[%d,%d,\"%s\",%d,%d]", b.id, b.num, typeShort(b.type), (int)b.x, (int)b.y);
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

    snprintf(buf, sizeof buf, "\"players\":[[\"%s\",0,\"-\",0,2],[\"%s\",0,\"-\",0,2]],",
             g.players[0].name.c_str(), g.players[1].name.c_str());
    s += buf;
    snprintf(buf, sizeof buf, "\"current\":%d,", g.current); s += buf;
    s += "\"phase\":\"aim\",";
    snprintf(buf, sizeof buf, "\"break\":%s,\"open\":%s,\"inHand\":%s,",
             g.breakShot ? "true" : "false", g.openTable ? "true" : "false",
             g.ballInHand ? "true" : "false");
    s += buf;
    s += "\"physics\":{\"friction\":470,\"cushion\":0.79,\"ballE\":0.945,\"capture\":0.82,\"contain\":0.9},";

    s += "\"cands\":[";
    for (size_t i = 0; i < cands.size(); i++) {
        if (i) s += ",";
        const Cand& c = cands[i];
        const char* pn = (c.pocketIdx >= 0 && c.pocketIdx < 6) ? POCKETS[c.pocketIdx].name : "";
        snprintf(buf, sizeof buf, "[\"%s\",%d,\"%s\",%.1f,%.0f,%d,%d]",
                 c.id.c_str(), c.targetNum, pn, c.cutDeg, c.power * 100, (int)c.cueX, (int)c.cueY);
        s += buf;
    }
    s += "]}";
    return s;
}

struct Decision {
    bool hasId = false; std::string id;
    bool hasAngle = false; double angle = 0;
    bool hasPower = false; double power = 0.5;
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

// 一次决策：把 raw 转成 angle/power
static bool decideToShot(Bot& bot, Game& g, const std::vector<Cand>& cands,
                         double& angle, double& power) {
    std::string st = makeStateJson(g, cands, g.current);
    auto t0 = std::chrono::high_resolution_clock::now();
    const char* raw = bot.decide(st.c_str());
    auto t1 = std::chrono::high_resolution_clock::now();
    bot.totalMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
    bot.calls++;

    if (!raw) return false;
    Decision d = parseDecision(raw);

    if (d.hasId) {
        for (auto& c : cands) {
            if (c.id == d.id) {
                angle = c.angle;
                power = d.hasPower ? d.power : c.power;
                return true;
            }
        }
        // 无效 id：空杆
        angle = 0; power = 0.3;
        return false;
    }
    if (d.hasAngle) {
        angle = d.angle * PI / 180.0;
        power = d.hasPower ? d.power : 0.5;
        return true;
    }
    angle = 0; power = 0.3;
    return false;
}

// ---------------------------------------------------------------- 一局
struct GameOutcome { int winner = -1; int potted[2] = {0, 0}; };

static GameOutcome playGame(Mode mode, Bot& b0, Bot& b1, unsigned seed, int maxShots = 300) {
    Game g = newGame(mode);

    // 随机化局面
    srand(seed);
    for (auto& b : g.balls) {
        if (b.id == 0) continue;
        b.x = clampd(b.x + ((rand() % 200) - 100) * 0.06, TABLE_X + g.R, TABLE_X + TABLE_W - g.R);
        b.y = clampd(b.y + ((rand() % 200) - 100) * 0.06, TABLE_Y + g.R, TABLE_Y + TABLE_H - g.R);
    }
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

    g.players[0].name = b0.name;
    g.players[1].name = b1.name;

    GameOutcome out;
    int noProgress = 0;

    for (int shot = 0; shot < maxShots && !g.over; shot++) {
        std::vector<Cand> cands = buildCandidates(g);
        int who = g.current;
        Bot& bot = (who == 0) ? b0 : b1;

        double angle = 0, power = 0.4;
        decideToShot(bot, g, cands, angle, power);

        ShotResult r = playShot(g, angle, power);
        out.potted[who] += r.pottedCount;
        bot.potted += r.pottedCount;

        if (r.pottedCount > 0) noProgress = 0;
        else if (++noProgress >= 60) break;
    }

    if (g.over) out.winner = g.winner;
    else {
        // 超时：按模式计分
        if (mode == M_ROTATION || mode == M_SNOOKER || mode == M_SNOOKER6) {
            int s0 = g.players[0].score, s1 = g.players[1].score;
            out.winner = (s0 == s1) ? -1 : (s0 > s1 ? 0 : 1);
        } else {
            out.winner = (out.potted[0] == out.potted[1]) ? -1 : (out.potted[0] > out.potted[1] ? 0 : 1);
        }
    }
    return out;
}

// ---------------------------------------------------------------- main
int main(int argc, char** argv) {
    SetConsoleOutputCP(65001);

    std::vector<std::string> paths;
    int gamesPerMode = 1;
    std::string csvPath;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--games") && i + 1 < argc) gamesPerMode = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--csv") && i + 1 < argc) csvPath = argv[++i];
        else if (argv[i][0] != '-') paths.push_back(argv[i]);
    }

    if (paths.size() < 2) {
        printf("用法: tournament.exe <a.dll> <b.dll> [...] [--games N] [--csv out.csv]\n");
        printf("至少需要 2 个选手。\n");
        return 1;
    }

    printf("=== 两两对打 ===\n");
    printf("加载选手 ...\n");

    std::vector<Bot> bots;
    for (auto& p : paths) {
        Bot b;
        if (loadBot(b, p)) {
            printf("  [OK] %s\n", b.name.c_str());
            bots.push_back(b);
        }
    }
    if (bots.size() < 2) { printf("可用选手不足 2 个。\n"); return 1; }

    struct MEntry { const char* key; const char* name; Mode mode; };
    MEntry modes[] = {
        {"8ball",    "经典八球", M_8BALL},
        {"9ball",    "九球",     M_9BALL},
        {"10ball",   "十球",     M_10BALL},
        {"rotation", "轮转追分", M_ROTATION},
        {"snooker",  "斯诺克",   M_SNOOKER},
        {"snooker6", "6红斯诺克", M_SNOOKER6},
    };

    int n = (int)bots.size();
    int totalGames = n * (n - 1) / 2 * 6 * gamesPerMode;
    printf("\n选手 %d 人，对局 %d 场（%d 对 × 6 模式 × %d 局）\n",
           n, totalGames, n * (n - 1) / 2, gamesPerMode);
    printf("开始 ...\n\n");

    // 对阵矩阵
    std::vector<std::vector<int>> matrix(n, std::vector<int>(n, 0));
    // 每模式统计
    std::vector<std::vector<std::pair<int,int>>> modeScore(6, std::vector<std::pair<int,int>>(n, {0,0}));
    // CSV
    std::vector<std::string> csvLines;
    csvLines.push_back("mode,seat0,seat1,winner,potted0,potted1");

    unsigned seed = 20260101;
    int done = 0;

    for (int mi = 0; mi < 6; mi++) {
        for (int a = 0; a < n; a++) {
            for (int b = a + 1; b < n; b++) {
                for (int rep = 0; rep < gamesPerMode; rep++) {
                    // 交替先手，抵消先手优势
                    bool swap = (rep % 2 == 1);
                    Bot& s0 = swap ? bots[b] : bots[a];
                    Bot& s1 = swap ? bots[a] : bots[b];

                    GameOutcome o = playGame(modes[mi].mode, s0, s1, seed++);

                    int idxA = a, idxB = b;
                    int winnerIdx = -1;
                    if (o.winner == 0) winnerIdx = swap ? b : a;
                    else if (o.winner == 1) winnerIdx = swap ? a : b;

                    if (winnerIdx >= 0) {
                        bots[winnerIdx].win++;
                        int loser = (winnerIdx == idxA) ? idxB : idxA;
                        bots[loser].lose++;
                        matrix[winnerIdx][loser]++;
                        modeScore[mi][winnerIdx].first++;
                        modeScore[mi][loser].second++;
                    } else {
                        bots[a].draw++; bots[b].draw++;
                    }

                    char buf[256];
                    snprintf(buf, sizeof buf, "%s,%s,%s,%s,%d,%d",
                             modes[mi].key, s0.name.c_str(), s1.name.c_str(),
                             o.winner < 0 ? "draw" : (o.winner == 0 ? s0.name.c_str() : s1.name.c_str()),
                             o.potted[0], o.potted[1]);
                    csvLines.push_back(buf);

                    done++;
                    if (done % 10 == 0 || done == totalGames)
                        printf("\r  进度 %d/%d (%.0f%%)", done, totalGames, done * 100.0 / totalGames);
                }
            }
        }
    }
    printf("\n\n");

    // ---------------- 总榜
    std::vector<int> order(n);
    for (int i = 0; i < n; i++) order[i] = i;
    std::sort(order.begin(), order.end(), [&](int x, int y) {
        if (bots[x].win != bots[y].win) return bots[x].win > bots[y].win;
        if (bots[x].lose != bots[y].lose) return bots[x].lose < bots[y].lose;
        return bots[x].potted > bots[y].potted;
    });

    printf("=== 总榜 ===\n");
    printf("%-4s %-16s %5s %5s %5s %8s %10s\n", "名次", "选手", "胜", "负", "平", "胜率", "均杆耗时");
    printf("--------------------------------------------------------------\n");
    for (int i = 0; i < n; i++) {
        Bot& b = bots[order[i]];
        int played = b.win + b.lose + b.draw;
        double rate = played ? b.win * 100.0 / played : 0;
        double ms = b.calls ? b.totalMs / b.calls : 0;
        printf("%-4d %-16s %5d %5d %5d %7.1f%% %8.2f ms\n",
               i + 1, b.name.c_str(), b.win, b.lose, b.draw, rate, ms);
    }

    // ---------------- 分模式
    printf("\n=== 分模式胜场 ===\n");
    printf("%-12s", "模式");
    for (int i = 0; i < n; i++) printf(" %-12s", bots[i].name.c_str());
    printf("\n");
    for (int mi = 0; mi < 6; mi++) {
        printf("%-12s", modes[mi].name);
        for (int i = 0; i < n; i++) printf(" %-12d", modeScore[mi][i].first);
        printf("\n");
    }

    // ---------------- 对阵矩阵
    printf("\n=== 对阵矩阵（行胜列）===\n");
    printf("%-16s", "");
    for (int i = 0; i < n; i++) printf(" %-8s", bots[i].name.c_str());
    printf("\n");
    for (int i = 0; i < n; i++) {
        printf("%-16s", bots[i].name.c_str());
        for (int j = 0; j < n; j++) {
            if (i == j) printf(" %-8s", "-");
            else printf(" %-8d", matrix[i][j]);
        }
        printf("\n");
    }

    if (!csvPath.empty()) {
        FILE* f = fopen(csvPath.c_str(), "w");
        if (f) {
            for (auto& l : csvLines) fprintf(f, "%s\n", l.c_str());
            fclose(f);
            printf("\n逐局结果已导出: %s\n", csvPath.c_str());
        }
    }

    printf("\n完成。\n");
    return 0;
}
