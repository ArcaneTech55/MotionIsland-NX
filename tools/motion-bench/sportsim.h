#pragma once
#include <functional>
#include <vector>
#include <cstdlib>
#include "sim.h"
#include <cstring>
#include <cstdio>
constexpr double DEG = 57.29577951; inline double wrapd(double a) { return std::remainder(a, 6.283185307); }
inline double bump(double t, double a, double d) { return t<=a?0.0:t>=a+d?1.0:(t-a)/d-std::sin(6.283185307*(t-a)/d)/6.283185307; }
// A hand: big movements on an arm, tremor and sway about the wrist (12 cm).
struct Angles { double h, p, r; };
struct Sport { const char* n; double secs; std::function<Angles(double)> big; double arm; double shake, sway; };
struct Body { Sport s; D3 bias; std::mt19937 rng; std::normal_distribution<double> n;
  Rot Big(double t) const { const Angles a = s.big(t); return pose(a.h, a.p, a.r); }
  // HAND=2: irregular sway, slow wander to 8 s and tremor of many unrelated frequencies, other in every seed
  double Noise(double t, int axis) const { struct C { int key=-1; double f[11],p[11],a[11]; }; static thread_local C c[3]; C& q=c[axis]; const int key=axis*131+17+int(bias.x*1e6)+int(s.sway*100)*1000;
    if (q.key!=key) { q.key=key; std::mt19937 g(axis*131+17+int(bias.x*1e6)); std::uniform_real_distribution<double> U(0,1); for (int i=0;i<11;++i) { q.f[i]=6.2832*(i<7?.12*std::pow(1.6,i)*(.8+.4*U(g)):6+6*U(g)); q.a[i]=i<7?.63/(1+q.f[i]/6.2832*1.5):.6; q.p[i]=6.2832*U(g); } }
    double v=0; for (int i=0;i<11;++i) v+=(i<7?s.sway:s.shake)*q.a[i]*std::sin(q.f[i]*t+q.p[i]); return v/DEG; }
  Rot At(double t) const { const Angles a = s.big(t); const double k = s.shake, w = s.sway; static const bool other = getenv("HAND") && atoi(getenv("HAND"))==2;
    if (other) return pose(a.h+Noise(t,0),a.p+Noise(t,1),a.r+Noise(t,2));
    return pose(a.h+(k*sin(56*t)+k*.7*sin(47*t+1)+w*sin(4.1*t)+w*.8*sin(2.3*t+2))/DEG, a.p+(k*sin(61*t)+w*sin(3.3*t))/DEG, a.r+(k*sin(50*t)+w*sin(2.9*t))/DEG); }
  Reading Read(double t) { const double e=1e-4, E=2e-3; const Rot r0=At(t-e), r=At(t), r1=At(t+e); Rot d{}; for(int i=0;i<9;i++) d.m[i]=(r1.m[i]-r0.m[i])/(2*e);
    const Rot rt{r.m[0],r.m[3],r.m[6],r.m[1],r.m[4],r.m[7],r.m[2],r.m[5],r.m[8]}; const Rot w=rot(rt,d); const double W[3]={(w.m[7]-w.m[5])/2+bias.x,(w.m[2]-w.m[6])/2+bias.y,(w.m[3]-w.m[1])/2+bias.z};
    const auto pos=[&](double u){ const D3 a=mul(Big(u),{0,s.arm,0}), b=mul(At(u),{0,.12,0}); return D3{a.x+b.x,a.y+b.y,a.z+b.z}; }; const D3 a=pos(t-E), b=pos(t), c=pos(t+E);
    const D3 g=tmul(r,{(a.x-2*b.x+c.x)/(E*E)/9.81,(a.y-2*b.y+c.y)/(E*E)/9.81,(a.z-2*b.z+c.z)/(E*E)/9.81+1}); const double A[3]={-g.x,-g.y,-g.z}; Reading o{}; o.dt=.005f;
    for(int i=0;i<3;i++){ o.w[i]=float(std::clamp(W[i]+.0017*n(rng),-35.0,35.0)); o.a[i]=float(std::clamp(A[i]+.004*n(rng),-8.0,8.0)); } return o; } };
inline std::vector<Sport> Sports(double shake, double sway) { std::vector<Sport> L;
  L.push_back({"sword, cuts from all sides", 180, [](double s){ double u=std::fmod(s,20.0),h=0,p=.6,r=0; for(int i=0;i<24;++i){ const double a=.5+.7*i; const double k=bump(u,a,.13)-bump(u,a+.25,.35); const int w=(i*7)%5; h+=k*(w==0?1.6:w==1?-1.6:w==2?.3:0); p+=k*(w==3?-1.9:w==4?.7:-.4); r+=k*(w==0?1.4:w==1?-1.4:w==2?1.5:0);} return Angles{h,p,r}; }, .6});
  L.push_back({"sword, blocks to both sides", 180, [](double s){ double u=std::fmod(s,12.0); const double k=bump(u,1,.3)-bump(u,5,.3), l=bump(u,6,.3)-bump(u,10,.3); return Angles{1.3*k-1.3*l,.3,1.3*k-1.3*l}; }, .5});
  L.push_back({"archery, 12 arrows", 180, [](double s){ double u=std::fmod(s,15.0); const double d=bump(u,.2,.8)-bump(u,3,1.0); const double aim=.12*sin(.45*s)+.05*sin(1.1*s); return Angles{aim*(1-d)+.5*d,1.45-2.2*d,.2*d}; }, .4});
  L.push_back({"bowling, 10 throws with spin", 200, [](double s){ double u=std::fmod(s,20.0); const double b=bump(u,4,.7)-bump(u,4.8,.45), f=bump(u,5.0,.3)-bump(u,6.3,1.0); return Angles{.15*(bump(u,10,2)-bump(u,14,2)),-.9-1.0*b+2.3*f,1.0*(bump(u,5.05,.25)-bump(u,6.5,.8))}; }, .65});
  L.push_back({"golf, 10 strokes with practice", 200, [](double s){ double u=std::fmod(s,20.0),p=-.8,h=0,r=0; for(int i=0;i<3;++i){ const double a=4+4*i; const double b=bump(u,a,.9)-bump(u,a+1.1,.3), f=bump(u,a+1.4,.3)-bump(u,a+2.3,.9); p+=1.5*b+1.5*f; h+=.9*b-.9*f; r+=.8*b-.8*f; } return Angles{h,p,r}; }, .7});
  L.push_back({"rally", 180, [](double s){ double u=std::fmod(s,12.0),h=0,p=.15,r=0; for (int i=0;i<6;++i){ const double k=bump(u,.6+1.3*i,.2)-bump(u,1.0+1.3*i,.6); const double d=i%2?1:-1; h+=1.2*d*k; p+=.4*k; r+=1.2*d*k; } return Angles{h,p,r}; }, .4});
  for (auto& q : L) q.shake=shake, q.sway=sway; return L; }
