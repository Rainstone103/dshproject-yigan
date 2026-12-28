// algo.cpp — 一杆清台 C++ 算法（自包含实现）
//
// 设计要点：
//   1. 完全自带 JSON 解析 + 物理步进 + 规则判定，不依赖工作区头文件，
//      也不盲信引擎给的候选杆（cands 只作兜底）。
//   2. 每一杆都用自己的物理跑通再决定：先几何找线，再用模拟在角度窗口里
//      搜索，选「整段都能进」的中心角度（对整数化坐标/物理误差鲁棒）。
//   3. 自由球（inHand / cue=null）单独处理：返回 {"cue":[x,y]} 的摆位。
//   4. 覆盖 8/9/10 球、轮转、斯诺克、6 红、三球、六球（按 game 字段与 legal 自适应）。
//
// 输出协议：
//   正常出杆  {"angle":度,"power":0-100,"reason":"..."}
//   自由球    {"cue":[x,y]}  （也兼容 cueX/cueY）

#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <chrono>

// ============================================================ 基础数学
static const double API_PI = 3.14159265358979323846;
static inline double clampd(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }
static inline double dist2d(double ax, double ay, double bx, double by) { return std::sqrt((ax-bx)*(ax-bx)+(ay-by)*(ay-by)); }
static inline double deg2rad(double d) { return d * API_PI / 180.0; }
static inline double rad2deg(double r) { return r * 180.0 / API_PI; }

// ============================================================ 极简 JSON
namespace jx {

struct Val {
    enum Kind { NUL, BL, NUM, STR, ARR, OBJ } k = NUL;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Val> a;
    std::vector<std::pair<std::string, Val> > o;

    const Val& operator[](const char* key) const {
        static Val nul;
        if (k != OBJ) return nul;
        for (size_t i = 0; i < o.size(); i++) if (o[i].first == key) return o[i].second;
        return nul;
    }
    const Val& at(size_t i) const {
        static Val nul;
        if (k != ARR || i >= a.size()) return nul;
        return a[i];
    }
    size_t size() const { return k == ARR ? a.size() : (k == OBJ ? o.size() : 0); }
    bool isNum() const { return k == NUM; }
    bool isStr() const { return k == STR; }
    bool isArr() const { return k == ARR; }
    bool isObj() const { return k == OBJ; }
    bool isBool() const { return k == BL; }
    double num(double d = 0) const { return k == NUM ? n : d; }
    std::string str() const { return k == STR ? s : std::string(); }
    bool truthy() const { return k == BL ? b : (k == NUM ? n != 0 : false); }
};

struct Parser {
    const char* p;
    explicit Parser(const char* s) : p(s ? s : "") {}

    void skip() { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; }

    std::string str() {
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
                    case 'u': for (int i = 0; i < 4 && p[1]; i++) p++; break;
                    default: out += *p; break;
                }
                if (*p) p++;
            } else out += *p++;
        }
        if (*p == '"') p++;
        return out;
    }

    Val value() {
        skip();
        Val v;
        if (*p == '{') {
            v.k = Val::OBJ; p++; skip();
            if (*p == '}') { p++; return v; }
            while (*p) {
                skip();
                if (*p != '"') break;
                std::string key = str();
                skip();
                if (*p == ':') p++;
                Val sub = value();
                v.o.push_back(std::make_pair(key, sub));
                skip();
                if (*p == ',') { p++; continue; }
                if (*p == '}') { p++; break; }
                break;
            }
            return v;
        }
        if (*p == '[') {
            v.k = Val::ARR; p++; skip();
            if (*p == ']') { p++; return v; }
            while (*p) {
                v.a.push_back(value());
                skip();
                if (*p == ',') { p++; continue; }
                if (*p == ']') { p++; break; }
                break;
            }
            return v;
        }
        if (*p == '"') { v.k = Val::STR; v.s = str(); return v; }
        if (!std::strncmp(p, "true", 4))  { v.k = Val::BL; v.b = true;  p += 4; return v; }
        if (!std::strncmp(p, "false", 5)) { v.k = Val::BL; v.b = false; p += 5; return v; }
        if (!std::strncmp(p, "null", 4))  { p += 4; return v; }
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
            if (any) { v.k = Val::NUM; v.n = std::atof(p); p = q; return v; }
        }
        p++;
        return v;
    }
};

}  // namespace jx

// ============================================================ 物理常量
static const double POCKET_R = 23.5;   // 与上游一致，和球半径无关

struct Phys {
    double friction = 470.0;
    double cushion  = 0.79;
    double ballE    = 0.945;
    double capture  = 0.82;
    double contain  = 0.9;
    double pc       = 1.5;   // 角袋系数
    double ps       = 1.2;   // 中袋系数
};

struct Tb { double x = 50, y = 50, w = 900, h = 450; };

struct Pk {
    double x = 0, y = 0;
    bool corner = false;
    std::string name;
};

struct Ball {
    int id = 0;
    int num = 0;
    char type = '?';
    double x = 0, y = 0, vx = 0, vy = 0;
    bool active = true;
};

struct World {
    std::vector<Ball> bs;
    double R = 11.2;
    Phys ph;
    Tb tb;
    std::vector<Pk> pk;

    int firstContact = -1;
    std::vector<int> potted;

    double mouth(const Pk& p) const { return POCKET_R * (p.corner ? ph.pc : ph.ps); }
    double capR(const Pk& p) const { return mouth(p) * ph.capture; }
    double ctnR(const Pk& p) const { return mouth(p) * ph.contain; }

    int cueIdx() const {
        for (size_t i = 0; i < bs.size(); i++) if (bs[i].id == 0 && bs[i].active) return (int)i;
        return -1;
    }
    int idxOf(int id) const {
        for (size_t i = 0; i < bs.size(); i++) if (bs[i].id == id) return (int)i;
        return -1;
    }
    int nearestPocketIdx(double x, double y) const {
        int best = 0; double bd = 1e18;
        for (size_t i = 0; i < pk.size(); i++) {
            double d = dist2d(x, y, pk[i].x, pk[i].y);
            if (d < bd) { bd = d; best = (int)i; }
        }
        return best;
    }
};

// 快速通过：球高速掠过袋口不会落袋（与上游判据一致）
static bool passThrough(const Ball& b, const Pk& p, const World& w) {
    double r = w.capR(p);
    double d = dist2d(b.x, b.y, p.x, p.y);
    if (d >= r || d < r * 0.35) return false;
    double sp = std::sqrt(b.vx * b.vx + b.vy * b.vy);
    if (sp < 1.0) return false;
    double dx = b.vx / sp, dy = b.vy / sp;
    double rx = b.x - p.x, ry = b.y - p.y;
    double proj = rx * dx + ry * dy;
    double perp2 = d * d - proj * proj;
    if (perp2 < 0) perp2 = 0;
    double half = std::sqrt(std::max(0.0, r * r - perp2));
    return (2.0 * half) / sp <= 0.8;
}

static void pocketBall(World& w, Ball& b) {
    b.active = false;
    b.vx = b.vy = 0;
    w.potted.push_back(b.id);
}

static void stepPhys(World& w, double dt) {
    // 1) 位移 + 摩擦
    for (size_t i = 0; i < w.bs.size(); i++) {
        Ball& b = w.bs[i];
        if (!b.active) continue;
        b.x += b.vx * dt;
        b.y += b.vy * dt;
        double sp = std::sqrt(b.vx * b.vx + b.vy * b.vy);
        if (sp > 0) {
            double dec = w.ph.friction * dt;
            if (sp <= dec) { b.vx = b.vy = 0; }
            else { double ns = (sp - dec) / sp; b.vx *= ns; b.vy *= ns; }
        }
    }
    // 2) 落袋
    for (size_t i = 0; i < w.bs.size(); i++) {
        Ball& b = w.bs[i];
        if (!b.active) continue;
        int pi = w.nearestPocketIdx(b.x, b.y);
        const Pk& p = w.pk[pi];
        if (dist2d(b.x, b.y, p.x, p.y) < w.capR(p) && !passThrough(b, p, w)) pocketBall(w, b);
    }
    // 3) 球球碰撞
    double R2 = 2 * w.R;
    for (size_t i = 0; i < w.bs.size(); i++) {
        Ball& a = w.bs[i];
        if (!a.active) continue;
        for (size_t j = i + 1; j < w.bs.size(); j++) {
            Ball& b = w.bs[j];
            if (!b.active) continue;
            double dx = b.x - a.x, dy = b.y - a.y;
            double d = std::sqrt(dx * dx + dy * dy);
            if (d >= R2) continue;
            if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
            double nx = dx / d, ny = dy / d;
            double overlap = R2 - d;
            a.x -= nx * overlap * 0.5; a.y -= ny * overlap * 0.5;
            b.x += nx * overlap * 0.5; b.y += ny * overlap * 0.5;
            double rvx = b.vx - a.vx, rvy = b.vy - a.vy;
            double rel = rvx * nx + rvy * ny;
            if (rel < 0) {
                double imp = -(1 + w.ph.ballE) * rel * 0.5;
                a.vx -= imp * nx; a.vy -= imp * ny;
                b.vx += imp * nx; b.vy += imp * ny;
                if (w.firstContact < 0 && (a.id == 0 || b.id == 0))
                    w.firstContact = (a.id == 0 ? b.id : a.id);
            }
        }
    }
    // 4) 库边
    double rx0 = w.tb.x + w.R, rx1 = w.tb.x + w.tb.w - w.R;
    double ry0 = w.tb.y + w.R, ry1 = w.tb.y + w.tb.h - w.R;
    for (size_t i = 0; i < w.bs.size(); i++) {
        Ball& b = w.bs[i];
        if (!b.active) continue;
        if (b.x < w.tb.x - w.R * 2 || b.x > w.tb.x + w.tb.w + w.R * 2 ||
            b.y < w.tb.y - w.R * 2 || b.y > w.tb.y + w.tb.h + w.R * 2) {
            int pi = w.nearestPocketIdx(b.x, b.y);
            const Pk& p = w.pk[pi];
            if (dist2d(b.x, b.y, p.x, p.y) < w.mouth(p) * 3.2) { pocketBall(w, b); continue; }
            b.x = clampd(b.x, rx0, rx1);
            b.y = clampd(b.y, ry0, ry1);
            b.vx = b.vy = 0;
            continue;
        }
        double rest = w.ph.cushion;
        if (b.x < rx0) { b.x = rx0; b.vx =  std::fabs(b.vx) * rest; }
        if (b.x > rx1) { b.x = rx1; b.vx = -std::fabs(b.vx) * rest; }
        if (b.y < ry0) { b.y = ry0; b.vy =  std::fabs(b.vy) * rest; }
        if (b.y > ry1) { b.y = ry1; b.vy = -std::fabs(b.vy) * rest; }
    }
    // 5) 兜底：只处理数值异常与漏出台面（与本地裁判 yigan_sim.h 保持一致，
    //    不额外做袋口吸附，否则会把擦袋球误判为进袋）
    for (size_t i = 0; i < w.bs.size(); i++) {
        Ball& b = w.bs[i];
        if (!b.active) continue;
        if (!(b.x == b.x) || !(b.y == b.y)) {
            b.x = w.tb.x + w.tb.w * 0.5; b.y = w.tb.y + w.tb.h * 0.5;
            b.vx = b.vy = 0;
        }
    }
}

struct SimOut {
    std::vector<Ball> after;
    std::vector<int> potted;
    int first = -1;
    bool cueAlive = true;
    double cueX = 0, cueY = 0;
};

static SimOut runShot(const World& w0, double angle, double power, int stopPot = -1, int stepCap = 5000) {
    World w = w0;
    w.firstContact = -1;
    w.potted.clear();
    SimOut r;
    int ci = w.cueIdx();
    if (ci < 0) { r.after = w.bs; r.cueAlive = false; return r; }
    double pw = clampd(power, 0.1, 1.0);
    double sp = 230.0 + pw * 1270.0;
    w.bs[ci].vx = std::cos(angle) * sp;
    w.bs[ci].vy = std::sin(angle) * sp;
    const int CAP = stepCap;
    const double DT = 1.0 / 240.0;
    int steps = 0;
    for (; steps < CAP; steps++) {
        bool moving = false;
        for (size_t i = 0; i < w.bs.size(); i++) {
            Ball& b = w.bs[i];
            if (b.active && std::sqrt(b.vx * b.vx + b.vy * b.vy) > 1.2) { moving = true; break; }
        }
        if (!moving) break;
        stepPhys(w, DT);
        if (stopPot >= 0) {
            for (size_t i = 0; i < w.potted.size(); i++)
                if (w.potted[i] == stopPot) { steps = CAP; goto done; }
        }
    }
done:
    if (steps >= CAP) for (size_t i = 0; i < w.bs.size(); i++) { w.bs[i].vx = w.bs[i].vy = 0; }
    r.after = w.bs;
    r.potted = w.potted;
    r.first = w.firstContact;
    int ci2 = w.cueIdx();
    r.cueAlive = (ci2 >= 0);
    if (ci2 >= 0) { r.cueX = w.bs[ci2].x; r.cueY = w.bs[ci2].y; }
    return r;
}

// ============================================================ 规则
struct Rules {
    bool eight = false;    // 八球
    bool snk = false;      // 斯诺克（含 6 红）
    bool seq = false;      // 按号码顺序（9/10/3/6 球）
    bool rot = false;      // 轮转追分
    bool unknown = false;
    int keyNum = -1;       // 三球 3 / 六球 6 / 九球 9 / 十球 10
    int group = -1;        // 0 全色 1 花色
    bool open = true;
    std::string snkOn = "red";
};

static int groupOfNum(int num) { return num < 8 ? 0 : 1; }

static std::vector<int> legalIds(const std::vector<Ball>& bs, const Rules& r) {
    std::vector<int> out;
    std::vector<int> all;
    for (size_t i = 0; i < bs.size(); i++) if (bs[i].active && bs[i].id != 0) all.push_back(bs[i].id);

    if (r.eight) {
        if (r.open || r.group < 0) {
            for (size_t i = 0; i < all.size(); i++) {
                int bi = -1;
                for (size_t j = 0; j < bs.size(); j++) if (bs[j].id == all[i]) { bi = (int)j; break; }
                if (bi >= 0 && bs[bi].num != 8) out.push_back(all[i]);
            }
            if (out.empty()) {
                for (size_t i = 0; i < all.size(); i++) {
                    int bi = -1;
                    for (size_t j = 0; j < bs.size(); j++) if (bs[j].id == all[i]) { bi = (int)j; break; }
                    if (bi >= 0 && bs[bi].num == 8) out.push_back(all[i]);
                }
            }
        } else {
            for (size_t i = 0; i < all.size(); i++) {
                int bi = -1;
                for (size_t j = 0; j < bs.size(); j++) if (bs[j].id == all[i]) { bi = (int)j; break; }
                if (bi >= 0 && groupOfNum(bs[bi].num) == r.group) out.push_back(all[i]);
            }
            if (out.empty()) {
                for (size_t i = 0; i < all.size(); i++) {
                    int bi = -1;
                    for (size_t j = 0; j < bs.size(); j++) if (bs[j].id == all[i]) { bi = (int)j; break; }
                    if (bi >= 0 && bs[bi].num == 8) out.push_back(all[i]);
                }
            }
        }
        return out;
    }

    if (r.seq || r.rot) {
        int low = 1 << 30, lowId = -1;
        for (size_t i = 0; i < bs.size(); i++) {
            if (!bs[i].active || bs[i].id == 0) continue;
            if (bs[i].num < low) { low = bs[i].num; lowId = bs[i].id; }
        }
        if (lowId >= 0) out.push_back(lowId);
        return out;
    }

    if (r.snk) {
        const std::string& on = r.snkOn;
        if (on == "red") {
            for (size_t i = 0; i < bs.size(); i++)
                if (bs[i].active && bs[i].type == 'R') out.push_back(bs[i].id);
        } else if (on == "color" || on == "last-color") {
            for (size_t i = 0; i < bs.size(); i++)
                if (bs[i].active && bs[i].type == 'C') out.push_back(bs[i].id);
        } else {
            int v = std::atoi(on.c_str());
            for (size_t i = 0; i < bs.size(); i++)
                if (bs[i].active && bs[i].type == 'C' && bs[i].num == v) out.push_back(bs[i].id);
        }
        return out;
    }

    // 未知模式：保守地按最小号球处理
    int low = 1 << 30, lowId = -1;
    for (size_t i = 0; i < bs.size(); i++) {
        if (!bs[i].active || bs[i].id == 0) continue;
        if (bs[i].num < low) { low = bs[i].num; lowId = bs[i].id; }
    }
    if (lowId >= 0) out.push_back(lowId);
    return out;
}

// ============================================================ 几何判定
static bool pathClear(const World& w, double ax, double ay, double bx, double by,
                      int ignoreA, int ignoreB, double thr) {
    for (size_t i = 0; i < w.bs.size(); i++) {
        const Ball& b = w.bs[i];
        if (!b.active || b.id == ignoreA || b.id == ignoreB) continue;
        double dx = bx - ax, dy = by - ay;
        double l2 = dx * dx + dy * dy;
        double t = 0;
        if (l2 > 1e-12) t = clampd(((b.x - ax) * dx + (b.y - ay) * dy) / l2, 0, 1);
        double px = ax + t * dx, py = ay + t * dy;
        if (dist2d(b.x, b.y, px, py) < thr) return false;
    }
    return true;
}

struct Geom {
    bool ok = false;
    double ang = 0, cutDeg = 0, cueDist = 0, objDist = 0;
};

static Geom geomPot(const World& w, const Ball& t, const Pk& p, double cx, double cy) {
    Geom g;
    double R = w.R;
    double ox = p.x - t.x, oy = p.y - t.y;
    double ol = std::sqrt(ox * ox + oy * oy);
    if (ol < 1e-6) return g;
    ox /= ol; oy /= ol;
    double gx = t.x - ox * 2 * R, gy = t.y - oy * 2 * R;
    double margin = R + 1.5;
    if (gx < w.tb.x + margin || gx > w.tb.x + w.tb.w - margin) return g;
    if (gy < w.tb.y + margin || gy > w.tb.y + w.tb.h - margin) return g;
    double dx = gx - cx, dy = gy - cy;
    double cd = std::sqrt(dx * dx + dy * dy);
    if (cd < 2 * R + 0.5) return g;
    dx /= cd; dy /= cd;
    double cosCut = clampd(dx * ox + dy * oy, -1, 1);
    double cut = std::acos(cosCut);
    if (cut > deg2rad(75)) return g;
    if (!pathClear(w, cx, cy, gx, gy, 0, t.id, 2 * R - 0.5)) return g;
    if (!pathClear(w, t.x, t.y, p.x, p.y, t.id, 0, 2 * R - 0.5)) return g;
    g.ok = true;
    g.ang = std::atan2(dy, dx);
    g.cutDeg = rad2deg(cut);
    g.cueDist = cd;
    g.objDist = ol;
    return g;
}

// ============================================================ 局面解析
struct Cand {
    std::string id;
    int targetNum = -1;
    std::string targetStr;
    std::string pocket;
    double cut = 0, power = 50;
    double cueX = 0, cueY = 0;
    bool hasCue = false;
};

struct St {
    std::string game;
    std::vector<Ball> balls;
    std::vector<Cand> cands;
    std::vector<Pk> pk;
    Tb tb;
    Phys ph;
    double R = 11.2;
    bool hasCue = false;
    double cueX = 0, cueY = 0;
    bool brk = false, open = false, inHand = false, freePlaced = false;
    std::string target, groupStr;
    int redsLeft = -1;
    int sandboxLeft = 0;
    int sandboxHist = 0;
    bool lastLimit = false;
    bool lastHasSim = false;
    bool lastTargetPotted = false, lastCuePotted = false, lastFoul = false;
    double lastAngle = 1e9, lastPower = 0;
    std::vector<double> scores;
    int current = 0;
};

static St parseState(const char* json) {
    St st;
    jx::Parser ps(json);
    jx::Val root = ps.value();
    if (!root.isObj()) return st;

    st.game = root["game"].str();
    st.target = root["target"].str();
    st.groupStr = root["group"].str();
    st.brk = root["break"].truthy();
    st.open = root["open"].truthy();
    st.inHand = root["inHand"].truthy();
    st.freePlaced = root["freeBallPlaced"].truthy();
    st.R = root["R"].num(11.2);
    st.redsLeft = (int)root["redsLeft"].num(-1);
    st.current = (int)root["current"].num();

    const jx::Val& tb = root["table"];
    if (tb.isArr() && tb.size() >= 4) {
        st.tb.x = tb.at(0).num(50);
        st.tb.y = tb.at(1).num(50);
        st.tb.w = tb.at(2).num(900);
        st.tb.h = tb.at(3).num(450);
    }

    const jx::Val& phv = root["physics"];
    if (phv.isObj()) {
        st.ph.friction = phv["friction"].num(470);
        st.ph.cushion  = phv["cushion"].num(0.79);
        st.ph.ballE    = phv["ballE"].num(0.945);
        st.ph.capture  = phv["capture"].num(0.82);
        st.ph.contain  = phv["contain"].num(0.9);
        st.ph.pc       = phv["pocketCorner"].num(1.5);
        st.ph.ps       = phv["pocketSide"].num(1.2);
    }

    const jx::Val& cue = root["cue"];
    if (cue.isArr() && cue.size() >= 2) {
        st.hasCue = true;
        st.cueX = cue.at(0).num();
        st.cueY = cue.at(1).num();
    }

    const jx::Val& pockets = root["pockets"];
    for (size_t i = 0; i < pockets.size(); i++) {
        const jx::Val& p = pockets.at(i);
        if (!p.isArr() || p.size() < 3) continue;
        Pk pk;
        pk.name = p.at(0).str();
        pk.x = p.at(1).num();
        pk.y = p.at(2).num();
        double ex = (std::fabs(pk.x - st.tb.x) < 1.0 || std::fabs(pk.x - (st.tb.x + st.tb.w)) < 1.0);
        double ey = (std::fabs(pk.y - st.tb.y) < 1.0 || std::fabs(pk.y - (st.tb.y + st.tb.h)) < 1.0);
        pk.corner = (ex && ey);
        st.pk.push_back(pk);
    }
    if (st.pk.empty()) {
        Pk a; a.x = st.tb.x; a.y = st.tb.y; a.corner = true; st.pk.push_back(a);
        a.x = st.tb.x + st.tb.w / 2; a.y = st.tb.y; a.corner = false; st.pk.push_back(a);
        a.x = st.tb.x + st.tb.w; a.y = st.tb.y; a.corner = true; st.pk.push_back(a);
        a.x = st.tb.x; a.y = st.tb.y + st.tb.h; a.corner = true; st.pk.push_back(a);
        a.x = st.tb.x + st.tb.w / 2; a.y = st.tb.y + st.tb.h; a.corner = false; st.pk.push_back(a);
        a.x = st.tb.x + st.tb.w; a.y = st.tb.y + st.tb.h; a.corner = true; st.pk.push_back(a);
    }

    const jx::Val& balls = root["balls"];
    for (size_t i = 0; i < balls.size(); i++) {
        const jx::Val& b = balls.at(i);
        if (!b.isArr() || b.size() < 5) continue;
        Ball bi;
        bi.id = (int)b.at(0).num();
        bi.num = (int)b.at(1).num();
        std::string ty = b.at(2).str();
        bi.type = ty.empty() ? '?' : ty[0];
        bi.x = b.at(3).num();
        bi.y = b.at(4).num();
        bi.active = true;
        st.balls.push_back(bi);
    }

    const jx::Val& cands = root["cands"];
    for (size_t i = 0; i < cands.size(); i++) {
        const jx::Val& c = cands.at(i);
        if (!c.isArr() || c.size() < 7) continue;
        Cand ci;
        ci.id = c.at(0).str();
        if (c.at(1).isNum()) ci.targetNum = (int)c.at(1).num();
        else ci.targetStr = c.at(1).str();
        ci.pocket = c.at(2).str();
        ci.cut = c.at(3).num();
        ci.power = c.at(4).num(50);
        if (c.at(5).isNum() && c.at(6).isNum()) {
            ci.cueX = c.at(5).num();
            ci.cueY = c.at(6).num();
            ci.hasCue = true;
        }
        st.cands.push_back(ci);
    }

    const jx::Val& sc = root["score"];
    if (sc.isArr()) for (size_t i = 0; i < sc.size(); i++) st.scores.push_back(sc.at(i).num());

    const jx::Val& dev = root["dev"];
    if (dev.isObj()) st.sandboxLeft = (int)dev["sandboxLeft"].num(0);

    const jx::Val& hist = root["sandboxHistory"];
    st.sandboxHist = (int)hist.size();
    const jx::Val& lf = root["lastFeedback"];
    if (lf.isObj()) {
        if (lf["limitReached"].truthy()) st.lastLimit = true;
        const jx::Val& sh = lf["shot"];
        if (sh.isArr() && sh.size() >= 1) st.lastAngle = sh.at(0).num(1e9);
        if (sh.isArr() && sh.size() >= 2) st.lastPower = sh.at(1).num();
        const jx::Val& sim = lf["simulation"];
        if (sim.isObj()) {
            st.lastHasSim = true;
            st.lastTargetPotted = sim["targetPotted"].truthy();
            st.lastCuePotted = sim["cuePotted"].truthy();
            st.lastFoul = sim["foul"].truthy();
        }
    }
    return st;
}

// ============================================================ 辅助
static bool isLegalId(const std::vector<int>& legal, int id) {
    for (size_t i = 0; i < legal.size(); i++) if (legal[i] == id) return true;
    return false;
}

static int potValue(const Rules& r, const World& w, int id) {
    int bi = w.idxOf(id);
    if (bi < 0) return 1;
    const Ball& b = w.bs[bi];
    if (r.eight) return b.num == 8 ? 320 : 20;
    if (r.snk) return 6 + (b.type == 'R' ? 1 : b.num);
    if (r.rot) return 6 + b.num * 6;
    if (r.seq) return (b.num == r.keyNum) ? 320 : 12;
    return 12;
}

// 对一组合法球，评估「下一杆有多好打」
static World worldFrom(const World& base, const std::vector<Ball>& balls) {
    World wa = base;
    wa.bs = balls;
    return wa;
}

static double nextQualityFrom(const World& w2, const std::vector<int>& legal2) {
    int ci = w2.cueIdx();
    if (ci < 0) return -800;
    double cx = w2.bs[ci].x, cy = w2.bs[ci].y;
    double best1 = -1e9, best2 = -1e9;
    for (size_t i = 0; i < legal2.size(); i++) {
        int bi = w2.idxOf(legal2[i]);
        if (bi < 0 || !w2.bs[bi].active) continue;
        for (size_t k = 0; k < w2.pk.size(); k++) {
            Geom g = geomPot(w2, w2.bs[bi], w2.pk[k], cx, cy);
            if (!g.ok) continue;
            double sc = 1100 - g.cutDeg * 8.5 - g.cueDist * 0.18 - g.objDist * 0.3;
            if (sc > best1) { best2 = best1; best1 = sc; }
            else if (sc > best2) { best2 = sc; }
        }
    }
    double q = 0;
    if (best1 > -1e8) q += std::max(0.0, best1);
    if (best2 > -1e8) q += std::max(0.0, best2) * 0.45;

    // 白球安全：别停在袋口/贴库
    double pd = 1e9;
    for (size_t k = 0; k < w2.pk.size(); k++)
        pd = std::min(pd, dist2d(cx, cy, w2.pk[k].x, w2.pk[k].y) - w2.mouth(w2.pk[k]));
    if (pd < w2.R * 1.2) q -= 480;
    else if (pd < w2.R * 3.0) q -= 150;
    double edge = std::min(std::min(cx - w2.tb.x, w2.tb.x + w2.tb.w - cx),
                           std::min(cy - w2.tb.y, w2.tb.y + w2.tb.h - cy));
    if (edge < w2.R * 1.6) q -= 90;
    return q;
}

// 击球后的规则：用于评估下一杆的合法球
static std::vector<int> legalAfter(const std::vector<Ball>& after, const Rules& r) {
    Rules r2 = r;
    if (r.snk) {
        // 近似：红球在打红球/彩球之间切换
        bool redLeft = false;
        for (size_t i = 0; i < after.size(); i++)
            if (after[i].active && after[i].type == 'R') { redLeft = true; break; }
        if (r.snkOn == "red") r2.snkOn = "color";
        else r2.snkOn = redLeft ? "red" : "last-color";
    }
    return legalIds(after, r2);
}

// ============================================================ 出杆方案
struct PotOpt {
    bool ok = false;
    int tid = -1, pidx = -1;
    double angle = 0, power = 0.5;
    double win = 0;         // 角度成功窗口（度）
    double cut = 0, cueDist = 0, objDist = 0;
    double score = -1e9;
    SimOut sim;
};

struct Planner {
    std::chrono::steady_clock::time_point t0;
    double budgetMs = 620;
    bool timeUp(double extra = 0) const {
        double el = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return el > budgetMs - extra;
    }
};

static bool potSuccess(const SimOut& s, int tid, const Rules& r, bool blackLegal) {
    if (!s.cueAlive) return false;
    if (s.first != tid) return false;
    bool hit = false;
    for (size_t i = 0; i < s.potted.size(); i++) if (s.potted[i] == tid) hit = true;
    if (!hit) return false;
    if (r.eight && !blackLegal) {
        for (size_t i = 0; i < s.potted.size(); i++) {
            if (s.potted[i] == tid) continue;
            for (size_t j = 0; j < s.after.size(); j++) {
                if (s.after[j].id == s.potted[i] && s.after[j].num == 8) return false;
            }
        }
    }
    return true;
}

// 进袋的关键：目标球到袋口时必须足够慢，否则触发「快速通过」直接穿袋。
// 用能量反推：目标球到袋口剩 ~40px/s；白球先走 cueDist 再传递速度。
static double potPower(double cueDist, double objDist, double cutDeg) {
    double cut = deg2rad(std::min(cutDeg, 68.0));
    double cc = std::cos(cut);
    if (cc < 0.36) cc = 0.36;
    double vObj = std::sqrt(1600.0 + 940.0 * objDist);
    double vCue = vObj / (0.9725 * cc);
    double vNeed = std::sqrt(vCue * vCue + 2.0 * 470.0 * cueDist);
    return clampd((vNeed - 230.0) / 1270.0, 0.10, 1.0);
}

// 校准入球线：粗扫 + 细扫，取「连续成功段」的中心；最后用完整物理确认一次
static bool calibrate(const World& w, const Ball& t, const Pk& p, double a0,
                      double cutDeg, double cueDist, double objDist,
                      const Rules& r, bool blackLegal, Planner& pl, PotOpt& out) {
    int pidx = (int)(&p - &w.pk[0]);
    double p0 = potPower(cueDist, objDist, cutDeg);
    double pwers[4] = {
        p0,
        clampd(p0 * 0.85, 0.10, 1.0),
        clampd(p0 * 1.18, 0.10, 1.0),
        clampd(p0 * 1.45, 0.10, 1.0)
    };

    auto simOk = [&](double offDeg, double pw) -> bool {
        SimOut s = runShot(w, a0 + deg2rad(offDeg), pw, t.id, 1000);
        return potSuccess(s, t.id, r, blackLegal);
    };

    // 先按 4 档力度在名义角附近找可行力度（最省时间）
    int goodPw = -1;
    for (int pi = 0; pi < 4; pi++) {
        if (pl.timeUp(90)) return false;
        if (simOk(0, pwers[pi]) || simOk(0.25, pwers[pi]) || simOk(-0.25, pwers[pi])) { goodPw = pi; break; }
    }
    if (goodPw < 0) return false;

    double pw = pwers[goodPw];
    // 粗扫：±1.2°，步长 0.3°（窗口可能偏离几何点较远）
    const double cs = 0.2;
    const int cN = 6;
    std::vector<char> cf(2 * cN + 1, 0);
    bool anyOk = false;
    for (int i = -cN; i <= cN; i++) {
        if (pl.timeUp(70)) break;
        cf[i + cN] = simOk(i * cs, pw) ? 1 : 0;
        if (cf[i + cN]) anyOk = true;
    }
    if (!anyOk) return false;

    int bestL = 0, bestR = -1;
    {
        int curL = -1;
        for (int i = 0; i <= 2 * cN; i++) {
            if (cf[i]) { if (curL < 0) curL = i; }
            else {
                if (curL >= 0) { if (bestR < 0 || (i - curL) > (bestR - bestL)) { bestL = curL; bestR = i - 1; } curL = -1; }
            }
        }
        if (curL >= 0) { if (bestR < 0 || (2 * cN + 1 - curL) > (bestR - bestL)) { bestL = curL; bestR = 2 * cN; } }
    }
    if (bestR < 0) return false;

    // 细扫：在成功段中心 ±0.25° 内步长 0.05°
    double centerOff = ((bestL + bestR) * 0.5 - cN) * cs; // 0.2*6=±1.2 粗扫后在中心附近细扫
    double lo = (bestL - cN - 1) * cs, hi = (bestR - cN + 1) * cs;
    const double fs = 0.05;
    std::vector<double> offs;
    for (double o = lo; o <= hi + 1e-9; o += fs) offs.push_back(o);
    std::vector<char> ff(offs.size(), 0);
    int fL = -1, fR = -1, curL = -1;
    for (size_t i = 0; i < offs.size(); i++) {
        if (pl.timeUp(60)) break;
        ff[i] = simOk(offs[i], pw) ? 1 : 0;
    }
    for (size_t i = 0; i < offs.size(); i++) {
        if (ff[i]) { if (curL < 0) curL = (int)i; }
        else {
            if (curL >= 0) { if (fR < 0 || ((int)i - curL) > (fR - fL)) { fL = curL; fR = (int)i - 1; } curL = -1; }
        }
    }
    if (curL >= 0) {
        if (fR < 0 || ((int)offs.size() - curL) > (fR - fL)) { fL = curL; fR = (int)offs.size() - 1; }
    }
    if (fR < 0) return false;
    size_t mid = (size_t)((fL + fR) / 2);
    double ang = a0 + deg2rad(offs[mid]);

    // 完整物理确认（同时拿到白球落点）。同一角度再试两档力度，选走位更好的。
    SimOut full = runShot(w, ang, pw);
    if (!potSuccess(full, t.id, r, blackLegal)) {
        // 退一步：用窗口内其他点再确认
        bool fixed = false;
        for (int k = fL; k <= fR && !fixed; k++) {
            if (pl.timeUp(60)) break;
            double a2 = a0 + deg2rad(offs[k]);
            SimOut f2 = runShot(w, a2, pw);
            if (potSuccess(f2, t.id, r, blackLegal)) { ang = a2; full = f2; fixed = true; }
        }
        if (!fixed) return false;
    }
    double pwBest = pw;
    {
        double qBest = nextQualityFrom(worldFrom(w, full.after), legalAfter(full.after, r));
        for (int k = 0; k < 2; k++) {
            if (pl.timeUp(50)) break;
            double p2 = clampd(pw * (k == 0 ? 1.30 : 0.82), 0.10, 1.0);
            if (std::fabs(p2 - pw) < 0.02) continue;
            SimOut f2 = runShot(w, ang, p2);
            if (!potSuccess(f2, t.id, r, blackLegal)) continue;
            double q2 = nextQualityFrom(worldFrom(w, f2.after), legalAfter(f2.after, r));
            if (q2 > qBest + 120) { qBest = q2; pwBest = p2; full = f2; }
        }
    }

    out.ok = true;
    out.tid = t.id;
    out.pidx = pidx;
    out.angle = ang;
    out.power = pwBest;
    out.win = (fR - fL + 1) * fs;
    out.cut = cutDeg;
    out.cueDist = cueDist;
    out.objDist = objDist;
    out.sim = full;
    return true;
}

// ============================================================ 主决策
static std::string g_out;

// 记录上一次被沙盒否决的角度，避免重复
static double g_badAngle = 1e9;

static bool isBadAngle(double angDeg) {
    if (g_badAngle > 1e8) return false;
    double d = std::fabs(angDeg - g_badAngle);
    if (d > 180) d = 360 - d;
    return d < 0.35;
}

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    Planner pl;
    pl.budgetMs = 260;
    pl.t0 = std::chrono::steady_clock::now();

    St st = parseState(stateJson);

    // 沙盒复核反馈：上一杆被否决就把这个角度拉黑，避免重复同一杆
    g_badAngle = 1e9;
    if (st.sandboxHist > 0 && st.lastHasSim) {
        if (!st.lastTargetPotted || st.lastFoul || st.lastCuePotted) g_badAngle = st.lastAngle;
    }

    Rules r;
    if (st.game.find("\xE5\x85\xAB\xE7\x90\x83") != std::string::npos) {   // “八球”
        r.eight = true;
        r.open = st.open;
        if (st.groupStr.find("\xE5\x85\xA8") != std::string::npos) r.group = 0;       // “全”
        else if (st.groupStr.find("\xE8\x8A\xB1") != std::string::npos) r.group = 1; // “花”
    } else if (st.game.find("\xE6\x96\xAF\xE8\xAF\xBA\xE5\x85\x8B") != std::string::npos) { // “斯诺克”
        r.snk = true;
        r.snkOn = st.target.empty() ? "red" : st.target;
        if (r.snkOn.empty()) r.snkOn = "red";
    } else if (st.game.find("\xE8\xBD\xAE\xE8\xBD\xAC") != std::string::npos) {   // “轮转”
        r.rot = true;
    } else {
        r.seq = true;
        if (st.game.find("\xE4\xB8\x89\xE7\x90\x83") != std::string::npos) r.keyNum = 3;        // “三球”
        else if (st.game.find("\xE5\x85\xAD\xE7\x90\x83") != std::string::npos) r.keyNum = 6;   // “六球”
        else if (st.game.find("\xE5\x8D\x81\xE7\x90\x83") != std::string::npos) r.keyNum = 10;  // “十球”
        else if (st.game.find("\xE4\xB9\x9D\xE7\x90\x83") != std::string::npos) r.keyNum = 9;   // “九球”
        else if (st.game.empty()) { r.seq = false; r.unknown = true; }
    }
    if (r.snk && st.target.empty()) r.snkOn = "red";

    // 构造物理世界
    World w;
    w.R = st.R;
    w.ph = st.ph;
    w.tb = st.tb;
    w.pk = st.pk;
    w.bs = st.balls;
    if (st.hasCue) {
        bool found = false;
        for (size_t i = 0; i < w.bs.size(); i++) if (w.bs[i].id == 0) {
            w.bs[i].x = st.cueX; w.bs[i].y = st.cueY; w.bs[i].active = true;
            w.bs[i].vx = w.bs[i].vy = 0;
            found = true;
        }
        if (!found) {
            Ball cb; cb.id = 0; cb.num = 0; cb.type = 'Q';
            cb.x = st.cueX; cb.y = st.cueY; cb.active = true;
            w.bs.push_back(cb);
        }
    }

    // ---------------- 自由球：只返回白球摆位 ----------------
    if ((st.inHand || !st.hasCue) && w.cueIdx() < 0) {
        std::vector<int> legal = legalIds(w.bs, r);
        if (legal.empty()) {
            for (size_t i = 0; i < w.bs.size(); i++)
                if (w.bs[i].active && w.bs[i].id != 0) legal.push_back(w.bs[i].id);
        }

        // 有效性（比引擎的判定更保守）
        auto validPos = [&](double x, double y) -> bool {
            double R = w.R;
            if (x < w.tb.x + R + 3 || x > w.tb.x + w.tb.w - R - 3) return false;
            if (y < w.tb.y + R + 3 || y > w.tb.y + w.tb.h - R - 3) return false;
            for (size_t i = 0; i < w.bs.size(); i++) {
                if (!w.bs[i].active || w.bs[i].id == 0) continue;
                if (dist2d(w.bs[i].x, w.bs[i].y, x, y) < 2 * R + 3) return false;
            }
            for (size_t i = 0; i < w.pk.size(); i++) {
                if (dist2d(w.pk[i].x, w.pk[i].y, x, y) < w.mouth(w.pk[i]) + R + 3) return false;
            }
            return true;
        };

        struct Place { double x, y, heur; int tid; int pidx; };
        std::vector<Place> places;

        // 先用引擎给的候选摆位（通常几何合理）
        for (size_t i = 0; i < st.cands.size(); i++) {
            if (!st.cands[i].hasCue) continue;
            if (!validPos(st.cands[i].cueX, st.cands[i].cueY)) continue;
            places.push_back({ st.cands[i].cueX, st.cands[i].cueY, 3000 - (double)i * 3, -1, -1 });
        }

        // 再自己按目标球-袋口连线摆位
        for (size_t i = 0; i < legal.size(); i++) {
            int bi = w.idxOf(legal[i]);
            if (bi < 0) continue;
            const Ball& t = w.bs[bi];
            for (size_t k = 0; k < w.pk.size(); k++) {
                const Pk& p = w.pk[k];
                double ox = p.x - t.x, oy = p.y - t.y;
                double ol = std::sqrt(ox * ox + oy * oy);
                if (ol < 1e-6) continue;
                ox /= ol; oy /= ol;
                double gx = t.x - ox * 2 * w.R, gy = t.y - oy * 2 * w.R;
                for (double back = 60; back <= 270; back += 35) {
                    for (int ri = -2; ri <= 2; ri++) {
                        double rot = ri * 0.20;
                        double dx = ox * std::cos(rot) - oy * std::sin(rot);
                        double dy = ox * std::sin(rot) + oy * std::cos(rot);
                        double x = gx - dx * back, y = gy - dy * back;
                        if (!validPos(x, y)) continue;
                        Geom g = geomPot(w, t, p, x, y);
                        if (!g.ok) continue;
                        double heur = 1100 - g.cutDeg * 9.0 - ol * 0.3 - back * 0.05;
                        places.push_back({ x, y, heur, t.id, (int)k });
                    }
                }
            }
        }

        std::sort(places.begin(), places.end(), [](const Place& a, const Place& b) { return a.heur > b.heur; });

        // 去重后逐个用物理验证
        std::vector<Place> uniq;
        for (size_t i = 0; i < places.size() && uniq.size() < 7; i++) {
            bool dup = false;
            for (size_t j = 0; j < uniq.size(); j++)
                if (dist2d(uniq[j].x, uniq[j].y, places[i].x, places[i].y) < w.R * 2.0) { dup = true; break; }
            if (!dup) uniq.push_back(places[i]);
        }

        pl.budgetMs = 380;
        double bestX = 0, bestY = 0, bestScore = -1e18;
        bool haveBest = false;
        for (size_t i = 0; i < uniq.size(); i++) {
            if (pl.timeUp(60)) break;
            World w2 = w;
            Ball cb; cb.id = 0; cb.num = 0; cb.type = 'Q';
            cb.x = uniq[i].x; cb.y = uniq[i].y; cb.active = true;
            w2.bs.push_back(cb);
            std::vector<int> legal2 = legalIds(w2.bs, r);

            int evalTid[3];
            int evalPidx[3];
            int evalN = 0;
            if (uniq[i].tid >= 0 && isLegalId(legal2, uniq[i].tid)) {
                evalTid[0] = uniq[i].tid;
                evalPidx[0] = uniq[i].pidx < 0 ? 0 : uniq[i].pidx;
                evalN = 1;
            } else {
                for (size_t ti = 0; ti < legal2.size() && evalN < 2; ti++) {
                    int bi = w2.idxOf(legal2[ti]);
                    if (bi < 0) continue;
                    int bp = -1; double bh = -1e18;
                    for (size_t k = 0; k < w2.pk.size(); k++) {
                        Geom g = geomPot(w2, w2.bs[bi], w2.pk[k], uniq[i].x, uniq[i].y);
                        if (!g.ok) continue;
                        double hh = 1100 - g.cutDeg * 9.0 - g.objDist * 0.3 - g.cueDist * 0.15;
                        if (hh > bh) { bh = hh; bp = (int)k; }
                    }
                    if (bp >= 0) { evalTid[evalN] = legal2[ti]; evalPidx[evalN] = bp; evalN++; }
                }
            }

            for (int e = 0; e < evalN; e++) {
                if (pl.timeUp(60)) break;
                int bi = w2.idxOf(evalTid[e]);
                if (bi < 0) continue;
                Geom g = geomPot(w2, w2.bs[bi], w2.pk[evalPidx[e]], uniq[i].x, uniq[i].y);
                if (!g.ok) continue;
                PotOpt o;
                bool blackLegal = isLegalId(legal2, w2.bs[bi].id);
                if (!calibrate(w2, w2.bs[bi], w2.pk[evalPidx[e]], g.ang, g.cutDeg, g.cueDist, g.objDist, r, blackLegal, pl, o)) continue;
                std::vector<int> legalNext = legalAfter(o.sim.after, r);
                double q = nextQualityFrom(worldFrom(w2, o.sim.after), legalNext);
                double sc = o.win * 130 + q * 0.35 + potValue(r, w, o.tid) + uniq[i].heur * 0.05;
                if (sc > bestScore) { bestScore = sc; bestX = uniq[i].x; bestY = uniq[i].y; haveBest = true; }
            }
        }

        if (!haveBest) {
            // 兜底：挑一个离所有球最远的合法点
            for (size_t i = 0; i < uniq.size(); i++) {
                if (uniq[i].heur > bestScore) { bestScore = uniq[i].heur; bestX = uniq[i].x; bestY = uniq[i].y; haveBest = true; }
            }
        }
        if (!haveBest) {
            double step = w.R * 2.2;
            for (double y = w.tb.y + w.R * 2; y < w.tb.y + w.tb.h - w.R; y += step) {
                for (double x = w.tb.x + w.R * 2; x < w.tb.x + w.tb.w - w.R; x += step) {
                    if (validPos(x, y)) { bestX = x; bestY = y; haveBest = true; break; }
                }
                if (haveBest) break;
            }
        }
        if (!haveBest) { bestX = w.tb.x + w.tb.w * 0.25; bestY = w.tb.y + w.tb.h * 0.5; }

        char buf[160];
        std::snprintf(buf, sizeof buf, "{\"cue\":[%.1f,%.1f],\"reason\":\"freeball\"}", bestX, bestY);
        g_out = buf;
        return g_out.c_str();
    }

    // ---------------- 正常出杆 ----------------
    int ci = w.cueIdx();
    if (ci < 0) {
        // 没有白球又不在自由球：交给引擎自己兜底
        g_out = "{\"angle\":0,\"power\":40,\"reason\":\"no-cue\"}";
        return g_out.c_str();
    }

    std::vector<int> legal = legalIds(w.bs, r);
    if (legal.empty()) {
        // 没有合法目标：随便找颗球碰一下
        double bd = 1e18, ang = 0;
        for (size_t i = 0; i < w.bs.size(); i++) {
            if (w.bs[i].id == 0 || !w.bs[i].active) continue;
            double d = dist2d(w.bs[i].x, w.bs[i].y, w.bs[ci].x, w.bs[ci].y);
            if (d < bd) { bd = d; ang = std::atan2(w.bs[i].y - w.bs[ci].y, w.bs[i].x - w.bs[ci].x); }
        }
        char buf[160];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":45,\"reason\":\"no-legal\"}", rad2deg(ang));
        g_out = buf;
        return g_out.c_str();
    }

    // ---------------- 开球 ----------------
    if (st.brk) {
        // 目标：球堆的顶点球（斯诺克必须打红球，不能打靠近底库的彩球）
        int apex = -1;
        double bestScoreA = -1e18;
        for (size_t i = 0; i < w.bs.size(); i++) {
            if (w.bs[i].id == 0 || !w.bs[i].active) continue;
            int neigh = 0;
            for (size_t j = 0; j < w.bs.size(); j++) {
                if (j == i || !w.bs[j].active || w.bs[j].id == 0) continue;
                if (dist2d(w.bs[i].x, w.bs[i].y, w.bs[j].x, w.bs[j].y) < 3.2 * w.R) neigh++;
            }
            double d = dist2d(w.bs[i].x, w.bs[i].y, w.bs[ci].x, w.bs[ci].y);
            double sc = neigh * 1000.0 - d;
            if (sc > bestScoreA) { bestScoreA = sc; apex = (int)i; }
        }
        double bestSc = -1e18, bestAng = 0, bestPw = 0.95;
        if (apex >= 0) {
            double a0 = std::atan2(w.bs[apex].y - w.bs[ci].y, w.bs[apex].x - w.bs[ci].x);
            const double offs[5] = { 0, -0.012, 0.012, -0.026, 0.026 };
            const double pwA[2] = { r.snk ? 0.52 : 0.92, r.snk ? 0.62 : 1.0 };
            for (int oi = 0; oi < 5; oi++) {
                for (int pwi = 0; pwi < 2; pwi++) {
                    if (pl.timeUp(120)) break;
                    double a = a0 + offs[oi];
                    SimOut s = runShot(w, a, pwA[pwi]);
                    if (!s.cueAlive) continue;
                    double sc = 0;
                    // 打散程度 & 制造威胁
                    for (size_t i = 0; i < s.after.size(); i++) {
                        if (!s.after[i].active || s.after[i].id == 0) continue;
                        double pd = 1e9;
                        for (size_t k = 0; k < w.pk.size(); k++)
                            pd = std::min(pd, dist2d(s.after[i].x, s.after[i].y, w.pk[k].x, w.pk[k].y));
                        if (pd < w.mouth(w.pk[0]) * 2.2) sc += 12;
                        sc -= pd * 0.01;
                    }
                    // 白球别进袋口、别停死在库边
                    double cpd = 1e9;
                    for (size_t k = 0; k < w.pk.size(); k++)
                        cpd = std::min(cpd, dist2d(s.cueX, s.cueY, w.pk[k].x, w.pk[k].y));
                    if (cpd < w.mouth(w.pk[0]) * 2.0) sc -= 200;
                    bool potted8 = false;
                    for (size_t i = 0; i < s.potted.size(); i++) {
                        int bi = w.idxOf(s.potted[i]);
                        if (bi >= 0 && w.bs[bi].num == 8) potted8 = true;
                    }
                    if (r.eight && potted8) sc -= 5;   // 开球黑八回摆，问题不大
                    if (sc > bestSc) { bestSc = sc; bestAng = a; bestPw = pwA[pwi]; }
                }
            }
        }
        char buf[160];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"break\"}",
                      rad2deg(bestAng), bestPw * 100);
        g_out = buf;
        return g_out.c_str();
    }

    // ---------------- 主动进攻：枚举入球线并校准 ----------------
    bool blackLegal = false;
    for (size_t i = 0; i < legal.size(); i++) {
        int bi = w.idxOf(legal[i]);
        if (bi >= 0 && w.bs[bi].num == 8) blackLegal = true;
    }

    struct Aim { int tid; int pidx; double ang, cut, cd, od, heur; };
    std::vector<Aim> aims;
    for (size_t i = 0; i < legal.size(); i++) {
        int bi = w.idxOf(legal[i]);
        if (bi < 0 || !w.bs[bi].active) continue;
        for (size_t k = 0; k < w.pk.size(); k++) {
            Geom g = geomPot(w, w.bs[bi], w.pk[k], w.bs[ci].x, w.bs[ci].y);
            if (!g.ok) continue;
            double heur = 1100 - g.cutDeg * 8.0 - g.cueDist * 0.16 - g.objDist * 0.28;
            if (r.eight && w.bs[bi].num == 8 && blackLegal) heur += 150;
            aims.push_back({ legal[i], (int)k, g.ang, g.cutDeg, g.cueDist, g.objDist, heur });
        }
    }
    std::sort(aims.begin(), aims.end(), [](const Aim& a, const Aim& b) { return a.heur > b.heur; });

    std::vector<PotOpt> opts;
    int tried = 0;
    for (size_t i = 0; i < aims.size(); i++) {
        if (pl.timeUp(150)) break;
        if (tried >= 6) break;
        int bi = w.idxOf(aims[i].tid);
        if (bi < 0) continue;
        PotOpt o;
        tried++;
        if (!calibrate(w, w.bs[bi], w.pk[aims[i].pidx], aims[i].ang, aims[i].cut, aims[i].cd, aims[i].od,
                        r, blackLegal, pl, o)) continue;
        if (o.win <= 0) continue;
        std::vector<int> legalNext = legalAfter(o.sim.after, r);
        double q = nextQualityFrom(worldFrom(w, o.sim.after), legalNext);
        // 一杆多进：轮转按分数、九球/斯诺克多进球也能续杆
        double extra = 0;
        for (size_t q2 = 0; q2 < o.sim.potted.size(); q2++) {
            int pid = o.sim.potted[q2];
            if (pid == o.tid) continue;
            int pbi = w.idxOf(pid);
            if (pbi < 0) continue;
            const Ball& pb = w.bs[pbi];
            if (r.rot) extra += pb.num * 1.5;
            else if (r.snk) extra += 14 + pb.num;
            else if (r.eight) { if (r.group >= 0 && groupOfNum(pb.num) == r.group) extra += 30; }
            else extra += 22;
        }
        o.score = o.win * 150.0 + q * 0.35 + potValue(r, w, o.tid) + extra - o.cut * 0.35;
        opts.push_back(o);
        if (o.win >= 0.55 && o.cut < 35 && opts.size() >= 2) break;
    }

    PotOpt best;
    for (size_t i = 0; i < opts.size(); i++) if (opts[i].score > best.score) best = opts[i];

    // ---------------- 防守：没把握进球时做安全球 ----------------
    bool goPot = best.ok && best.win >= 0.10;
    if (best.ok && best.win >= 0.05) {
        // 窗口很窄但目标价值高（黑八/关键球）也值得打
        if (potValue(r, w, best.tid) >= 300) goPot = true;
    }

    if (goPot && best.ok) {
        double angDeg = rad2deg(best.angle);
        if (isBadAngle(angDeg)) goPot = false;
    }

    if (goPot && best.ok) {
        // 沙盒一次复核（只在窗口偏窄、且本杆还没用过沙盒时）
        bool wantTry = (best.win < 0.40) && st.sandboxHist == 0 && st.sandboxLeft > 0 && !st.lastLimit;
        char buf[224];
        if (wantTry)
            std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"try\":true,\"reason\":\"pot-verify\"}",
                          rad2deg(best.angle), best.power * 100);
        else
            std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"pot\"}",
                          rad2deg(best.angle), best.power * 100);
        g_out = buf;
        return g_out.c_str();
    }

    // 安全球：碰合法球，尽量把白球和目标球都留得难打
    struct Safe { double ang, pw, sc; bool ok; };
    Safe bs; bs.ok = false; bs.sc = -1e18; bs.ang = 0; bs.pw = 0.4;

    int considered = 0;
    for (size_t i = 0; i < legal.size() && considered < 2; i++) {
        int bi = w.idxOf(legal[i]);
        if (bi < 0 || !w.bs[bi].active) continue;
        considered++;
        const Ball& t = w.bs[bi];
        double dx = t.x - w.bs[ci].x, dy = t.y - w.bs[ci].y;
        double dl = std::sqrt(dx * dx + dy * dy);
        if (dl < 1e-6) continue;
        double px = -dy / dl, py = dx / dl;
        const double latK[7] = { 0.0, 0.5, -0.5, 1.0, -1.0, 1.45, -1.45 };
        const double pws[3] = { 0.28, 0.42, 0.58 };
        for (int li = 0; li < 7; li++) {
            for (int pi2 = 0; pi2 < 3; pi2++) {
                if (pl.timeUp(90)) break;
                double tx = t.x + px * latK[li] * w.R;
                double ty = t.y + py * latK[li] * w.R;
                double a = std::atan2(ty - w.bs[ci].y, tx - w.bs[ci].x);
                SimOut s = runShot(w, a, pws[pi2]);
                if (!s.cueAlive) continue;
                if (!isLegalId(legal, s.first)) continue;
                // 八球：别把黑八撞进袋，那是直接判负
                bool blackDropped = false;
                for (size_t q = 0; q < s.after.size(); q++)
                    if (!s.after[q].active && s.after[q].num == 8 && s.after[q].id != 0) blackDropped = true;
                if (r.eight && !blackLegal && blackDropped) continue;
                // 对手下一杆有多好打
                Rules rOpp = r;
                if (r.eight && r.group >= 0) { rOpp.group = 1 - r.group; rOpp.open = false; }
                std::vector<int> legalOpp = legalIds(s.after, rOpp);
                double oppQ = nextQualityFrom(worldFrom(w, s.after), legalOpp);
                double sc = 950 - oppQ * 0.90;
                // 对手完全没有球路 = 斯诺克，价值很高
                if (oppQ < 1.0) sc += 700;
                // 白球别贴库、别在袋口
                double cpd = 1e9;
                for (size_t k = 0; k < w.pk.size(); k++)
                    cpd = std::min(cpd, dist2d(s.cueX, s.cueY, w.pk[k].x, w.pk[k].y));
                if (cpd < w.mouth(w.pk[0]) * 2.0) sc -= 400;
                double edge = std::min(std::min(s.cueX - w.tb.x, w.tb.x + w.tb.w - s.cueX),
                                       std::min(s.cueY - w.tb.y, w.tb.y + w.tb.h - s.cueY));
                if (edge < w.R * 1.6) sc -= 80;
                if (sc > bs.sc) { bs.sc = sc; bs.ang = a; bs.pw = pws[pi2]; bs.ok = true; }
            }
        }
    }

    if (bs.ok) {
        char buf[192];
        std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"safety\"}",
                      rad2deg(bs.ang), bs.pw * 100);
        g_out = buf;
        return g_out.c_str();
    }

    // 最后兜底：从引擎候选里挑一个能进的（仍用自家物理复核）
    for (size_t i = 0; i < st.cands.size(); i++) {
        const Cand& c = st.cands[i];
        if (c.pocket == "-" || c.targetNum < 0) continue;
        int tid = -1;
        for (size_t j = 0; j < w.bs.size(); j++)
            if (w.bs[j].active && w.bs[j].num == c.targetNum && w.bs[j].id != 0) { tid = w.bs[j].id; break; }
        if (tid < 0) continue;
        int bi = w.idxOf(tid);
        int pidx = -1;
        for (size_t k = 0; k < w.pk.size(); k++)
            if (!c.pocket.empty() && w.pk[k].name == c.pocket) { pidx = (int)k; break; }
        if (pidx < 0) pidx = 0;
        PotOpt o;
        double a0 = std::atan2(w.bs[bi].y - w.bs[ci].y, w.bs[bi].x - w.bs[ci].x);
        if (calibrate(w, w.bs[bi], w.pk[pidx], a0, c.cut, 0, 0, r, blackLegal, pl, o) && o.ok) {
            char buf[192];
            std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":%.0f,\"reason\":\"cand-fallback\"}",
                          rad2deg(o.angle), o.power * 100);
            g_out = buf;
            return g_out.c_str();
        }
    }

    if (!st.cands.empty()) {
        char buf[128];
        std::snprintf(buf, sizeof buf, "{\"id\":\"%s\"}", st.cands[0].id.c_str());
        g_out = buf;
        return g_out.c_str();
    }

    double ang = 0;
    if (!legal.empty()) {
        int li = w.idxOf(legal[0]);
        if (li >= 0) ang = std::atan2(w.bs[li].y - w.bs[ci].y, w.bs[li].x - w.bs[ci].x);
    }
    char buf[128];
    std::snprintf(buf, sizeof buf, "{\"angle\":%.2f,\"power\":50}", rad2deg(ang));
    g_out = buf;
    return g_out.c_str();
}



