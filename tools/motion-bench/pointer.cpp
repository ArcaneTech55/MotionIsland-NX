// Pointer quality in pixels of a 1920x1080 picture: a simulated hand, a Joy-Con's samples and radio, 60 reads a second.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
#include "motion_pointing.h"
using namespace fusion;
constexpr float R=0.0174532925f; constexpr double PI=3.14159265358979;
struct Hand { // yaw, pitch in rad over time: sway + tremor + min-jerk moves
  std::vector<double> t0,dur,ax,ay; std::vector<double> f,px,py,am; double tremor,sway; std::vector<std::pair<double,double>> tab;
  Hand(int seed,double tr,double sw,int kind):tremor(tr),sway(sw){ std::mt19937 g(seed); { std::mt19937 q(seed+99); std::normal_distribution<double> n(0,1); double fr=9.5+1.5*n(q)*.7,a[2]={1,1},b[2]={0,0}; for(int i=0;i<12400;++i){ fr+=(9.5-fr)*.002+.06*n(q); fr=std::clamp(fr,6.5,13.); double c=std::cos(2*PI*fr*.005),s=std::sin(2*PI*fr*.005),r=std::exp(-PI*1.5*.005),e=std::sqrt(1-r*r); for(int k=0;k<2;++k){double u=r*(a[k]*c-b[k]*s)+e*n(q);b[k]=r*(a[k]*s+b[k]*c)+e*n(q);a[k]=u;} tab.push_back({a[0],a[1]}); } } std::uniform_real_distribution<double> u(0,1);
    for(int i=0;i<24;++i){ f.push_back(7.5+4.5*u(g)); px.push_back(2*PI*u(g)); py.push_back(2*PI*u(g)); am.push_back(1); }
    for(int i=0;i<10;++i){ f.push_back(0.15+1.1*u(g)); px.push_back(2*PI*u(g)); py.push_back(2*PI*u(g)); am.push_back(0); }
    double t=3; double x=0,y=0; while(t<58&&kind){ double nx=(u(g)*2-1)*28,ny=(u(g)*2-1)*18; if(kind==2){nx=x+(u(g)*2-1)*3;ny=y+(u(g)*2-1)*2;}
      double d=std::hypot(nx-x,ny-y),T=kind==2?0.25+0.1*u(g):0.18+d*0.008*(0.7+u(g)); t0.push_back(t);dur.push_back(T);ax.push_back((nx-x)*R);ay.push_back((ny-y)*R);x=nx;y=ny;t+=T+0.6+0.5*u(g);} }
  void base(double t,double&x,double&y)const{ x=y=0; for(size_t i=0;i<t0.size();++i){ double k=(t-t0[i])/dur[i]; k=k<0?0:k>1?1:k; double s=k*k*k*(10-15*k+6*k*k); x+=ax[i]*s;y+=ay[i]*s; } }
  void at(double t,double&x,double&y)const{ base(t,x,y); static const bool wander=getenv("WANDER")!=nullptr; if(wander&&!tab.empty()){ double z=std::max(0.,t/.005); size_t i=std::min((size_t)z,tab.size()-2); double k=z-i; x+=(tab[i].first*(1-k)+tab[i+1].first*k)*tremor*R; y+=(tab[i].second*(1-k)+tab[i+1].second*k)*tremor*R; } for(size_t i=wander?24:0;i<f.size();++i){ double a=(am[i]?tremor*std::sqrt(2/24.):sway*std::sqrt(2/10.))*R; x+=a*std::sin(2*PI*f[i]*t+px[i]); y+=a*std::sin(2*PI*f[i]*t+py[i]); } }
  Quat q(double t)const{ double x,y; at(t,x,y); return Unit(Turned({0,0,(float)-x})*Turned({(float)y,0,0})); }
};
static const int S0=getenv("SEED0")?atoi(getenv("SEED0")):0;
int main(int argc,char**argv){ const int nSeed=getenv("SEEDS")?atoi(getenv("SEEDS")):4; float ahead=argc>1?atof(argv[1])/1000:0.008f; const float ys=35*R,ps=25*R; const char*names[]={"still","aim","small"};
  struct Case{const char*n;double tr,sw;} cs[]={{"steady",.02,.10},{"normal",.05,.2},{"shaky",.12,.35}};
  for(int kind=argc>2?atoi(argv[2]):0;kind<(argc>2?atoi(argv[2])+1:3);++kind) for(auto&c:cs){ double half=0,left=0,left2=0; long nh=0; double jit=0,over=0,rough=0,lagA=0,lagB=0,worst=0,stillmove=0; long nj=0,nr=0,no=0; for(int seed=1+S0;seed<=nSeed+S0;++seed){
    Hand h(seed*7+kind,c.tr,c.sw,kind); std::mt19937 g(seed); std::normal_distribution<float> n(0,1); std::uniform_real_distribution<double> u(0,1);
    Tracker tr; pointing::Pointer p; pointing::SampleAge age; double next=0; int made=0; std::vector<std::pair<double,int>> pk; // arrival, last sample
    const int N=60*200; std::vector<Quat> qs(N+1); for(int i=0;i<=N;++i) qs[i]=h.q(i*0.005);
    for(int i=3;i<=N;i+=3) pk.push_back({i*0.005+0.003+0.0015*std::fabs(n(g)),i}); size_t pi=0; V3 bias{n(g)*.0005f,n(g)*.0005f,n(g)*.0005f};
    std::vector<double> X,Y,T; std::vector<double> bx,by; double t=0.1;
    for(int fr=0;t<59;++fr,t+=1/59.94+0.0004*(u(g)-.5)*0){ double read=t+0.0002*n(g); while(pi<pk.size()&&std::ceil(pk[pi].first/0.004)*0.004<=read){ int to=pk[pi].second; std::vector<int> todo; for(int s=made+1;s<=to;++s) todo.push_back(s); double arrive=std::ceil(pk[pi].first/0.004)*0.004; (void)arrive; ++pi;
          for(int s:todo){ age.Take(0.005f); (void)s; } age.Arrived(arrive);
          for(size_t k=0;k<todo.size();++k){ int s=todo[k]; Quat d=Unit(Conj(qs[s-1])*qs[s]); const double sn=std::sqrt(double(d.x)*d.x+double(d.y)*d.y+double(d.z)*d.z), w=2*std::atan2(sn,std::fabs(double(d.w))); const float sg=d.w<0?-1:1; V3 r{0,0,0}; if(sn>1e-12) r=V3{d.x,d.y,d.z}*float(sg*w/sn/0.005);
            r=r+bias+V3{n(g),n(g),n(g)}*0.0022f; V3 up=Back(qs[s],{0,0,1}); V3 acc=up*-1.f+V3{n(g),n(g),n(g)}*0.004f; tr.Update(r,acc,0.005f); if(!p.placed&&tr.seconds>.3f) p.Centre(tr.Attitude(),true,false);
            if(p.placed) p.Update(tr,0.005f,ys,ps,age.Age(read)+ahead); } made=to; }
      if(!p.placed||t<2.5) continue; double hx,hy; h.at(t,hx,hy); X.push_back(p.aheadX*960);Y.push_back(p.aheadY*540);T.push_back(t); }
    // the ideal pointer: the hand itself without tremor's delay, projected; offset removed by the median at rest
    auto ideal=[&](double tt,double&x,double&y,bool clean){ double a,b; if(clean) h.base(tt,a,b); else h.at(tt,a,b); x=std::tan(a)/std::tan(ys)*960; y=-std::tan(b)/std::cos(a)/std::tan(ps)*540; };
    // latency: least squares shift over moving frames
    if(kind){ double best=1e30; for(int ms=-40;ms<=60;ms+=2){ double e=0; double mx=0,my=0; long m=0; for(int pass=0;pass<2;++pass) for(size_t i=0;i<X.size();i+=3){ double x,y; ideal(T[i]-ms/1000.,x,y,false); if(!pass){mx+=X[i]-x;my+=Y[i]-y;++m;} else e+=std::pow(X[i]-x-mx/m,2)+std::pow(Y[i]-y-my/m,2);} if(e<best){best=e;lagB=ms;} } lagA+=lagB/nSeed; }
    for(size_t i=2;i<X.size();++i){ bool mv=false; double q=1e9; int last=-1; for(size_t k=0;k<h.t0.size();++k){ if(T[i]>h.t0[k]-.1&&T[i]<h.t0[k]+h.dur[k]+.35) mv=true; if(T[i]>h.t0[k]+h.dur[k]*.6) last=k; }
      double sx=X[i]-X[i-1],sy=Y[i]-Y[i-1]; if(!mv){ jit+=sx*sx+sy*sy; ++nj; stillmove=std::max(stillmove,std::hypot(sx,sy)); }
      else { double x0,y0,x1,y1,x2,y2; double L=lagB/1000.; ideal(T[i]-L,x0,y0,true);ideal(T[i-1]-L,x1,y1,true);ideal(T[i-2]-L,x2,y2,true); double ax=(X[i]-2*X[i-1]+X[i-2])-(x0-2*x1+x2),ay=(Y[i]-2*Y[i-1]+Y[i-2])-(y0-2*y1+y2); rough+=ax*ax+ay*ay; ++nr; } }
    // what is felt: how late the pointer is half-way through a move, and how far it still has to go when the hand arrives
    for(size_t k=0;k<h.t0.size();++k){ double L=std::hypot(h.ax[k],h.ay[k]); if(L<.4*R) continue; double x0,y0,x1,y1; double b=h.t0[k],e=b+h.dur[k]; h.at(b,x0,y0); ideal(b,x0,y0,false); ideal(e,x1,y1,false); double ux=x1-x0,uy=y1-y0,un=std::hypot(ux,uy); if(un<4) continue; ux/=un;uy/=un;
      auto when=[&](auto pos){ double pt=b-.05,pv=-1e9; for(double tt=b-.05;tt<e+.4;tt+=.002){ double v=pos(tt); if(v>=.5*un){ return tt; } } return e+.4; };
      auto cur_=[&](double tt){ size_t i=std::lower_bound(T.begin(),T.end(),tt)-T.begin(); if(i==0||i>=T.size()) return -1e9; double q=(tt-T[i-1])/(T[i]-T[i-1]); return (X[i-1]+(X[i]-X[i-1])*q-x0)*ux+(Y[i-1]+(Y[i]-Y[i-1])*q-y0)*uy; };
      auto hand_=[&](double tt){ double x,y; ideal(tt,x,y,false); return (x-x0)*ux+(y-y0)*uy; };
      double c0=0,h0=0; for(int q=0;q<20;++q){ c0+=cur_(b-.02-q*.01)/20; h0+=hand_(b-.02-q*.01)/20; }
      auto cur=[&](double tt){ return cur_(tt)-c0; }; auto hand=[&](double tt){ return hand_(tt)-h0; };
      half+=(when(cur)-when(hand))*1000; left+=std::fabs(cur(e)-hand(e)); left2+=std::fabs(cur(e+.1)-hand(e+.1)); ++nh; }
    for(size_t k=0;k<h.t0.size();++k){ double ex,ey,fx,fy; double e=h.t0[k]+h.dur[k]; h.base(e+.3,ex,ey); double L=std::hypot(h.ax[k],h.ay[k]); if(L<1*R) continue; double ux=h.ax[k]/L*960/std::tan(ys),uy=-h.ay[k]/L*540/std::tan(ps); double un=std::hypot(ux,uy);ux/=un;uy/=un; ideal(e+.4,fx,fy,false); double m=-1e9,rest=0;int nrst=0; for(size_t i=0;i<X.size();++i){ if(T[i]>e-.12&&T[i]<e+.2) m=std::max(m,X[i]*ux+Y[i]*uy); if(T[i]>e+.25&&T[i]<e+.5){rest+=X[i]*ux+Y[i]*uy;++nrst;} } if(!nrst) continue; double hm=-1e9,hr=0;int hn=0; for(double tt=e-.12;tt<e+.5;tt+=.005){double x,y;ideal(tt,x,y,false); if(tt<e+.2)hm=std::max(hm,x*ux+y*uy); if(tt>e+.25){hr+=x*ux+y*uy;++hn;}} double o=std::max(0.,(m-rest/nrst)-(hm-hr/hn)); over+=o;worst=std::max(worst,o);++no; }
  }
  printf("%-6s %-7s still: %5.2f px/frame rms, %5.1f max | move: unevenness %5.2f px, overshoot %5.1f mean %5.1f max, behind the hand %4.0f ms, half-way %5.1f ms late, at arrival %5.1f px off, 0.1 s later %5.1f\n",names[kind],c.n,std::sqrt(jit/std::max(1L,nj)),stillmove,nr?std::sqrt(rough/nr):0,no?over/no:0,worst,lagA,half/std::max(1L,nh),left/std::max(1L,nh),left2/std::max(1L,nh)); }
}
