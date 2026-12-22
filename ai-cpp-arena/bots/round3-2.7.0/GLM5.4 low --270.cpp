// algo.cpp 鈥?涓€鏉嗘竻鍙?C++ 鍙扮悆绠楁硶
// 绛栫暐锛氳嚜寤哄€欓€?鍑犱綍+璺緞妫€娴? -> 蹇€熸ā鎷熸牎鍑?瑙掑害/鍔涘害) -> 璇勪及杩涚悆鍚庤蛋浣?-> 閫夋渶浼橈紱鏃犺繘鐞冨垯鎵撳畨鍏ㄧ悆
#include "player_api.h"

#include <chrono>
#include <set>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

using namespace yigan;

namespace {

using Clock = std::chrono::steady_clock;
Clock::time_point g_t0;
double elapsedMs() { return std::chrono::duration<double, std::milli>(Clock::now() - g_t0).count(); }
bool g_debug = false;

// 鍏悆鍒嗙粍璺熻釜
std::set<int> g_lastBalls; bool g_haveLast = false; bool g_lastOpen = true; int g_group = -1;
Game g_lastGame; double g_lastAng = 0, g_lastPow = 0; bool g_lastValid = false; bool g_lastWasPot = false;
std::vector<int> g_lastPotted;
Game g_exact; bool g_haveExact = false;
int g_safeStreak = 0;
int fastShoot(Game& t, double angle, double power, int targetId);

// 绮剧‘灞€闈笌 JSON锛堝彇鏁村潗鏍囷級鏄惁涓€鑷?
bool exactMatches(Game& e, const State& st) {
    for (auto& b : st.balls) {
        Ball* x = e.findById(b.id);
        if (!x || !x->active) return false;
        if ((int)x->x != (int)b.x || (int)x->y != (int)b.y) return false;
    }
    for (auto& x : e.balls) {
        if (x.id == 0 || !x.active) continue;
        bool found = false;
        for (auto& b : st.balls) if (b.id == x.id) { found = true; break; }
        if (!found) return false;
    }
    return true;
}
void copyExact(Game& g, Game& e) {
    for (auto& b : g.balls) { Ball* x = e.findById(b.id); if (x) { b.x = x->x; b.y = x->y; } }
}

Mode modeFrom(const std::string& s) {
    if (s.find("\xE5\x85\xAB\xE7\x90\x83") != std::string::npos) return M_8BALL;
    if (s.find("\xE4\xB9\x9D\xE7\x90\x83") != std::string::npos) return M_9BALL;
    if (s.find("\xE5\x8D\x81\xE7\x90\x83") != std::string::npos) return M_10BALL;
    if (s.find("\xE8\xBD\xAE\xE8\xBD\xAC") != std::string::npos) return M_ROTATION;
    if (s.find("\xE6\x96\xAF\xE8\xAF\xBA\xE5\x85\x8B") != std::string::npos) return s.find('6') != std::string::npos ? M_SNOOKER6 : M_SNOOKER;
    return M_8BALL;
}
bool isSnooker(Mode m) { return m == M_SNOOKER || m == M_SNOOKER6; }

BallType typeFrom(char c) {
    switch (c) {
        case 'S': return SOLID; case 'T': return STRIPE; case 'E': return EIGHT;
        case 'Q': return CUE;   case 'R': return RED;    case 'C': return COLOR;
    }
    return SOLID;
}

struct Ctx {
    Game g;
// 褰撳墠鍚堟硶鐩爣鐞?id
// 鍏悆锛氭垜鏂瑰垎缁?
    std::set<int> legal; int myGroup = -1;
    bool ballOnRed = true;
int myScore = 0;
};

void buildCtx(const State& st, Ctx& cx) {
    Game& g = cx.g;
    g.mode = modeFrom(st.game);
    g.R = st.R > 0 ? st.R : 11.2;
    g.current = st.current;
    g.breakShot = st.breakShot;
    g.openTable = st.openTable;
    g.ballInHand = st.inHand;
    for (auto& b : st.balls) {
        Ball nb; nb.id = b.id; nb.num = b.num; nb.type = typeFrom(b.type);
        nb.x = b.x; nb.y = b.y; nb.active = true;
        if (nb.type == COLOR) nb.value = nb.num;
        g.balls.push_back(nb);
    }
    if (!g.findById(0) && !st.cands.empty()) {
        Ball c; c.id = 0; c.type = CUE; c.x = st.cands[0].cueX; c.y = st.cands[0].cueY;
        g.balls.push_back(c);
    }
    g.players[0].name = "P0"; g.players[1].name = "P1";

// 鐢ㄧ簿纭潗鏍囨浛鎹㈠彇鏁村潗鏍囷細寮€鐞冩椂鐢ㄦ爣鍑嗘憜鐞冿紝涔嬪悗鐢ㄤ笂涓€鏉嗘ā鎷熼娴嬬殑绮剧‘灞€闈紙闇€涓?JSON 涓€鑷达級
    if (st.breakShot) {
        Game ng = newGame(g.mode);
        if (exactMatches(ng, st)) copyExact(g, ng);
        g_haveExact = false;
    } else if (g_haveExact && exactMatches(g_exact, st)) {
        copyExact(g, g_exact);
    }
    g_exact = Game(); g_haveExact = false;

// 鍏悆鍒嗙粍锛欽SON 涓嶅甫鍒嗙粍淇℃伅锛宑ands 涔熶笉鎸夊垎缁勮繃婊わ紝鍙兘鑷繁璺熻釜
    if (g.mode == M_8BALL) {
        std::set<int> cur;
        for (auto& b : g.balls) if (b.id != 0 && b.active) cur.insert(b.id);
        if (st.breakShot || !g_haveLast) { g_group = -1; g_lastOpen = true; }
        else if (g_lastOpen && !st.openTable) {
// 涓ゆ鍐崇瓥涔嬮棿瀹屾垚浜嗗垎缁?
std::vector<int> myPotted;
            if (g_lastValid && g_lastWasPot) myPotted = g_lastPotted;
            std::vector<int> other;
            for (int id : g_lastBalls) if (!cur.count(id)) {
                bool mine = false; for (int m : myPotted) if (m == id) mine = true;
                if (!mine) other.push_back(id);
            }
            if (!myPotted.empty() && !cur.count(myPotted[0])) {
                Ball* b = g_lastGame.findById(myPotted[0]);
                if (b && b->num != 8) g_group = typeOfNum(b->num);
            } else if (!other.empty()) {
                int sol = 0, str = 0;
                for (int id : other) { Ball* b = g_lastGame.findById(id); if (b && b->num != 8) { if (b->num < 8) sol++; else str++; } }
                if (sol || str) g_group = (sol >= str) ? 1 : 0;
            }
        }
        g_lastBalls = cur; g_haveLast = true; g_lastOpen = st.openTable;
        cx.myGroup = st.openTable ? -1 : g_group;
        g.players[st.current].group = cx.myGroup;
        g.players[1 - st.current].group = cx.myGroup < 0 ? -1 : 1 - cx.myGroup;
    }
    if (isSnooker(g.mode)) {
        bool isColor = st.target.find("color") != std::string::npos;
        for (char ch : st.target) if (ch >= '0' && ch <= '9') isColor = true;
        bool haveInfo = st.target.find("red") != std::string::npos || isColor;
        if (!haveInfo) {
            bool anyRed = false, anyColor = false;
            for (auto& c : st.cands) {
                Ball* b = g.findById(c.target); if (!b) continue;
                if (b->type == RED) anyRed = true; else if (b->type == COLOR) anyColor = true;
            }
            if (anyRed && !anyColor) isColor = false; else if (anyColor && !anyRed) isColor = true;
        }
        cx.ballOnRed = !isColor;
        int reds = 0; for (auto& b : g.balls) if (b.active && b.type == RED) reds++;
        g.redsLeft = reds;
        if (reds == 0) g.ballOn = "last-color";
        else g.ballOn = cx.ballOnRed ? "red" : "color";
    }
// 鍚堟硶鐩爣闆嗗悎锛氭寜瑙勫垯鑷繁绠楋紙瑁佸垽缁欑殑 cands 涓嶆寜鍒嗙粍/闃舵杩囨护锛屼笉鍙俊锛?
for (auto* b : legalTargets(g)) cx.legal.insert(b->id);
    JParser jp(st.raw.c_str());
    JVal root = jp.parse();
    const JVal& pl = root["players"];
    if (pl.isArr() && pl.size() > (size_t)st.current) cx.myScore = (int)pl[(size_t)st.current][1].n();
}

// ------------------------------------------------------------- 蹇€熸ā鎷?// 杩斿洖: 0 = 鎻愬墠鍒ゅ畾澶辫触(鐩爣鏈繘/绌烘潌), 1 = 璺戝畬鍏ㄧ▼
// t 涓哄嚮鐞冨悗鐨勫眬闈?
int fastShoot(Game& t, double angle, double power, int targetId) {
    Ball* cue = t.cueBall();
    if (!cue) return 0;
    t.firstContact = nullptr;
    t.pottedThisShot.clear();
    power = clampd(power, 0.1, 1.0);
    double speed = 230 + power * 1270;
    cue->vx = std::cos(angle) * speed;
    cue->vy = std::sin(angle) * speed;
    for (int steps = 0; steps < STEP_CAP; steps++) {
        bool moving = false;
        for (auto& b : t.balls) {
            if (!b.active) continue;
            if (std::fabs(b.vx) + std::fabs(b.vy) > REST_SPEED) { moving = true; break; }
        }
        if (!moving) break;
        simulateStep(t, DT);
        if (targetId >= 0) {
            Ball* tb = t.findById(targetId);
// 宸茶繘琚嬶紝缁х画璺戝畬妫€鏌ョ櫧鐞?            else if (t.firstContact && std::fabs(tb->vx) + std::fabs(tb->vy) < REST_SPEED) return 0;  // 纰板埌浜嗕絾娌¤繘
// 绌烘潌
        }
    }
    for (auto& b : t.balls) if (b.active) { b.vx = b.vy = 0; }
    return 1;
}

std::vector<Ball*> activeObj(Game& t) {
    std::vector<Ball*> v;
    for (auto& b : t.balls) if (b.active && b.id != 0) v.push_back(&b);
    return v;
}

// 杩涚悆鍚庝笅涓€鏉嗙殑鍚堟硶鐩爣
std::vector<Ball*> nextTargets(Game& t, const Ctx& cx, const std::vector<Ball*>& potted) {
    std::vector<Ball*> out, all = activeObj(t);
    Mode m = t.mode;
    if (m == M_9BALL || m == M_10BALL || m == M_ROTATION) {
        Ball* low = nullptr;
        for (auto* b : all) if (!low || b->num < low->num) low = b;
        if (low) out.push_back(low);
        return out;
    }
    if (m == M_8BALL) {
        int grp = cx.myGroup;
        if (cx.g.openTable) {
            for (auto* b : potted) if (b->num != 8) { grp = typeOfNum(b->num); break; }
        }
        if (grp < 0) { for (auto* b : all) if (b->num != 8) out.push_back(b); }
        else {
            for (auto* b : all) if (b->num != 8 && typeOfNum(b->num) == grp) out.push_back(b);
            if (out.empty()) for (auto* b : all) if (b->num == 8) out.push_back(b);
        }
        return out;
    }
    bool pottedRed = false, pottedColor = false;
    for (auto* b : potted) { if (b->type == RED) pottedRed = true; else if (b->type == COLOR) pottedColor = true; }
    if (cx.ballOnRed) {
        if (pottedRed) for (auto* b : all) if (b->type == COLOR) out.push_back(b);
    } else {
        if (pottedColor) {
            for (auto* b : all) if (b->type == RED) out.push_back(b);
            if (out.empty()) for (auto* b : all) if (b->type == COLOR) out.push_back(b);
        }
    }
    return out;
}

// 瀵规墜涓嬩竴鏉嗙殑鐩爣锛堢敤浜庡畨鍏ㄧ悆璇勪及锛?
std::vector<Ball*> oppTargets(Game& t, const Ctx& cx) {
    std::vector<Ball*> out, all = activeObj(t);
    Mode m = t.mode;
    if (m == M_9BALL || m == M_10BALL || m == M_ROTATION) return nextTargets(t, cx, all);
    if (m == M_8BALL) {
        int grp = cx.g.openTable ? -1 : (cx.myGroup < 0 ? -1 : 1 - cx.myGroup);
        if (grp < 0) { for (auto* b : all) if (b->num != 8) out.push_back(b); }
        else {
            for (auto* b : all) if (b->num != 8 && typeOfNum(b->num) == grp) out.push_back(b);
            if (out.empty()) for (auto* b : all) if (b->num == 8) out.push_back(b);
        }
        return out;
    }
    if (cx.ballOnRed) { for (auto* b : all) if (b->type == COLOR) out.push_back(b); }
    else {
        for (auto* b : all) if (b->type == RED) out.push_back(b);
        if (out.empty()) for (auto* b : all) if (b->type == COLOR) out.push_back(b);
    }
    return out;
}

struct Option {
    double angle = 0, power = 0.5, score = -1e9;
    bool usable = false, win = false;
    int robust = 0;
};

// 瀵硅窇瀹岀殑灞€闈㈡墦鍒嗭紙t 涓哄嚮鐞冨悗灞€闈級
void scoreResult(const Game& g, const Ctx& cx, Game& t, Option& o) {
    std::vector<Ball*> potted; bool cuePotted = false;
    for (int id : t.pottedThisShot) {
        if (id == 0) { cuePotted = true; continue; }
        Ball* b = t.findById(id); if (b) potted.push_back(b);
    }
    Ball* first = t.firstContact;
    bool legalContact = first && cx.legal.count(first->id) > 0;
    o.usable = false; o.win = false;
    if (cuePotted || !first || !legalContact) {
        o.score = -1e6 + (first ? 1000 : 0) + (legalContact ? 500 : 0) + (cuePotted ? 0 : 2000);
        return;
    }
    int pts = 0; bool eightPotted = false;
    for (auto* b : potted) {
        if (g.mode == M_8BALL) { if (b->num == 8) eightPotted = true; else pts++; }
        else if (g.mode == M_ROTATION) pts += b->num;
        else if (isSnooker(g.mode)) pts += (b->type == RED ? 1 : b->value);
        else pts++;
    }
    if (g.mode == M_8BALL && eightPotted) {
        bool eightLegal = false;
        for (auto& b : g.balls) if (b.num == 8 && cx.legal.count(b.id)) eightLegal = true;
// 榛戝叓鎻愬墠鍏ヨ = 鍒よ礋
        o.win = true; o.score = 1e9; o.usable = true; return;
    }
    if (g.mode == M_9BALL || g.mode == M_10BALL) {
        int key = (g.mode == M_9BALL) ? 9 : 10;
        for (auto* b : potted) if (b->num == key) { o.win = true; o.score = 1e9; o.usable = true; return; }
    }
    if (g.mode == M_ROTATION && cx.myScore + pts >= 61) { o.win = true; o.score = 1e9; o.usable = true; return; }

    o.usable = true;
    double score;
    if (pts > 0) {
        if (isSnooker(g.mode))
            for (int id : t.pottedThisShot) { Ball* b = t.findById(id); if (b && b->type == COLOR) respot(t, b); }
        double W = (g.mode == M_ROTATION) ? 6 : (isSnooker(g.mode) ? 10 : 60);
        score = 1000 + pts * W;
        Ball* cue = t.cueBall();
        auto targets = nextTargets(t, cx, potted);
        double best = 0; int count = 0;
        if (cue) {
            for (auto* tg : targets) {
                for (auto& p : POCKETS) {
                    if (hypot2(p.x - tg->x, p.y - tg->y) < 2 * t.R) continue;
                    Cand c;
                    if (potCandidate(t, cue, tg, p, cue->x, cue->y, c)) {
                        count++; if (c.score > best) best = c.score;
                    }
                }
            }
        }
        if (count) score += 500 + best + 40 * std::min(count, 6);
        else score -= 300;
    } else {
        Ball* cue = t.cueBall();
        auto opp = oppTargets(t, cx);
        double minD = 1e9; bool allBlocked = !opp.empty();
        if (cue) {
            for (auto* tg : opp) {
                double d = hypot2(tg->x - cue->x, tg->y - cue->y);
                if (d < minD) minD = d;
                if (pathClear(t, cue->x, cue->y, tg->x, tg->y, cue, tg, 2 * t.R - 0.5)) allBlocked = false;
            }
        }
        score = 100 + (cue ? std::min(minD, 700.0) * 0.6 + (allBlocked ? 400 : 0) : 0);
    }
    score -= o.power * 40;
    o.score = score;
}

// 瀹屾暣妯℃嫙骞舵墦鍒嗐€俽equirePot: 鐩爣蹇呴』杩涜
bool evaluate(const Game& g, const Ctx& cx, double angle, double power, int targetId,
              bool requirePot, Option& o) {
    Game t = g;
    o.angle = angle; o.power = power;
    if (fastShoot(t, angle, power, requirePot ? targetId : -1) == 0) { o.usable = false; o.score = -1e5; return false; }
    scoreResult(g, cx, t, o);
    return o.usable;
}

double ghostAngle(const Game& g, const Ball* target, const Pocket& p, double cx, double cy) {
    Vec od = normv(p.x - target->x, p.y - target->y);
    double gx = target->x - od.x * 2 * g.R, gy = target->y - od.y * 2 * g.R;
    return std::atan2(gy - cy, gx - cx);
}

// 鏁板€兼牎鍑嗭細鎼滅储鐪熸鑳借繘鐞冪殑瑙掑害/鍔涘害锛堜綆鍔涘害浼樺厛锛岀鏁ｈ宸皬锛?
bool calibrate(Game& g, const Ctx& cx, const Cand& c, double& outA, double& outP, Option& best) {
    Ball* cue = g.cueBall();
    Ball* tg = g.findById(c.targetId);
    if (!cue || !tg) return false;
    const Pocket& pk = POCKETS[c.pocketIdx >= 0 && c.pocketIdx < 6 ? c.pocketIdx : 0];
    double cueDist = hypot2(tg->x - cue->x, tg->y - cue->y);
    double objDist = hypot2(pk.x - tg->x, pk.y - tg->y);
    double need = (std::sqrt(2.0 * FRICTION * (cueDist + objDist * 0.6 + 60)) - 230) / 1270.0 / std::max(0.35, std::cos(c.cutDeg * PI / 180.0));
    double pw[7] = { clampd(need * 1.15, 0.12, 0.95), clampd(need * 1.4, 0.12, 0.95), clampd(need * 1.8, 0.12, 0.95),
                     clampd(c.power, 0.12, 0.95), 0.5, 0.65, 0.8 };
    Option o;
    for (double p : pw) {
        if (evaluate(g, cx, c.angle, p, c.targetId, true, o) && o.usable) { outA = c.angle; outP = p; best = o; return true; }
    }
    const double step = 0.15 * PI / 180.0;
    for (int ring = 1; ring <= (g_safeStreak >= 3 ? 6 : 3); ring++) {
        for (int sign = -1; sign <= 1; sign += 2) {
            double a = c.angle + sign * ring * step;
            for (int i = 0; i < 3; i++) {
                if (evaluate(g, cx, a, pw[i], c.targetId, true, o) && o.usable && !o.win) { outA = a; outP = pw[i]; best = o; return true; }
            }
        }
    }
    return false;
}

// 绋冲仴鎬э細瑙掑害寰壈 + 鐞冧綅鎶栧姩锛堣緭鍏ュ潗鏍囨槸鍙栨暣鐨勶級涓嬩粛鑳借繘鐞冪殑娆℃暟
Game jitter(const Game& g, int v) {
    Game j = g;
    for (auto& b : j.balls) {
        if (!b.active) continue;
        if (v == 0) { b.x += ((b.id * 37) % 7) / 7.0; b.y += ((b.id * 53) % 7) / 7.0; }
        else { b.x += 0.5; b.y += ((b.id * 29) % 5) / 5.0; }
    }
    return j;
}
int robustness(const Game& g, const Ctx& cx, int targetId, double a, double p) {
    int ok = 0; Option o;
    for (double d : {-0.2, 0.2})
        if (evaluate(g, cx, a + d * PI / 180.0, p, targetId, true, o) && o.usable) ok++;
    for (int v = 0; v < 2; v++) {
        Game j = jitter(g, v);
        if (evaluate(j, cx, a, p, targetId, true, o) && o.usable) ok++;
    }
    return ok;
}
// 瀹夊叏鐞冪ǔ鍋ユ€э細鐞冧綅鎶栧姩涓嬮瑙︿粛鍚堟硶鐨勬鏁?
int safetyRobust(const Game& g, const Ctx& cx, double a, double p) {
    int ok = 0; Option o;
    for (int v = 0; v < 2; v++) {
        Game j = jitter(g, v);
        if (evaluate(j, cx, a, p, -1, false, o) && o.usable) ok++;
    }
    return ok;
}

const char* fmt(char* buf, const Option& o, const char* rs) {
    std::snprintf(buf, 160, "{\"angle\":%.3f,\"power\":%.1f,\"reason\":\"%s\"}", o.angle * 180.0 / PI, o.power * 100, rs);
    return buf;
}

}  // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    g_t0 = Clock::now();
    g_debug = std::getenv("YG_DEBUG") != nullptr;
    char buf[160];

    State st = parseState(stateJson);
    Ctx cx; buildCtx(st, cx);
    Game& g = cx.g;
    Ball* cue = g.cueBall();

// 璁板綍鏈潌锛屼緵涓嬩竴鏉嗘帹鏂垎缁?/ 绮剧‘鍧愭爣
    auto record = [&](double a, double p, bool pot) {
        g_lastGame = g; g_lastAng = a; g_lastPow = p; g_lastValid = true; g_lastWasPot = pot;
        g_lastPotted.clear();
        Game t = g; fastShoot(t, a, p, -1);
        for (int id : t.pottedThisShot) if (id != 0) g_lastPotted.push_back(id);
        g_exact = t; g_haveExact = true;
    };

// 鏃犲€欓€?/ 鏃犵櫧鐞冿細鏈濇渶杩戠殑鐞冭交鎺?
if (st.cands.empty() || !cue) {
        double bestD = 1e18, ang = 0;
        for (auto& b : g.balls) {
            if (b.id == 0 || !b.active) continue;
            double d = hypot2(b.x - cue->x, b.y - cue->y);
            if (d < bestD) { bestD = d; ang = std::atan2(b.y - cue->y, b.x - cue->x); }
        }
        std::snprintf(buf, sizeof buf, "{\"angle\":%.3f,\"power\":40,\"reason\":\"fallback\"}", ang * 180.0 / PI);
        out = buf; return out.c_str();
    }

// 寮€鐞冿細鎼滅储涓嶇姱瑙勩€佽繘鐞冨鐨勫紑鐞冩柟寮?
if (st.breakShot) {
        Ball* apex = nullptr;
        for (auto& b : g.balls) if (b.id != 0 && b.active) { apex = &b; break; }
        if (apex) {
            double base = std::atan2(apex->y - cue->y, apex->x - cue->x);
            Option best; bool have = false;
            for (double da : {-0.5, 0.0, 0.5}) {
                for (double p : {1.0, 0.92, 0.84}) {
                    Option o;
                    if (!evaluate(g, cx, base + da * PI / 180.0, p, -1, false, o) || !o.usable) continue;
                    if (!have || o.score > best.score) { best = o; have = true; }
                }
            }
            if (have) { record(best.angle, best.power, false); g_safeStreak = 0; out = fmt(buf, best, "break"); return out.c_str(); }
        }
        g_lastValid = false;
        out = "{\"id\":\"A1\"}"; return out.c_str();
    }

// 鑷缓鍊欓€夛紙甯﹁矾寰勬娴嬶級锛屾寜璇勫垎浠庨珮鍒颁綆鏍″噯
    std::vector<Cand> mine = buildCandidates(g);
    bool eightDanger = false;
    if (g.mode == M_8BALL)
        for (auto& b : g.balls) if (b.num == 8 && b.active && !cx.legal.count(b.id)) eightDanger = true;
    std::vector<Option> opts;
    Option bestFoul; bool haveFoul = false;
    int potTried = 0, calibOk = 0, nPotCands = 0;

    for (auto& c : mine) {
        if (c.isSafety) continue;
        nPotCands++;
        if (potTried >= 1 && elapsedMs() > (g_safeStreak >= 3 ? 40.0 : 35.0)) break;
        if (potTried >= (g_safeStreak >= 3 ? 8 : 6)) break;
        potTried++;
        double a, p; Option o;
        if (!calibrate(g, cx, c, a, p, o)) continue;
        calibOk++;
        if (o.win) { opts.push_back(o); continue; }
        o.robust = robustness(g, cx, c.targetId, a, p);
        if (eightDanger && o.robust < 2) continue;   // 黑八还在台上：宁可不冒进球带动黑八的风险
        o.score += o.robust * 40 - (o.robust == 0 ? 400 : 0);
        opts.push_back(o);
    }

    const Option* best = nullptr;
    for (auto& o : opts) if (o.usable && (!best || o.score > best->score)) best = &o;

    if (!best) {
// 瀹夊叏鐞冿細鏈濆悎娉曠洰鏍囩悆鎵擄紝鍔涘害鍒氬ソ澶熺鍒帮紱灏濊瘯涓嶅悓鎾炲嚮鐐硅鐧界悆杩滅瀵规墜鐩爣
        double bestScore = -1e9;
        for (auto& c : mine) {
            if (!c.isSafety) continue;
            Ball* tg = g.findById(c.targetId); if (!tg) continue;
            if (!pathClear(g, cue->x, cue->y, tg->x, tg->y, cue, tg, 2 * g.R - 0.5)) continue;
            double d = hypot2(tg->x - cue->x, tg->y - cue->y);
            double need = (std::sqrt(2.0 * FRICTION * (d + 40)) - 230) / 1270.0;
            double pw = clampd(need * 1.3, 0.15, 0.7);
            double pwMedium = clampd(need * 2.2, 0.3, 0.75);
            double a1 = std::asin(std::min(1.0, 0.55 * 2 * g.R / d)), a2 = std::asin(std::min(1.0, 0.85 * 2 * g.R / d));
            for (double da : {0.0, a1, -a1, a2, -a2, 9.0}) {
                if (da == 9.0) continue;
                double ang = c.angle + (da == 9.0 ? 0.0 : da);
                double pwr = da == 9.0 ? pwMedium : pw;
// 鍋忚鍚庝粛闇€鑳界鍒扮洰鏍囩悆
                if (da != 0.0 && da != 9.0) {
                    double px = cue->x + std::cos(ang) * d, py = cue->y + std::sin(ang) * d;
                    if (hypot2(px - tg->x, py - tg->y) >= 2 * g.R - 1.0) continue;
                }
                Option o;
                if (evaluate(g, cx, ang, pwr, c.targetId, false, o)) {
                    if (o.usable) {
                        Option s = o;
                        s.robust = safetyRobust(g, cx, ang, pwr);
                        s.score = o.score + s.robust * 300 - ((eightDanger && s.robust < 2) ? 2000 : 0);
                        if (s.score > bestScore) { opts.push_back(s); bestScore = s.score; }
                    }
                } else if (!haveFoul || o.score > bestFoul.score) { bestFoul = o; haveFoul = true; }
                if (elapsedMs() > 35) break;
            }
            if (elapsedMs() > 35) break;
        }
        for (auto& o : opts) if (o.usable && (!best || o.score > best->score)) best = &o;
    }

    if (g_debug) {
        static int dumpN = 0;
        if (dumpN < 8) { FILE* df = std::fopen(("ystate" + std::to_string(dumpN++) + ".json").c_str(), "w"); if (df) { std::fputs(stateJson, df); std::fclose(df); } }
        FILE* f = std::fopen("ydebug.log", "a");
        if (f) {
            std::fprintf(f, "t=%.1fms cands=%zu potcands=%d tried=%d calibOk=%d opts=%zu best=%s inHand=%d cue=(%.0f,%.0f) open=%d legal:",
                         elapsedMs(), mine.size(), nPotCands, potTried, calibOk, opts.size(), best ? "yes" : "no", (int)st.inHand, cue->x, cue->y, (int)st.openTable);
            for (int id : cx.legal) { Ball* b = g.findById(id); if (b) std::fprintf(f, " %d/%d", id, b->num); }
            if (best) {
                Game t = g; fastShoot(t, best->angle, best->power, -1);
                std::fprintf(f, " | shot ang=%.1f pow=%.0f first=%d potted:", best->angle * 180 / PI, best->power * 100, t.firstContact ? t.firstContact->num : -1);
                for (int id : t.pottedThisShot) std::fprintf(f, " %d", id);
            }
            std::fprintf(f, "\n");
            std::fclose(f);
        }
    }

    if (best) {
        const char* rs = best->win ? "win" : (best->score >= 900 ? "pot" : "safe");
        g_safeStreak = (best->win || best->score >= 900) ? 0 : g_safeStreak + 1;
        record(best->angle, best->power, best->win || best->score >= 900);
        out = fmt(buf, *best, rs); return out.c_str();
    }
    if (haveFoul) {
        record(bestFoul.angle, bestFoul.power, false);
        out = fmt(buf, bestFoul, "leastbad"); return out.c_str();
    }
    g_lastValid = false;
    out = "{\"id\":\"A1\"}";
    return out.c_str();
}

