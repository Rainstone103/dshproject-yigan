// algo.cpp — 一杆清台 C++ 算法 v5
// 重建物理引擎 + 解析滤波校准 + 全物理验证 + 走位/防守 + 自由球
#include "player_api.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace yigan;

namespace {

Mode modeFromGame(const std::string& s) {
    if (s.find("九球") != std::string::npos) return M_9BALL;
    if (s.find("十球") != std::string::npos) return M_10BALL;
    if (s.find("轮转") != std::string::npos) return M_ROTATION;
    if (s.find("6 红") != std::string::npos || s.find("6红") != std::string::npos) return M_SNOOKER6;
    if (s.find("斯诺克") != std::string::npos) return M_SNOOKER;
    return M_8BALL;
}

BallType ballTypeFromChar(char c) {
    switch (c) {
        case 'S': return SOLID; case 'T': return STRIPE; case 'E': return EIGHT;
        case 'R': return RED; case 'C': return COLOR; default: return CUE;
    }
}

struct Extra { std::vector<int> scores; std::vector<std::string> names; int myGroup = -1; };

Game buildGame(const State& st, Extra& ex) {
    Game g;
    g.mode = modeFromGame(st.game);
    g.R = st.R > 0 ? st.R : ((g.mode == M_SNOOKER || g.mode == M_SNOOKER6) ? 9.4 : 11.2);
    g.breakShot = st.breakShot; g.openTable = st.openTable; g.ballInHand = st.inHand;
    g.current = st.current; g.over = false; g.winner = -1;
    for (auto& b : st.balls)
        g.balls.push_back(makeBall(b.id, b.num, ballTypeFromChar(b.type), b.x, b.y,
                                   (b.type == 'C') ? b.num : 0, ""));
    JParser jp(st.raw.c_str());
    JVal root = jp.parse();
    if (root.isObj() && root["players"].isArr())
        for (size_t i = 0; i < root["players"].arr.size() && i < 2; i++) {
            const JVal& p = root["players"][(size_t)i];
            ex.names.push_back(p[0].s()); ex.scores.push_back((int)p[1].n());
        }
    for (int i = 0; i < 2; i++) {
        g.players[i].name = (size_t)i < ex.names.size() ? ex.names[i] : (i == 0 ? "P0" : "P1");
        g.players[i].score = (size_t)i < ex.scores.size() ? ex.scores[i] : 0;
        g.players[i].group = -1;
    }
    // 注意：cands[i].target 是球号 num（不是 id）
    if (g.mode == M_8BALL && !g.openTable) {
        int found = -1;
        for (auto& c : st.cands) {
            if (c.target == 8) continue;
            const Ball* b = nullptr;
            for (auto& bb : g.balls) if (bb.active && bb.num == c.target && bb.id != 0) { b = &bb; break; }
            if (b && b->type != EIGHT) { found = typeOfNum(b->num); break; }
        }
        if (found < 0) {
            int actS = 0, actT = 0;
            for (auto& b : g.balls) if (b.active && b.id != 0) {
                if (b.type == SOLID) actS++; else if (b.type == STRIPE) actT++;
            }
            found = (actS == 0 && actT > 0) ? 0 : (actT == 0 && actS > 0 ? 1 : 0);
        }
        g.players[g.current].group = found; g.players[1 - g.current].group = 1 - found;
        ex.myGroup = found;
    }
    if (g.mode == M_SNOOKER || g.mode == M_SNOOKER6) {
        bool sawRed = false, sawColor = false;
        for (auto& c : st.cands) {
            if (c.target == 0) sawRed = true;
            else if (c.target >= 2) sawColor = true;
        }
        g.ballOn = (sawColor && !sawRed) ? "color" : "red";
        int reds = 0;
        for (auto& b : g.balls) if (b.active && b.type == RED) reds++;
        g.redsLeft = reds;
        if (reds == 0 && g.ballOn == "red") g.ballOn = "last-color";
    }
    return g;
}

// 候选取目标（按球号解释）对应的在台合法球 id
inline void candTargetIds(const Game& g, const CandInfo& c, std::vector<int>& out) {
    out.clear();
    bool snooker = (g.mode == M_SNOOKER || g.mode == M_SNOOKER6);
    for (auto& b : g.balls) {
        if (!b.active || b.id == 0) continue;
        if (snooker) {
            if (c.target == 0 && b.type == RED) out.push_back(b.id);
            else if (c.target >= 2 && b.type == COLOR && b.value == c.target) out.push_back(b.id);
        } else {
            if (b.num == c.target) out.push_back(b.id);
        }
    }
}

// ---------------------------------------------------------------- 高速落袋判定
struct PK { double x, y, rc2, inner2; };
inline const PK* pkTable() {
    static PK pks[6];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 6; i++) {
            double rc = pocketCapture(POCKETS[i]);
            pks[i].x = POCKETS[i].x; pks[i].y = POCKETS[i].y;
            pks[i].rc2 = rc * rc; pks[i].inner2 = (rc * 0.35) * (rc * 0.35);
        }
        init = true;
    }
    return pks;
}
inline int nearestPkIdx(double x, double y, const PK* pks) {
    int best = 0; double bd = 1e18;
    for (int i = 0; i < 6; i++) {
        double dx = x - pks[i].x, dy = y - pks[i].y, d2 = dx * dx + dy * dy;
        if (d2 < bd) { bd = d2; best = i; }
    }
    return best;
}
inline bool capturedFast(double x, double y, double vx, double vy, const PK& p) {
    double rx = x - p.x, ry = y - p.y, d2 = rx * rx + ry * ry;
    if (d2 >= p.rc2) return false;
    if (d2 < p.inner2) return true;
    double sp = std::sqrt(vx * vx + vy * vy);
    if (sp < 1.0) return true;
    double dx = vx / sp, dy = vy / sp;
    double proj = rx * dx + ry * dy;
    double perp2 = std::max(0.0, d2 - proj * proj);
    double half = std::sqrt(std::max(0.0, p.rc2 - perp2));
    return (2.0 * half) > POCKET_PASS_TIME * sp;
}

struct FastTrace { bool hit=false, cuePocket=false, objPocket=false; double minD=1e9, perp=1e9; };
inline FastTrace fastTrace(double R, double cx0, double cy0, const Ball& target,
                           const PK& pTarget, double ang, double power) {
    FastTrace r;
    const double dt = DT;
    const PK* pks = pkTable();
    double sp = 230.0 + clampd(power, 0.1, 1.0) * 1270.0;
    double vx = std::cos(ang)*sp, vy = std::sin(ang)*sp;
    double cx = cx0, cy = cy0;
    const double tx = target.x, ty = target.y;
    double ux = pTarget.x - tx, uy = pTarget.y - ty;
    double ul = std::sqrt(ux*ux + uy*uy);
    if (ul < 1e-6) return r;
    ux /= ul; uy /= ul;
    const double xmin=TABLE_X+R, xmax=TABLE_X+TABLE_W-R, ymin=TABLE_Y+R, ymax=TABLE_Y+TABLE_H-R;
    const double twoR = 2*R;
    for (int s=0;s<1300;s++) {
        cx+=vx*dt; cy+=vy*dt;
        sp=std::sqrt(vx*vx+vy*vy); double dec=FRICTION*dt;
        if (sp<=dec) break;
        double ns=(sp-dec)/sp; vx*=ns; vy*=ns;
        if (capturedFast(cx,cy,vx,vy,pks[nearestPkIdx(cx,cy,pks)])) { r.cuePocket=true; return r; }
        if (cx<xmin) { cx=xmin; vx=std::fabs(vx)*CUSHION; }
        if (cx>xmax) { cx=xmax; vx=-std::fabs(vx)*CUSHION; }
        if (cy<ymin) { cy=ymin; vy=std::fabs(vy)*CUSHION; }
        if (cy>ymax) { cy=ymax; vy=-std::fabs(vy)*CUSHION; }
        double dx=tx-cx, dy=ty-cy, d2=dx*dx+dy*dy;
        if (d2<twoR*twoR) {
            double d=std::sqrt(d2);
            if (d<0.0001) { dx=0.01; dy=0; d=0.01; }
            double nx=dx/d, ny=dy/d, overlap=twoR-d;
            cx-=nx*overlap*0.5; cy-=ny*overlap*0.5;
            double ox=tx+nx*overlap*0.5, oy=ty+ny*overlap*0.5;
            double rel=-(vx*nx+vy*ny);
            if (rel<0) {
                double imp=-(1+BALL_E)*rel*0.5;
                double ovx=imp*nx, ovy=imp*ny;
                r.hit=true;
                double x=ox,y=oy;
                for (int k=0;k<1300;k++) {
                    x+=ovx*dt; y+=ovy*dt;
                    double ov=std::sqrt(ovx*ovx+ovy*ovy), d2f=FRICTION*dt;
                    if (ov<=d2f) break;
                    double n2=(ov-d2f)/ov; ovx*=n2; ovy*=n2;
                    if (capturedFast(x,y,ovx,ovy,pks[nearestPkIdx(x,y,pks)])) { r.objPocket=true; return r; }
                    if (x<xmin) { x=xmin; ovx=std::fabs(ovx)*CUSHION; }
                    if (x>xmax) { x=xmax; ovx=-std::fabs(ovx)*CUSHION; }
                    if (y<ymin) { y=ymin; ovy=std::fabs(ovy)*CUSHION; }
                    if (y>ymax) { y=ymax; ovy=-std::fabs(ovy)*CUSHION; }
                    double dP=std::fabs(ux*(y-pTarget.y)-uy*(x-pTarget.x));
                    if (dP<r.perp) r.perp=dP;
                    double dC=std::sqrt((x-pTarget.x)*(x-pTarget.x)+(y-pTarget.y)*(y-pTarget.y));
                    if (dC<r.minD) r.minD=dC;
                }
                return r;
            }
        }
        if (s>20 && (cx-tx)*vx+(cy-ty)*vy>0 && d2>900) break;
    }
    return r;
}

inline bool clearPath(Game& g, double ax, double ay, double bx, double by,
                      int ig1, int ig2, double thr) {
    for (auto& b : g.balls) {
        if (!b.active || b.id == ig1 || b.id == ig2) continue;
        if (segDist(ax, ay, bx, by, b.x, b.y) < thr) return false;
    }
    return true;
}

inline int firstContactFast(Game& g, double ang, double power) {
    Ball* cue = g.cueBall();
    if (!cue) return -1;
    const double R = g.R, dt = DT;
    double sp = 230.0 + clampd(power, 0.1, 1.0) * 1270.0;
    double vx = std::cos(ang)*sp, vy = std::sin(ang)*sp;
    double cx = cue->x, cy = cue->y;
    const double xmin=TABLE_X+R, xmax=TABLE_X+TABLE_W-R, ymin=TABLE_Y+R, ymax=TABLE_Y+TABLE_H-R;
    const double twoR2 = 4*R*R;
    for (int s=0;s<1400;s++) {
        cx+=vx*dt; cy+=vy*dt;
        sp=std::sqrt(vx*vx+vy*vy); double dec=FRICTION*dt;
        if (sp<=dec) return -1;
        double ns=(sp-dec)/sp; vx*=ns; vy*=ns;
        if (cx<xmin) { cx=xmin; vx=std::fabs(vx)*CUSHION; }
        if (cx>xmax) { cx=xmax; vx=-std::fabs(vx)*CUSHION; }
        if (cy<ymin) { cy=ymin; vy=std::fabs(vy)*CUSHION; }
        if (cy>ymax) { cy=ymax; vy=-std::fabs(vy)*CUSHION; }
        for (auto& b : g.balls) {
            if (!b.active || b.id == 0) continue;
            double dx=b.x-cx, dy=b.y-cy, d2=dx*dx+dy*dy;
            if (d2<twoR2 && d2>1e-8) {
                double d=std::sqrt(d2);
                if (vx*(dx/d)+vy*(dy/d) > 0) return b.id;
            }
        }
    }
    return -1;
}

// ---------------------------------------------------------------- 评估
int openPotLines(Game& g) {
    Ball* cue = g.cueBall();
    if (!cue) return 0;
    auto targets = legalTargets(g);
    int cnt = 0;
    for (auto* t : targets) for (auto& p : POCKETS) {
        Vec u = normv(p.x - t->x, p.y - t->y);
        double gx = t->x - u.x * 2 * g.R, gy = t->y - u.y * 2 * g.R;
        double margin = g.R + 1.5;
        if (gx < TABLE_X + margin || gx > TABLE_X + TABLE_W - margin ||
            gy < TABLE_Y + margin || gy > TABLE_Y + TABLE_H - margin) continue;
        Vec cd = normv(gx - cue->x, gy - cue->y);
        double cut = std::acos(clampd(cd.x * u.x + cd.y * u.y, -1, 1)) * 180.0 / PI;
        if (cut > 65) continue;
        if (clearPath(g, cue->x, cue->y, gx, gy, 0, t->id, 2 * g.R - 0.5) &&
            clearPath(g, t->x, t->y, p.x, p.y, t->id, 0, 2 * g.R - 0.5)) cnt++;
    }
    return cnt;
}

struct Eval { double score=-1e9; bool valid=false, win=false, lose=false, foul=false, potted=false; int pottedCount=0; };

double bestNextPotEase(Game& g) {
    Ball* cue=g.cueBall(); if (!cue||!cue->active) return -200.0;
    std::vector<Ball*> targets=legalTargets(g);
    double best=-300.0;
    for (auto* t : targets) for (auto& p : POCKETS) {
        Vec u=normv(p.x-t->x,p.y-t->y);
        double gx=t->x-u.x*2*g.R, gy=t->y-u.y*2*g.R, margin=g.R+1.5;
        if (gx<TABLE_X+margin||gx>TABLE_X+TABLE_W-margin||gy<TABLE_Y+margin||gy>TABLE_Y+TABLE_H-margin) continue;
        double cd=hypot2(gx-cue->x,gy-cue->y); if (cd<2*g.R) continue;
        Vec cdir=normv(gx-cue->x,gy-cue->y);
        double cutDeg=std::acos(clampd(cdir.x*u.x+cdir.y*u.y,-1,1))*180.0/PI;
        if (cutDeg>75) continue;
        double od=hypot2(p.x-t->x,p.y-t->y);
        double sc=1000-cutDeg*9-cd*0.16-od*0.30;
        if (!p.corner) sc-=12;
        if (sc>best) best=sc;
    }
    return best;
}

Eval evaluateShot(Game& g, double angle, double power, double posWeight=0.20) {
    Eval e;
    Game t=g; t.pottedThisShot.clear(); t.firstContact=nullptr;
    shoot(t,angle,power);
    ShotResult sr=resolveShot(t);
    e.foul=sr.foul; e.pottedCount=sr.pottedCount; e.valid=true;
    if (sr.win) { e.win=true; e.lose=(sr.winner!=g.current); e.score=e.lose?-100000.0:100000.0; return e; }
    if (sr.foul) { e.score=-4000.0-0.30*std::max(0.0,bestNextPotEase(t)); return e; }
    double sc=0.0; int shooter=g.current;
    for (int id : t.pottedThisShot) {
        if (id==0) continue;
        Ball* b=t.findById(id); if (!b) continue;
        if (g.mode==M_8BALL) {
            if (b->num==8) {}
            else if (g.openTable||g.players[shooter].group<0||typeOfNum(b->num)==g.players[shooter].group) sc+=120.0;
            else sc-=180.0;
        } else if (g.mode==M_9BALL||g.mode==M_10BALL) sc+=150.0;
        else if (g.mode==M_ROTATION) sc+=b->num*(sr.continueTurn?12.0:8.0);
        else sc+=(b->type==RED?20.0:b->value*24.0);
    }
    e.potted=sr.pottedCount>0;
    if (sr.continueTurn) sc+=40.0;
    double nextEase=bestNextPotEase(t);
    if (sr.continueTurn) sc+=posWeight*nextEase;
    else sc-=posWeight*0.85*std::max(0.0,nextEase);
    if (g.mode==M_8BALL && g.openTable && sr.continueTurn && g.players[shooter].group>=0) {
        int cnt=0; for (auto& b : t.balls) if (b.active && b.num!=8 && typeOfNum(b.num)==g.players[shooter].group) cnt++;
        sc+=(7-cnt)*6.0;
    }
    if (g.mode==M_SNOOKER||g.mode==M_SNOOKER6||g.mode==M_ROTATION)
        sc+=(t.players[shooter].score-t.players[1-shooter].score)*1.5;
    e.score=sc; return e;
}

struct CalResult { bool found=false; double angle=0, power=0.5; Eval eval; };
CalResult calibratePot(Game& g, double cueX, double cueY, int targetId, int pocketIdx,
                       double posWeight, int maxVerify=5) {
    CalResult best;
    const Ball* tb=g.findById(targetId);
    if (!tb||!tb->active||pocketIdx<0||pocketIdx>=6) return best;
    const PK& P=pkTable()[pocketIdx];
    double ux=P.x-tb->x, uy=P.y-tb->y, ul=std::sqrt(ux*ux+uy*uy);
    if (ul<1e-6) return best;
    ux/=ul; uy/=ul;
    double gx=tb->x-ux*2*g.R, gy=tb->y-uy*2*g.R, margin=g.R+1.0;
    if (gx<TABLE_X+margin||gx>TABLE_X+TABLE_W-margin||gy<TABLE_Y+margin||gy>TABLE_Y+TABLE_H-margin) return best;
    double a0=std::atan2(gy-cueY,gx-cueX), cd=hypot2(gx-cueX,gy-cueY), od=ul;
    if (cd<2*g.R) return best;
    Vec cdir=normv(gx-cueX,gy-cueY);
    double cutCos=clampd(cdir.x*ux+cdir.y*uy,0.05,1.0);
    double vneed=std::sqrt(2*FRICTION*std::max(10.0,od-8.0))/(0.9725*cutCos);
    double vc=std::sqrt(vneed*vneed+2*FRICTION*cd);
    double pmin=clampd((vc-230.0)/1270.0-0.02,0.12,0.96);
    if (!clearPath(g,cueX,cueY,gx,gy,0,targetId,2*g.R-1.5)) return best;
    if (!clearPath(g,tb->x,tb->y,P.x,P.y,targetId,0,2*g.R-1.5)) return best;
    struct Cand { double da,p,perp,margin; };
    std::vector<Cand> cands;
    const double daStep=0.055*PI/180.0; const int daRange=34;
    const double pStep=0.025;
    double cap = pocketCapture(POCKETS[pocketIdx]);
    for (int tier=0; tier<2; tier++) {
        double reqMargin = cap - (tier==0 ? 6.0 : 0.0);
        for (double p=std::max(0.12,pmin-0.06); p<=std::min(0.98,pmin+0.26)+1e-6; p+=pStep) {
            for (int ia=-daRange;ia<=daRange;ia++) {
                double a=a0+ia*daStep;
                FastTrace tr=fastTrace(g.R,cueX,cueY,*tb,P,a,p);
                if (tr.objPocket && !tr.cuePocket && tr.minD < reqMargin)
                    cands.push_back({ia*daStep,p,tr.perp,cap-tr.minD});
            }
        }
        if (!cands.empty()) break;
    }
    if (cands.empty()) return best;
    std::sort(cands.begin(),cands.end(),[](const Cand& x,const Cand& y){
        return x.p*2.0 + std::fabs(x.da)*14.0 - std::min(x.margin,12.0)*1.5 + x.perp*0.002
             < y.p*2.0 + std::fabs(y.da)*14.0 - std::min(y.margin,12.0)*1.5 + y.perp*0.002;
    });
    int verified=0; double lastP=-10;
    for (auto& c : cands) {
        if (verified>=maxVerify) break;
        if (std::fabs(c.p-lastP)<0.035) continue;
        lastP=c.p;
        Eval ev=evaluateShot(g,a0+c.da,c.p,posWeight);
        verified++;
        if (ev.foul||ev.lose) continue;
        if (ev.potted && (!best.found || ev.score>best.eval.score)) {
            best.found=true; best.angle=a0+c.da; best.power=c.p; best.eval=ev;
        }
    }
    return best;
}

} // namespace

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static std::string out;
    State st=parseState(stateJson);
    Extra ex; Game g=buildGame(st,ex);
    Ball* cue=g.cueBall();
    if (!cue) { out="{\"angle\":0,\"power\":50}"; return out.c_str(); }
    const double posWeight=0.20;
    double cueX=cue->x, cueY=cue->y;
    std::vector<Ball*> targets=legalTargets(g);
    if (targets.empty()) for (auto& b : g.balls) if (b.active&&b.id!=0) targets.push_back(&b);
    auto isLegalId=[&](int id){ for (auto* b:targets) if (b->id==id) return true; return false; };

    // ---------------- 开球 ----------------
    if (st.breakShot) {
        Ball* apex=nullptr;
        for (auto* b : targets) if (!apex||b->x<apex->x) apex=b;
        if (!apex) apex=targets[0];
        double a0=std::atan2(apex->y-cue->y,apex->x-cue->x), bestA=a0, bestP=0.96;
        Eval best;
        for (int ia=-8;ia<=8;ia++) for (double p : {0.75,0.85,0.92,0.97,1.0}) {
            double a=a0+ia*0.0025;
            Game t=g; t.pottedThisShot.clear(); t.firstContact=nullptr;
            shoot(t,a,p); ShotResult sr=resolveShot(t);
            double sc=0; if (sr.foul) sc-=5000;
            sc+=sr.pottedCount*160.0; if (sr.continueTurn) sc+=160;
            sc+=bestNextPotEase(t)*0.18 + openPotLines(t)*12.0;
            sc+=p*80.0;  // 开球尽量大力打散
            if (sc>best.score) { best.score=sc; bestA=a; bestP=p; }
        }
        char buf[128]; std::snprintf(buf,sizeof buf,"{\"angle\":%.3f,\"power\":%.1f}",bestA*180.0/PI,bestP*100.0);
        out=buf; return out.c_str();
    }

    // ---------------- 自由球：只能返回候选 id 来摆放白球 ----------------
    if (st.inHand && !st.cands.empty()) {
        Eval best; std::string bestId; double bestP=0.5;
        std::vector<int> tids;
        for (auto& c : st.cands) {
            if (c.pocket.empty()) continue;
            int pi=-1; for (int i=0;i<6;i++) if (POCKETS[i].name==c.pocket) { pi=i; break; }
            if (pi<0) continue;
            double px=c.cueX, py=c.cueY;
            if (px<TABLE_X+g.R||px>TABLE_X+TABLE_W-g.R||py<TABLE_Y+g.R||py>TABLE_Y+TABLE_H-g.R) continue;
            candTargetIds(g,c,tids);
            for (int tid : tids) {
                if (!isLegalId(tid)) continue;
                const Ball* tb=g.findById(tid); if (!tb||!tb->active) continue;
                Game tg=g; Ball* tc=tg.cueBall(); if (!tc) continue;
                tc->x=px; tc->y=py;
                Vec u=normv(POCKETS[pi].x-tb->x,POCKETS[pi].y-tb->y);
                double gx=tb->x-u.x*2*tg.R, gy=tb->y-u.y*2*tg.R;
                double a=std::atan2(gy-py,gx-px);
                for (double p=0.14;p<=0.94;p+=0.05) {
                    Eval ev=evaluateShot(tg,a,p,posWeight);
                    if (ev.foul||ev.lose||!ev.potted) continue;
                    if (!best.valid||ev.score>best.score) { best=ev; bestId=c.id; bestP=p; }
                }
            }
        }
        if (best.valid && best.score>-1000) {
            char buf[128]; std::snprintf(buf,sizeof buf,"{\"id\":\"%s\",\"power\":%.0f}",bestId.c_str(),bestP*100.0);
            out=buf; return out.c_str();
        }
        out="{\"id\":\"" + st.cands[0].id + "\"}"; return out.c_str();
    }

    // ---------------- 生成进攻路线 ----------------
    struct Plan { int targetId, pocketIdx; double cueX,cueY,order; std::string candId; };
    std::vector<Plan> plans;
    std::vector<int> tids;
    for (auto& c : st.cands) {
        if (c.pocket.empty()) continue;
        int pi=-1; for (int i=0;i<6;i++) if (POCKETS[i].name==c.pocket) { pi=i; break; }
        if (pi<0) continue;
        candTargetIds(g,c,tids);
        for (int tid : tids) {
            if (!isLegalId(tid)) continue;
            plans.push_back({tid,pi,cueX,cueY,c.cutDeg,c.id});
        }
    }
    std::sort(plans.begin(),plans.end(),[](const Plan& a,const Plan& b){return a.order<b.order;});
    if (plans.size()>12) plans.resize(12);

    Eval bestEval; double bestAngle=0,bestPower=0.5;
    for (auto& pl : plans) {
        CalResult cr=calibratePot(g,pl.cueX,pl.cueY,pl.targetId,pl.pocketIdx,posWeight,5);
        if (cr.found && (!bestEval.valid || cr.eval.score>bestEval.score)) {
            bestEval=cr.eval; bestAngle=cr.angle; bestPower=cr.power;
        }
    }

    // ---------------- 安全球 / 防犯规 ----------------
    if (!bestEval.valid || bestEval.score < 0) {
        // 按距白球远近排序目标，限制数量
        std::vector<Ball*> near = targets;
        std::sort(near.begin(), near.end(), [&](Ball* a, Ball* b) {
            return hypot2(a->x-cueX,a->y-cueY) < hypot2(b->x-cueX,b->y-cueY);
        });
        if (near.size() > 6) near.resize(6);
        Eval bestSafe; double sa=0,sp=0.45; int checked=0;
        for (double p : {0.45, 0.32, 0.65}) {
            std::vector<double> angles;
            for (auto* t : near) {
                double a0=std::atan2(t->y-cueY,t->x-cueX);
                for (int ia=-20;ia<=20;ia++) {
                    double a=a0+ia*0.012;
                    if (firstContactFast(g,a,p)==t->id) angles.push_back(a);
                }
            }
            for (double a : angles) {
                if (checked>=30) break;
                Eval ev=evaluateShot(g,a,p,posWeight); checked++;
                if (ev.foul||ev.lose) continue;
                if (!bestSafe.valid||ev.score>bestSafe.score) { bestSafe=ev; sa=a; sp=p; }
            }
            if (bestSafe.valid && checked>=12) break;
        }
        if (!bestSafe.valid) {
            for (auto* t : near) {
                double a=std::atan2(t->y-cueY,t->x-cueX);
                for (double p : {0.25,0.4,0.6,0.85}) {
                    Eval ev=evaluateShot(g,a,p,posWeight);
                    if (ev.foul||ev.lose) continue;
                    if (!bestSafe.valid||ev.score>bestSafe.score) { bestSafe=ev; sa=a; sp=p; }
                }
            }
        }
        if (bestSafe.valid && (!bestEval.valid||bestSafe.score>bestEval.score)) {
            bestEval=bestSafe; bestAngle=sa; bestPower=sp;
        }
    }

    char buf[192];
    if (!bestEval.valid) {
        if (!st.cands.empty()) std::snprintf(buf,sizeof buf,"{\"id\":\"%s\"}",st.cands[0].id.c_str());
        else { double a=targets.empty()?0:std::atan2(targets[0]->y-cueY,targets[0]->x-cueX);
               std::snprintf(buf,sizeof buf,"{\"angle\":%.2f,\"power\":35}",a*180.0/PI); }
        out=buf; return out.c_str();
    }
    std::snprintf(buf,sizeof buf,"{\"angle\":%.3f,\"power\":%.1f}",bestAngle*180.0/PI,bestPower*100.0);
    out=buf; return out.c_str();
}
