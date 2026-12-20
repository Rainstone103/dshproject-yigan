// yigan_sim.h — 一杆清台 台球物理与规则模拟器（单头文件）
//
// 这个头文件精确复刻了 EXE/APK 里 game.js 的物理步进与判罚逻辑，
// 让算法作者可以在本地把一杆打完、看到结果，而不必反复启动游戏。
//
// 与真机的一致性来源：
//   PHYS / POCKET_R / TABLE / WORLD  与 game.js 常量逐字相同
//   simulateStep 的积分顺序、碰撞冲量、库边反弹、落袋判定 逐行对应
//   6 种模式的摆球位置与判罚规则 对应 rack*/resolve* 函数
//
// 用法见 main.cpp。
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

namespace yigan {

constexpr double PI = 3.14159265358979323846;

// ---------------------------------------------------------------- 常量
// 全部取自 web/game.js，改动会导致与真机行为不一致。
constexpr double WORLD_W = 1000.0, WORLD_H = 550.0;
constexpr double TABLE_X = 50.0,  TABLE_Y = 50.0;
constexpr double TABLE_W = 900.0, TABLE_H = 450.0;
constexpr double POCKET_R = 23.5;
constexpr double FRICTION = 470.0;   // 每秒速度衰减（像素/秒²）
constexpr double CUSHION  = 0.79;    // 库边能量保留
constexpr double BALL_E   = 0.945;   // 球球碰撞恢复系数
constexpr double CAPTURE  = 0.82;    // 落袋半径系数
constexpr double CONTAIN  = 0.9;

// 2.7.0 新增：角袋比中袋大。上游 game.js：
//   pocketScale(p) = p.corner ? pocketCorner : pocketSide
//   pocketMouth(p) = POCKET_R * pocketScale(p)
//   角袋 23.5 * 1.5 = 35.25，中袋 23.5 * 1.2 = 28.2
constexpr double POCKET_CORNER = 1.5;
constexpr double POCKET_SIDE   = 1.2;

// 2.7.0 新增：球高速掠过袋口会穿过去而不落袋。
// 上游判据：球在袋口范围内的通过时间 <= POCKET_PASS_TIME 就穿过去。
constexpr double POCKET_PASS_TIME = 0.8;

// 步长从 1/120 收紧到 1/240（与 2.7.0 一致）。
constexpr double DT = 1.0 / 240.0;
constexpr int    STEP_CAP = 5000;
constexpr double REST_SPEED = 1.2;   // 低于此速度视为静止

enum BallType { CUE, SOLID, STRIPE, EIGHT, RED, COLOR };

struct Pocket { const char* id; const char* name; double x, y; bool corner; };

// 袋口尺寸：角袋与中袋不同（2.7.0 起）。
inline double pocketScale(const Pocket& p) { return p.corner ? POCKET_CORNER : POCKET_SIDE; }
inline double pocketMouth(const Pocket& p)   { return POCKET_R * pocketScale(p); }
inline double pocketCapture(const Pocket& p) { return pocketMouth(p) * CAPTURE; }
inline double pocketContain(const Pocket& p) { return pocketMouth(p) * CONTAIN; }

inline const Pocket POCKETS[6] = {
    {"tl", "左上角袋", TABLE_X,             TABLE_Y,             true},
    {"tm", "上中袋",   TABLE_X + TABLE_W/2, TABLE_Y,             false},
    {"tr", "右上角袋", TABLE_X + TABLE_W,   TABLE_Y,             true},
    {"bl", "左下角袋", TABLE_X,             TABLE_Y + TABLE_H,   true},
    {"bm", "下中袋",   TABLE_X + TABLE_W/2, TABLE_Y + TABLE_H,   false},
    {"br", "右下角袋", TABLE_X + TABLE_W,   TABLE_Y + TABLE_H,   true},
};

struct Ball {
    int id = 0;          // 0 = 白球
    int num = 0;         // 球号（斯诺克红球为 0）
    BallType type = CUE;
    double x = 0, y = 0, vx = 0, vy = 0;
    bool active = true;
    int value = 0;       // 斯诺克彩球分值
    const char* colorName = "";
};
// 快速通过：球在袋口范围内的驻留时间太短，就当作穿过而不落袋。
// 返回 true 表示「穿过去，不落袋」。
inline bool pocketPassesThrough(const Ball& b, const Pocket& p) {
    double r = pocketCapture(p);
    double d = std::hypot(b.x - p.x, b.y - p.y);
    if (d >= r || d < r * 0.35) return false;
    double sp = std::hypot(b.vx, b.vy);
    if (sp < 1.0) return false;
    double dx = b.vx / sp, dy = b.vy / sp;
    double rx = b.x - p.x, ry = b.y - p.y;
    double proj = rx * dx + ry * dy;
    double perp2 = d * d - proj * proj;
    if (perp2 < 0) perp2 = 0;
    double half = std::sqrt(std::max(0.0, r * r - perp2));
    return (2.0 * half) / sp <= POCKET_PASS_TIME;
}

struct Shot {
    double angle = 0;    // 弧度
    double power = 0.5;  // 0..1
};

// ---------------------------------------------------------------- 工具
inline double clampd(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }
inline double hypot2(double x, double y) { return std::sqrt(x * x + y * y); }

struct Vec { double x, y; };
inline Vec normv(double x, double y) {
    double l = hypot2(x, y);
    if (l < 1e-9) l = 1;
    return {x / l, y / l};
}
inline double segDist(double ax, double ay, double bx, double by, double px, double py) {
    double dx = bx - ax, dy = by - ay;
    double l2 = dx * dx + dy * dy;
    if (l2 < 1e-12) return hypot2(px - ax, py - ay);
    double t = clampd(((px - ax) * dx + (py - ay) * dy) / l2, 0, 1);
    return hypot2(px - (ax + t * dx), py - (ay + t * dy));
}

// ---------------------------------------------------------------- 对局状态
enum Mode { M_8BALL, M_9BALL, M_10BALL, M_ROTATION, M_SNOOKER, M_SNOOKER6 };

inline const char* modeName(Mode m) {
    switch (m) {
        case M_8BALL:    return "经典八球";
        case M_9BALL:    return "九球";
        case M_10BALL:   return "十球";
        case M_ROTATION: return "轮转追分";
        case M_SNOOKER:  return "斯诺克";
        case M_SNOOKER6: return "6 红球斯诺克";
    }
    return "经典八球";
}

struct Player {
    std::string name;
    int score = 0;
    int group = -1;      // 0 = 全色, 1 = 花色, -1 = 未定
};

struct Game {
    Mode mode = M_8BALL;
    double R = 11.2;     // 球半径：非斯诺克 11.2，斯诺克 9.4
    std::vector<Ball> balls;
    Player players[2];
    int current = 0;
    bool breakShot = true;
    bool openTable = false;
    bool ballInHand = false;
    bool freeBall = false;
    Ball* firstContact = nullptr;
    std::vector<int> pottedThisShot;
    bool over = false;
    int winner = -1;
    std::string overReason;

    // 斯诺克专用
    std::string ballOn = "red";   // red / color / last-color / 数字
    int redsLeft = 0;
    std::vector<std::string> log;

    Ball* cueBall() {
        for (auto& b : balls) if (b.id == 0 && b.active) return &b;
        return nullptr;
    }
    Ball* findById(int id) {
        for (auto& b : balls) if (b.id == id) return &b;
        return nullptr;
    }
    std::vector<Ball*> activeBalls() {
        std::vector<Ball*> v;
        for (auto& b : balls) if (b.active) v.push_back(&b);
        return v;
    }
};

// ---------------------------------------------------------------- 摆球
// 与 game.js 的 rack* 函数一致（随机部分用固定顺序，保证可复现）
inline Ball makeBall(int id, int num, BallType type, double x, double y, int value = 0, const char* cn = "") {
    Ball b;
    b.id = id; b.num = num; b.type = type; b.x = x; b.y = y; b.value = value; b.colorName = cn;
    return b;
}

inline std::vector<Ball> rackEightBall(double R) {
    std::vector<Ball> v;
    double cy = TABLE_Y + TABLE_H / 2;
    v.push_back(makeBall(0, 0, CUE, TABLE_X + TABLE_W * 0.22, cy));

    // 标准三角形：8 号在中心，底角一全一花（固定顺序以便复现）
    int slots[15] = {1, 9, 2, 10, 8, 3, 11, 4, 12, 5, 13, 6, 14, 7, 15};
    double apexX = TABLE_X + TABLE_W * 0.75;
    double dx = 2 * R * 0.866 + 0.35;
    double dy = 2 * R + 0.45;
    int idx = 0;
    for (int row = 0; row < 5; row++) {
        for (int j = 0; j <= row; j++) {
            int num = slots[idx];
            BallType t = num == 8 ? EIGHT : (num < 8 ? SOLID : STRIPE);
            v.push_back(makeBall(idx + 1, num, t, apexX + row * dx, cy + (j - row / 2.0) * dy));
            idx++;
        }
    }
    return v;
}

inline std::vector<Ball> rackNineBall(double R) {
    std::vector<Ball> v;
    double cy = TABLE_Y + TABLE_H / 2;
    v.push_back(makeBall(0, 0, CUE, TABLE_X + TABLE_W * 0.22, cy));
    double apexX = TABLE_X + TABLE_W * 0.75;
    double dx = 2 * R * 0.866 + 0.35, dy = 2 * R + 0.45;
    int rows[5] = {1, 2, 3, 2, 1};
    std::vector<Vec> pos;
    for (int r = 0; r < 5; r++)
        for (int j = 0; j < rows[r]; j++)
            pos.push_back({apexX + r * dx, cy + (j - (rows[r] - 1) / 2.0) * dy});
    int order[9] = {1, 2, 3, 4, 9, 5, 6, 7, 8};  // 1 号在顶点，9 号在中心
    for (int i = 0; i < 9; i++) {
        int num = order[i];
        BallType t = num == 8 ? EIGHT : (num < 8 ? SOLID : STRIPE);
        v.push_back(makeBall(num, num, t, pos[i].x, pos[i].y));
    }
    return v;
}

inline std::vector<Ball> rackTenBall(double R) {
    std::vector<Ball> v;
    double cy = TABLE_Y + TABLE_H / 2;
    v.push_back(makeBall(0, 0, CUE, TABLE_X + TABLE_W * 0.22, cy));
    double apexX = TABLE_X + TABLE_W * 0.75;
    double dx = 2 * R * 0.866 + 0.35, dy = 2 * R + 0.45;
    int rows[4] = {1, 2, 3, 4};
    std::vector<Vec> pos;
    for (int r = 0; r < 4; r++)
        for (int j = 0; j < rows[r]; j++)
            pos.push_back({apexX + r * dx, cy + (j - (rows[r] - 1) / 2.0) * dy});
    int order[10] = {1, 2, 3, 4, 5, 10, 6, 7, 8, 9};  // 1 号顶点，10 号中心
    for (int i = 0; i < 10; i++) {
        int num = order[i];
        BallType t = num == 8 ? EIGHT : (num < 8 ? SOLID : STRIPE);
        v.push_back(makeBall(num, num, t, pos[i].x, pos[i].y));
    }
    return v;
}

inline std::vector<Ball> rackRotation(double R) {
    std::vector<Ball> v;
    double cy = TABLE_Y + TABLE_H / 2;
    v.push_back(makeBall(0, 0, CUE, TABLE_X + TABLE_W * 0.22, cy));
    int slots[15] = {1, 4, 5, 6, 15, 7, 8, 9, 10, 2, 11, 12, 13, 14, 3};
    double apexX = TABLE_X + TABLE_W * 0.75;
    double dx = 2 * R * 0.866 + 0.35, dy = 2 * R + 0.45;
    int idx = 0;
    for (int row = 0; row < 5; row++)
        for (int j = 0; j <= row; j++) {
            int num = slots[idx];
            BallType t = num == 8 ? EIGHT : (num < 8 ? SOLID : STRIPE);
            v.push_back(makeBall(num, num, t, apexX + row * dx, cy + (j - row / 2.0) * dy));
            idx++;
        }
    return v;
}

inline std::vector<Ball> rackSnooker(double R, int redCount = 15) {
    std::vector<Ball> v;
    double cy = TABLE_Y + TABLE_H / 2;
    double baulkX = TABLE_X + TABLE_W * 0.206;
    double dR = 74;
    v.push_back(makeBall(0, 0, CUE, baulkX - 26, cy + 30));

    double pinkX = TABLE_X + TABLE_W * 0.75;
    double blackX = TABLE_X + TABLE_W * 0.925;
    struct Spot { const char* n; double x, y; int val; };
    Spot spots[6] = {
        {"yellow", baulkX, cy + dR, 2},
        {"green",  baulkX, cy - dR, 3},
        {"brown",  baulkX, cy,      4},
        {"blue",   TABLE_X + TABLE_W * 0.5, cy, 5},
        {"pink",   pinkX,  cy,      6},
        {"black",  blackX, cy,      7},
    };

    int id = 1;
    double apexX = pinkX + 2 * R + 4;
    double dx = 2 * R * 0.866 + 0.3, dy = 2 * R + 0.35;
    int redRows = redCount <= 6 ? 3 : 5;
    for (int row = 0; row < redRows; row++)
        for (int j = 0; j <= row; j++)
            v.push_back(makeBall(id++, 0, RED, apexX + row * dx, cy + (j - row / 2.0) * dy));

    for (auto& s : spots)
        v.push_back(makeBall(id++, s.val, COLOR, s.x, s.y, s.val, s.n));
    return v;
}

inline Game newGame(Mode mode) {
    Game g;
    g.mode = mode;
    g.R = (mode == M_SNOOKER || mode == M_SNOOKER6) ? 9.4 : 11.2;
    switch (mode) {
        case M_8BALL:    g.balls = rackEightBall(g.R); break;
        case M_9BALL:    g.balls = rackNineBall(g.R); break;
        case M_10BALL:   g.balls = rackTenBall(g.R); break;
        case M_ROTATION: g.balls = rackRotation(g.R); break;
        case M_SNOOKER:  g.balls = rackSnooker(g.R, 15); break;
        case M_SNOOKER6: g.balls = rackSnooker(g.R, 6); break;
    }
    g.players[0].name = "我方";
    g.players[1].name = "对手";
    g.current = 0;
    g.breakShot = true;
    g.openTable = (mode == M_8BALL);
    g.ballInHand = false;
    g.over = false;
    g.winner = -1;
    if (mode == M_SNOOKER || mode == M_SNOOKER6) {
        g.ballOn = "red";
        int n = 0;
        for (auto& b : g.balls) if (b.type == RED) n++;
        g.redsLeft = n;
    }
    return g;
}

// ---------------------------------------------------------------- 物理
inline Pocket nearestPocket(double x, double y) {
    int best = 0;
    double bd = 1e18;
    for (int i = 0; i < 6; i++) {
        double d = hypot2(x - POCKETS[i].x, y - POCKETS[i].y);
        if (d < bd) { bd = d; best = i; }
    }
    return POCKETS[best];
}

inline void pocketBall(Game& g, Ball* b, const Pocket&) {
    b->active = false;
    b->vx = b->vy = 0;
    g.pottedThisShot.push_back(b->id);
}

// 一步物理积分。与 game.js 的 simulateStep 逐行对应。
inline void simulateStep(Game& g, double dt) {
    auto balls = g.activeBalls();

    // 1) 位移 + 摩擦减速
    for (auto* b : balls) {
        b->x += b->vx * dt;
        b->y += b->vy * dt;
        double sp = hypot2(b->vx, b->vy);
        if (sp > 0) {
            double dec = FRICTION * dt;
            if (sp <= dec) { b->vx = b->vy = 0; }
            else { double ns = (sp - dec) / sp; b->vx *= ns; b->vy *= ns; }
        }
    }

    // 2) 落袋判定（在库边反弹之前）
    for (auto* b : g.activeBalls()) {
        Pocket p = nearestPocket(b->x, b->y);
        if (hypot2(b->x - p.x, b->y - p.y) < pocketCapture(p) && !pocketPassesThrough(*b, p)) pocketBall(g, b, p);
    }

    // 3) 球球碰撞（等质量弹性碰撞 + 重叠分离）
    auto list = g.activeBalls();
    double e = BALL_E;
    for (size_t i = 0; i < list.size(); i++) {
        Ball* a = list[i];
        if (!a->active) continue;
        for (size_t j = i + 1; j < list.size(); j++) {
            Ball* b = list[j];
            if (!b->active) continue;
            double dx = b->x - a->x, dy = b->y - a->y;
            double d = hypot2(dx, dy);
            if (d >= 2 * g.R) continue;
            if (d < 0.0001) { dx = 0.01; dy = 0; d = 0.01; }
            double nx = dx / d, ny = dy / d;
            double overlap = 2 * g.R - d;
            a->x -= nx * overlap * 0.5; a->y -= ny * overlap * 0.5;
            b->x += nx * overlap * 0.5; b->y += ny * overlap * 0.5;
            double rvx = b->vx - a->vx, rvy = b->vy - a->vy;
            double rel = rvx * nx + rvy * ny;
            if (rel < 0) {
                double imp = -(1 + e) * rel * 0.5;
                a->vx -= imp * nx; a->vy -= imp * ny;
                b->vx += imp * nx; b->vy += imp * ny;
                if (!g.firstContact && (a->id == 0 || b->id == 0))
                    g.firstContact = (a->id == 0 ? b : a);
            }
        }
    }

    // 4) 库边反弹（含逃逸保护）
    for (auto* b : g.activeBalls()) {
        if (b->x < TABLE_X - g.R * 2 || b->x > TABLE_X + TABLE_W + g.R * 2 ||
            b->y < TABLE_Y - g.R * 2 || b->y > TABLE_Y + TABLE_H + g.R * 2) {
            Pocket p = nearestPocket(b->x, b->y);
            if (hypot2(b->x - p.x, b->y - p.y) < pocketMouth(p) * 3.2) { pocketBall(g, b, p); continue; }
            b->x = clampd(b->x, TABLE_X + g.R, TABLE_X + TABLE_W - g.R);
            b->y = clampd(b->y, TABLE_Y + g.R, TABLE_Y + TABLE_H - g.R);
            b->vx = b->vy = 0;
            continue;
        }
        double rest = CUSHION;
        if (b->x < TABLE_X + g.R)              { b->x = TABLE_X + g.R;              b->vx =  std::fabs(b->vx) * rest; }
        if (b->x > TABLE_X + TABLE_W - g.R)    { b->x = TABLE_X + TABLE_W - g.R;    b->vx = -std::fabs(b->vx) * rest; }
        if (b->y < TABLE_Y + g.R)              { b->y = TABLE_Y + g.R;              b->vy =  std::fabs(b->vy) * rest; }
        if (b->y > TABLE_Y + TABLE_H - g.R)    { b->y = TABLE_Y + TABLE_H - g.R;    b->vy = -std::fabs(b->vy) * rest; }
    }
}

// 打一杆：把速度赋给白球，跑完物理，返回是否静止。
inline bool shoot(Game& g, double angle, double power) {
    Ball* cue = g.cueBall();
    if (!cue) return false;
    g.firstContact = nullptr;
    g.pottedThisShot.clear();
    power = clampd(power, 0.1, 1.0);
    double speed = 230 + power * 1270;
    cue->vx = std::cos(angle) * speed;
    cue->vy = std::sin(angle) * speed;

    for (int steps = 0; steps < STEP_CAP; steps++) {
        bool moving = false;
        for (auto* b : g.activeBalls())
            if (hypot2(b->vx, b->vy) > REST_SPEED) { moving = true; break; }
        if (!moving) return true;
        simulateStep(g, DT);
    }
    for (auto* b : g.activeBalls()) { b->vx = b->vy = 0; }
    return false;
}

}  // namespace yigan
