// WuhuMotion NX motion benchmark. GPL-3.0-only. See README.md here.
#include "motion_pointing.h"
#define fusion fusion15
#define input input15
#define heading heading15
#include "motion15.h"
#undef fusion
#undef input
#undef heading
#include "sportsim.h"
#include <thread>
using fusion::V3;
static float kLead = .025f;  // what the games ship with (pointer_ahead), whatever the TV does
static constexpr float Y = 35/57.29578f, P = 25/57.29578f;
struct Stat { std::vector<double> e, j; void Out(const char* n) { std::sort(e.begin(), e.end()); double s=0,q=0; for (double v : e) s+=v*v; for (double v : j) q+=v*v; std::printf("  %-22s error rms %5.2f p95 %5.2f worst %6.2f | step error rms %5.3f\n", n, std::sqrt(s/e.size()), e[e.size()*95/100], e.back(), std::sqrt(q/std::max<size_t>(j.size(),1))); } };
void Run(const char* name, Sport s, double display, bool dirs) {
  Body y{s, {.0017, -.0012, .001}}; fusion::Tracker t; pointing::Pointer p; pointing::SampleAge age; fusion15::Tracker t5; fusion15::Pointer p5; std::mt19937 g(3); std::uniform_real_distribution<double> U(0, .003);
  Stat a5, a0, a16, d5, dn; double off5 = 0, offn = 0; int made = 0; double next = .0151 + U(g); float dt = .005f; double p5x=0,pnx=0,p0x=0,ptx=0; bool first = true; float ax = 0;
  auto heads = [](fusion::Quat q, const Rot& r) { double S=0,C=0; for (int k=0;k<3;++k) { const V3 v{k==0?1.f:0.f,k==1?1.f:0.f,k==2?1.f:0.f}; const V3 a=Rotate(q,v); const D3 b=mul(r,{v.x,v.y,v.z}); S+=a.y*b.x-a.x*b.y; C+=a.x*b.x+a.y*b.y; } return std::atan2(S,C); };
  auto angle = [&](fusion::Quat q, double off, const Rot& r) { const fusion::Quat h = fusion::Turned({0,0,(float)-off}) * q; double tr = 0; for (int k=0;k<3;++k) { const V3 v{k==0?1.f:0.f,k==1?1.f:0.f,k==2?1.f:0.f}; const V3 a=Rotate(h,v); const D3 b=mul(r,{v.x,v.y,v.z}); tr+=a.x*b.x+a.y*b.y+a.z*b.z; } return std::acos(std::clamp((tr-1)/2,-1.,1.))*DEG; };
  for (int f = 1; f < 60 * 50; ++f) { const double now = f / 60.0; int got = 0; 
    while (next <= now) { for (int i = 0; i < 3; ++i) { const double st = ++made * .005; const Reading r = y.Read(st); const V3 w{r.w[0], r.w[1], r.w[2]}, a{r.a[0], r.a[1], r.a[2]}; t.Update(w, a, dt); t5.Update({w.x,w.y,w.z}, {a.x,a.y,a.z}, dt); age.Take(dt); ++got; if (made == 300) { p.Centre(t.Attitude(), true, false); p5.Centre(t5.Attitude(), true, false); off5 = heads({t5.Attitude().w,t5.Attitude().x,t5.Attitude().y,t5.Attitude().z}, y.At(st)); offn = heads(t.Attitude(), y.At(st)); } if (made > 300) { p5.Update(t5, dt, Y, P, .024f); } } 
      age.Arrived(next); next = (made / 3 + 1) * .015 + .0001 + U(g); }
    if (made <= 303) continue; const float A = age.Age(now); if (got) for (int i = 0; i < 1; ++i) p.Update(t, dt * got, Y, P, 0); // steady fed once
    // true pointer
    const Rot r = y.At(now + display), rc = y.At(1.5); const D3 hx = mul(rc, {0,1,0}); const double h0 = std::atan2(-hx.x, hx.y); const D3 tip = mul(r, {0, 1, 0}); const double th = wrapd(std::atan2(-tip.x, tip.y) - h0) * DEG, tp = std::asin(tip.z) * DEG; const double p0 = std::asin(hx.z) * DEG;
    if (!dirs) { static pointing::Steady st5; float nx, ny; p.Project(t.Ahead(A + kLead, dt, .1f), Y, P, nx, ny); static pointing::Steady ss; if (first) ss.on = false; const float al = fusion::Dot(t.rate, p.axis); ss.Update(nx, ny, std::sqrt(std::max(fusion::Dot(t.rate,t.rate)-al*al,0.f)), 1/60.f); nx = ss.x; ny = ss.y;
      auto deg = [](float v, float span) { return std::atan(v * std::tan(span)) * DEG; }; const double e5 = std::hypot(-p5.aheadX * 35 - th, -p5.aheadY * 25 - (tp - p0)), en = std::hypot(-deg(nx, Y) - th, -deg(ny, P) - (tp - p0));
      if (!first && std::fabs(th) < 30) { a5.e.push_back(e5); a16.e.push_back(en); a5.j.push_back((-p5.aheadX*35 - p5x) - (th - ptx)); a16.j.push_back((-deg(nx, Y) - pnx) - (th - ptx)); } p5x = -p5.aheadX*35; pnx = -deg(nx, Y); ptx = th; }
    else { const Rot n = y.At(now); auto q5 = t5.Attitude(); d5.e.push_back(angle({q5.w,q5.x,q5.y,q5.z}, off5, n)); dn.e.push_back(angle(t.Ahead(A, dt, .5f), offn, n)); a0.e.push_back(angle(t.Attitude(), offn, n)); }
    first = false; }
  std::printf("%s\n", name); if (!dirs) a5.Out("v1.5"), a16.Out("v1.7"); else d5.Out("v1.5 direction"), a0.Out("v1.7, as sampled"), dn.Out("v1.7, brought to now");
}
int main() {
  auto aim = [](double t) { static double H[200], Q[200]; static bool on = false; if (!on) { on = true; std::mt19937 r(4); for (int i = 0; i < 200; ++i) H[i] = (int(r()%401)-200)/10./57.3, Q[i] = (int(r()%241)-120)/10./57.3; H[0]=H[1]=H[2]=H[3]=Q[0]=Q[1]=Q[2]=Q[3]=0; } const double s = t/.667; const int i = (int)s % 199; const double k = bump(s-(int)s, 0, .5); return Angles{H[i]+(H[i+1]-H[i])*k, Q[i]+(Q[i+1]-Q[i])*k, 0}; };
  for (double d : {.0, .033}) { std::printf("== picture seen %.0f ms after the read\n", d*1000);
    Run("aiming at targets", {"", 50, aim, .35, .05, .2}, d, false);
    Run("steady sweep", {"", 50, [](double t) { return Angles{.45*std::sin(1.2*t), .15*std::sin(.7*t), 0}; }, .35, .03, .1}, d, false);
    Run("held still, tremor", {"", 50, [](double) { return Angles{0,0,0}; }, .35, .05, 0}, d, false); }
  std::printf("== direction of paddle or sword at the read\n"); for (int i : {0, 1, 5}) { auto s = Sports(.06, .2)[i]; Run(s.n, s, 0, true); }
  std::printf("== slow turns on purpose, degrees lost\n"); for (double rate : {.5, 1., 2., 4.}) for (int axis = 0; axis < 2; ++axis) { double l[2]; for (int v = 0; v < 2; ++v) { double worst = 0; for (int seed = 1; seed <= 3; ++seed) { const double len = 60 / rate > 40 ? 40 : 60 / rate; Body y{{"", 60, [=](double t) { const double u = std::clamp(t - 20, 0., len) * rate / DEG; return Angles{axis ? 0 : u, axis ? u : 0, 0}; }, .3, .05, .25}, {.0007, -.0005, .0007}}; y.rng.seed(seed); fusion::Tracker t; fusion15::Tracker o; double b = 0; for (int i = 0; i < (20 + len + 1) * 200; ++i) { const Reading r = y.Read(i*.005 + .001); if (v) t.Update({r.w[0],r.w[1],r.w[2]}, {r.a[0],r.a[1],r.a[2]}, .005f); else o.Update({r.w[0],r.w[1],r.w[2]}, {r.a[0],r.a[1],r.a[2]}, .005f); if (i % 20) continue; auto q5 = o.Attitude(); const fusion::Quat q = v ? t.Attitude() : fusion::Quat{q5.w,q5.x,q5.y,q5.z}; const D3 T = mul(y.At(i*.005+.001), {0,1,0}); const V3 E = Rotate(q, {0,1,0}); const double e = axis ? std::asin(E.z) - std::asin(T.z) : wrapd(std::atan2(-E.x, E.y) - std::atan2(-T.x, T.y)); if (i == 4000) b = e; if (i > 4000) worst = std::max(worst, std::fabs(e - b) * DEG); } } l[v] = worst; } std::printf("  %.1f deg/s %s: v1.5 %.2f  v1.7 %.2f\n", rate, axis ? "up" : "sideways", l[0], l[1]); }
}
