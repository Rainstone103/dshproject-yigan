// algo.cpp — 一杆清台 C++ 台球算法（自包含，兼容 2.7.0 比赛环境与 2.9.3 APK）
//
// 核心思路
//   1. 候选杆只给「几何瞄准」，真机命中率很低（离散积分 + 落袋判定），
//      本算法自带一套与引擎逐行一致的物理模拟，用数值搜索把角度/力度校准到真能进球。
//   2. 瞄准不靠纯几何：复刻引擎「每步位移 + 首次进入 2R 判定」的离散过程，
//      解析求出白球撞上目标球瞬间的接触法线（= 目标球飞出方向），精确补偿几度的系统误差。
//   3. 力度要落在「能进窗口」的中点（窗口只有 1~3% 宽，取边缘容易被版本差异毁掉）。
//   4. 进球之后做走位评估（下一杆机会分），而不是无脑选 A1。
//   5. 八球防黑八（开放球桌时黑八提前入袋 = 直接判负）、九球/十球/轮转按号顺序、
//      斯诺克红彩交替、自由球用候选里的 cueX/cueY 选摆放点。
//   6. 自带 JSON 解析 + 自带物理模拟，不依赖 player_api.h / yigan_*.h，
//      任何编译环境都能直接编译；物理常量从 stateJson 的 physics 字段读取，适配新版本。
//
// 编译：
//   cl  /LD /utf-8 /O2 /EHsc /std:c++17 algo.cpp /Fe:algorithm.dll
//   g++ -shared -O2 -std=c++17 -o algorithm.dll algo.cpp
//
// 输出：{"angle":角度,"power":力度}   角度单位「度」（0° 向右，顺时针为正），力度 0-100

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>

#if defined(_WIN32)
#define YIGAN_API extern "C" __declspec(dllexport)
#else
#define YIGAN_API extern "C" __attribute__((visibility("default")))
#endif

namespace yg {

// =====================================================================
//  基础工具
// =====================================================================
static const double PI_ = 3.14159265358979323846;

static inline double clampd(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }
static inline double hyp2(double x, double y) { return std::sqrt(x * x + y * y); }
static inline double rad2deg(double r) { return r * 180.0 / PI_; }
static inline double deg2rad(double d) { return d * PI_ / 180.0; }

static bool hasBytes(const std::string& s, const char* sub) {
    size_t n = strlen(sub);
    if (!n || s.size() < n) return false;
    return s.find(sub) != std::string::npos;
}

// =====================================================================
//  极简 JSON 解析（只覆盖本协议用到的子集）
// =====================================================================
struct JV {
    enum K { NUL, BOOL, NUM, STR, ARR, OBJ };
    K k = NUL;
    bool b = false;
    double d = 0;
    std::string s;
    std::vector<JV> a;
    std::vector<std::pair<std::string, JV> > o;

    bool isNum() const { return k == NUM; }
    bool isStr() const { return k == STR; }
    bool isArr() const { return k == ARR; }
    bool isObj() const { return k == OBJ; }
    bool isBool() const { return k == BOOL; }
    double num(double def = 0) const { return k == NUM ? d : def; }
    const std::string& str() const { static std::string e; return k == STR ? s : e; }
    size_t size() const { return k == ARR ? a.size() : (k == OBJ ? o.size() : 0); }
    const JV& operator[](const char* key) const {
        static JV nul;
        if (k != OBJ) return nul;
        for (size_t i = 0; i < o.size(); i++) if (o[i].first == key) return o[i].second;
        return nul;
    }
    const JV& operator[](size_t i) const {
        static JV nul;
        if (k != ARR || i >= a.size()) return nul;
        return a[i];
    }
};

class JParse {
public:
    explicit JParse(const char* s) : p(s ? s : "") {}
    JV parse() { skip(); return value(); }
private:
    const char* p;
    void skip() { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; }
    JV value() {
        skip();
        JV v;
        if (*p == '{') {
            v.k = JV::OBJ; p++; skip();
            if (*p == '}') { p++; return v; }
            while (*p) {
                skip();
                if (*p != '"') break;
                std::string key = strLit(); skip();
                if (*p == ':') p++;
                v.o.push_back(std::make_pair(key, value()));
                skip();
                if (*p == ',') { p++; continue; }
                if (*p == '}') { p++; break; }
                break;
            }
            return v;
        }
        if (*p == '[') {
            v.k = JV::ARR; p++; skip();
            if (*p == ']') { p++; return v; }
            while (*p) {
                v.a.push_back(value()); skip();
                if (*p == ',') { p++; continue; }
                if (*p == ']') { p++; break; }
                break;
            }
            return v;
        }
        if (*p == '"') { v.k = JV::STR; v.s = strLit(); return v; }
        if (!strncmp(p, "true", 4)) { v.k = JV::BOOL; v.b = true; p += 4; return v; }
        if (!strncmp(p, "false", 5)) { v.k = JV::BOOL; v.b = false; p += 5; return v; }
        if (!strncmp(p, "null", 4)) { p += 4; return v; }
        {
            const char* q = p;
            if (*q == '-' || *q == '+') q++;
            bool any = false;
            while (*q >= '0' && *q <= '9') { q++; any = true; }
            if (*q == '.') { q++; while (*q >= '0' && *q <= '9') { q++; any = true; } }
            if (*q == 'e' || *q == 'E') {
                q++; if (*q == '-' || *q == '+') q++;
                while (*q >= '0' && *q <= '9') q++;
            }
            if (any) { v.k = JV::NUM; v.d = atof(p); p = q; return v; }
        }
        p++;
        return v;
    }
    std::string strLit() {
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
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'u': {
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

// =====================================================================
//  局面
// =====================================================================
enum Mode { M_8BALL, M_9BALL, M_10BALL, M_ROTATION, M_SNOOKER, M_SNOOKER6 };

struct YBall {
    int id = 0, num = 0, value = 0;
    char type = '?';
    double x = 0, y = 0, vx = 0, vy = 0;
    bool active = true;
};

struct YPk {
    double x = 0, y = 0;
    bool corner = false;
    std::string name;      // tl/tm/tr/bl/bm/br
};

struct Cand {
    std::string id;
    int target = -1;
    std::string pocket;
    double cutDeg = 0, powerPct = 50, cueX = 0, cueY = 0;
};

struct St {
    std::string game, target, phase;
    Mode mode = M_8BALL;
    bool isBreak = false, openTable = false, inHand = false;
    double R = 11.2;
    double tx = 50, ty = 50, tw = 900, th = 450;
    std::vector<int> potted;
    std::vector<YBall> balls;
    std::vector<YPk> pockets;
    bool haveCue = false;
    double cueX = 0, cueY = 0;
    std::vector<Cand> cands;
    double friction = 470, cushion = 0.79, ballE = 0.945, capture = 0.82, contain = 0.9;
    double pocketR = 23.5, cornerScale = 1.5, sideScale = 1.2, passTime = 0.8;
    int myScore = 0, oppScore = 0;
    int myGroup = -1;      // 0=全色 1=花色 -1=未知

    const YBall* ballById(int id) const {
        for (size_t i = 0; i < balls.size(); i++) if (balls[i].id == id) return &balls[i];
        return 0;
    }
};

// =====================================================================
//  物理模拟（与 game.js / yigan_sim.h 逐步对齐）
// =====================================================================
struct YSim {
    std::vector<YBall> balls;
    std::vector<YPk> pockets;
    double R = 11.2;
    double tx = 50, ty = 50, tw = 900, th = 450;
    double friction = 470, cushion = 0.79, ballE = 0.945, capture = 0.82, contain = 0.9;
    double pocketR = 23.5, cornerScale = 1.5, sideScale = 1.2, passTime = 0.8;
    int firstContact = -1;
    std::vector<int> potted;

    inline double mouth(const YPk& p) const { return pocketR * (p.corner ? cornerScale : sideScale); }
    const YBall* ballById(int id) const {
        for (size_t i = 0; i < balls.size(); i++) if (balls[i].id == id) return &balls[i];
        return 0;
    }
};

static inline int nearestPocketIdx(const YSim& g, double x, double y) {
    int best = 0; double bd = 1e18;
    for (size_t i = 0; i < g.pockets.size(); i++) {
        double d = hyp2(x - g.pockets[i].x, y - g.pockets[i].y);
        if (d < bd) { bd = d; best = (int)i; }
    }
    return best;
}

static inline bool passesThrough(const YSim& g, const YBall& b, const YPk& p) {
    double r = g.mouth(p) * g.capture;
    double d = hyp2(b.x - p.x, b.y - p.y);
    if (d >= r || d < r * 0.35) return false;
    double sp = hyp2(b.vx, b.vy);
    if (sp < 1.0) return false;
    double dx = b.vx / sp, dy = b.vy / sp;
    double rx = b.x - p.x, ry = b.y - p.y;
    double proj = rx * dx + ry * dy;
    double perp2 = d * d - proj * proj;
    if (perp2 < 0) perp2 = 0;
    double half = std::sqrt(std::max(0.0, r * r - perp2));
    return (2.0 * half) / sp <= g.passTime;
}

static void stepSim(YSim& g, double dt) {
    // 1) 位移 + 摩擦
    for (size_t i = 0; i < g.balls.size(); i++) {
        YBall& b = g.balls[i];
        if (!b.active) continue;
        b.x += b.vx * dt;
        b.y += b.vy * dt;
        double sp = hyp2(b.vx, b.vy);
        if (sp > 0) {
            double dec = g.friction * dt;
            if (sp <= dec) { b.vx = b.vy = 0; }
            else { double ns = (sp - dec) / sp; b.vx *= ns; b.vy *= ns; }
        }
    }
    // 2) 落袋
    for (size_t i = 0; i < g.balls.size(); i++) {
        YBall& b = g.balls[i];
        if (!b.active) continue;
        const YPk& p = g.pockets[(size_t)nearestPocketIdx(g, b.x, b.y)];
        if (hyp2(b.x - p.x, b.y - p.y) < g.mouth(p) * g.capture && !passesThrough(g, b, p)) {
            b.active = false; b.vx = b.vy = 0;
            g.potted.push_back(b.id);
        }
    }
    // 3) 球球碰撞
    for (size_t i = 0; i < g.balls.size(); i++) {
        for (size_t j = i + 1; j < g.balls.size(); j++) {
            YBall& a = g.balls[i];
            YBall& b = g.balls[j];
            if (!a.active || !b.active) continue;
            double dx = b.x - a.x, dy = b.y - a.y;
            double d = hyp2(dx, dy);
            if (d >= 2 * g.R) continue;
            if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
            double nx = dx / d, ny = dy / d;
            double overlap = 2 * g.R - d;
            a.x -= nx * overlap * 0.5; a.y -= ny * overlap * 0.5;
            b.x += nx * overlap * 0.5; b.y += ny * overlap * 0.5;
            double rvx = b.vx - a.vx, rvy = b.vy - a.vy;
            double rel = rvx * nx + rvy * ny;
            if (rel < 0) {
                double imp = -(1 + g.ballE) * rel * 0.5;
                a.vx -= imp * nx; a.vy -= imp * ny;
                b.vx += imp * nx; b.vy += imp * ny;
                if (g.firstContact < 0 && (a.id == 0 || b.id == 0))
                    g.firstContact = (a.id == 0 ? b.id : a.id);
            }
        }
    }
    // 4) 库边
    for (size_t i = 0; i < g.balls.size(); i++) {
        YBall& b = g.balls[i];
        if (!b.active) continue;
        if (b.x < g.tx - g.R * 2 || b.x > g.tx + g.tw + g.R * 2 ||
            b.y < g.ty - g.R * 2 || b.y > g.ty + g.th + g.R * 2) {
            const YPk& p = g.pockets[(size_t)nearestPocketIdx(g, b.x, b.y)];
            if (hyp2(b.x - p.x, b.y - p.y) < g.mouth(p) * 3.2) {
                b.active = false; b.vx = b.vy = 0;
                g.potted.push_back(b.id);
                continue;
            }
            b.x = clampd(b.x, g.tx + g.R, g.tx + g.tw - g.R);
            b.y = clampd(b.y, g.ty + g.R, g.ty + g.th - g.R);
            b.vx = b.vy = 0;
            continue;
        }
        double rest = g.cushion;
        if (b.x < g.tx + g.R)             { b.x = g.tx + g.R;             b.vx =  std::fabs(b.vx) * rest; }
        if (b.x > g.tx + g.tw - g.R)      { b.x = g.tx + g.tw - g.R;      b.vx = -std::fabs(b.vx) * rest; }
        if (b.y < g.ty + g.R)             { b.y = g.ty + g.R;             b.vy =  std::fabs(b.vy) * rest; }
        if (b.y > g.ty + g.th - g.R)      { b.y = g.ty + g.th - g.R;      b.vy = -std::fabs(b.vy) * rest; }
    }
}

// 打一杆。
// mode: 0 = 跑完；1 = 早停（目标球落袋 / 首触非法 / 目标球停住就结束，搜索阶段省时间）
static void shootSim(YSim& g, double angle, double power, int earlyTarget = -1, int mode = 0) {
    int cueIdx = -1, tgtIdx = -1;
    for (size_t i = 0; i < g.balls.size(); i++) {
        if (g.balls[i].id == 0 && g.balls[i].active) cueIdx = (int)i;
        if (earlyTarget >= 0 && g.balls[i].id == earlyTarget) tgtIdx = (int)i;
    }
    if (cueIdx < 0) return;
    g.firstContact = -1;
    g.potted.clear();
    power = clampd(power, 0.1, 1.0);
    double speed = 230 + power * 1270;
    g.balls[(size_t)cueIdx].vx = std::cos(angle) * speed;
    g.balls[(size_t)cueIdx].vy = std::sin(angle) * speed;

    const double dt = 1.0 / 240.0;
    for (int step = 0; step < 5000; step++) {
        bool moving = false;
        for (size_t i = 0; i < g.balls.size(); i++)
            if (g.balls[i].active && hyp2(g.balls[i].vx, g.balls[i].vy) > 1.2) { moving = true; break; }
        if (!moving) break;
        stepSim(g, dt);
        if (mode == 1 && earlyTarget >= 0) {
            for (size_t i = 0; i < g.potted.size(); i++) {
                if (g.potted[i] == earlyTarget) return;      // 进了
                if (g.potted[i] == 0) return;                 // 白球落袋 = 失败
            }
            if (g.firstContact >= 0 && g.firstContact != earlyTarget) return;  // 首触非法
            if (g.firstContact == earlyTarget && tgtIdx >= 0) {
                const YBall& tb = g.balls[(size_t)tgtIdx];
                if (!tb.active) return;
                if (hyp2(tb.vx, tb.vy) <= 1.2) return;        // 停住却没进 = 失败
            }
        }
    }
    for (size_t i = 0; i < g.balls.size(); i++)
        if (g.balls[i].active) { g.balls[i].vx = g.balls[i].vy = 0; }
}

// =====================================================================
//  一杆的结果
// =====================================================================
struct ShotRes {
    bool targetPotted = false;
    bool cuePotted = false;
    bool anyPotted = false;
    int firstContact = -1;
    int pottedCount = 0;
    std::vector<int> pottedIds;
    std::vector<char> pottedTypes;
    double cueX = 0, cueY = 0;
    bool cueAlive = false;
    bool legal = false;
};

static ShotRes evalShot(const YSim& base, double angle, double power, int targetId, bool full) {
    YSim g = base;
    shootSim(g, angle, power, targetId, full ? 0 : 1);
    ShotRes r;
    r.firstContact = g.firstContact;
    for (size_t i = 0; i < g.potted.size(); i++) {
        int id = g.potted[i];
        r.pottedIds.push_back(id);
        if (id == 0) { r.cuePotted = true; continue; }
        r.pottedCount++;
        const YBall* b = base.ballById(id);
        if (b) {
            r.pottedTypes.push_back(b->type);
            if (id == targetId) r.targetPotted = true;
        }
    }
    r.anyPotted = r.pottedCount > 0;
    const YBall* cue = 0;
    for (size_t i = 0; i < g.balls.size(); i++)
        if (g.balls[i].id == 0) { cue = &g.balls[i]; break; }
    if (cue && cue->active) { r.cueAlive = true; r.cueX = cue->x; r.cueY = cue->y; }
    r.legal = (targetId < 0) ? (r.firstContact >= 0) : (r.firstContact == targetId);
    return r;
}

// 完整模拟并保留结果局面（用于走位评估）
static ShotRes evalShotFull(const YSim& base, double angle, double power, int targetId, YSim& post) {
    post = base;
    shootSim(post, angle, power, -1, 0);
    ShotRes r;
    r.firstContact = post.firstContact;
    for (size_t i = 0; i < post.potted.size(); i++) {
        int id = post.potted[i];
        r.pottedIds.push_back(id);
        if (id == 0) { r.cuePotted = true; continue; }
        r.pottedCount++;
        const YBall* b = base.ballById(id);
        if (b) {
            r.pottedTypes.push_back(b->type);
            if (id == targetId) r.targetPotted = true;
        }
    }
    r.anyPotted = r.pottedCount > 0;
    const YBall* cue = 0;
    for (size_t i = 0; i < post.balls.size(); i++)
        if (post.balls[i].id == 0) { cue = &post.balls[i]; break; }
    if (cue && cue->active) { r.cueAlive = true; r.cueX = cue->x; r.cueY = cue->y; }
    r.legal = (targetId < 0) ? (r.firstContact >= 0) : (r.firstContact == targetId);
    return r;
}

// =====================================================================
//  几何瞄准
// =====================================================================
struct Aim {
    bool ok = false;
    double angle = 0;      // 弧度
    double cut = 0;        // 弧度
    double ghostX = 0, ghostY = 0;
    double geo = 0;        // 几何评分（越大越好）
};

static inline double segDist(double ax, double ay, double bx, double by, double px, double py) {
    double dx = bx - ax, dy = by - ay;
    double l2 = dx * dx + dy * dy;
    if (l2 < 1e-12) return hyp2(px - ax, py - ay);
    double t = clampd(((px - ax) * dx + (py - ay) * dy) / l2, 0, 1);
    return hyp2(px - (ax + t * dx), py - (ay + t * dy));
}

static bool pathClear(const YSim& s, double ax, double ay, double bx, double by,
                       int igA, int igB, double thr) {
    for (size_t i = 0; i < s.balls.size(); i++) {
        const YBall& b = s.balls[i];
        if (!b.active || b.id == igA || b.id == igB) continue;
        if (segDist(ax, ay, bx, by, b.x, b.y) < thr) return false;
    }
    return true;
}

// 标准「幽灵球」瞄准：白球 -> 目标球 -> 袋口
static Aim computeAim(const YSim& s, double cx, double cy, const YBall& t, const YPk& p,
                       bool checkPath = true) {
    Aim a;
    double R = s.R;
    double odx = p.x - t.x, ody = p.y - t.y;
    double ol = hyp2(odx, ody);
    if (ol < 1e-6) return a;
    odx /= ol; ody /= ol;
    double gx = t.x - odx * 2 * R;
    double gy = t.y - ody * 2 * R;
    double margin = R + 1.5;
    if (gx < s.tx + margin || gx > s.tx + s.tw - margin ||
        gy < s.ty + margin || gy > s.ty + s.th - margin) return a;
    double cdx = gx - cx, cdy = gy - cy;
    double cd = hyp2(cdx, cdy);
    if (cd < 2 * R) return a;
    double cux = cdx / cd, cuy = cdy / cd;
    double cutCos = cux * odx + cuy * ody;
    double cut = std::acos(clampd(cutCos, -1, 1));
    if (cut > 80 * PI_ / 180.0) return a;
    if (checkPath) {
        if (!pathClear(s, cx, cy, gx, gy, 0, t.id, 2 * R - 0.5)) return a;
        if (!pathClear(s, t.x, t.y, p.x, p.y, t.id, 0, 2 * R - 0.5)) return a;
    }
    a.ok = true;
    a.angle = std::atan2(gy - cy, gx - cx);
    a.cut = cut;
    a.ghostX = gx; a.ghostY = gy;
    double score = 1100 - rad2deg(cut) * 8.5 - cd * 0.18 - ol * 0.3;
    if (!p.corner) score -= 14;
    a.geo = score;
    return a;
}

// =====================================================================
//  合法目标
// =====================================================================
static bool isSnooker(const St& st) { return st.mode == M_SNOOKER || st.mode == M_SNOOKER6; }

static void legalTargets(const St& st, const YSim& sim, const ShotRes* justPotted,
                          std::vector<int>& out) {
    out.clear();
    if (isSnooker(st)) {
        std::string t = st.target;
        bool wantColor = (t == "color" || t == "last-color");
        if (t == "red") wantColor = false;
        else if (t != "color" && t != "last-color") {
            int v = atoi(t.c_str());
            for (size_t i = 0; i < sim.balls.size(); i++) {
                const YBall& b = sim.balls[i];
                if (b.active && b.id != 0 && b.type == 'C' && b.value == v) out.push_back(b.id);
            }
            return;
        }
        for (size_t i = 0; i < sim.balls.size(); i++) {
            const YBall& b = sim.balls[i];
            if (!b.active || b.id == 0) continue;
            if (wantColor) { if (b.type == 'C') out.push_back(b.id); }
            else { if (b.type == 'R') out.push_back(b.id); }
        }
        return;
    }
    if (st.mode == M_9BALL || st.mode == M_10BALL || st.mode == M_ROTATION) {
        int low = 1 << 30, id = -1;
        for (size_t i = 0; i < sim.balls.size(); i++) {
            const YBall& b = sim.balls[i];
            if (!b.active || b.id == 0) continue;
            if (b.num < low) { low = b.num; id = b.id; }
        }
        if (id >= 0) out.push_back(id);
        return;
    }
    // 八球
    int group = -1;
    if (!st.openTable) {
        group = st.myGroup;
    } else if (justPotted && justPotted->pottedCount > 0) {
        for (size_t i = 0; i < justPotted->pottedTypes.size(); i++) {
            char t = justPotted->pottedTypes[i];
            if (t == 'S') { group = 0; break; }
            if (t == 'T') { group = 1; break; }
        }
    }
    for (size_t i = 0; i < sim.balls.size(); i++) {
        const YBall& b = sim.balls[i];
        if (!b.active || b.id == 0 || b.num == 8) continue;
        if (group < 0) { out.push_back(b.id); continue; }
        int g = (b.num < 8) ? 0 : 1;
        if (g == group) out.push_back(b.id);
    }
    if (out.empty()) {
        for (size_t i = 0; i < sim.balls.size(); i++) {
            const YBall& b = sim.balls[i];
            if (b.active && b.id != 0 && b.num == 8) { out.push_back(b.id); break; }
        }
    }
}

// =====================================================================
//  机会评估（下一杆有多好打）
// =====================================================================
// 可打性：这一杆「物理上」能不能进。
// 引擎里目标球必须慢到一定程度才落袋（高速会穿袋而过），
// 所以力度窗口只有 1~3% 宽；几何好看但打不到的球要压低评分。
static double potability(const YSim& sim, double cx, double cy, const YBall& t,
                         const YPk& pk, const Aim& a) {
    double objDist = hyp2(pk.x - t.x, pk.y - t.y);
    double objTravel = std::max(18.0, objDist - 12.0);
    double vObjNeed = std::sqrt(2.0 * sim.friction * objTravel);
    double cutCos = std::cos(a.cut);
    double vCueNeed = vObjNeed / std::max(0.15, cutCos * (1 + sim.ballE) / 2);
    double cueTravel = std::max(8.0, hyp2(a.ghostX - cx, a.ghostY - cy) - 4.0 * sim.R * cutCos);
    double v0 = std::sqrt(vCueNeed * vCueNeed + 2.0 * sim.friction * cueTravel);
    double p = (v0 - 230.0) / 1270.0;
    if (p > 1.0) return -1.0;            // 力度不够，打不到
    if (p < 0.06) return 0.15;           // 太轻，基本到不了
    double room = clampd(p + 0.16, 0.0, 1.0) - p;   // 力度窗口还剩多少空间
    return clampd(room / 0.16, 0.0, 1.0);
}

static double opportunity(const St& st, const YSim& sim, const std::vector<int>& targets,
                           double cx, double cy, double groupBonus) {
    double best = -1e9;
    for (size_t i = 0; i < targets.size(); i++) {
        const YBall* t = sim.ballById(targets[i]);
        if (!t) continue;
        for (size_t p = 0; p < sim.pockets.size(); p++) {
            Aim a = computeAim(sim, cx, cy, *t, sim.pockets[p], true);
            if (!a.ok) continue;
            double pot = potability(sim, cx, cy, *t, sim.pockets[p], a);
            if (pot < 0) continue;        // 根本打不到
            double s = a.geo + groupBonus + pot * 70.0;
            if (s > best) best = s;
        }
    }
    return best;
}

// 下一杆的合法目标（用于走位评估）
static void nextTargets(const St& st, const YSim& post, const ShotRes& ev,
                        std::vector<int>& out, double& groupBonus) {
    groupBonus = 0;
    if (isSnooker(st)) {
        bool pottedRed = false, pottedColor = false;
        for (size_t i = 0; i < ev.pottedTypes.size(); i++) {
            if (ev.pottedTypes[i] == 'R') pottedRed = true;
            if (ev.pottedTypes[i] == 'C') pottedColor = true;
        }
        // 彩球入袋后会回摆
        YSim p2 = post;
        for (size_t i = 0; i < p2.balls.size(); i++) {
            YBall& b = p2.balls[i];
            if (!b.active && b.type == 'C') {
                b.active = true; b.vx = b.vy = 0;
                b.x = st.tx + st.tw * 0.75;
                b.y = st.ty + st.th * 0.5;
                bool clash = true;
                for (int tries = 0; tries < 40 && clash; tries++) {
                    clash = false;
                    for (size_t j = 0; j < p2.balls.size(); j++) {
                        if (j == i || !p2.balls[j].active) continue;
                        if (hyp2(p2.balls[j].x - b.x, p2.balls[j].y - b.y) < 2 * st.R + 0.5) { clash = true; break; }
                    }
                    if (clash) {
                        b.x -= 2 * st.R + 1;
                        if (b.x < st.tx + st.R * 2) { b.x = st.tx + st.tw * 0.75; b.y += 2 * st.R + 1; }
                    }
                }
            }
        }
        std::vector<int> tmp;
        if (pottedColor && !pottedRed) {
            St st2 = st; st2.target = "red";
            legalTargets(st2, p2, 0, tmp);
            out = tmp;
        } else {
            St st2 = st; st2.target = "color";
            legalTargets(st2, p2, 0, tmp);
            out = tmp;
            double bestVal = 0;
            for (size_t i = 0; i < tmp.size(); i++) {
                const YBall* b = p2.ballById(tmp[i]);
                if (b && b->value > bestVal) bestVal = b->value;
            }
            groupBonus = bestVal * 12;
        }
        return;
    }
    legalTargets(st, post, &ev, out);
}

// =====================================================================
//  选项 / 上下文
// =====================================================================
struct Opt {
    int targetId = -1;
    int pocketIdx = -1;
    double angle = 0;
    double power = 0.5;
    double geo = -1e9;
    double cx = 0, cy = 0;   // 使用的白球位置（自由球时可能不同）
    bool safety = false;
    std::string candId;      // 对应的候选 id（自由球时需要用 id 携带摆放点）
};

struct Ctx {
    std::chrono::steady_clock::time_point t0;
    double budgetMs = 26.0;
    long sims = 0;
    bool outOfTime() const {
        if (sims > 4000) return true;
        std::chrono::duration<double, std::milli> d = std::chrono::steady_clock::now() - t0;
        return d.count() > budgetMs;
    }
};

struct Calib {
    bool found = false;
    double angle = 0, power = 0.5;
    ShotRes res;
};

struct Decision {
    bool useId = false;
    std::string id;
    double angle = 0, power = 50;
    const char* reason = "";
};

// =====================================================================
//  解析状态
// =====================================================================
static Mode detectMode(const std::string& game, const St& st) {
    if (hasBytes(game, "\xE6\x96\xAF\xE8\xB0\xA7\xE5\x85\x8B")) {          // 斯诺克
        if (!game.empty() && (game[0] == '6' || game[0] == 0xEF)) return M_SNOOKER6;
        return M_SNOOKER;
    }
    if (hasBytes(game, "\xE8\xBD\xAE\xE8\xBD\xAC")) return M_ROTATION;        // 轮转
    if (hasBytes(game, "\xE5\x85\xAB\xE7\x90\x83")) return M_8BALL;           // 八球
    if (hasBytes(game, "\xE4\xB9\x9D\xE7\x90\x83")) return M_9BALL;           // 九球
    if (hasBytes(game, "\xE5\x8D\x81\xE7\x90\x83")) return M_10BALL;          // 十球
    bool hasRed = false; int maxNum = 0, n = 0;
    for (size_t i = 0; i < st.balls.size(); i++) {
        if (st.balls[i].id == 0) continue;
        n++;
        if (st.balls[i].type == 'R') hasRed = true;
        if (st.balls[i].num > maxNum) maxNum = st.balls[i].num;
    }
    if (hasRed) return M_SNOOKER;
    if (maxNum >= 10) return M_10BALL;
    if (maxNum == 9) return M_9BALL;
    if (n >= 16) return M_8BALL;
    return M_8BALL;
}

static bool parseState(const char* json, St& st) {
    JParse jp(json);
    JV root = jp.parse();
    if (!root.isObj()) return false;
    st.game = root["game"].str();
    st.target = root["target"].str();
    st.phase = root["phase"].str();
    st.isBreak = root["break"].isBool() ? root["break"].b : false;
    st.openTable = root["open"].isBool() ? root["open"].b : false;
    st.inHand = root["inHand"].isBool() ? root["inHand"].b : false;
    st.R = root["R"].num(11.2);
    if (root["table"].isArr() && root["table"].size() == 4) {
        st.tx = root["table"][(size_t)0].num(st.tx);
        st.ty = root["table"][(size_t)1].num(st.ty);
        st.tw = root["table"][(size_t)2].num(st.tw);
        st.th = root["table"][(size_t)3].num(st.th);
    }
    JV cue = root["cue"];
    if (cue.isArr() && cue.size() == 2) {
        st.cueX = cue[(size_t)0].num();
        st.cueY = cue[(size_t)1].num();
        st.haveCue = true;
    }
    JV ph = root["physics"];
    if (ph.isObj()) {
        st.friction = ph["friction"].num(st.friction);
        st.cushion = ph["cushion"].num(st.cushion);
        st.ballE = ph["ballE"].num(st.ballE);
        st.capture = ph["capture"].num(st.capture);
        st.contain = ph["contain"].num(st.contain);
        st.pocketR = ph["pocketR"].num(st.pocketR);
    }
    st.pocketR = root["pocketR"].num(st.pocketR);
    // 袋口
    JV pk = root["pockets"];
    if (pk.isArr()) {
        for (size_t i = 0; i < pk.size(); i++) {
            const JV& p = pk[i];
            if (!p.isArr() || p.size() < 3) continue;
            YPk k;
            k.x = p[(size_t)1].num();
            k.y = p[(size_t)2].num();
            std::string nm = p[(size_t)0].str();
            bool corner;
            if (nm == "tl" || nm == "tr" || nm == "bl" || nm == "br") corner = true;
            else if (nm == "tm" || nm == "bm") corner = false;
            else {
                bool sideX = (std::fabs(k.x - st.tx) < 1e-6 || std::fabs(k.x - (st.tx + st.tw)) < 1e-6);
                bool sideY = (std::fabs(k.y - st.ty) < 1e-6 || std::fabs(k.y - (st.ty + st.th)) < 1e-6);
                corner = sideX && sideY;
            }
            k.corner = corner;
            k.name = nm;
            st.pockets.push_back(k);
        }
    }
    if (st.pockets.empty()) {
        YPk p[6] = { { st.tx, st.ty, true, "tl" }, { st.tx + st.tw / 2, st.ty, false, "tm" },
                     { st.tx + st.tw, st.ty, true, "tr" }, { st.tx, st.ty + st.th, true, "bl" },
                     { st.tx + st.tw / 2, st.ty + st.th, false, "bm" },
                     { st.tx + st.tw, st.ty + st.th, true, "br" } };
        for (int i = 0; i < 6; i++) st.pockets.push_back(p[i]);
    }
    // 球
    JV bl = root["balls"];
    if (bl.isArr()) {
        for (size_t i = 0; i < bl.size(); i++) {
            const JV& b = bl[i];
            if (!b.isArr() || b.size() < 5) continue;
            YBall y;
            y.id = (int)b[(size_t)0].num();
            y.num = (int)b[(size_t)1].num();
            std::string t = b[(size_t)2].str();
            y.type = t.empty() ? '?' : t[0];
            y.x = b[(size_t)3].num();
            y.y = b[(size_t)4].num();
            y.active = true;
            st.balls.push_back(y);
        }
    }
    // 斯诺克彩球分值
    for (size_t i = 0; i < st.balls.size(); i++) {
        YBall& b = st.balls[i];
        if (b.type != 'C') continue;
        if (b.num >= 1 && b.num <= 7) { b.value = b.num; continue; }
        if (b.x > st.tx + st.tw * 0.9) b.value = 7;
        else if (b.x > st.tx + st.tw * 0.7) b.value = 6;
        else if (std::fabs(b.x - (st.tx + st.tw * 0.5)) < 20) b.value = 5;
        else if (b.x < st.tx + st.tw * 0.25) {
            if (b.y > st.ty + st.th * 0.5) b.value = 2;
            else if (std::fabs(b.y - (st.ty + st.th * 0.5)) < 20) b.value = 4;
            else b.value = 3;
        } else b.value = 4;
    }
    JV pt = root["potted"];
    if (pt.isArr()) for (size_t i = 0; i < pt.size(); i++) st.potted.push_back((int)pt[i].num());
    JV pl = root["players"];
    if (pl.isArr() && pl.size() >= 2) {
        for (size_t i = 0; i < 2 && i < pl.size(); i++) {
            const JV& p = pl[i];
            if (!p.isArr() || p.size() < 3) continue;
            int score = (int)p[(size_t)1].num();
            std::string g = p[(size_t)2].str();
            int grp = -1;
            if (g == "0" || g == "S" || g == "s") grp = 0;
            else if (g == "1" || g == "T" || g == "t") grp = 1;
            if (i == 0) { st.myScore = score; st.myGroup = grp; }
            else st.oppScore = score;
        }
    }
    JV cd = root["cands"];
    if (cd.isArr()) {
        for (size_t i = 0; i < cd.size(); i++) {
            const JV& c = cd[i];
            if (!c.isArr() || c.size() < 7) continue;
            Cand k;
            k.id = c[(size_t)0].str();
            k.target = (int)c[(size_t)1].num();
            k.pocket = c[(size_t)2].str();
            k.cutDeg = c[(size_t)3].num();
            k.powerPct = c[(size_t)4].num();
            k.cueX = c[(size_t)5].num();
            k.cueY = c[(size_t)6].num();
            st.cands.push_back(k);
        }
    }
    st.mode = detectMode(st.game, st);
    return true;
}

static void buildSim(const St& st, YSim& sim) {
    sim.balls = st.balls;
    sim.pockets = st.pockets;
    sim.R = st.R;
    sim.tx = st.tx; sim.ty = st.ty; sim.tw = st.tw; sim.th = st.th;
    sim.friction = st.friction; sim.cushion = st.cushion; sim.ballE = st.ballE;
    sim.capture = st.capture; sim.contain = st.contain;
    sim.pocketR = st.pocketR; sim.cornerScale = st.cornerScale;
    sim.sideScale = st.sideScale; sim.passTime = st.passTime;
    sim.firstContact = -1;
    sim.potted.clear();
}

// =====================================================================
//  候选目标识别
//  不同版本里 cands[].target 可能是「球号 num」也可能是「id」。
//  这里自动探测约定，并用切角做二次校验，保证任何版本都能找到真正的目标球。
// =====================================================================
static int g_conv = 0;   // 0=未知 1=num 2=id

// 袋口名 -> 袋口下标（中文名 / tl tm tr bl bm br 都认）
static int pocketIndexByName(const St& st, const YSim& sim, const std::string& name) {
    if (name.empty()) return -1;
    static const char* stdIds[6] = { "tl", "tm", "tr", "bl", "bm", "br" };
    static const char* cnNames[6] = {
        "\xE5\xB7\x95\xE4\xB8\x8A\xE8\xA7\x92\xE8\xA2\x8B",   // 左上角袋
        "\xE4\xB8\x8A\xE4\xB8\xAD\xE8\xA2\x8B",               // 上中袋
        "\xE5\x8F\xB3\xE4\xB8\x8A\xE8\xA7\x92\xE8\xA2\x8B",   // 右上角袋
        "\xE5\xB7\x95\xE4\xB8\x8B\xE8\xA7\x92\xE8\xA2\x8B",   // 左下角袋
        "\xE4\xB8\x8B\xE4\xB8\xAD\xE8\xA2\x8B",               // 下中袋
        "\xE5\x8F\xB3\xE4\xB8\x8B\xE8\xA7\x92\xE8\xA2\x8B"    // 右下角袋
    };
    int stdIdx = -1;
    for (int i = 0; i < 6; i++)
        if (name == cnNames[i] || name == stdIds[i]) { stdIdx = i; break; }
    if (stdIdx < 0) return -1;
    for (size_t i = 0; i < sim.pockets.size(); i++)
        if (sim.pockets[i].name == stdIds[stdIdx]) return (int)i;
    if (stdIdx < (int)sim.pockets.size()) return stdIdx;
    return -1;
}

static void detectConvention(const St& st, const YSim& sim) {
    if (g_conv) return;
    if (!st.haveCue) return;
    double sNum = 0, sId = 0; int n = 0;
    for (size_t i = 0; i < st.cands.size(); i++) {
        const Cand& c = st.cands[i];
        if (c.pocket.empty() || c.cutDeg < 0.5) continue;
        int pi = pocketIndexByName(st, sim, c.pocket);
        if (pi < 0) continue;
        double bNum = 1e9, bId = 1e9;
        for (size_t j = 0; j < sim.balls.size(); j++) {
            const YBall& b = sim.balls[j];
            if (!b.active || b.id == 0) continue;
            Aim a = computeAim(sim, st.cueX, st.cueY, b, sim.pockets[(size_t)pi], false);
            if (!a.ok) continue;
            double err = std::fabs(rad2deg(a.cut) - c.cutDeg);
            if (b.num == c.target && err < bNum) bNum = err;
            if (b.id == c.target && err < bId) bId = err;
        }
        if (bNum < 1e8 && bId < 1e8) { sNum += bNum; sId += bId; n++; }
    }
    if (n > 0) g_conv = (sNum <= sId) ? 1 : 2;
}

// 找出某个候选对应的目标球 id
static void identifyTargets(const St& st, const YSim& sim, const Cand& c, int pocketIdx,
                            double cx, double cy, std::vector<int>& out) {
    out.clear();
    if (c.pocket.empty() || pocketIdx < 0) {
        // 安全球：按约定找同号/同 id 的球（斯诺克红球 num 都是 0，会得到全部红球）
        for (size_t j = 0; j < sim.balls.size(); j++) {
            const YBall& b = sim.balls[j];
            if (!b.active || b.id == 0) continue;
            if (g_conv == 2 ? (b.id == c.target) : (b.num == c.target)) { out.push_back(b.id); return; }
        }
        if (out.empty()) {
            for (size_t j = 0; j < sim.balls.size(); j++) {
                const YBall& b = sim.balls[j];
                if (!b.active || b.id == 0) continue;
                if (b.num == c.target || b.id == c.target) { out.push_back(b.id); return; }
            }
        }
        return;
    }
    // 进球候选：先按「球号 / id」锁定候选球，再用切角在候选球里挑最准的
    // （若两者都对不上，再用切角全局反查）
    const YPk& pk = sim.pockets[(size_t)pocketIdx];
    double bestErr = 1e9; int bestId = -1;
    for (size_t j = 0; j < sim.balls.size(); j++) {
        const YBall& b = sim.balls[j];
        if (!b.active || b.id == 0) continue;
        bool match = (b.num == c.target) || (b.id == c.target);
        if (!match) continue;
        Aim a = computeAim(sim, cx, cy, b, pk, false);
        if (!a.ok) continue;
        double err = std::fabs(rad2deg(a.cut) - c.cutDeg);
        if (err < bestErr) { bestErr = err; bestId = b.id; }
    }
    if (bestId >= 0 && bestErr < 6.0) { out.push_back(bestId); return; }
    // 切角对不上：全局反查（万一这一版的 target 用的是别的编号方式）
    bestErr = 1e9; bestId = -1;
    for (size_t j = 0; j < sim.balls.size(); j++) {
        const YBall& b = sim.balls[j];
        if (!b.active || b.id == 0) continue;
        Aim a = computeAim(sim, cx, cy, b, pk, false);
        if (!a.ok) continue;
        double err = std::fabs(rad2deg(a.cut) - c.cutDeg);
        if (err < bestErr) { bestErr = err; bestId = b.id; }
    }
    if (bestId >= 0 && bestErr < 4.0) { out.push_back(bestId); return; }
    // 还是不行：按约定取同号球
    for (size_t j = 0; j < sim.balls.size(); j++) {
        const YBall& b = sim.balls[j];
        if (!b.active || b.id == 0) continue;
        if (g_conv == 2 ? (b.id == c.target) : (b.num == c.target)) { out.push_back(b.id); return; }
    }
    if (out.empty()) {
        for (size_t j = 0; j < sim.balls.size(); j++) {
            const YBall& b = sim.balls[j];
            if (!b.active || b.id == 0) continue;
            if (b.num == c.target || b.id == c.target) { out.push_back(b.id); return; }
        }
    }
}

// 生成候选选项
static void genOptions(const St& st, const YSim& sim, std::vector<Opt>& opts,
                       std::vector<int>& legalIds) {
    opts.clear();
    legalIds.clear();

    double cx = st.cueX, cy = st.cueY;
    bool haveCue = st.haveCue;
    if (!haveCue) {
        for (size_t i = 0; i < st.cands.size(); i++)
            if (st.cands[i].cueX != 0 || st.cands[i].cueY != 0) {
                cx = st.cands[i].cueX; cy = st.cands[i].cueY; haveCue = true; break;
            }
    }
    if (!haveCue) {
        bool anyPlace = false;
        for (size_t i = 0; i < st.cands.size(); i++)
            if (st.cands[i].cueX != 0 || st.cands[i].cueY != 0) { anyPlace = true; break; }
        if (!anyPlace) return;
    }

    detectConvention(st, sim);

    // 收集这个状态下的合法目标球 id
    for (size_t i = 0; i < st.cands.size(); i++) {
        const Cand& c = st.cands[i];
        int pi = pocketIndexByName(st, sim, c.pocket);
        if (pi < 0 && !c.pocket.empty()) {
            double bestCutDiff = 1e9; int bp = -1;
            for (size_t p = 0; p < sim.pockets.size(); p++) {
                for (size_t j = 0; j < sim.balls.size(); j++) {
                    const YBall& b = sim.balls[j];
                    if (!b.active || b.id == 0) continue;
                    Aim a = computeAim(sim, cx, cy, b, sim.pockets[p], false);
                    if (!a.ok) continue;
                    double diff = std::fabs(rad2deg(a.cut) - c.cutDeg);
                    if (diff < bestCutDiff) { bestCutDiff = diff; bp = (int)p; }
                }
            }
            if (bp >= 0 && bestCutDiff < 6.0) pi = bp;
        }
        std::vector<int> ids;
        identifyTargets(st, sim, c, pi, cx, cy, ids);
        for (size_t k = 0; k < ids.size(); k++) {
            bool has = false;
            for (size_t j = 0; j < legalIds.size(); j++) if (legalIds[j] == ids[k]) { has = true; break; }
            if (!has) legalIds.push_back(ids[k]);
        }
    }
    // 候选为空时，自己按模式规则推导合法目标
    if (legalIds.empty()) {
        std::vector<int> lt;
        legalTargets(st, sim, 0, lt);
        for (size_t i = 0; i < lt.size(); i++) legalIds.push_back(lt[i]);
    }
    if (legalIds.empty()) return;

    // 八球：黑八保护。开放球桌时黑八提前入袋 = 直接判负；只有自己组清完才能打黑八。
    bool allow8 = true;
    if (st.mode == M_8BALL) {
        allow8 = false;
        if (!st.openTable) {
            int group = -1, mineLeft = 0;
            for (size_t i = 0; i < legalIds.size(); i++) {
                const YBall* b = sim.ballById(legalIds[i]);
                if (!b) continue;
                int g = (b->type == 'S') ? 0 : (b->type == 'T') ? 1 : -1;
                if (g < 0) continue;
                if (group < 0) group = g;
                if (g == group && b->active) mineLeft++;
            }
            allow8 = (group >= 0 && mineLeft == 0);
        }
    }

    if (st.haveCue) {
        for (size_t i = 0; i < legalIds.size(); i++) {
            const YBall* t = sim.ballById(legalIds[i]);
            if (!t) continue;
            if (st.mode == M_8BALL && t->type == 'E' && !allow8) continue;
            for (size_t pi = 0; pi < sim.pockets.size(); pi++) {
                Aim a = computeAim(sim, cx, cy, *t, sim.pockets[pi], true);
                if (!a.ok) continue;
                Opt o;
                o.targetId = t->id;
                o.pocketIdx = (int)pi;
                o.angle = a.angle;
                o.power = 0.5;
                o.geo = a.geo;
                o.cx = cx; o.cy = cy;
                opts.push_back(o);
            }
        }
    } else {
        // 自由球：白球不在台面。候选里的 cueX/cueY 是摆放方案，
        // 对每个摆放方案分别评估，最后用候选 id 把摆放点带回去。
        for (size_t i = 0; i < st.cands.size(); i++) {
            const Cand& c = st.cands[i];
            if (c.cueX == 0 && c.cueY == 0) continue;
            int pi = pocketIndexByName(st, sim, c.pocket);
            std::vector<int> ids;
            identifyTargets(st, sim, c, pi, c.cueX, c.cueY, ids);
            for (size_t k = 0; k < ids.size(); k++) {
                const YBall* t = sim.ballById(ids[k]);
                if (!t) continue;
                if (st.mode == M_8BALL && t->type == 'E' && !allow8) continue;
                for (size_t pj = 0; pj < sim.pockets.size(); pj++) {
                    Aim a = computeAim(sim, c.cueX, c.cueY, *t, sim.pockets[pj], true);
                    if (!a.ok) continue;
                    Opt o;
                    o.targetId = t->id;
                    o.pocketIdx = (int)pj;
                    o.angle = a.angle;
                    o.power = 0.5;
                    o.geo = a.geo;
                    o.cx = c.cueX; o.cy = c.cueY;
                    o.candId = c.id;
                    opts.push_back(o);
                }
            }
        }
    }
}

// =====================================================================
//  解析瞄准：复刻引擎「离散步进 + 首次进入 2R 判定」的过程，
//  直接算出白球撞上目标球瞬间的接触法线（= 目标球飞出方向）。
//  纯几何瞄准会因离散积分产生数度误差，这里可以精确补偿。
// =====================================================================
struct Contact {
    bool ok = false;
    double nAng = 0;      // 接触法线方向
    double vObj = 0;      // 目标球碰撞后的速度
    double travel = 0;    // 白球到接触点的行程
};

static inline double angDiff(double a, double b) {
    double d = a - b;
    while (d > PI_) d -= 2 * PI_;
    while (d < -PI_) d += 2 * PI_;
    return d;
}

static Contact analyticContact(const YSim& g, double cx, double cy, double tx, double ty,
                               double aimAng, double v0) {
    Contact c;
    double ux = std::cos(aimAng), uy = std::sin(aimAng);
    double wx = cx - tx, wy = cy - ty;
    double wu = wx * ux + wy * uy;
    double disc = wu * wu - (wx * wx + wy * wy) + 4 * g.R * g.R;
    if (disc < 0) return c;
    double s = -wu + std::sqrt(disc);
    if (s <= 0) return c;
    double h = v0 / 240.0;                 // 每步位移
    double k = std::ceil(s / h);
    double ccx = cx + k * h * ux, ccy = cy + k * h * uy;
    double dx = tx - ccx, dy = ty - ccy;
    double dl = hyp2(dx, dy);
    if (dl < 1e-9) return c;
    c.nAng = std::atan2(dy, dx);
    double vCue = std::sqrt(std::max(0.0, v0 * v0 - 2 * g.friction * (k * h)));
    c.vObj = (1 + g.ballE) / 2 * vCue * (ux * dx / dl + uy * dy / dl);
    c.travel = k * h;
    c.ok = true;
    return c;
}

// 找一个让目标球正对袋口的瞄准角
static double solveAim(const YSim& g, double cx, double cy, double tx, double ty,
                       double objAng, double v0, double baseAim) {
    double best = baseAim, bestErr = 1e9;
    for (int i = -100; i <= 100; i++) {          // ±5 度，0.05 度步长
        double a = baseAim + i * 0.05 * PI_ / 180.0;
        Contact c = analyticContact(g, cx, cy, tx, ty, a, v0);
        if (!c.ok) continue;
        double err = std::fabs(angDiff(c.nAng, objAng));
        if (err < bestErr) { bestErr = err; best = a; }
    }
    return best;
}

// =====================================================================
//  校准：找一个真能进球的角度 + 力度
// =====================================================================
static bool calibrateOption(Ctx& ctx, const St& st, const YSim& base, const Opt& o, Calib& best) {
    const YBall* t = base.ballById(o.targetId);
    if (!t) return false;
    if (o.pocketIdx < 0) return false;
    const YPk& pk = base.pockets[(size_t)o.pocketIdx];

    double cx = o.cx, cy = o.cy;
    double tx = t->x, ty = t->y;
    double objAng = std::atan2(pk.y - ty, pk.x - tx);
    double objDist = hyp2(pk.x - tx, pk.y - ty);
    double geoAngle = o.angle;

    double ux = std::cos(geoAngle), uy = std::sin(geoAngle);
    double gdx = tx - cx, gdy = ty - cy;
    double gd = hyp2(gdx, gdy);
    if (gd < 1e-6) return false;
    double cut = std::acos(clampd((gdx * ux + gdy * uy) / gd, -1, 1));
    double cosCut = std::cos(cut);
    if (cosCut < 0.12) return false;                  // 太薄，不考虑
    double cueTravel = std::max(8.0, gd - 4.0 * base.R * cosCut);

    // 力度下界：让目标球刚好能滚到袋口
    double objTravel = std::max(18.0, objDist - 12.0);
    double vObjNeed = std::sqrt(2.0 * base.friction * objTravel);
    double vCueNeed = vObjNeed / std::max(0.15, cosCut * (1 + base.ballE) / 2);
    double v0Reach = std::sqrt(vCueNeed * vCueNeed + 2.0 * base.friction * cueTravel);
    double pReach = (v0Reach - 230.0) / 1270.0;
    double pLo = clampd(pReach - 0.04, 0.10, 1.0);
    double pHi = clampd(pReach + 0.16, pLo + 0.05, 1.0);

    // 1) 解析瞄准 + 力度扫描
    double firstOk = -1;
    for (double pw = pLo; pw <= pHi + 1e-9; pw += 0.01) {
        if (ctx.outOfTime()) break;
        double v0 = 230.0 + pw * 1270.0;
        double aim = solveAim(base, cx, cy, tx, ty, objAng, v0, geoAngle);
        ctx.sims++;
        ShotRes r = evalShot(base, aim, pw, o.targetId, false);
        if (r.targetPotted && !r.cuePotted && r.legal) {
            best.found = true; best.angle = aim; best.power = pw; best.res = r;
            firstOk = pw;
            break;
        }
    }
    if (firstOk >= 0) {
        // 2) 找到「能进的力度窗口」的中点：力度取整点更稳（不同版本力度取整也不会偏太多）
        double lo = firstOk, hi = firstOk;
        for (double d = 0.005; d <= 0.035; d += 0.005) {
            bool okLo = false, okHi = false;
            if (!ctx.outOfTime()) {
                double v0 = 230.0 + (firstOk - d) * 1270.0;
                double aim = solveAim(base, cx, cy, tx, ty, objAng, v0, geoAngle);
                ctx.sims++;
                ShotRes r = evalShot(base, aim, firstOk - d, o.targetId, false);
                okLo = (r.targetPotted && !r.cuePotted && r.legal);
            }
            if (!ctx.outOfTime()) {
                double v0 = 230.0 + (firstOk + d) * 1270.0;
                double aim = solveAim(base, cx, cy, tx, ty, objAng, v0, geoAngle);
                ctx.sims++;
                ShotRes r = evalShot(base, aim, firstOk + d, o.targetId, false);
                okHi = (r.targetPotted && !r.cuePotted && r.legal);
            }
            if (okLo) lo = firstOk - d; else break;
            if (okHi) hi = firstOk + d; else break;
        }
        double pw = (lo + hi) * 0.5;
        double v0 = 230.0 + pw * 1270.0;
        double aim = solveAim(base, cx, cy, tx, ty, objAng, v0, geoAngle);
        ctx.sims++;
        ShotRes r = evalShot(base, aim, pw, o.targetId, false);
        if (r.targetPotted && !r.cuePotted && r.legal) {
            best.found = true; best.angle = aim; best.power = pw; best.res = r;
            return true;
        }
        best.found = true;
        best.angle = solveAim(base, cx, cy, tx, ty, objAng, 230.0 + firstOk * 1270.0, geoAngle);
        best.power = firstOk;
        return true;
    }
    // 3) 几何瞄准 + 力度扫描（解析模型失配时的兜底）
    for (double pw = pLo; pw <= pHi + 1e-9; pw += 0.02) {
        if (ctx.outOfTime()) break;
        ctx.sims++;
        ShotRes r = evalShot(base, geoAngle, pw, o.targetId, false);
        if (r.targetPotted && !r.cuePotted && r.legal) {
            best.found = true; best.angle = geoAngle; best.power = pw; best.res = r;
            return true;
        }
    }
    // 4) 在解析瞄准附近微调角度
    {
        double v0 = 230.0 + (pLo + pHi) * 0.5 * 1270.0;
        double aim = solveAim(base, cx, cy, tx, ty, objAng, v0, geoAngle);
        for (int k = -6; k <= 6; k++) {
            if (k == 0 || ctx.outOfTime()) continue;
            double a = aim + k * 0.15 * PI_ / 180.0;
            for (double pw = pLo; pw <= pHi + 1e-9; pw += 0.02) {
                if (ctx.outOfTime()) break;
                ctx.sims++;
                ShotRes r = evalShot(base, a, pw, o.targetId, false);
                if (r.targetPotted && !r.cuePotted && r.legal) {
                    best.found = true; best.angle = a; best.power = pw; best.res = r;
                    return true;
                }
            }
        }
    }
    (void)st;
    return false;
}

// 走位评分：这一杆打完之后，下一杆有多好打
static double positionScore(const St& st, const YSim& base, const Opt& o, double angle, double power) {
    YSim post;
    ShotRes full = evalShotFull(base, angle, power, o.targetId, post);
    if (!full.cueAlive) return -1e8;
    std::vector<int> nt;
    double gBonus = 0;
    nextTargets(st, post, full, nt, gBonus);
    double opp = opportunity(st, post, nt, full.cueX, full.cueY, gBonus);
    // 白球离袋口太近 -> 下一杆容易洗袋，轻微惩罚
    double pocketRisk = 0;
    for (size_t i = 0; i < post.pockets.size(); i++) {
        double d = hyp2(full.cueX - post.pockets[i].x, full.cueY - post.pockets[i].y);
        if (d < 45) pocketRisk += (45 - d) * 1.5;
    }
    return opp - pocketRisk;
}

// =====================================================================
//  主流程
// =====================================================================
static Decision decide(St& st) {
    Decision d;
    Ctx ctx;
    ctx.t0 = std::chrono::steady_clock::now();
    ctx.budgetMs = 26.0;
    static const bool dbg = (getenv("YIGAN_LOG") != 0);
    if (dbg) fprintf(stderr, "[yigan] game=%s cands=%zu balls=%zu cue=%.0f,%.0f\n",
                     st.game.c_str(), st.cands.size(), st.balls.size(), st.cueX, st.cueY);

    YSim base;
    buildSim(st, base);

    // 白球位置（自由球时白球可能不在台面，用候选里的摆放点）
    double cueX = st.cueX, cueY = st.cueY;
    if (!st.haveCue) {
        for (size_t i = 0; i < st.cands.size(); i++) {
            if (st.cands[i].cueX != 0 || st.cands[i].cueY != 0) {
                cueX = st.cands[i].cueX; cueY = st.cands[i].cueY;
                break;
            }
        }
    }
    if (!st.haveCue && cueX == 0 && cueY == 0) {
        d.reason = "no-cue";
        d.angle = 0; d.power = 50;
        return d;
    }

    // 开球
    if (st.isBreak) {
        const YBall* apex = 0;
        for (size_t i = 0; i < base.balls.size(); i++)
            if (base.balls[i].id != 0 && base.balls[i].active) { apex = &base.balls[i]; break; }
        if (!apex) { d.angle = 0; d.power = 80; d.reason = "break-noball"; return d; }
        double ang0 = std::atan2(apex->y - cueY, apex->x - cueX);
        double bestScore = -1e18, bestA = ang0, bestP = 0.9;
        double offs[5] = { 0.0, -1.6, 1.6, -3.2, 3.2 };
        double pows[3] = { 0.72, 0.88, 0.97 };
        for (int i = 0; i < 5; i++) {
            for (int j = 0; j < 3; j++) {
                if (ctx.outOfTime()) break;
                ctx.sims++;
                YSim post;
                ShotRes r = evalShotFull(base, ang0 + offs[i] * PI_ / 180.0, pows[j], apex->id, post);
                if (r.cuePotted || !r.legal) continue;          // 开球洗袋/空杆 = 犯规
                int pot = 0;
                for (size_t k = 0; k < r.pottedTypes.size(); k++)
                    if (r.pottedTypes[k] != 'E') pot++;
                std::vector<int> nt; double gb = 0;
                nextTargets(st, post, r, nt, gb);
                double opp = opportunity(st, post, nt, r.cueX, r.cueY, gb);
                double spread = 0;
                for (size_t k = 0; k < post.balls.size(); k++) {
                    const YBall& b = post.balls[k];
                    if (b.id == 0 || !b.active) continue;
                    spread += hyp2(b.x - apex->x, b.y - apex->y);
                }
                double score = pot * 260 + opp * 0.9 + spread * 0.35;
                if (score > bestScore) {
                    bestScore = score; bestA = ang0 + offs[i] * PI_ / 180.0; bestP = pows[j];
                }
            }
        }
        d.angle = bestA; d.power = bestP * 100.0; d.reason = "break";
        return d;
    }

    std::vector<Opt> opts;
    std::vector<int> legalIds;
    genOptions(st, base, opts, legalIds);

    if (opts.empty() && legalIds.empty()) {
        // 完全没有可用目标：朝最近的球打
        double bestD = 1e18, ang = 0;
        for (size_t i = 0; i < base.balls.size(); i++) {
            const YBall& b = base.balls[i];
            if (b.id == 0 || !b.active) continue;
            double dd = hyp2(b.x - cueX, b.y - cueY);
            if (dd < bestD) { bestD = dd; ang = std::atan2(b.y - cueY, b.x - cueX); }
        }
        double vNeed = std::sqrt(2.0 * base.friction * (bestD + 30.0));
        d.angle = ang; d.power = clampd((vNeed - 230.0) / 1270.0, 0.15, 1.0) * 100.0;
        d.reason = "no-cands";
        return d;
    }

    std::sort(opts.begin(), opts.end(), [](const Opt& a, const Opt& b) { return a.geo > b.geo; });

    // 阶段 1：找能进的球
    struct Found { Opt o; double angle, power; double score; };
    std::vector<Found> founds;

    size_t tryCount = 0;
    int perTarget[64]; memset(perTarget, 0, sizeof(perTarget));
    for (size_t i = 0; i < opts.size() && tryCount < 8; i++) {
        const Opt& o = opts[i];
        int& cnt = perTarget[o.targetId & 63];
        if (cnt >= 2) continue;                 // 同一个目标球最多试两个袋口
        cnt++;
        tryCount++;
        Calib cal;
        bool ok = calibrateOption(ctx, st, base, o, cal);
        if (dbg) fprintf(stderr, "   opt tgt=%d pk=%d geo=%.0f -> %s (sims=%ld)\n",
                         o.targetId, o.pocketIdx, o.geo, ok ? "POT" : "fail", ctx.sims);
        if (ok) {
            double ps = positionScore(st, base, o, cal.angle, cal.power);
            Found f; f.o = o; f.angle = cal.angle; f.power = cal.power; f.score = ps;
            founds.push_back(f);
        }
        if (ctx.outOfTime() && !founds.empty()) break;
        if (founds.size() >= 3) break;
    }

    if (!founds.empty()) {
        double best = -1e18; int bi = 0;
        for (size_t i = 0; i < founds.size(); i++)
            if (founds[i].score > best) { best = founds[i].score; bi = (int)i; }
        const Found& f = founds[(size_t)bi];
        d.angle = f.angle;
        d.power = f.power * 100.0;
        d.reason = "pot";
        if (dbg) {
            const YBall* tb = base.ballById(f.o.targetId);
            fprintf(stderr, "   CHOSE tgt=%d(num=%d) at (%.0f,%.0f) cue(%.0f,%.0f) pk=%d ang=%.2f pow=%.4f score=%.1f\n",
                    f.o.targetId, tb ? tb->num : -1, tb ? tb->x : -1, tb ? tb->y : -1,
                    f.o.cx, f.o.cy, f.o.pocketIdx, rad2deg(f.angle), f.power, f.score);
        }
        // 自由球：用 id 携带摆放点
        if (st.inHand || !f.o.candId.empty()) {
            if (!f.o.candId.empty()) { d.useId = true; d.id = f.o.candId; }
            else {
                const YBall* tb = base.ballById(f.o.targetId);
                if (tb) {
                    for (size_t i = 0; i < st.cands.size(); i++) {
                        const Cand& c = st.cands[i];
                        if (c.target != tb->num && c.target != tb->id) continue;
                        int pi = pocketIndexByName(st, base, c.pocket);
                        if (pi < 0 || pi == f.o.pocketIdx) { d.useId = true; d.id = c.id; break; }
                    }
                }
            }
        }
        return d;
    }

    // 阶段 2：安全球（尽量不犯规，并把白球留在离对手远的地方）
    {
        double bestScore = -1e18, bestA = 0, bestP = 0.42;
        bool found = false;
        std::vector<const YBall*> cands;
        bool allow8 = true;
        if (st.mode == M_8BALL) {
            allow8 = false;
            if (!st.openTable) {
                int group = -1, mineLeft = 0;
                for (size_t i = 0; i < legalIds.size(); i++) {
                    const YBall* b = base.ballById(legalIds[i]);
                    if (!b) continue;
                    int g = (b->type == 'S') ? 0 : (b->type == 'T') ? 1 : -1;
                    if (g < 0) continue;
                    if (group < 0) group = g;
                    if (g == group && b->active) mineLeft++;
                }
                allow8 = (group >= 0 && mineLeft == 0);
            }
        }
        for (size_t i = 0; i < legalIds.size(); i++) {
            const YBall* b = base.ballById(legalIds[i]);
            if (!b || !b->active) continue;
            if (st.mode == M_8BALL && b->type == 'E' && !allow8) continue;
            cands.push_back(b);
        }
        std::sort(cands.begin(), cands.end(), [&](const YBall* a, const YBall* b) {
            return hyp2(a->x - cueX, a->y - cueY) < hyp2(b->x - cueX, b->y - cueY);
        });
        // 先对最近的合法目标多试几个角度（被挡时可以从边上绕过去碰到它）
        for (size_t i = 0; i < cands.size() && i < 3; i++) {
            const YBall* t = cands[i];
            double dist = hyp2(t->x - cueX, t->y - cueY);
            double vNeed = std::sqrt(2.0 * base.friction * (dist + 30.0));
            double pNeed = clampd((vNeed - 230.0) / 1270.0, 0.12, 1.0);
            double baseAng = std::atan2(t->y - cueY, t->x - cueX);
            // 第一轮：正打 + 小角度；第二轮：大范围扫角度找一条能先碰到目标的线
            for (int pass = 0; pass < 2 && !ctx.outOfTime(); pass++) {
                int from = (pass == 0) ? -2 : -12;
                int to = (pass == 0) ? 2 : 12;
                double stepDeg = (pass == 0) ? 3.0 : 2.5;
                int nPow = (pass == 0) ? 3 : 2;
                for (int k = from; k <= to; k++) {
                    if (ctx.outOfTime()) break;
                    for (int pi = 0; pi < nPow; pi++) {
                        if (ctx.outOfTime()) break;
                        double pw = clampd(pNeed + pi * 0.09, 0.12, 0.95);
                        double off = (k == 0) ? 0.0 : (double)k * stepDeg * PI_ / 180.0;
                        ctx.sims++;
                        double ang = baseAng + off;
                        YSim post;
                        ShotRes r = evalShotFull(base, ang, pw, t->id, post);
                        if (!r.legal || r.cuePotted) continue;
                        std::vector<int> all;
                        for (size_t j = 0; j < post.balls.size(); j++)
                            if (post.balls[j].active && post.balls[j].id != 0 && post.balls[j].num != 8)
                                all.push_back(post.balls[j].id);
                        double opp = opportunity(st, post, all, r.cueX, r.cueY, 0);
                        double d2 = hyp2(r.cueX - t->x, r.cueY - t->y);
                        double score = -opp * 1.0 + d2 * 0.6;
                        if (score > bestScore) { bestScore = score; bestA = ang; bestP = pw; found = true; }
                    }
                }
                if (found) break;          // 这一轮找到合法线路就不用再扫了
            }
            if (found && i == 0) break;   // 最近的球能安全打就够用了
        }
        if (!found) {
            // 实在没得选：打最近的「合法」球（别碰非法球，否则一定犯规）
            double bestD = 1e18, ang = 0; int tid = -1;
            for (size_t i = 0; i < cands.size(); i++) {
                const YBall* b = cands[i];
                double dd = hyp2(b->x - cueX, b->y - cueY);
                if (dd < bestD) { bestD = dd; ang = std::atan2(b->y - cueY, b->x - cueX); tid = b->id; }
            }
            if (tid < 0) {
                for (size_t i = 0; i < base.balls.size(); i++) {
                    const YBall& b = base.balls[i];
                    if (b.id == 0 || !b.active) continue;
                    double dd = hyp2(b.x - cueX, b.y - cueY);
                    if (dd < bestD) { bestD = dd; ang = std::atan2(b.y - cueY, b.x - cueX); }
                }
            }
            double vNeed = std::sqrt(2.0 * base.friction * (bestD + 30.0));
            d.angle = ang;
            d.power = clampd((vNeed - 230.0) / 1270.0, 0.15, 1.0) * 100.0;
            d.reason = "desperate";
            return d;
        }
        d.angle = bestA; d.power = bestP * 100.0; d.reason = "safety";
        return d;
    }
}

}  // namespace yg

// =====================================================================
//  导出入口
// =====================================================================
YIGAN_API const char* yigan_decide(const char* stateJson) {
    static std::string out;
    yg::St st;
    if (!stateJson || !yg::parseState(stateJson, st)) {
        out = "{\"angle\":0.0,\"power\":50,\"reason\":\"parse-fail\"}";
        return out.c_str();
    }
    yg::Decision d = yg::decide(st);
    char buf[256];
    // 协议里的角度单位是「度」（0° 向右，顺时针为正），内部计算用弧度
    double deg = yg::rad2deg(d.angle);
    if (d.useId && !d.id.empty()) {
        snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"power\":%.4f,\"reason\":\"%s\"}",
                 d.id.c_str(), d.power, d.reason);
    } else {
        snprintf(buf, sizeof buf, "{\"angle\":%.4f,\"power\":%.4f,\"reason\":\"%s\"}",
                 deg, d.power, d.reason);
    }
    out = buf;
    if (getenv("YIGAN_LOG")) fprintf(stderr, "[yigan-out] %s\n", out.c_str());
    return out.c_str();
}
