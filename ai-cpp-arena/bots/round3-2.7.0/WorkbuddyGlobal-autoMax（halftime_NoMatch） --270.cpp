// Offline, simulation-driven player. Standard C++17; only this file is submitted.
#include "player_api.h"
#include <array>
#include <chrono>
#include <limits>
#include <cstdint>
#include <cstdlib>

using namespace yigan;
namespace player {
constexpr int MAX_BALLS = 40;
constexpr double DEG = PI / 180.0;
using Clock = std::chrono::steady_clock;

// Fixed storage avoids allocations in the inner physics loop. The order of
// integration, pockets, collisions and cushions matches yigan_sim.h exactly.
struct World {
    std::array<Ball, MAX_BALLS> b{};
    int n = 0, first = -1, np = 0;
    std::array<int, MAX_BALLS> pots{};
    double R = 11.2;
    int cueIndex() const { for (int i=0;i<n;++i) if (b[i].id==0) return i; return -1; }
    int index(int id) const { for(int i=0;i<n;++i) if(b[i].id==id) return i; return -1; }
};
World worldOf(const Game& g) {
    World w; w.R=g.R; w.n=std::min(MAX_BALLS,(int)g.balls.size());
    for(int i=0;i<w.n;++i) w.b[i]=g.balls[i];
    return w;
}
void pot(World& w,int i) {
    w.b[i].active=false; w.b[i].vx=w.b[i].vy=0;
    w.pots[w.np++]=w.b[i].id;
}
void fastShoot(World& w,double angle,double power) {
    int ci=w.cueIndex(); w.np=0; w.first=-1;
    if(ci<0 || !w.b[ci].active) return;
    double speed=230+clampd(power,0.1,1.0)*1270;
    w.b[ci].vx=std::cos(angle)*speed; w.b[ci].vy=std::sin(angle)*speed;
    int list[MAX_BALLS];
    for(int step=0;step<STEP_CAP;++step) {
        int n=0; bool moving=false;
        for(int i=0;i<w.n;++i) if(w.b[i].active) {
            list[n++]=i;
            if(w.b[i].vx*w.b[i].vx+w.b[i].vy*w.b[i].vy>REST_SPEED*REST_SPEED) moving=true;
        }
        if(!moving) return;
        for(int k=0;k<n;++k) {
            Ball& b=w.b[list[k]];
            b.x+=b.vx*DT; b.y+=b.vy*DT;
            double sp=std::sqrt(b.vx*b.vx+b.vy*b.vy);
            if(sp>0) {
                double dec=FRICTION*DT;
                if(sp<=dec) b.vx=b.vy=0;
                else { double ns=(sp-dec)/sp; b.vx*=ns; b.vy*=ns; }
            }
        }
        for(int k=0;k<n;++k) {
            int i=list[k]; Ball& b=w.b[i];
            int pk=(b.y>TABLE_Y+TABLE_H/2?3:0)+(b.x>725?2:b.x>275?1:0);
            double dx=b.x-POCKETS[pk].x,dy=b.y-POCKETS[pk].y,best=dx*dx+dy*dy;
            double r=pocketCapture(POCKETS[pk]);
            if(best<r*r && !pocketPassesThrough(b,POCKETS[pk])) pot(w,i);
        }
        for(int k=0;k<n;++k) {
            Ball& a=w.b[list[k]]; if(!a.active) continue;
            for(int l=k+1;l<n;++l) {
                Ball& b=w.b[list[l]]; if(!b.active) continue;
                double dx=b.x-a.x,dy=b.y-a.y,diam=2*w.R;
                if(std::fabs(dx)>=diam || std::fabs(dy)>=diam) continue;
                double d=std::sqrt(dx*dx+dy*dy); if(d>=diam) continue;
                if(d<0.0001) {dx=0.01;dy=0;d=0.01;}
                double nx=dx/d,ny=dy/d,overlap=diam-d;
                a.x-=nx*overlap*0.5; a.y-=ny*overlap*0.5;
                b.x+=nx*overlap*0.5; b.y+=ny*overlap*0.5;
                double rel=(b.vx-a.vx)*nx+(b.vy-a.vy)*ny;
                if(rel<0) {
                    double imp=-(1+BALL_E)*rel*0.5;
                    a.vx-=imp*nx; a.vy-=imp*ny; b.vx+=imp*nx; b.vy+=imp*ny;
                    if(w.first<0 && (a.id==0 || b.id==0)) w.first=(a.id==0 ? list[l] : list[k]);
                }
            }
        }
        for(int k=0;k<n;++k) {
            int i=list[k]; Ball& b=w.b[i]; if(!b.active) continue;
            if(b.x<TABLE_X-w.R*2 || b.x>TABLE_X+TABLE_W+w.R*2 ||
               b.y<TABLE_Y-w.R*2 || b.y>TABLE_Y+TABLE_H+w.R*2) {
                int pk=(b.y>TABLE_Y+TABLE_H/2?3:0)+(b.x>725?2:b.x>275?1:0);
                double dx=b.x-POCKETS[pk].x,dy=b.y-POCKETS[pk].y,best=dx*dx+dy*dy;
                double r=pocketMouth(POCKETS[pk])*3.2;
                if(best<r*r) {pot(w,i);continue;}
                b.x=clampd(b.x,TABLE_X+w.R,TABLE_X+TABLE_W-w.R);
                b.y=clampd(b.y,TABLE_Y+w.R,TABLE_Y+TABLE_H-w.R);
                b.vx=b.vy=0;continue;
            }
            if(b.x<TABLE_X+w.R) {b.x=TABLE_X+w.R;b.vx=std::fabs(b.vx)*CUSHION;}
            if(b.x>TABLE_X+TABLE_W-w.R) {b.x=TABLE_X+TABLE_W-w.R;b.vx=-std::fabs(b.vx)*CUSHION;}
            if(b.y<TABLE_Y+w.R) {b.y=TABLE_Y+w.R;b.vy=std::fabs(b.vy)*CUSHION;}
            if(b.y>TABLE_Y+TABLE_H-w.R) {b.y=TABLE_Y+TABLE_H-w.R;b.vy=-std::fabs(b.vy)*CUSHION;}
        }
    }
    for(int i=0;i<w.n;++i) if(w.b[i].active) w.b[i].vx=w.b[i].vy=0;
}

bool snooker(const Game& g) {return g.mode==M_SNOOKER || g.mode==M_SNOOKER6;}
int ownCount(const Game& g,int group) {
    int n=0;for(const auto& b:g.balls) if(b.active && b.id && b.num!=8 && typeOfNum(b.num)==group) ++n;return n;
}
std::vector<int> targets(const Game& g) {
    std::vector<int> v;
    if(g.mode==M_9BALL || g.mode==M_10BALL || g.mode==M_ROTATION) {
        int low=100,id=-1;
        for(const auto& b:g.balls) if(b.active && b.id && b.num<low) {low=b.num;id=b.id;}
        if(id>=0) v.push_back(id);
        return v;
    }
    if(g.mode==M_8BALL) {
        int group=g.players[g.current].group;
        bool eightOnly=!g.openTable && group>=0 && ownCount(g,group)==0;
        for(const auto& b:g.balls) if(b.active && b.id) {
            if(eightOnly ? b.num==8 : b.num!=8 && (g.openTable || group<0 || typeOfNum(b.num)==group)) v.push_back(b.id);
        }
    } else {
        int val=std::atoi(g.ballOn.c_str());
        for(const auto& b:g.balls) if(b.active && b.id) {
            if(g.ballOn=="red" ? b.type==RED : (b.type==COLOR && (g.ballOn=="color" || g.ballOn=="last-color" || b.value==val))) v.push_back(b.id);
        }
    }
    return v;
}
bool contains(const std::vector<int>& ids,int id) {return std::find(ids.begin(),ids.end(),id)!=ids.end();}

const BallInfo* inputTarget(const State& st,int target) {
    // Referee JSON uses ball numbers for pool, but IDs for snooker reds.
    bool isSnooker=st.game.find("斯诺克")!=std::string::npos || st.game.find("snooker")!=std::string::npos;
    if(!isSnooker) for(const auto& b:st.balls) if(b.id && b.num==target) return &b;
    return findBall(st,target);
}

Game reconstruct(const State& st,const JVal& root) {
    Game g;g.breakShot=st.breakShot;g.openTable=st.openTable;g.ballInHand=st.inHand;
    g.current=std::max(0,std::min(1,st.current));g.R=st.R;
    if(st.game.find("6")!=std::string::npos && st.game.find("斯诺克")!=std::string::npos) g.mode=M_SNOOKER6;
    else if(st.game.find("斯诺克")!=std::string::npos || st.game=="snooker") g.mode=M_SNOOKER;
    else if(st.game.find("九")!=std::string::npos || st.game=="9ball") g.mode=M_9BALL;
    else if(st.game.find("十")!=std::string::npos || st.game=="10ball") g.mode=M_10BALL;
    else if(st.game.find("轮转")!=std::string::npos || st.game=="rotation") g.mode=M_ROTATION;
    else if(st.game=="snooker6") g.mode=M_SNOOKER6;
    for(const auto& bi:st.balls) {
        BallType t=CUE;
        if(bi.type=='S') t=SOLID;else if(bi.type=='T') t=STRIPE;else if(bi.type=='E') t=EIGHT;
        else if(bi.type=='R') t=RED;else if(bi.type=='C') t=COLOR;
        g.balls.push_back(makeBall(bi.id,bi.num,t,bi.x,bi.y,t==COLOR?bi.num:0));
        if(t==RED) ++g.redsLeft;
    }
    if(!g.findById(0)) g.balls.insert(g.balls.begin(),makeBall(0,0,CUE,248,275));
    Ball* q=g.findById(0);
    if(st.cue.size()==2) {q->x=st.cue[0];q->y=st.cue[1];}
    else if(!st.cands.empty()) {q->x=st.cands[0].cueX;q->y=st.cands[0].cueY;}
    g.ballOn=st.target;
    if(snooker(g)) {
        if(g.ballOn!="red" && g.ballOn!="color" && g.ballOn!="last-color" && std::atoi(g.ballOn.c_str())==0) {
            const BallInfo* t=st.cands.empty()?nullptr:inputTarget(st,st.cands[0].target);
            g.ballOn=t && t->type=='C' ? "color" : "red";
        }
    }
    for(int i=0;i<2;++i) {
        const JVal& p=root["players"][(size_t)i];
        g.players[i].name=p[0].s();g.players[i].score=(int)p[1].n();
        const JVal& gr=p[2];
        if(gr.isNum()) g.players[i].group=(int)gr.n(-1);
        else {
            const std::string& s=gr.s();
            if(s=="S" || s=="solid" || s=="solids" || s=="全色" || s=="0") g.players[i].group=0;
            else if(s=="T" || s=="stripe" || s=="stripes" || s=="花色" || s=="1") g.players[i].group=1;
        }
    }
    if(g.mode==M_8BALL && !g.openTable && g.players[g.current].group<0) {
        for(const auto& c:st.cands) {
            const BallInfo* b=inputTarget(st,c.target);
            if(b && b->num && b->num!=8) {g.players[g.current].group=typeOfNum(b->num);break;}
        }
        if(g.players[g.current].group<0) {
            if(st.target.find("全")!=std::string::npos || st.target=="S") g.players[g.current].group=0;
            else if(st.target.find("花")!=std::string::npos || st.target=="T") g.players[g.current].group=1;
            else {
                // Only the eight remains as a legal candidate: use the group
                // already cleared, rather than the opponent's remaining balls.
                g.players[g.current].group=ownCount(g,0)==0 ? 0 : 1;
            }
        }
        g.players[1-g.current].group=1-g.players[g.current].group;
    }
    return g;
}

struct Seed {
    double angle=0,power=0.5,score=0,cut=0;
    int target=-1,pocket=-1;
    double qx=0,qy=0;bool placed=false,bank=false;
    double aimX=0,aimY=0;bool combination=false;
};
struct Choice {
    Seed s; Game after; ShotResult result;
    double value=-1e20;int points=0,robust=0;
};
struct Search {
    Clock::time_point start=Clock::now();
    int trials=0;double limit=35;
    bool time(double cap=-1) const {
        return std::chrono::duration<double,std::milli>(Clock::now()-start).count() >= (cap<0 ? limit : cap);
    }
};

std::vector<Seed> makeSeeds(Game& g,bool hand=false) {
    std::vector<Seed> v;Ball* cue=g.cueBall();if(!cue) return v;
    for(int id:targets(g)) {
        Ball* b=g.findById(id);if(!b) continue;
        for(int p=0;p<6;++p) {
            const Pocket& pk=POCKETS[p];Cand c;
            if(potCandidate(g,cue,b,pk,cue->x,cue->y,c)) {
                Seed s;s.angle=c.angle;s.power=c.power;s.score=c.score;s.cut=c.cutDeg;
                s.target=id;s.pocket=p;s.qx=cue->x;s.qy=cue->y;v.push_back(s);
            }
            if(hand) {
                Vec d=normv(pk.x-b->x,pk.y-b->y);
                for(double dist:{75.0,125.0,200.0}) {
                    double x=b->x-d.x*dist,y=b->y-d.y*dist;
                    if(x<TABLE_X+g.R+2 || x>TABLE_X+TABLE_W-g.R-2 || y<TABLE_Y+g.R+2 || y>TABLE_Y+TABLE_H-g.R-2) continue;
                    bool valid=true;
                    for(const auto& o:g.balls) if(o.active && o.id && hypot2(x-o.x,y-o.y)<2*g.R+2) valid=false;
                    if(!valid || !potCandidate(g,cue,b,pk,x,y,c)) continue;
                    Seed s;s.angle=c.angle;s.power=c.power;s.score=c.score;s.cut=c.cutDeg;
                    s.target=id;s.pocket=p;s.qx=x;s.qy=y;s.placed=true;v.push_back(s);
                    break;
                }
            }
        }
    }
    if(g.mode==M_9BALL || g.mode==M_10BALL) {
        Ball* key=nullptr;int num=g.mode==M_9BALL?9:10;
        for(auto& b:g.balls) if(b.active && b.num==num) key=&b;
        auto legal=targets(g);
        Ball* low=legal.empty()?nullptr:g.findById(legal[0]);
        if(key && low && key!=low) for(int p=0;p<6;++p) {
            Vec kd=normv(POCKETS[p].x-key->x,POCKETS[p].y-key->y);
            double kx=key->x-2*g.R*kd.x,ky=key->y-2*g.R*kd.y;
            Vec ld=normv(kx-low->x,ky-low->y);
            double gx=low->x-2*g.R*ld.x,gy=low->y-2*g.R*ld.y;
            Vec cd=normv(gx-cue->x,gy-cue->y);
            double cc=cd.x*ld.x+cd.y*ld.y,kc=ld.x*kd.x+ld.y*kd.y;
            if(cc<0.4 || kc<0.4 || gx<TABLE_X+g.R || gx>TABLE_X+TABLE_W-g.R || gy<TABLE_Y+g.R || gy>TABLE_Y+TABLE_H-g.R) continue;
            if(!pathClear(g,cue->x,cue->y,gx,gy,cue,low,2*g.R-0.5) ||
               !pathClear(g,low->x,low->y,kx,ky,low,key,2*g.R-0.5) ||
               !pathClear(g,key->x,key->y,POCKETS[p].x,POCKETS[p].y,key,low,2*g.R-0.5)) continue;
            double d0=hypot2(gx-cue->x,gy-cue->y),d1=hypot2(kx-low->x,ky-low->y);
            double d2=std::max(0.0,hypot2(key->x-POCKETS[p].x,key->y-POCKETS[p].y)-15);
            double e=0.9725;
            double speed=std::sqrt(2*FRICTION*(d0+(d1+d2/(e*e*kc*kc))/(e*e*cc*cc)));
            Seed s;s.target=low->id;s.pocket=p;s.angle=std::atan2(gy-cue->y,gx-cue->x);
            s.power=clampd((speed-230)/1270+0.03,0.1,1.0);s.cut=std::acos(cc)/DEG;
            s.combination=true;s.aimX=kx;s.aimY=ky;
            s.score=1320-s.cut*8-std::acos(kc)/DEG*5-(d0+d1+d2)*0.2;
            v.push_back(s);
        }
    }
    std::sort(v.begin(),v.end(),[](const Seed&a,const Seed&b){return a.score>b.score;});
    return v;
}

// The engine's resolveShot is used unchanged, including color respots and
// game-end handling. All local predictions therefore obey the referee rules.
Choice run(const Game& g,const Seed& s,const std::vector<int>& legal,Search& ctx,bool eval=true);
double position(Game& g) {
    auto v=makeSeeds(g);if(v.empty()) return 0;
    double x=clampd((v[0].score-220)/780,0,1);
    double second=v.size()>1 ? clampd((v[1].score-250)/800,0,1) : 0;
    return 100*x+16*second+std::min(10.0,(double)v.size());
}
double defensiveValue(Game& g) {
    Ball* cue=g.cueBall();if(!cue) return -1000;
    double risk=position(g),bestVisibility=0,minDist=1e6;
    auto ids=targets(g);
    for(int id:ids) {
        Ball* t=g.findById(id);if(!t) continue;
        double d=hypot2(cue->x-t->x,cue->y-t->y);minDist=std::min(minDist,d);
        bool clear=pathClear(g,cue->x,cue->y,t->x,t->y,cue,t,2*g.R-0.1);
        if(clear) bestVisibility=std::max(bestVisibility,1.0-clampd(d/1200,0,0.9));
    }
    return -risk*0.95-bestVisibility*24+clampd(minDist/50,0,15)+(bestVisibility==0 ? 25 : 0);
}
Choice run(const Game& g,const Seed& s,const std::vector<int>& legal,Search& ctx,bool eval) {
    Choice c;c.s=s;++ctx.trials;
    World w=worldOf(g);int qi=w.cueIndex();
    if(qi>=0 && s.placed) {w.b[qi].x=s.qx;w.b[qi].y=s.qy;}
    fastShoot(w,s.angle,s.power);
    c.after=g;c.after.balls.clear();c.after.balls.reserve(w.n);
    for(int i=0;i<w.n;++i) c.after.balls.push_back(w.b[i]);
    c.after.firstContact=w.first<0 ? nullptr : &c.after.balls[w.first];
    c.after.pottedThisShot.assign(w.pots.begin(),w.pots.begin()+w.np);
    bool goodFirst=w.first>=0 && contains(legal,w.b[w.first].id);
    bool cueSafe=qi>=0 && w.b[qi].active;
    int shooter=g.current;
    c.result=resolveShot(c.after);
    c.after.firstContact=nullptr; // Never leave a pointer into a copied Game.
    if(c.result.win) {
        c.value=c.result.winner==shooter && goodFirst && cueSafe ? 100000 : -100000;return c;
    }
    if(!goodFirst || !cueSafe || c.result.foul) {c.value=-10000;return c;}
    for(int k=0;k<w.np;++k) {
        int i=w.index(w.pots[k]);if(i<0 || w.b[i].id==0) continue;
        c.points+=snooker(g)?(w.b[i].type==RED?1:w.b[i].value):(g.mode==M_ROTATION?w.b[i].num:1);
    }
    if(c.result.continueTurn) {
        double progress=snooker(g)?15*c.points : (g.mode==M_ROTATION?9*c.points:95*c.points);
        c.value=180+progress+(eval?position(c.after)*1.1:0);
        if(g.mode==M_8BALL && !g.openTable) {
            int own=g.players[shooter].group;
            if(own>=0) {
                int left=ownCount(c.after,own);
                c.value+=12*(7-left);
                if(left==0) c.value+=35;
            }
        }
        c.value-=s.power*3;
    } else {
        c.after.current=1-shooter;
        c.value=eval?defensiveValue(c.after):-100;
    }
    return c;
}
void keep(std::vector<Choice>& choices,Choice&& c) {
    if(c.value<-1000) return;
    for(auto& old:choices) {
        if(old.s.target==c.s.target && old.s.pocket==c.s.pocket &&
           std::fabs(old.s.power-c.s.power)<0.025 && std::fabs(old.s.angle-c.s.angle)<0.08*DEG &&
           old.s.placed==c.s.placed) {
            if(c.value>old.value) old=std::move(c);
            return;
        }
    }
    choices.push_back(std::move(c));
    std::sort(choices.begin(),choices.end(),[](const Choice&a,const Choice&b){return a.value>b.value;});
    if(choices.size()>14) choices.resize(14);
}

double estimatedPower(const Game& g,const Seed& s) {
    const Ball* b=nullptr;const Ball* q=nullptr;
    for(const auto& x:g.balls) {if(x.id==s.target) b=&x;if(x.id==0) q=&x;}
    if(!b || !q || s.pocket<0 || s.combination || s.bank) return s.power;
    double qx=s.placed?s.qx:q->x,qy=s.placed?s.qy:q->y;
    double d1=std::max(0.0,hypot2(b->x-qx,b->y-qy)-2*g.R);
    double d2=std::max(0.0,hypot2(b->x-POCKETS[s.pocket].x,b->y-POCKETS[s.pocket].y)-15);
    double cs=std::max(0.22,std::cos(s.cut*DEG)*0.9725);
    double sp=std::sqrt(2*FRICTION*(d1+d2/(cs*cs)));
    return clampd((sp-230)/1270+0.025,0.1,1.0);
}

// Solve the discrete-time contact point, not the continuous ghost-ball
// approximation. At first overlap, the collision normal must point at the
// pocket. This removes most of the systematic cut-angle calibration error.
double correctedAngle(const Game& g,const Seed& s,double power) {
    if(s.pocket<0) return s.angle;
    const Ball* t=nullptr;const Ball* q=nullptr;
    for(const auto& b:g.balls) {if(b.id==s.target) t=&b;if(b.id==0) q=&b;}
    if(!t || !q) return s.angle;
    double qx=s.placed?s.qx:q->x,qy=s.placed?s.qy:q->y;
    Vec d=normv(((s.combination || s.bank)?s.aimX:POCKETS[s.pocket].x)-t->x,((s.combination || s.bank)?s.aimY:POCKETS[s.pocket].y)-t->y);
    double vx=t->x-qx,vy=t->y-qy,diam=2*g.R;
    double ghost=hypot2(vx-diam*d.x,vy-diam*d.y);
    double proj=vx*d.x+vy*d.y,perp=std::max(0.0,vx*vx+vy*vy-proj*proj);
    double speed=230+clampd(power,0.1,1.0)*1270,distance=0,previous=0;
    for(int step=0;step<1600 && speed>REST_SPEED;++step) {
        previous=distance;distance+=speed*DT;speed=std::max(0.0,speed-FRICTION*DT);
        if(distance+1e-8<ghost) continue;
        if(distance*distance<perp) return s.angle;
        double l=proj-std::sqrt(distance*distance-perp);
        if(l<=0 || l>diam) return s.angle;
        double ax=vx-l*d.x,ay=vy-l*d.y;
        double ratio=previous/distance;
        double dx=vx-ax*ratio,dy=vy-ay*ratio;
        if(dx*dx+dy*dy<diam*diam-1e-7) return s.angle;
        return std::atan2(ay,ax);
    }
    return s.angle;
}

bool exploreSeed(const Game& g,const Seed& seed,const std::vector<int>& legal,
                 Search& ctx,std::vector<Choice>& out,double cap,int rings=5) {
    double p0=estimatedPower(g,seed);
    double powers[]={p0,clampd(p0+0.055,0.1,1.0),seed.power,0.45,0.55,0.65,0.35,0.75,0.9};
    bool found=false;
    for(int ring=0;ring<=rings;++ring) {
        for(int sign=ring==0?0:-1;sign<=1;sign+=2) {
            if(ctx.time(cap)) return found;
            Seed s=seed;s.angle+=sign*ring*0.15*DEG;
            for(int k=0;k<9;++k) {
                if(k && std::fabs(powers[k]-powers[k-1])<0.008) continue;
                if(ctx.time(cap)) return found;
                s.power=powers[k];s.angle=correctedAngle(g,seed,s.power)+sign*ring*0.15*DEG;
                Choice c=run(g,s,legal,ctx);
                bool ok=c.value>150;
                keep(out,std::move(c));
                if(ok) {
                    found=true;
                    // Keep an alternative speed for position, then move to
                    // another seed rather than exhausting an easy pot.
                    if(k+1<9 && !ctx.time(cap)) {s.power=powers[k+1];s.angle=correctedAngle(g,seed,s.power)+sign*ring*0.15*DEG;keep(out,run(g,s,legal,ctx));}
                    return true;
                }
            }
        }
    }
    return found;
}

std::vector<Seed> bankSeeds(Game& g) {
    std::vector<Seed> v;Ball* cue=g.cueBall();if(!cue) return v;
    for(int id:targets(g)) {
        Ball* t=g.findById(id);if(!t) continue;
        for(int p=0;p<6;++p) for(int rail=0;rail<4;++rail) {
            double x=POCKETS[p].x,y=POCKETS[p].y;
            double wall=rail==0?TABLE_X+g.R:rail==1?TABLE_X+TABLE_W-g.R:rail==2?TABLE_Y+g.R:TABLE_Y+TABLE_H-g.R;
            // Normal velocity is multiplied by CUSHION at the rail;
            // a plain mirror would systematically miss the outgoing line.
            if(rail<2) x=wall+(wall-x)/CUSHION;else y=wall+(wall-y)/CUSHION;
            Vec d=normv(x-t->x,y-t->y);
            double gx=t->x-2*g.R*d.x,gy=t->y-2*g.R*d.y;
            if(gx<TABLE_X+g.R || gx>TABLE_X+TABLE_W-g.R || gy<TABLE_Y+g.R || gy>TABLE_Y+TABLE_H-g.R) continue;
            Vec cd=normv(gx-cue->x,gy-cue->y);double cs=cd.x*d.x+cd.y*d.y;
            if(cs<0.4 || !pathClear(g,cue->x,cue->y,gx,gy,cue,t,2*g.R-0.5)) continue;
            double denominator=rail<2?d.x:d.y;if(std::fabs(denominator)<1e-8) continue;
            double a=(wall-(rail<2?t->x:t->y))/denominator;if(a<=0) continue;
            double bx=t->x+a*d.x,by=t->y+a*d.y;
            if(bx<TABLE_X+g.R-0.1 || bx>TABLE_X+TABLE_W-g.R+0.1 || by<TABLE_Y+g.R-0.1 || by>TABLE_Y+TABLE_H-g.R+0.1) continue;
            if(!pathClear(g,t->x,t->y,bx,by,t,cue,2*g.R-0.5) ||
               !pathClear(g,bx,by,POCKETS[p].x,POCKETS[p].y,t,cue,2*g.R-0.5)) continue;
            Seed s;s.target=id;s.pocket=p;s.bank=true;s.angle=std::atan2(gy-cue->y,gx-cue->x);
            s.cut=std::acos(clampd(cs,-1,1))/DEG;
            double normal=rail<2?d.x:d.y;
            double retain=1-(1-CUSHION*CUSHION)*normal*normal;
            double leg2=hypot2(POCKETS[p].x-bx,POCKETS[p].y-by);
            double cueDist=hypot2(gx-cue->x,gy-cue->y),transfer=0.9725*cs;
            double speed=std::sqrt(2*FRICTION*(cueDist+(a+std::max(0.0,leg2-15)/retain)/(transfer*transfer)));
            s.power=clampd((speed-230)/1270+0.025,0.1,1.0);
            s.aimX=x;s.aimY=y;
            s.score=700-s.cut*8-(a+leg2)*0.2;v.push_back(s);
        }
    }
    std::sort(v.begin(),v.end(),[](const Seed&a,const Seed&b){return a.score>b.score;});return v;
}

void searchSafety(const Game& g,const std::vector<int>& legal,Search& ctx,std::vector<Choice>& out) {
    const Ball* q=nullptr;for(const auto& b:g.balls) if(b.id==0) q=&b;if(!q) return;
    std::vector<int> ordered=legal;
    auto targetScore=[&](int id) {
        const Ball* t=nullptr;for(const auto& b:g.balls) if(b.id==id) t=&b;
        if(!t) return -1e9;
        bool clear=true;
        for(const auto& b:g.balls) if(b.active && b.id && b.id!=id && segDist(q->x,q->y,t->x,t->y,b.x,b.y)<2*g.R) clear=false;
        return (clear?2000.0:0.0)-hypot2(t->x-q->x,t->y-q->y);
    };
    std::sort(ordered.begin(),ordered.end(),[&](int a,int b){return targetScore(a)>targetScore(b);});
    for(int id:ordered) {
        const Ball* t=nullptr;for(const auto& b:g.balls) if(b.id==id) t=&b;if(!t) continue;
        double d=hypot2(t->x-q->x,t->y-q->y),a=std::atan2(t->y-q->y,t->x-q->x);
        double cone=std::asin(clampd(2*g.R/std::max(d,2*g.R),0,1))*0.92;
        double p=clampd((std::sqrt(2*FRICTION*std::max(0.0,d-2*g.R))+65-230)/1270,0.1,1.0);
        for(double f:{0.0,-0.7,0.7,-0.95,0.95,-0.35,0.35}) {
            for(double pw:{p,clampd(p+0.11,0.1,1.0),0.45,0.65,0.9}) {
                if(ctx.time()) return;
                Seed s;s.target=id;s.angle=a+f*cone;s.power=pw;keep(out,run(g,s,legal,ctx));
            }
        }
    }
    // Consider all visible legal balls before spending time on long kicks.
    for(int id:ordered) {
        const Ball* t=nullptr;for(const auto& b:g.balls) if(b.id==id) t=&b;if(!t) continue;
        // One-cushion kick: a hidden legal ball is better than a guaranteed foul.
        for(int rail=0;rail<4;++rail) {
            double x=t->x,y=t->y;
            if(rail==0) x=TABLE_X+g.R+(TABLE_X+g.R-x)/CUSHION;
            else if(rail==1) x=TABLE_X+TABLE_W-g.R+(TABLE_X+TABLE_W-g.R-x)/CUSHION;
            else if(rail==2) y=TABLE_Y+g.R+(TABLE_Y+g.R-y)/CUSHION;
            else y=TABLE_Y+TABLE_H-g.R+(TABLE_Y+TABLE_H-g.R-y)/CUSHION;
            double ang=std::atan2(y-q->y,x-q->x);
            for(double offset:{0.0,-0.3,0.3,-0.7,0.7}) for(double pw:{0.5,0.7,0.9}) {
                if(ctx.time()) return;
                Seed s;s.target=id;s.angle=ang+offset*DEG;s.power=pw;keep(out,run(g,s,legal,ctx));
            }
        }
    }
}

void breakSearch(const Game& g,const std::vector<int>& legal,Search& ctx,std::vector<Choice>& out) {
    const Ball* q=nullptr;const Ball* apex=nullptr;
    for(const auto& b:g.balls) {if(b.id==0) q=&b;else if(!apex && b.active) apex=&b;}
    if(!q || !apex) return;
    double a=std::atan2(apex->y-q->y,apex->x-q->x);
    for(double offset:{0.0,0.3,-0.3,0.6,-0.6,1.0,-1.0,1.4,-1.4,1.8,-1.8}) {
        for(double p:{0.95,0.8,1.0,0.65}) {
            if(ctx.time(22)) return;
            Seed s;s.angle=a+offset*DEG;s.power=p;s.target=apex->id;
            keep(out,run(g,s,legal,ctx));
        }
    }
}

void refine(const Game& g,const std::vector<int>& legal,Search& ctx,std::vector<Choice>& out) {
    if(out.empty() || out[0].value<150) return;
    std::vector<Choice> base=out;int n=std::min(4,(int)base.size());
    for(int i=0;i<n;++i) {
        Seed s=base[i].s;
        for(double dp:{-0.025,0.025,-0.06,0.06,-0.1,0.1}) {
            if(ctx.time(25)) return;
            s.power=clampd(base[i].s.power+dp,0.1,1.0);
            s.angle=correctedAngle(g,base[i].s,s.power);
            keep(out,run(g,s,legal,ctx));
        }
        for(double da:{-0.12,0.12,-0.24,0.24}) {
            if(ctx.time(25)) return;
            s=base[i].s;s.angle+=da*DEG;keep(out,run(g,s,legal,ctx));
        }
    }
}

// Integer observations conceal +/-0.5 pixel real positions. Prefer a broad
// success basin to a single lucky trajectory, especially near cushions.
void robustRank(const Game& g,const std::vector<int>& legal,Search& ctx,std::vector<Choice>& out) {
    if(out.empty()) return;
    int n=std::min(6,(int)out.size());
    bool rounded=true;
    for(const auto& b:g.balls) if(std::fabs(b.x-std::round(b.x))>1e-7 || std::fabs(b.y-std::round(b.y))>1e-7) rounded=false;
    double width=rounded?0.98:0.2;
    std::array<int,6> samples{},good{},bad{};
    for(int k=0;k<6;++k) for(int i=0;i<n;++i) {
        if(ctx.time(32)) goto finish;
        Game jitter=g;
        for(auto& b:jitter.balls) {
            b.x+=(((b.id*17+k*13)%23)/22.0-0.5)*width;
            b.y+=(((b.id*11+k*7)%19)/18.0-0.5)*width;
        }
        Choice test=run(jitter,out[i].s,legal,ctx,false);
        ++samples[i];good[i]+=test.value>150;bad[i]+=test.value<-1000;
    }
finish:
    for(int i=0;i<n;++i) {
        if(!samples[i]) {out[i].value-=90;continue;}
        double hit=(good[i]+1.0)/(samples[i]+1.0),foul=bad[i]/(samples[i]+1.0);
        if(out[i].value>150) {
            double base=out[i].value>90000?1500:out[i].value;
            out[i].value=base*hit-80*(1-hit)-420*foul;
            out[i].robust=good[i];
        } else out[i].value-=420*foul;
    }
    // Candidates not tested must not beat a tested reliable shot by default.
    for(int i=n;i<(int)out.size();++i) out[i].value=out[i].value>150 ? out[i].value*0.35-80 : out[i].value-50;
    std::sort(out.begin(),out.end(),[](const Choice&a,const Choice&b){return a.value>b.value;});
}

void lookAhead(Search& ctx,std::vector<Choice>& out) {
    if(out.empty() || out[0].value<150 || out[0].value>90000) return;
    int n=std::min(4,(int)out.size());
    std::vector<double> bonus(n,0);
    for(int i=0;i<n;++i) {
        if(ctx.time(34)) break;
        Game g=out[i].after;if(!out[i].result.continueTurn || out[i].result.win) continue;
        auto seeds=makeSeeds(g);auto legal=targets(g);std::vector<Choice> next;
        for(int k=0;k<std::min(3,(int)seeds.size());++k) {
            if(ctx.time(34)) break;
            exploreSeed(g,seeds[k],legal,ctx,next,34,2);
            if(!next.empty() && next[0].value>90000) break;
        }
        if(!next.empty() && next[0].value>150) {
            bonus[i]=next[0].value>90000 ? 500 : 100+next[0].points*(snooker(g)?12:20)+position(next[0].after)*0.25;
        } else if(!seeds.empty()) bonus[i]=-30;
    }
    for(int i=0;i<n;++i) out[i].value+=bonus[i];
    std::sort(out.begin(),out.end(),[](const Choice&a,const Choice&b){return a.value>b.value;});
}

void defensiveLookAhead(Search& ctx,std::vector<Choice>& out) {
    if(out.empty() || out[0].value>150) return;
    int n=std::min(5,(int)out.size());
    for(int i=0;i<n;++i) {
        if(ctx.time(34)) break;
        Game opp=out[i].after;
        auto seeds=makeSeeds(opp);auto legal=targets(opp);
        if(seeds.empty()) {out[i].value+=35;continue;}
        double now=std::chrono::duration<double,std::milli>(Clock::now()-ctx.start).count();
        double cap=std::min(34.0,now+2.5);
        std::vector<Choice> replies;
        for(int j=0;j<std::min(3,(int)seeds.size()) && !ctx.time(cap);++j) {
            exploreSeed(opp,seeds[j],legal,ctx,replies,cap,2);
            if(!replies.empty() && replies[0].value>90000) break;
        }
        if(!replies.empty() && replies[0].value>90000) out[i].value-=800;
        else if(!replies.empty() && replies[0].value>150)
            out[i].value-=110+replies[0].points*12+position(replies[0].after)*0.35;
        else out[i].value+=25;
    }
    std::sort(out.begin(),out.end(),[](const Choice&a,const Choice&b){return a.value>b.value;});
}

Seed decide(Game& g,const State& st,Search& ctx) {
    auto legal=targets(g);std::vector<Choice> choices;
    if(g.breakShot && !snooker(g)) breakSearch(g,legal,ctx,choices);
    else {
        // A null cue has no valid current position: only incoming placement
        // candidates can establish it through a real candidate ID.
        auto seeds=st.cue.empty()?std::vector<Seed>{}:makeSeeds(g);
        // Incoming candidates can encode a free-ball placement that the local
        // simplified referee cannot reproduce itself. Respect that placement.
        if(st.inHand || st.cue.empty()) {
            for(const auto& c:st.cands) {
                const BallInfo* bi=inputTarget(st,c.target);
                if(!bi || !contains(legal,bi->id)) continue;
                Ball* t=g.findById(bi->id);Ball* q=g.cueBall();if(!t || !q) continue;
                for(int p=0;p<6;++p) if(c.pocket==POCKETS[p].name || c.pocket==POCKETS[p].id) {
                    Cand cc;
                    if(potCandidate(g,q,t,POCKETS[p],c.cueX,c.cueY,cc)) {
                        Seed s;s.angle=cc.angle;s.power=cc.power;s.score=cc.score;s.cut=cc.cutDeg;
                        s.target=t->id;s.pocket=p;s.qx=c.cueX;s.qy=c.cueY;
                        s.placed=st.cue.empty() || st.inHand || std::fabs(q->x-c.cueX)>0.01 || std::fabs(q->y-c.cueY)>0.01;
                        seeds.push_back(s);
                    }
                }
            }
            std::sort(seeds.begin(),seeds.end(),[](const Seed&a,const Seed&b){return a.score>b.score;});
        }
        int count=std::min(16,(int)seeds.size());
        for(int i=0;i<count;++i) {
            if(ctx.time(21)) break;
            double cap=std::min(21.0,5.0+i*1.2);
            if(ctx.time(cap)) cap=std::min(21.0,std::chrono::duration<double,std::milli>(Clock::now()-ctx.start).count()+1.4);
            exploreSeed(g,seeds[i],legal,ctx,choices,cap,6);
            if(!choices.empty() && choices[0].value>90000 && choices.size()>3) break;
        }
        if(choices.empty() || choices[0].value<150) {
            auto banks=bankSeeds(g);
            for(int i=0;i<std::min(6,(int)banks.size()) && !ctx.time(26);++i)
                exploreSeed(g,banks[i],legal,ctx,choices,26,4);
        }
    }
    if(choices.empty() || choices[0].value<150) searchSafety(g,legal,ctx,choices);
    else {
        refine(g,legal,ctx,choices);
        // Nine-ball favors immediate combination/run-out opportunities;
        // ten-ball and point games benefit more from a wider success basin.
        if(g.mode==M_9BALL) lookAhead(ctx,choices);
        else {
            robustRank(g,legal,ctx,choices);
            if(!choices.empty() && choices[0].value>110) lookAhead(ctx,choices);
            else searchSafety(g,legal,ctx,choices);
        }
    }
    if(!choices.empty() && choices[0].value<150) defensiveLookAhead(ctx,choices);
    if(!choices.empty()) return choices[0].s;
    // Last-resort legal target. No invalid candidate IDs are ever returned.
    Seed s;Ball* q=g.cueBall();Ball* t=legal.empty()?nullptr:g.findById(legal[0]);
    if(q && t) {s.angle=std::atan2(t->y-q->y,t->x-q->x);s.target=t->id;s.power=0.6;}
    return s;
}
} // namespace player

extern "C" __declspec(dllexport)
const char* yigan_decide(const char* stateJson) {
    static thread_local std::string out;
    try {
        player::Search ctx;
        State st=parseState(stateJson);
        JVal root=JParser(stateJson).parse();
        Game g=player::reconstruct(st,root);
        player::Seed s=player::decide(g,st,ctx);
        char buf[384];
        // Include a real candidate ID for placements: older referees only read
        // cue coordinates from that ID. For normal shots, use full precision.
        const CandInfo* placement=nullptr;
        if(s.placed) for(const auto& c:st.cands)
            if(std::fabs(c.cueX-s.qx)<0.05 && std::fabs(c.cueY-s.qy)<0.05) {placement=&c;break;}
        if(!placement && st.cue.empty() && !st.cands.empty()) {
            std::snprintf(buf,sizeof buf,"{\"id\":\"%s\",\"power\":%.6f,\"reason\":\"placement-fallback\"}",st.cands[0].id.c_str(),st.cands[0].powerPct);
            out=buf;
            return out.c_str();
        }
        if(placement)
            std::snprintf(buf,sizeof buf,"{\"id\":\"%s\",\"angle\":%.9f,\"power\":%.9f,\"cue\":[%.6f,%.6f],\"reason\":\"search-placement\"}",placement->id.c_str(),s.angle/player::DEG,s.power*100,s.qx,s.qy);
        else
            std::snprintf(buf,sizeof buf,"{\"angle\":%.9f,\"power\":%.9f,\"reason\":\"physics-search\"}",s.angle/player::DEG,s.power*100);
        out=buf;
    } catch(...) {
        out="{\"angle\":0,\"power\":40,\"reason\":\"fallback\"}";
    }
    return out.c_str();
}
