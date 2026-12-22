#include "player_api.h"
#include <chrono>
#include <cstdio>
using namespace yigan;
namespace {
using Clock=std::chrono::steady_clock;
struct Line {double a,p,q;};
Game restore(const State& s){
    Mode m=M_8BALL;
    for(int i=0;i<6;i++) if(s.game==modeName(Mode(i))) m=Mode(i);
    Game g=newGame(m); g.balls.clear(); g.R=s.R; g.breakShot=s.breakShot;
    g.current=s.current==1?1:0;
    g.openTable=s.openTable; g.ballOn=s.target;
    for(auto& b:s.balls){
        BallType t=b.id==0?CUE:b.type=='R'?RED:b.type=='C'?COLOR:b.num==8?EIGHT:b.num<8?SOLID:STRIPE;
        g.balls.push_back(makeBall(b.id,b.num,t,b.x,b.y,b.num));
    }
    // Group labels can be missing; the safety targets still encode ownership.
    if(m==M_8BALL&&!s.openTable){
        int group=-1;
        auto root=JParser(s.raw.c_str()).parse();
        auto label=root["players"][size_t(g.current)][size_t(2)].s();
        if(label=="S"||label=="solid"||label=="全色")group=0;
        if(label=="T"||label=="stripe"||label=="花色")group=1;
        if(group<0)
        for(auto& c:s.cands)if(c.target>0&&c.target!=8){group=typeOfNum(c.target);break;}
        if(group<0) group=countGroup(g,0,0)==0?0:1;
        g.players[g.current].group=group;g.players[1-g.current].group=1-group;
    }
    return g;
}
std::vector<Ball*> targets(Game& g){
    auto v=legalTargets(g);
    if(g.mode==M_8BALL&&!g.openTable){
        v.clear();for(auto& b:g.balls)if(b.active&&b.id&&b.num!=8&&typeOfNum(b.num)==g.players[g.current].group)v.push_back(&b);
        if(v.empty())for(auto& b:g.balls)if(b.active&&b.num==8)v.push_back(&b);
    }
    return v;
}
// Solve backwards from the desired stopping point. Half-step penetration
// compensates for the discrete collision normal in the 240 Hz integrator.
std::vector<Line> routes(Game& g,double extra=0){
    std::vector<Line> out;auto c=g.cueBall();if(!c)return out;
    double D=2*g.R;
    for(auto b:targets(g))for(auto& h:POCKETS){
        double x=h.x+(h.corner?(h.x<500?1:-1)*(g.R+2):0),y=h.y+(h.y<275?1:-1)*(g.R+1);
        double L=hypot2(x-b->x,y-b->y);if(L<1)continue;
        double u=(x-b->x)/L,v=(y-b->y)/L;
        double gx=b->x-D*u,gy=b->y-D*v;
        if(gx<48+g.R||gx>952-g.R||gy<48+g.R||gy>502-g.R)continue;
        double d=hypot2(gx-c->x,gy-c->y);if(d<.01)continue;
        double cosCut=((gx-c->x)*u+(gy-c->y)*v)/d;if(cosCut<.16)continue;
        if(!pathClear(g,c->x,c->y,gx,gy,c,b,D-.6)||!pathClear(g,b->x,b->y,x,y,c,b,D-.6))continue;
        double normal=sqrt(2*FRICTION*(L+extra)) *2/(1+BALL_E);
        double penetration=.5*DT*normal;
        double dx=gx+penetration*u-c->x,dy=gy+penetration*v-c->y;
        double dist=hypot2(dx,dy), impact=normal*dist/(dx*u+dy*v);
        double speed=sqrt(impact*impact+2*FRICTION*dist);
        if(speed>1520)continue;
        double q=cosCut*35-L*.055-d*.014+(h.corner?6:0)+(b->type==COLOR?b->num*4:0);
        out.push_back({atan2(dy,dx),clampd((speed-230)/1270,.1,1),q});
    }
    std::sort(out.begin(),out.end(),[](Line a,Line b){return a.q>b.q;});return out;
}
Line choose(Game& g,Clock::time_point start){
    auto c=g.cueBall(); auto ts=targets(g);if(!c||ts.empty())return {0,.7,0};
    auto expired=[&]{return Clock::now()-start>std::chrono::milliseconds(36);};
    Line best{0,0,-1e6};
    int hits=0;
    auto test=[&](Line l){
        Game t=g;auto r=playShot(t,l.a,l.p);
        if(r.foul||(r.win&&r.winner!=g.current))return;
        // Require the nearest ray intersection to be legal before any cushion.
        double ux=cos(l.a),uy=sin(l.a),nearD=1e9;
        Ball* first=nullptr;
        for(auto& b:g.balls)if(b.active&&b.id){
            double x=b.x-c->x,y=b.y-c->y,z=x*ux+y*uy,w=x*uy-y*ux;
            if(z<=0||fabs(w)>=2*g.R)continue;
            double d=z-sqrt(4*g.R*g.R-w*w);
            if(d<nearD){nearD=d;first=&b;}
        }
        if(!first||std::find(ts.begin(),ts.end(),first)==ts.end()||!t.firstContact||t.firstContact->id!=first->id)return;
        double x=c->x+nearD*ux,y=c->y+nearD*uy;
        if(x<50+g.R||x>950-g.R||y<50+g.R||y>500-g.R)return;
        double score=l.q*.08;
        if(r.win)score+=10000;
        else if(r.continueTurn){
            ++hits;score+=100+9*r.pottedCount+4*t.players[g.current].score+l.q*.48;
            auto next=routes(t);if(!next.empty())score+=30+.32*next.front().q+std::min(5,int(next.size()));
        }else{
            auto next=routes(t);if(!next.empty())score-=20+.4*next.front().q;
            for(auto b:targets(t))if(pathClear(t,t.cueBall()->x,t.cueBall()->y,b->x,b->y,t.cueBall(),b,2*t.R)) {score-=10;break;}
        }
        if(score>best.q)best={l.a,l.p,score};
    };
    if(!g.breakShot)for(double extra:{0.,6.,15.,32.,65.}){
        auto lines=routes(g,extra);int n=0;
        for(auto l:lines){if(expired()||hits>=4||best.q>9000)return best;
            if(++n>9)break;
            l.q-=extra*.25;test(l);
        }
        if(hits>=2)return best;
    }
    if(hits||best.q>9000)return best;
    // Search legal hits, including one-cushion escapes when snookered.
    for(int i=0;i<36&&!expired();i++){
        auto b=ts[i%ts.size()];double x=b->x,y=b->y;
        if(i>=12&&i<28){switch(i%4){case 0:x=2*(50+g.R)-x;break;case 1:x=2*(950-g.R)-x;break;case 2:y=2*(50+g.R)-y;break;default:y=2*(500-g.R)-y;}}
        double a=atan2(y-c->y,x-c->x),d=hypot2(x-c->x,y-c->y);
        double f=i==0?0:std::sin(i*2.4)*.88;
        double p=clampd((sqrt(940*(d+100+((i*173)%700)))-230)/1270,.14,1);
        test({a+asin(f*std::min(1.,2*g.R/d)),g.breakShot?1:p,0});
        if(best.q>9000||hits>=2||(i>=7&&best.q>=-1))break;
    }
    return best;
}
}
extern "C" __declspec(dllexport) const char* yigan_decide(const char* json){
    static thread_local std::string out;
    auto start=Clock::now();auto s=parseState(json);auto g=restore(s);
    auto l=choose(g,start);char buf[128];
    if(l.p<=0||!g.cueBall()||targets(g).empty()){
        out=s.cands.empty()?"{}":"{\"id\":\""+s.cands.front().id+"\"}";
        return out.c_str();
    }
    std::snprintf(buf,sizeof buf,"{\"angle\":%.10f,\"power\":%.9f}",l.a*57.29577951308232,l.p*100);
    out=buf;return out.c_str();
}
