// WuhuMotion NX motion benchmark. GPL-3.0-only. See README.md here.
#include "sensor_bar.h"
#include "sportsim.h"
using fusion::V3;
// A simulated camera: pinhole, unknown field of view and mounting, 1 px noise, lamps in the room, bar 0.2 m wide.
void Run(const char* n, double fov, double turn, bool mirror, double dist, bar::Place place, double hideFrom, double hideTo, int lamps, double gyroDrift, double latency) {
  auto aim = [](double t) { return Angles{.22*std::sin(1.9*t) + .08*std::sin(5*t), .13*std::sin(2.7*t + 1), .1*std::sin(.8*t)}; };
  Body y{{"", 60, aim, .3, .05, .2}, {0, 0, gyroDrift / DEG}}; fusion::Tracker t; pointing::Pointer p; bar::Tracker b; b.SetPlace(place);
  const double f = 160 / std::tan(fov / DEG / 2); std::mt19937 g(2); std::normal_distribution<double> N(0, .7); const double up = place == bar::Place::AboveTv ? .38 : -.38;
  auto see = [&](D3 at, double time, std::vector<bar::Dot>& out, double light) { const D3 h = tmul(y.At(time), at); if (h.y <= 0) return; double x = f * h.x / h.y, z = f * h.z / h.y; if (mirror) x = -x; const double c = std::cos(turn), s = std::sin(turn); const double u = 160 + c*x - s*z + N(g), v = 120 + s*x + c*z + N(g); if (u < 0 || u >= 320 || v < 0 || v >= 240) return; out.push_back({(float)u, (float)v, (float)(light + 5*N(g)), 6}); };
  double e0 = 0, e1 = 0, eh = 0, step = 0, last = 0; int n0 = 0, n1 = 0, nh = 0; double nextPic = 0, learntAt = -1; bool clicked = false;
  for (int i = 0; i < 60 * 200; ++i) { const double s = i * .005 + .001; const Reading r = y.Read(s); t.Update({r.w[0],r.w[1],r.w[2]}, {r.a[0],r.a[1],r.a[2]}, .005f); b.history.Add(s, t.Attitude());
    if (s >= nextPic) { nextPic += .015; const double at = s - latency; std::vector<bar::Dot> d; const bool hidden = s > hideFrom && s < hideTo; if (at > 0) { if (!hidden) { see({-.1, dist, up}, at, d, 200); see({.1, dist, up}, at, d, 190); } for (int l = 0; l < lamps; ++l) see({-1.2 + 2.1*l, dist + .5, .9 - .7*l}, at, d, 230 - 60*l); b.Look(d.data(), (int)d.size(), at + (latency - .010)); } }
    if (learntAt < 0 && b.camera.learnt) learntAt = s;
    if (!p.placed && s > .3) p.Centre(t.Attitude(), true, false);
    b.Guide(p, .005f, s); p.Update(t, .005f, 35/57.29578f, 25/57.29578f, 0);
    // truth: the ray through the screen's plane, the screen's middle straight ahead at height 0
    const D3 tip = mul(y.At(s), {p.axis.x, p.axis.y, p.axis.z}); const double tx = tip.x / tip.y, tz = tip.z / tip.y; const double ex = p.x * std::tan(35/57.29578) - tx, ey = -p.y * std::tan(25/57.29578) - tz, e = std::hypot(ex, ey) * DEG;
    if (!clicked && s > 12 && std::hypot(tx, tz) < .02) { clicked = true; const fusion::Quat q = t.Attitude(); p.Centre(q, true, false); b.Calibrate(p, s); }
    if (s > 20 && !(s > hideFrom && s < hideTo + 1)) e0 = std::max(e0, e), e1 += e, ++n1; else if (s > hideFrom && s < hideTo) eh = std::max(eh, e); if (s > 20) { step = std::max(step, std::fabs(e - last)); } last = e; }
  std::printf("%-34s learnt at %5.1f s, focal %4.0f (true %4.0f) | found %3.0f%% | error mean %.2f worst %.2f, hidden %.2f, biggest jump %.2f deg\n", n, learntAt, 1 / std::sqrt(std::fabs(b.camera.a*b.camera.d - b.camera.b*b.camera.c)), f, 100.0 * b.found / b.pictures, e1 / std::max(n1, 1), e0, eh, step); }
int main() { using P = bar::Place;
  Run("no bar at all, drift 1 deg/s", 55, 0, false, 2, P::AboveTv, 0, 99, 0, 1, .015);
  Run("55 deg, 2 m, above", 55, 0, false, 2, P::AboveTv, 30, 40, 0, 1, .015);
  Run("75 deg, turned 90, 2 m, below", 75, 1.5708, false, 2, P::BelowTv, 30, 40, 0, 1, .015);
  Run("45 deg, mirrored, 3 m, lamp", 45, 3.1416, true, 3, P::AboveTv, 30, 40, 1, 1, .015);
  Run("55 deg, 1.2 m, two lamps", 55, 0, true, 1.2, P::BelowTv, 30, 40, 2, 1, .015);
  Run("55 deg, 2 m, picture 40 ms old", 55, 0, false, 2, P::AboveTv, 30, 40, 0, 1, .040); }
