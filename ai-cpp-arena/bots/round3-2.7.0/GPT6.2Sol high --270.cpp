// One-shot pool player: geometry, discrete collision aiming, and rule-aware rollouts.
#include "player_api.h"
#include <array>
#include <chrono>
#include <limits>
#include <tuple>

namespace {
using namespace yigan;
constexpr double DEG = PI / 180.0;
constexpr double TRANSFER = (1.0 + BALL_E) * .5;
constexpr double BIG = 1e8;
using Clock = std::chrono::steady_clock;

Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
Vec operator*(Vec a, double f) { return {a.x * f, a.y * f}; }
double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y; }
double sq(Vec a) { return dot(a, a); }
double len(Vec a) { return std::sqrt(sq(a)); }
Vec unit(Vec a) { double l = len(a); return l > 1e-8 ? a * (1 / l) : Vec{0, 0}; }
Vec perp(Vec a) { return {-a.y, a.x}; }
Vec rotate(Vec a, double t) { return a * std::cos(t) + perp(a) * std::sin(t); }
Vec pos(const Ball& b) { return {b.x, b.y}; }
Vec pos(const Pocket& p) { return {p.x, p.y}; }
double arg(Vec a) { return std::atan2(a.y, a.x); }
bool snooker(Mode m) { return m == M_SNOOKER || m == M_SNOOKER6; }
bool ordered(Mode m) { return m == M_9BALL || m == M_10BALL || m == M_ROTATION; }
int keyBall(Mode m) { return m == M_9BALL ? 9 : m == M_10BALL ? 10 : -1; }
int groupOf(const Ball& b) { return b.num == 8 ? -1 : b.num < 8 ? 0 : 1; }

struct Input {
    Game g;
    bool hasCue = false;
    bool dArea = false;
};

int readGroup(const JVal& j) {
    if (j.isNum() && (j.n() == 0 || j.n() == 1)) return (int)j.n();
    const auto& s = j.s();
    if (s == "S" || s == "solid" || s == "solids" || s == "全色" || s == "全色球") return 0;
    if (s == "T" || s == "stripe" || s == "stripes" || s == "花色" || s == "花色球") return 1;
    return -1;
}

Input makeInput(const State& s) {
    Input in;
    Game& g = in.g;
    g.R = s.R > 5 && s.R < 20 ? s.R : 11.2;
    for (int i = 0; i < 6; ++i) if (s.game == modeName((Mode)i)) g.mode = (Mode)i;
    if (s.game == "8ball") g.mode = M_8BALL;
    if (s.game == "9ball") g.mode = M_9BALL;
    if (s.game == "10ball") g.mode = M_10BALL;
    if (s.game == "rotation") g.mode = M_ROTATION;
    if (s.game == "snooker") g.mode = M_SNOOKER;
    if (s.game == "snooker6") g.mode = M_SNOOKER6;
    g.current = s.current == 1 ? 1 : 0;
    g.breakShot = s.breakShot;
    g.openTable = s.openTable;
    g.ballInHand = s.inHand;
    g.ballOn = s.target.empty() ? "red" : s.target;
    if (g.ballOn == "红球") g.ballOn = "red";
    if (g.ballOn == "彩球") g.ballOn = "color";
    for (auto& b : s.balls) {
        if (b.id == 0 || b.type == 'Q') {
            if (!g.findById(0)) g.balls.push_back(makeBall(0, 0, CUE, b.x, b.y));
            in.hasCue = true;
        } else {
            BallType t = b.type == 'R' ? RED : b.type == 'C' ? COLOR : b.type == 'E' || b.num == 8 ? EIGHT : b.type == 'T' || b.num > 8 ? STRIPE : SOLID;
            g.balls.push_back(makeBall(b.id, b.num, t, b.x, b.y, t == COLOR ? b.num : 0));
            if (t == RED) ++g.redsLeft;
        }
    }
    if (s.cue.size() == 2) {
        if (!g.findById(0)) g.balls.insert(g.balls.begin(), makeBall(0, 0, CUE, s.cue[0], s.cue[1]));
        else { auto* q = g.findById(0); q->x = s.cue[0]; q->y = s.cue[1]; }
        in.hasCue = true;
    }
    if (!g.findById(0)) g.balls.insert(g.balls.begin(), makeBall(0, 0, CUE, 248, 275));
    if (g.mode == M_8BALL || snooker(g.mode) || g.mode == M_ROTATION) {
        JVal root = JParser(s.raw.c_str()).parse();
        for (size_t i = 0; i < 2; ++i) {
            auto& p = root["players"][i];
            g.players[i].score = (int)(p.isObj() ? p["score"].n() : p[1].n());
            g.players[i].group = readGroup(p.isObj() ? p["group"] : p[2]);
        }
        if (g.mode == M_8BALL && !g.openTable) {
            auto& ours = g.players[g.current].group;
            auto& theirs = g.players[1-g.current].group;
            if (ours < 0 && theirs >= 0) ours = 1 - theirs;
            if (ours < 0) { JVal t; t.kind = JVal::STR; t.str = s.target; ours = readGroup(t); }
            if (ours < 0) {
                int counts[2] = {0, 0};
                // The local referee prints candidate target as a ball number, not a rack ID.
                for (const auto& c : s.cands) {
                    if (c.target >= 1 && c.target <= 15 && c.target != 8)
                        ++counts[c.target < 8 ? 0 : 1];
                }
                if (counts[0] != counts[1]) ours = counts[1] > counts[0] ? 1 : 0;
                else if (s.target == "8" || s.target == "eight" || s.target == "黑八" ||
                         std::any_of(s.cands.begin(), s.cands.end(), [](const CandInfo& c) { return c.target == 8; })) {
                    int live[2] = {0,0};
                    for (const auto& b : g.balls) if (b.id != 0 && groupOf(b) >= 0) ++live[groupOf(b)];
                    if (!live[0] || !live[1]) ours = live[0] ? 1 : 0;
                }
            }
            if (ours >= 0) theirs = 1 - ours;
        }
        if (snooker(g.mode) && (g.ballInHand || s.phase == "place")) {
            in.dArea = true;
            const Vec baulk{TABLE_X+TABLE_W*.206,TABLE_Y+TABLE_H*.5};
            const auto* cue = g.cueBall();
            for (const auto& c : s.cands) {
                Vec at{c.cueX,c.cueY};
                if (at.x<TABLE_X || at.x>TABLE_X+TABLE_W || at.y<TABLE_Y || at.y>TABLE_Y+TABLE_H) continue;
                if (in.hasCue && cue && len(at-pos(*cue))<1.5) continue;
                if (at.x > baulk.x+1 || len(at-baulk)>75) in.dArea=false;
            }
        }
    }
    return in;
}

struct Legal {
    std::array<int, 32> idx{};
    std::array<bool, 32> yes{};
    int n = 0;
    void add(int i) { idx[n++] = i; yes[i] = true; }
};

Legal legal(const Game& g) {
    Legal l;
    int low = -1, black = -1, group = g.players[g.current].group;
    bool anyRed = false;
    for (const auto& b : g.balls) if (b.active && b.type == RED) anyRed = true;
    for (int i = 0; i < (int)g.balls.size(); ++i) {
        const Ball& b = g.balls[i];
        if (!b.active || b.id == 0) continue;
        if (ordered(g.mode)) {
            if (low < 0 || b.num < g.balls[low].num) low = i;
        } else if (g.mode == M_8BALL) {
            if (b.num == 8) black = i;
            else if (g.openTable || group < 0 || groupOf(b) == group) l.add(i);
        } else if (g.ballOn == "red" && anyRed) {
            if (b.type == RED) l.add(i);
        } else if (b.type == COLOR) {
            int v = std::atoi(g.ballOn.c_str());
            if (v <= 1 || b.value == v) l.add(i);
        }
    }
    if (low >= 0) l.add(low);
    if (!l.n && black >= 0) l.add(black);
    return l;
}

// Same 2.7.0 update order and constants as the reference; no allocation per tick.
// Retaining stationary-on-stationary overlaps is important for rounded rack snapshots.
void roll(Game& g, int q, double a, double p) {
    auto* z = g.balls.data();
    const int n = (int)g.balls.size();
    const double minX = TABLE_X + g.R, maxX = TABLE_X + TABLE_W - g.R;
    const double minY = TABLE_Y + g.R, maxY = TABLE_Y + TABLE_H - g.R;
    const double diam = 2 * g.R, diam2 = diam * diam;
    const double speed = 230 + 1270 * clampd(p, .1, 1);
    z[q].vx = std::cos(a) * speed; z[q].vy = std::sin(a) * speed;
    g.firstContact = nullptr;
    g.pottedThisShot.clear();
    int live[32], count = 0;
    for (int i = 0; i < n; ++i) if (z[i].active) live[count++] = i;
    for (int tick = 0; tick < STEP_CAP; ++tick) {
        bool moving = false;
        for (int j = 0; j < count; ++j) {
            auto& b = z[live[j]];
            const double v2 = b.vx*b.vx + b.vy*b.vy;
            if (v2 > REST_SPEED*REST_SPEED) { moving = true; break; }
        }
        if (!moving) return;
        for (int j = 0; j < count; ++j) {
            auto& b = z[live[j]];
            b.x += b.vx * DT; b.y += b.vy * DT;
            if (b.vx == 0 && b.vy == 0) continue;
            const double sp = hypot2(b.vx, b.vy), dec = FRICTION * DT;
            if (sp <= dec) b.vx = b.vy = 0;
            else { double f = (sp - dec) / sp; b.vx *= f; b.vy *= f; }
        }
        int keep = 0;
        for (int j = 0; j < count; ++j) {
            auto& b = z[live[j]];
            if (b.y < TABLE_Y + 29 || b.y > TABLE_Y + TABLE_H - 29) {
                const int pk = (b.y > TABLE_Y + TABLE_H*.5 ? 3 : 0) + (b.x < 275 ? 0 : b.x <= 725 ? 1 : 2);
                const auto& pck = POCKETS[pk];
                if (sq(pos(b) - pos(pck)) < pocketCapture(pck)*pocketCapture(pck) && !pocketPassesThrough(b, pck)) {
                    pocketBall(g, &b, pck); continue;
                }
            }
            live[keep++] = live[j];
        }
        count = keep;
        for (int i = 0; i < count; ++i) {
            auto& b = z[live[i]];
            for (int j = i + 1; j < count; ++j) {
                auto& c = z[live[j]];
                double dx = c.x-b.x;
                if (dx <= -diam || dx >= diam) continue;
                double dy = c.y-b.y, d2 = dx*dx + dy*dy;
                if (d2 >= diam2) continue;
                double d = std::sqrt(d2);
                if (d < .0001) { dx = .01; dy = 0; d = .01; }
                double nx = dx/d, ny = dy/d, h = (diam-d)*.5;
                b.x -= nx*h; b.y -= ny*h; c.x += nx*h; c.y += ny*h;
                double rel = (c.vx-b.vx)*nx + (c.vy-b.vy)*ny;
                if (rel < 0) {
                    const double imp = -TRANSFER * rel;
                    b.vx -= imp*nx; b.vy -= imp*ny; c.vx += imp*nx; c.vy += imp*ny;
                    if (!g.firstContact && (b.id == 0 || c.id == 0)) g.firstContact = b.id == 0 ? &c : &b;
                }
            }
        }
        keep = 0;
        for (int j = 0; j < count; ++j) {
            auto& b = z[live[j]];
            if (b.x < TABLE_X-diam || b.x > TABLE_X+TABLE_W+diam || b.y < TABLE_Y-diam || b.y > TABLE_Y+TABLE_H+diam) {
                Pocket pck = nearestPocket(b.x,b.y);
                if (len(pos(b)-pos(pck)) < pocketMouth(pck)*3.2) { pocketBall(g,&b,pck); continue; }
                b.x = clampd(b.x,minX,maxX); b.y = clampd(b.y,minY,maxY); b.vx = b.vy = 0;
            } else {
                if (b.x < minX) { b.x = minX; b.vx = std::fabs(b.vx)*CUSHION; }
                if (b.x > maxX) { b.x = maxX; b.vx = -std::fabs(b.vx)*CUSHION; }
                if (b.y < minY) { b.y = minY; b.vy = std::fabs(b.vy)*CUSHION; }
                if (b.y > maxY) { b.y = maxY; b.vy = -std::fabs(b.vy)*CUSHION; }
            }
            live[keep++] = live[j];
        }
        count = keep;
    }
}

bool inside(const Game& g, Vec p, double add = 0) {
    const double r = g.R + add;
    return p.x >= TABLE_X+r && p.x <= TABLE_X+TABLE_W-r && p.y >= TABLE_Y+r && p.y <= TABLE_Y+TABLE_H-r;
}

double clearance(const Game& g, Vec a, Vec b, int skip1, int skip2 = -1) {
    Vec delta = b-a;
    double ds = sq(delta), best = 70*70;
    double left = std::min(a.x,b.x)-70, right = std::max(a.x,b.x)+70;
    double top = std::min(a.y,b.y)-70, bottom = std::max(a.y,b.y)+70;
    for (int i=0; i<(int)g.balls.size(); ++i) {
        const auto& x = g.balls[i];
        if (!x.active || x.id == 0 || i == skip1 || i == skip2 || x.x < left || x.x > right || x.y < top || x.y > bottom) continue;
        Vec d = pos(x)-a;
        if (ds > 1e-9) d = d - delta * clampd(dot(d,delta)/ds,0,1);
        best = std::min(best,sq(d));
    }
    return std::sqrt(best);
}

double geometricLook(const Game& g, int q, const Legal& l) {
    double best = 0, second = 0, diam = 2*g.R;
    Vec cue = pos(g.balls[q]);
    for (int k = 0; k < l.n; ++k) {
        int i = l.idx[k]; Vec t = pos(g.balls[i]); double one = 0;
        for (const auto& p : POCKETS) {
            Vec v = pos(p)-t; double d = len(v);
            if (d < 1e-6) continue;
            Vec u = v*(1/d), ghost = t-u*diam, path = ghost-cue;
            double c = len(path);
            if (c < 1 || !inside(g,ghost,-.6)) continue;
            double cut = dot(path,u)/c;
            if (cut < .28 || c + std::max(0.,d-pocketCapture(p))/(cut*cut*TRANSFER*TRANSFER) > 2250) continue;
            double space = std::min(clearance(g,cue,ghost,i),clearance(g,t,pos(p),i));
            if (space < diam-.7) continue;
            double s = (d < 75 ? 1.05 : 1.0) * (p.corner ? 1 : .94) *
                       (16 + 75*cut*cut) * clampd((space-diam+4)/13,.2,1) /
                       (1 + c*.002 + d*.0028);
            one = std::max(one,s);
        }
        if (one > best) { second=best; best=one; }
        else second = std::max(second,one);
    }
    return best + .22*second;
}

struct Plan {
    Vec from;
    double a, p, prior;
    int type; // 0 pot, 1 combination/bank, 2 safety/kick, 3 break
    const CandInfo* cand = nullptr;
    unsigned route = 0;
};
struct Eval {
    double score = -BIG;
    int tier = -3; // win 3, continue 2, safety 1, foul 0, loss -1
    int good = 0;
    int points = 0;
    int first = -1;
    unsigned pots = 0;
};

struct Search {
    const State& st;
    Input in;
    Game& g;
    Legal l;
    int q = 0, tries = 0;
    Vec cue;
    bool hand, canPlace, useFixedCue;
    Clock::time_point end;
    std::vector<Plan> pot, extra, safe;
    std::vector<std::pair<Eval,Plan>> ranked;

    explicit Search(const State& s, Clock::time_point started) : st(s), in(makeInput(s)), g(in.g), l(legal(g)),
        hand(s.inHand || s.phase == "place"), canPlace(hand), useFixedCue(in.hasCue || !hand),
        end(started + std::chrono::milliseconds(30)) {
        for (int i=0; i<(int)g.balls.size(); ++i) if (g.balls[i].id == 0) q=i;
        cue = pos(g.balls[q]);
        if(hand && (!in.hasCue || !placement(cue))) useFixedCue=false;
        pot.reserve(640); extra.reserve(480); safe.reserve(300); ranked.reserve(20);
    }

    bool time(int maxTries = 290) const { return tries < maxTries && Clock::now() < end; }
    bool placement(Vec p) const {
        if (!inside(g,p,1.15)) return false;
        if (in.dArea) {
            Vec center{TABLE_X+TABLE_W*.206,TABLE_Y+TABLE_H*.5};
            if (p.x > center.x-.25 || len(p-center) > 73.1) return false;
        }
        if (clearance(g,p,p,-1) < 2*g.R+1.15) return false;
        for (const auto& pocket : POCKETS) if (len(p-pos(pocket)) < pocketCapture(pocket)+3) return false;
        return true;
    }

    static double travel(double power, int n) {
        return DT*n*(230+1270*power) - (FRICTION*DT*DT)*n*(n-1)*.5;
    }

    // Invert the discrete flight to put the collision normal on the requested ray.
    bool discrete(Vec origin, Vec t, Vec u, double p, Vec& hit) const {
        double diam = 2*g.R;
        Vec v = t-origin, D = v-u*diam;
        double d = len(D), speed = 230+1270*p;
        double me = speed+FRICTION*DT*.5;
        double discr = me*me - 2*FRICTION*d;
        if (d < .45 || discr < 0) return false;
        int tick = std::max(1,(int)std::floor((2*d/(me+std::sqrt(discr)))/DT + 1e-8)+1);
        double along = dot(v,u), side2 = std::max(0.,sq(v)-along*along);
        for (int i=tick; i<=tick+1; ++i) {
            double s = travel(p,i), r2 = s*s-side2;
            if (r2 < 0 || speed < FRICTION*DT*(i-1)) continue;
            double r = along-std::sqrt(r2);
            if (r > diam+1e-7 || r < diam-9.2) continue;
            Vec w = v-u*r;
            Vec prev = w*(travel(p,i-1)/s);
            if (sq(v-prev) < diam*diam-1e-7) continue;
            hit = t-u*r;
            return true;
        }
        return false;
    }

    void line(std::vector<Plan>& out, Vec origin, int ti, Vec dir, double objTravel,
              double mouth, double priority, int type, bool broad, unsigned route=0) {
        const Vec t=pos(g.balls[ti]);
        const double diam=2*g.R;
        const Vec ghost=t-dir*diam, d=ghost-origin;
        const double cd=len(d);
        if (cd<.7 || !inside(g,ghost,-1.25)) return;
        const double cos=dot(dir,d)/cd;
        if (cos<.21) return;
        double gap=clearance(g,origin,ghost,ti);
        if (gap<diam-1.75) return;
        double score=priority + 22*cos - cd*.043 + clampd(gap-diam,-3.,15.)*.7;
        if (sq(origin-cue) < .1) score += hand ? 5 : 0;
        const double contactD=std::max(4.,objTravel-mouth*.72);
        const double fractions[] = {0, .25, .58, 1, -.42, 1.65, 2.5, 4.1, 6.2};
        double last=-1;
        for (int k=0; k<(broad?9:5); ++k) {
            double energy = std::max(5.,contactD + mouth*fractions[k]);
            const double den=std::max(.15,cos)*TRANSFER;
            double raw = (std::sqrt(2*FRICTION*(std::max(0.,cd-2) + energy/(den*den)))-230)/1270;
            if (raw>1.035 && k>0) continue;
            double p=clampd(raw,.1,1.0);
            if (std::abs(p-last)<.002) continue;
            last=p;
            Vec hit;
            if (!discrete(origin,t,dir,p,hit) || !inside(g,hit,-.95)) continue;
            double a = arg(hit-origin);
            out.push_back({origin,a,p,score - (k == 0 ? 0 : k == 4 ? 3.5 : 1.7*k),type,nullptr,route});
        }
    }

    void direct(bool broad) {
        const double diam=2*g.R;
        const double offsets[]={0, .28, -.28, .58, -.58, .81, -.81};
        for (int j=0;j<l.n;++j) {
            const int i=l.idx[j]; const Ball& b=g.balls[i]; Vec t=pos(b);
            for (const auto& p : POCKETS) {
                Vec v=pos(p)-t; double d=len(v); if (d<1) continue;
                Vec u=unit(v); double r=pocketCapture(p);
                for (int o=0;o<(broad?7:3);++o) {
                    Vec aim=pos(p)+perp(u)*(r*offsets[o]);
                    Vec dir=unit(aim-t);
                    if (clearance(g,t,aim,i)<diam-1.6) continue;
                    double prior = 80 - d*.065 - std::abs(offsets[o])*16 + (p.corner?3:0) + (b.value>=2 ? b.value*1.45 : 0);
                    if (b.num==8 && g.mode==M_8BALL) prior+=10;
                    if (b.num==keyBall(g.mode)) prior+=20;
                    const unsigned route=1+i*6+(&p-POCKETS);
                    if(useFixedCue) line(pot,cue,i,dir,d,r,prior,0,broad,route);
                    if (!canPlace || (!broad && o>0) || (broad && (o==0 || o>4))) continue;
                    for (double ang : {0., -16., 16., -34., 34., -52., 52.}) {
                        Vec impact = t-dir*diam;
                        for (double distance : {13., 34., 72.}) {
                            Vec from=impact-rotate(dir,ang*DEG)*distance;
                            if (placement(from)) line(pot,from,i,dir,d,r,prior+3-std::abs(ang)*.06,0,false,route);
                        }
                    }
                    if (in.dArea) for (double x : {-4.,-24.,-49.,-69.}) for (double y : {0.,-30.,30.,-61.,61.}) {
                        Vec from={TABLE_X+TABLE_W*.206+x,TABLE_Y+TABLE_H*.5+y};
                        if (placement(from)) line(pot,from,i,dir,d,r,prior,0,false,route);
                    }
                }
            }
        }
    }

    void combos() {
        const double diam=2*g.R;
        for (int j=0;j<l.n;++j) {
            int i=l.idx[j]; Vec t=pos(g.balls[i]);
            for (int z=0;z<(int)g.balls.size();++z) {
                const Ball& b=g.balls[z];
                if (b.id==0 || z==i || !b.active || (g.mode==M_8BALL && b.num==8)) continue;
                int key=keyBall(g.mode);
                if (ordered(g.mode) && b.num!=key && len(pos(b)-t)>155) continue;
                if (!ordered(g.mode) && (!l.yes[z] || len(pos(b)-t)>185)) continue;
                for (const auto& p: POCKETS) {
                    Vec v=pos(p)-pos(b); double d=len(v), r=pocketCapture(p);
                    if (d<1 || d>(b.num==key?500:280) || clearance(g,pos(b),pos(p),i,z)<diam-1) continue;
                    Vec u=unit(v), impact=pos(b)-u*diam, dir=unit(impact-t);
                    double cs=dot(u,dir), dist=len(impact-t);
                    if (cs<.52 || dist<.9 || clearance(g,t,impact,i,z)<diam-1.3) continue;
                    double prior=(b.num==key?105:42)-d*.06-dist*.065;
                    double eff=dist+d/(cs*cs*TRANSFER*TRANSFER);
                    if(useFixedCue) line(extra,cue,i,dir,eff,r,prior,1,true);
                    if (canPlace) for (double a: {0.,-18.,18.,-37.,37.}) {
                        Vec from=t-dir*diam-rotate(dir,a*DEG)*24;
                        if (placement(from)) line(extra,from,i,dir,eff,r,prior+6,1,true);
                    }
                }
            }
        }
    }

    void kickPots() {
        if(!useFixedCue) return;
        const double diam=2*g.R;
        for(int j=0;j<l.n;++j) {
            int i=l.idx[j];Vec t=pos(g.balls[i]);
            for(const auto& pk:POCKETS) {
                Vec v=pos(pk)-t;double d=len(v);if(d<1||d>470)continue;
                const double r=pocketCapture(pk);
                for(double off:{0.,-.45,.45}) {
                    Vec dest=pos(pk)+perp(unit(v))*(off*r);
                    Vec dir=unit(dest-t), ghost=t-dir*diam;
                    if(!inside(g,ghost,-.6)||clearance(g,t,dest,i)<diam-1.4)continue;
                    for(int w=0;w<4;++w) {
                        int ax=w/2;
                        double edge=ax==0 ? TABLE_X+(w%2?TABLE_W-g.R:g.R) : TABLE_Y+(w%2?TABLE_H-g.R:g.R);
                        double a0=ax==0?cue.x:cue.y,a1=ax==0?ghost.x:ghost.y;
                        if((a0-edge)*(a1-edge)<=0||std::abs(a0-edge)<4||std::abs(a1-edge)<5)continue;
                        double f=std::abs(a0-edge)/(std::abs(a0-edge)+std::abs(a1-edge)/CUSHION);
                        Vec pad=cue+(ghost-cue)*f;
                        if(ax==0)pad.x=edge;else pad.y=edge;
                        if(!inside(g,pad,-.1)||clearance(g,cue,pad,i)<diam-1.2||clearance(g,pad,ghost,i)<diam-1.2)continue;
                        if(segDist(cue.x,cue.y,pad.x,pad.y,t.x,t.y)<diam-1.)continue;
                        double d1=len(pad-cue),d2=len(ghost-pad),cs=dot(unit(ghost-pad),dir);
                        if(cs<.31 || d2<12)continue;
                        Vec u=unit(pad-cue); double normal=ax==0?u.x:u.y;
                        double e=1-(1-CUSHION*CUSHION)*normal*normal;
                        double theta=arg(pad-cue);
                        double prior=42-.033*d-.012*(d1+d2)+12*cs-5*std::abs(off);
                        const double span=std::atan2(2.2,d1+.77*d2);
                        for(double extraD:{0.,18.,44.,85.}) {
                            double need=d1+(d2+(std::max(3.,d-r*.8)+extraD)/(cs*cs*TRANSFER*TRANSFER))/e;
                            double p=(std::sqrt(2*FRICTION*need)-230)/1270.;
                            if(p>1.03)continue;
                            for(double adj:{0.,-.45,.45,-1.,1.})
                                extra.push_back({cue,theta+span*adj,clampd(p,.1,1.),prior-std::abs(adj)*2-extraD*.045,1});
                        }
                    }
                }
            }
        }
    }

    void banks() {
        const double diam=2*g.R;
        for (int j=0;j<l.n;++j) {
            int i=l.idx[j]; Vec t=pos(g.balls[i]);
            for (const auto& p:POCKETS) for (int w=0;w<4;++w) {
                int ax=w/2; double bound= ax==0 ? TABLE_X+(w%2?TABLE_W-g.R:g.R) : TABLE_Y+(w%2?TABLE_H-g.R:g.R);
                double ts=ax==0?t.x:t.y, ps=ax==0?p.x:p.y;
                if ((ts-bound)*(ps-bound)<=0 || std::abs(ts-bound)<12) continue;
                double frac=std::abs(ts-bound)/(std::abs(ts-bound)+std::abs(ps-bound)/CUSHION);
                Vec b=t+(pos(p)-t)*frac;
                if (ax==0) b.x=bound; else b.y=bound;
                if (!inside(g,b,-.05)) continue;
                double d1=len(b-t), d2=len(pos(p)-b), r=pocketCapture(p);
                if (d2<40 || clearance(g,t,b,i)<diam-1 || clearance(g,b,pos(p),i)<diam-1) continue;
                Vec dir=unit(b-t);
                double normal=ax==0?dir.x:dir.y;
                double e=1-(1-CUSHION*CUSHION)*normal*normal;
                if(useFixedCue) line(extra,cue,i,dir,d1+d2/e,r,23-.04*(d1+d2),1,true);
                if (canPlace) {
                    Vec from=t-dir*(diam+23);
                    if (placement(from)) line(extra,from,i,dir,d1+d2/e,r,24-.04*(d1+d2),1,true);
                }
            }
        }
    }

    void safeties() {
        double diam=2*g.R;
        for (int j=0;j<l.n;++j) {
            int i=l.idx[j]; Vec t=pos(g.balls[i]);
            auto at=[&](Vec from, bool kicks) {
                Vec v=t-from; double d=len(v); if (d<diam*.8) return;
                double a=arg(v), half=std::asin(clampd((diam-.55)/d,0,1));
                for (double f: {0.,-.45,.45,-.8,.8,-.94,.94,-.985,.985}) {
                    Vec dir={std::cos(a+f*half),std::sin(a+f*half)};
                    double miss=d*std::sin(f*half);
                    double hit=d*std::cos(f*half)-std::sqrt(std::max(0.,diam*diam-miss*miss));
                    Vec dest=from+dir*std::max(0.,hit);
                    double gap=clearance(g,from,dest,i);
                    if (gap<diam-1.75) continue;
                    double base=std::max(0.,(std::sqrt(2*FRICTION*(std::max(0.,hit)+8))-230)/1270);
                    int k=0;
                    for(double add:{.025,.12,.27,.48,.73}) {
                        double p=clampd(base+add,.1,1.);
                        ++k;
                        safe.push_back({from,a+f*half,p,35-k*2-d*.022+gap*.11+(k>1&&std::abs(f)>.75?4:0),2});
                    }
                }
                if (!kicks) return;
                for (int w=0; w<4; ++w) {
                    int ax=w/2; double bound= ax==0 ? TABLE_X+(w%2?TABLE_W-g.R:g.R) : TABLE_Y+(w%2?TABLE_H-g.R:g.R);
                    double a0=ax==0?from.x:from.y, a1=ax==0?t.x:t.y;
                    if ((a0-bound)*(a1-bound)<=0 || std::abs(a0-bound)<2) continue;
                    for (double off : {0.,-10.,10.,-18.,18.}) {
                        Vec aim=t+perp(unit(v))*off;
                        double f=std::abs(a0-bound)/(std::abs(a0-bound)+std::abs(a1-bound)/CUSHION);
                        Vec b=from+(aim-from)*f;
                        if(ax==0)b.x=bound; else b.y=bound;
                        if(!inside(g,b,-.05) || clearance(g,from,b,i)<diam-.6 || clearance(g,b,aim,i)<diam-1) continue;
                        double d1=len(b-from), d2=len(aim-b), bb=arg(b-from);
                        Vec bn=unit(b-from); double normal=ax==0?bn.x:bn.y;
                        double e=1-(1-CUSHION*CUSHION)*normal*normal;
                        double p=(std::sqrt(2*FRICTION*(d1+(d2+17)/e))-230)/1270;
                        for (double add: {.025,.17,.38}) if(p+add<=1.1)
                            safe.push_back({from,bb,clampd(p+add,.1,1),20-.019*(d1+d2)-add*8,2});
                    }
                }
            };
            if(useFixedCue) at(cue,true);
            if(canPlace) {
                for(int k=0;k<12;++k) {
                    double a=k*PI/6;
                    Vec from=t+Vec{std::cos(a),std::sin(a)}*(diam+25);
                    if(placement(from)) at(from,false);
                }
                if(in.dArea) for(double x:{-12.,-37.,-61.}) for(double y:{-51.,0.,51.}) {
                    Vec from={TABLE_X+TABLE_W*.206+x,TABLE_Y+TABLE_H*.5+y};
                    if(placement(from)) at(from,x==-37.);
                }
            }
        }
    }

    void breaks() {
        int apex=l.n ? l.idx[0] : -1;
        if (g.mode==M_8BALL || snooker(g.mode)) {
            for (int i=0;i<(int)g.balls.size();++i) if (g.balls[i].id!=0 && (!snooker(g.mode)||g.balls[i].type==RED)) { apex=i;break; }
        }
        if(apex<0) return;
        Vec t=pos(g.balls[apex]); Vec v=t-cue;
        double a=arg(v), half=std::asin(clampd(2*g.R/std::max(2*g.R,len(v)),0,1));
        for (double p: {.95,1.,.88,.78,.68,.56,.47,.36}) for(double f:{0.,-.24,.24,-.48,.48,-.68,.68,-.86,.86,-.96,.96})
            pot.push_back({cue,a+f*half,p,40+12*p-3*std::abs(f),3});
        if(snooker(g.mode)) {
            // Aiming at the outside red or a one-cushion entry can avoid the baulk colours.
            safeties();
            for (auto& p:safe) { p.type=3; pot.push_back(p); }
            safe.clear();
            direct(false);
        }
    }

    Eval evaluate(const Plan& p, int jitter=0, Game* leave=nullptr) {
        ++tries;
        Game h=g;
        h.balls[q].x=p.from.x; h.balls[q].y=p.from.y;
        if(jitter) for (int i=0;i<(int)h.balls.size();++i) {
            auto& b=h.balls[i];
            if(i==q && sq(p.from-cue)>.1) continue;
            int f=(b.id*13+5)%11, k=(b.id*17+3)%11;
            if(std::abs(b.x-std::round(b.x))<1e-6) b.x+=jitter*.075*(f-5);
            if(std::abs(b.y-std::round(b.y))<1e-6) b.y+=jitter*.075*(k-5);
            b.x=clampd(b.x,TABLE_X+h.R,TABLE_X+TABLE_W-h.R);
            b.y=clampd(b.y,TABLE_Y+h.R,TABLE_Y+TABLE_H-h.R);
        }
        roll(h,q,p.a,p.p);
        Eval e;
        int first=h.firstContact?(int)(h.firstContact-h.balls.data()):-1;
        e.first=first;
        bool legalFirst=first>=0 && ((g.breakShot && g.mode==M_8BALL)||l.yes[first]);
        bool scratch=!h.balls[q].active, black=false, fin=false;
        int other=0, firstGroup=-1;
        int shooter=g.current, group=g.players[shooter].group;
        for (int id:h.pottedThisShot) {
            auto* b=h.findById(id);
            if (!b || id==0) continue;
            e.pots |= 1u << (b-h.balls.data());
            if (g.mode==M_8BALL) {
                if(b->num==8) {black=true;continue;}
                if(firstGroup<0) firstGroup=groupOf(*b);
                if(g.openTable || group<0 || groupOf(*b)==group) ++e.good;
                else ++other;
            } else if (snooker(g.mode)) {
                if(g.ballOn=="red" && l.n && g.balls[l.idx[0]].type==RED) {
                    if(b->type==RED) {++e.good;++e.points;} else ++other;
                } else if (b->type==COLOR && l.yes[b-h.balls.data()]) {++e.good;e.points+=b->value;}
                else ++other;
            } else {
                ++e.good;e.points+=b->num;
                if(b->num==keyBall(g.mode)) fin=true;
            }
        }
        bool blackOn=l.n==1 && g.balls[l.idx[0]].num==8;
        if (black && !g.breakShot && (!blackOn || scratch || !legalFirst)) { e.tier=-1;e.score=-4800;return e; }
        if (!legalFirst || scratch || (other && snooker(g.mode))) {
            e.tier=0; e.score=-1700+(legalFirst?25:0)-(scratch?45:0)+(first>=0?10:0); return e;
        }
        if ((black && !g.breakShot && blackOn) || fin || (g.mode==M_ROTATION && g.players[shooter].score+e.points>=61)) {
            e.tier=3;e.score=4000+p.prior*.13;return e;
        }
        if (g.mode==M_8BALL) {
            if(g.breakShot && black) for(auto& b:h.balls) if(b.num==8 && b.id!=0) {respot(h,&b);break;}
            if(g.openTable && !g.breakShot && firstGroup>=0) {
                h.openTable=false;h.players[shooter].group=firstGroup;h.players[1-shooter].group=1-firstGroup;
                e.good=0;
                for (int i=0;i<(int)h.balls.size();++i) if ((e.pots&(1u<<i)) && groupOf(h.balls[i])==firstGroup) ++e.good;
            }
        }
        if (snooker(g.mode)) {
            for (auto& b:h.balls) if (b.type==COLOR && !b.active) respot(h,&b);
            bool reds=false;
            for (const auto& b:h.balls) if (b.active && b.type==RED) {reds=true;break;}
            h.ballOn=!reds?"last-color":g.ballOn=="red"?"color":"red";
        }
        h.breakShot=false;
        h.ballInHand=false;
        if (g.mode==M_ROTATION || snooker(g.mode)) h.players[shooter].score+=e.points;
        bool keep = e.good>0 || (g.mode==M_8BALL && other>0);
        h.current=keep?shooter:1-shooter;
        const Legal next=legal(h);
        const double look=geometricLook(h,q,next);
        const bool moneyOn=keyBall(g.mode)>0 && next.n==1 && h.balls[next.idx[0]].num==keyBall(g.mode);
        Vec after=pos(h.balls[q]);
        double rail=std::min({after.x-TABLE_X,TABLE_X+TABLE_W-after.x,after.y-TABLE_Y,TABLE_Y+TABLE_H-after.y});
        double hole=100;
        for (const auto& pk:POCKETS) hole=std::min(hole,len(after-pos(pk))-pocketCapture(pk));
        if (keep) {
            e.tier=2;
            e.score=320+30*e.good+1.66*look+ (snooker(g.mode)?6.8*e.points:g.mode==M_ROTATION?2.6*e.points:0)
                -23*other-std::max(0.,24-rail)*.70-std::max(0.,24-hole)*.85 + .18*p.prior;
        } else {
            double vis=0, near=1e5;
            for(int j=0;j<next.n;++j) {
                int i=next.idx[j];Vec t=pos(h.balls[i]);
                double d=len(t-after); near=std::min(near,d);
                Vec u=unit(t-after);
                double gap=std::max({clearance(h,after,t,i),clearance(h,after,t+perp(u)*g.R,i),clearance(h,after,t-perp(u)*g.R,i)});
                vis=std::max(vis,clampd((gap-1.45*g.R)/(.60*g.R),0.,1.)*(1-std::min(.77,d*.00094)));
            }
            e.tier=1;
            e.score=140 - (moneyOn?2.30:1.55)*look - (moneyOn?54:42)*vis + std::min(650.,near)*.041 + std::max(0.,25-rail)*.32;
            if(g.breakShot && !snooker(g.mode)) {
                double spread=0; int pairs=0;
                for(int i=0;i<(int)h.balls.size();++i) if(i!=q && h.balls[i].active)
                    for(int j=i+1;j<(int)h.balls.size();++j) if(j!=q && h.balls[j].active) {spread+=std::min(450.,len(pos(h.balls[i])-pos(h.balls[j])));++pairs;}
                if(pairs)e.score+=.10*spread/pairs;
            }
        }
        if (canPlace && sq(p.from-cue)>.1) e.score-=1.2;
        if (leave) { h.firstContact=nullptr; *leave=std::move(h); }
        return e;
    }

    // Shallow beam: simulate a real next pot instead of trusting geometry alone.
    // Keep this bounded so a busy CPU cannot turn lookahead into a timeout.
    double follow(const Plan& p, int baseTier) {
        if (!time(289) || end-Clock::now()<std::chrono::milliseconds(4)) return 0;
        Game h;
        Eval first=evaluate(p,0,&h);
        if(first.tier!=baseTier || h.balls.empty()) return 0;
        Game before=std::move(g);
        Legal beforeLegal=l;
        Vec beforeCue=cue;
        const bool beforePlace=canPlace, beforeHand=hand, beforeFixed=useFixedCue;
        g=std::move(h);l=legal(g);cue=pos(g.balls[q]);canPlace=false;hand=false;useFixedCue=true;
        pot.clear();
        direct(false);
        if(ordered(g.mode) && keyBall(g.mode)>0 && time(289)) {
            extra.clear();combos();pot.insert(pot.end(),extra.begin(),extra.end());extra.clear();
        }
        int n=std::min(baseTier==2?12:10,(int)pot.size());
        const int shortlist=std::min(n*3,(int)pot.size());
        std::partial_sort(pot.begin(),pot.begin()+shortlist,pot.end(),[](const Plan& a,const Plan& b){return a.prior>b.prior;});
        std::array<int,193> usage{};
        double best=-BIG;
        bool finished=true;
        for(int i=0,used=0;i<shortlist&&used<n;++i) {
            if(!time(289)) {finished=false;break;}
            if(pot[i].route && usage[pot[i].route]++>=4)continue;
            ++used;
            Eval x=evaluate(pot[i]);
            if(x.tier==3) {best=680;break;}
            if(x.tier==2) best=std::max(best,x.score);
        }
        pot.clear();
        g=std::move(before);l=beforeLegal;cue=beforeCue;canPlace=beforePlace;hand=beforeHand;useFixedCue=beforeFixed;
        if(!finished&&best==-BIG) return 0;
        if(baseTier==2) return best==680 ? 139 : best>-BIG ? 14+.26*(best-350) : -49;
        return best==680 ? -96 : best>-BIG ? -26-.14*(best-350) : 24;
    }

    void keep(Eval e, const Plan& p) {
        auto at=ranked.begin();
        while(at!=ranked.end() && at->first.score>=e.score) ++at;
        if(at==ranked.end() && ranked.size()>=17) return;
        for (auto it=ranked.begin();it!=ranked.end();++it) if (sq(it->second.from-p.from)<.001 && std::abs(it->second.a-p.a)<.00045 && std::abs(it->second.p-p.p)<.007) {
            if(it->first.score>=e.score)return;
            ranked.erase(it);at=ranked.begin();while(at!=ranked.end()&&at->first.score>=e.score)++at;break;
        }
        ranked.insert(at,{e,p});
        if(ranked.size()>17)ranked.pop_back();
    }

    void stage(std::vector<Plan>& v,int count,int limit=255) {
        if(v.empty() || !time(limit)) {v.clear();return;}
        const auto better=[](const Plan&a,const Plan&b){return a.prior>b.prior;};
        int n=std::min(count,(int)v.size());
        if(hand && &v==&pot) {
            std::sort(v.begin(),v.end(),better);
            std::array<int,193> usage{};
            int used=0;
            for(auto& p:v) {
                if(used>=n||!time(limit)||(tier()==3&&used>=20))break;
                if(usage[p.route]>= (p.route ? 7 : 16))continue;
                ++usage[p.route];++used;keep(evaluate(p),p);
            }
            std::array<int,193> passed{};
            for(auto& p:v) {
                if(used>=n || !time(limit) || tier()==3)break;
                if(passed[p.route]++<usage[p.route])continue;
                ++used;keep(evaluate(p),p);
            }
        } else {
            std::partial_sort(v.begin(),v.begin()+n,v.end(),better);
            for(int i=0;i<n&&time(limit);++i) keep(evaluate(v[i]),v[i]);
        }
        v.clear();
    }
    int tier() const {return ranked.empty()?-2:ranked.front().first.tier;}

    void candidatePlacements() {
        if(!hand)return;
        for(const auto& c:st.cands) {
            Vec from={c.cueX,c.cueY}; if(!placement(from) || sq(from-cue)<.1)continue;
            for(int j=0;j<l.n;++j) {
                int i=l.idx[j];const auto& b=g.balls[i];
                if(c.target!=b.id && c.target!=b.num)continue;
                Vec t=pos(b);
                for(const auto& p:POCKETS) {
                    if(c.pocket!=p.name && c.pocket!=p.id)continue;
                    Vec v=pos(p)-t;double d=len(v);if(d<1)continue;
                    Vec u=unit(v), ghost=t-u*(2*g.R);
                    line(pot,from,i,u,d,pocketCapture(p),99-d*.065,0,true);
                    if (len(ghost-from)>1) for(double power:{c.powerPct*.01,.36,.48,.60,.72,.84,.95})
                        pot.push_back({from,arg(ghost-from),clampd(power,.1,1),84-d*.045,0,&c,1u+6u*(unsigned)i+(unsigned)(&p-POCKETS)});
                }
                if(c.pocket.empty())safe.push_back({from,arg(t-from),clampd(c.powerPct*.01,.1,1),33,2,&c});
            }
        }
    }

    Plan choose() {
        if(g.breakShot && !hand) {breaks();stage(pot,snooker(g.mode)?96:88,118);}
        else {
            direct(false);
            candidatePlacements();
            if(ordered(g.mode) && keyBall(g.mode)>0) {combos();stage(extra,hand?52:32,80);}
            if(tier()<3)stage(pot,hand?102:68,173);
        }
        if(tier()<2&&time(195)) {direct(true);stage(pot,58,192);}
        if(tier()<2&&time(215)) {
            if(!(ordered(g.mode)&&keyBall(g.mode)>0))combos();
            banks();stage(extra,53,215);
        }
        const bool endgame=keyBall(g.mode)>0 && l.n==1 && g.balls[l.idx[0]].num>=keyBall(g.mode)-2;
        if(tier()<2&&endgame&&time(225)) {
            kickPots();stage(extra,55,228);
        }
        if(tier()<2&&time(253)) {safeties();stage(safe,endgame?94:70,endgame?253:245);}
        if(tier()<1&&time(261)&&useFixedCue) {
            // Last resort: spread the kick angles, but only accept contacts verified by physics.
            for(int k=0;k<32&&time(261);++k) {
                Plan p{cue,k*PI/16,.77,0,2};keep(evaluate(p),p);
            }
        }
        if(ranked.empty() && hand && !useFixedCue) {
            Vec origin=cue;
            bool found=false;
            for(int ix=0;ix<20&&!found;++ix) for(int iy=0;iy<16&&!found;++iy) {
                Vec v=in.dArea?Vec{TABLE_X+TABLE_W*.206-4-ix*3.5,TABLE_Y+TABLE_H*.5+(iy%2?-1:1)*(iy/2)*8.5}:
                               Vec{TABLE_X+30+ix*44,TABLE_Y+30+iy*25};
                if(placement(v)) {origin=v;found=true;}
            }
            Vec target=l.n?pos(g.balls[l.idx[0]]):origin+Vec{1,0};
            if(found)return {origin,arg(target-origin),.68,0,2};
        }
        if(ranked.empty()) {
            if(l.n) {
                Vec t=pos(g.balls[l.idx[0]]);
                return {cue,arg(t-cue),.56,0,2};
            }
            return {cue,0,.50,0,2};
        }
        // Use near neighbours and two subpixel reconstructions to avoid a pocket-jaw fluke.
        // Jitter is only needed for the short, integer-coordinate referee protocol.
        bool rounded=true;
        for(const auto& b:g.balls) if (b.id!=0 && (b.x!=std::round(b.x)||b.y!=std::round(b.y))) {rounded=false;break;}
        auto top=ranked;
        if (!g.breakShot && top[0].first.tier==2 && time(261)) {
            const int m=std::min(4,(int)top.size());
            for(int i=0;i<m&&time(261);++i) if(top[i].first.tier==2) {
                const auto& p=top[i].second;
                for (double d:{-.037,.038,.095,-.085}) if(time(261) && p.p+d>=.1 && p.p+d<=1) {
                    Plan alt=p;alt.p+=d;
                    if(alt.cand) alt.cand=nullptr;
                    keep(evaluate(alt),alt);
                }
            }
            top=ranked;
        }
        Plan chosen=top[0].second;
        if(!time(286)||tier()<1)return chosen;
        std::vector<std::pair<double,int>> finalists;
        int wanted=top[0].first.tier;
        int m=std::min(g.breakShot?9:8,(int)top.size());
        for(int i=0;i<m&&time(288);++i) {
            auto& [base,p]=top[i];
            if(base.tier<wanted)break;
            double score=base.score;
            if(rounded) {
                Eval a=evaluate(p,1), b=evaluate(p,-1);
                if(base.tier==3) {
                    score=900 + 1250*(a.tier==3) + 1250*(b.tier==3) + std::min(a.tier,b.tier)*90 + base.score*.045;
                    if(std::min(a.tier,b.tier)<=0) score-=330;
                } else {
                    auto risk=[](int t){return t<0?420.:t==0?185.:0.;};
                    auto quality=[](const Eval& x){return x.tier>0&&x.tier<3?x.score:x.tier==3?640.:25.;};
                    score=.50*base.score+.25*quality(a)+.25*quality(b)-.43*(risk(a.tier)+risk(b.tier));
                }
            }
            finalists.push_back({score,i});
        }
        if(finalists.empty())return chosen;
        std::stable_sort(finalists.begin(),finalists.end(),[](auto a,auto b){return a.first>b.first;});
        chosen=top[finalists[0].second].second;
        if(wanted==3 || !time(282))return chosen;
        // In fixed-cue play, only spend another ply in the decisive rotation endgame.
        if(!hand && (g.mode!=M_SNOOKER6 && !endgame))return chosen;
        double best=-BIG;
        int beam=std::min(wanted==2?(hand || g.mode==M_SNOOKER6 ? 5 : 3):3,(int)finalists.size());
        for(int i=0;i<beam;++i) {
            if(i>0 && (!time(286) || end-Clock::now()<std::chrono::milliseconds(4)))break;
            auto [score,j]=finalists[i];
            if(i>0 && score<finalists[0].first-(wanted==2?115:68))break;
            const Plan& p=top[j].second;
            score+=follow(p,wanted);
            if(score>best){best=score;chosen=p;}
        }
        return chosen;
    }
};
} // namespace

#if defined(_WIN32)
#define YIGAN_EXPORT __declspec(dllexport)
#else
#define YIGAN_EXPORT __attribute__((visibility("default")))
#endif
extern "C" YIGAN_EXPORT const char* yigan_decide(const char* json) {
    static thread_local char out[256];
    const auto started=Clock::now();
    State s=parseState(json);
    if(s.balls.size()>=31) return s.cands.empty()?"{\"angle\":0,\"power\":50}":"{\"id\":\"A1\"}";
    Search search(s,started);
    Plan p=search.choose();
    double a=p.a/DEG;
    if (p.cand) {
        std::snprintf(out,sizeof out,"{\"id\":\"%s\",\"power\":%.8f,\"cueX\":%.7f,\"cueY\":%.7f}",p.cand->id.c_str(),p.p*100,p.from.x,p.from.y);
    } else if (search.hand && (!search.in.hasCue || sq(p.from-search.cue)>.1)) {
        std::snprintf(out,sizeof out,"{\"angle\":%.10f,\"power\":%.8f,\"cueX\":%.7f,\"cueY\":%.7f}",a,p.p*100,p.from.x,p.from.y);
    } else {
        std::snprintf(out,sizeof out,"{\"angle\":%.10f,\"power\":%.8f}",a,p.p*100);
    }
    return out;
}
