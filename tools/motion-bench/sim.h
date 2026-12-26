#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <vector>
struct D3 { double x = 0, y = 0, z = 0; };
struct Rot { double m[9]; };  // hand -> room, row major
inline D3 mul(const Rot& r, D3 v) { return {r.m[0]*v.x+r.m[1]*v.y+r.m[2]*v.z, r.m[3]*v.x+r.m[4]*v.y+r.m[5]*v.z, r.m[6]*v.x+r.m[7]*v.y+r.m[8]*v.z}; }
inline D3 tmul(const Rot& r, D3 v) { return {r.m[0]*v.x+r.m[3]*v.y+r.m[6]*v.z, r.m[1]*v.x+r.m[4]*v.y+r.m[7]*v.z, r.m[2]*v.x+r.m[5]*v.y+r.m[8]*v.z}; }
inline Rot rot(Rot const& a, Rot const& b) { Rot o{}; for (int i=0;i<3;i++) for (int j=0;j<3;j++) for (int k=0;k<3;k++) o.m[i*3+j]+=a.m[i*3+k]*b.m[k*3+j]; return o; }
// heading (left +), pitch (up +), roll, radians; tip y, right x, face z
inline Rot pose(double h, double p, double r) { double c=cos(h),s=sin(h); Rot H{c,-s,0,s,c,0,0,0,1}; c=cos(p);s=sin(p); Rot P{1,0,0,0,c,-s,0,s,c}; c=cos(r);s=sin(r); Rot R{c,0,s,0,1,0,-s,0,c}; return rot(rot(H,P),R); }
struct Truth { std::function<Rot(double)> at; double arm = 0.0; };
struct Reading { float w[3], a[3]; double heading, pitch; float dt; };  // rad/s, g
struct Joy { D3 bias; double noiseW = 0.0017, noiseA = 0.004; std::mt19937 rng{7}; std::normal_distribution<double> n;
  Reading read(const Truth& t, double s, float dt) { const double e = 1e-4; const Rot r0=t.at(s-e), r=t.at(s), r1=t.at(s+e); Reading o{}; o.dt=dt;
    Rot d{}; for(int i=0;i<9;i++) d.m[i]=(r1.m[i]-r0.m[i])/(2*e); Rot rt{r.m[0],r.m[3],r.m[6],r.m[1],r.m[4],r.m[7],r.m[2],r.m[5],r.m[8]}; Rot w=rot(rt,d);
    D3 W{(w.m[7]-w.m[5])/2,(w.m[2]-w.m[6])/2,(w.m[3]-w.m[1])/2};
    const D3 L{0,t.arm,0}; const double E=2e-3; const D3 a=mul(t.at(s-E),L),b=mul(r,L),c=mul(t.at(s+E),L); const D3 f{(a.x-2*b.x+c.x)/(E*E)/9.81,(a.y-2*b.y+c.y)/(E*E)/9.81,(a.z-2*b.z+c.z)/(E*E)/9.81+1}; const D3 g=tmul(r,f);
    const double ww[3]={W.x+bias.x,W.y+bias.y,W.z+bias.z}, aa[3]={-g.x,-g.y,-g.z};
    for(int i=0;i<3;i++){ o.w[i]=float(std::clamp(ww[i]+noiseW*n(rng),-40.0,40.0)); o.a[i]=float(std::clamp(aa[i]+noiseA*n(rng),-8.0,8.0)); }
    const D3 tip=mul(r,{0,1,0}); o.heading=atan2(-tip.x,tip.y); o.pitch=asin(tip.z); return o; } };
