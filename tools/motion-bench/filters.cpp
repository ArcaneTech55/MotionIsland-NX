// WuhuMotion NX motion benchmark. GPL-3.0-only. See README.md here.
// Orientation filters side by side on simulated hands with the sensor errors real Joy-Cons show.
#define WUHU_TUNING
#define WUHU_TUNED static inline
#include "motion_fusion.h"
#define fusion fusion15
#define input input15
#define heading heading15
#include "motion15.h"
#undef fusion
#undef input
#undef heading
#include "sportsim.h"
#include "GamepadMotionHelpers/GamepadMotion.hpp"
extern "C" {
#include "Fusion/Fusion/Fusion.h"
}
#include <memory>
#include <mutex>
#include <thread>
#include <atomic>
#include <map>
#include <string>
using fusion::Quat; using fusion::V3;
struct Algo { virtual ~Algo() {} virtual void Up(V3 w, V3 a, float dt) = 0; virtual Quat Q() = 0; };
struct New : Algo { fusion::Estimator e; void Up(V3 w, V3 a, float dt) override { e.Update(w, a, dt); } Quat Q() override { return e.q; } };
struct NewRest : Algo { fusion::Tracker t; void Up(V3 w, V3 a, float dt) override { t.Update(w, a, dt); } Quat Q() override { return t.Attitude(); } };
struct Known : NewRest {};  // a Joy-Con measured on another day, a fifth off
struct Old : Algo { fusion15::Tracker t; void Up(V3 w, V3 a, float dt) override { t.Update({w.x, w.y, w.z}, {a.x, a.y, a.z}, dt); } Quat Q() override { auto q = t.Attitude(); return {q.w, q.x, q.y, q.z}; } };
struct Gyro : Algo { Quat q; bool on = false; void Up(V3 w, V3 a, float dt) override { V3 f = a * -1.f; if (!on) q = fusion::Between(f * (1 / Norm(f)), {0, 0, 1}), on = true; q = fusion::Unit(q * fusion::Turned(w * dt)); } Quat Q() override { return q; } };
struct Madgwick : Gyro { float beta; Madgwick(float b) : beta(b) {} void Up(V3 w, V3 a, float dt) override { V3 f = a * -1.f; f = f * (1 / std::max(Norm(f), 1e-6f)); if (!on) q = fusion::Between(f, {0, 0, 1}), on = true;
  const float f1 = 2*(q.x*q.z - q.w*q.y) - f.x, f2 = 2*(q.w*q.x + q.y*q.z) - f.y, f3 = 2*(.5f - q.x*q.x - q.y*q.y) - f.z;
  Quat s{-2*q.y*f1 + 2*q.x*f2, 2*q.z*f1 + 2*q.w*f2 - 4*q.x*f3, -2*q.w*f1 + 2*q.z*f2 - 4*q.y*f3, 2*q.x*f1 + 2*q.y*f2}; const float n = std::sqrt(s.w*s.w+s.x*s.x+s.y*s.y+s.z*s.z); if (n > 1e-9f) s = {s.w/n, s.x/n, s.y/n, s.z/n}; else s = {0,0,0,0};
  Quat d = q * Quat{0, w.x, w.y, w.z}; q = fusion::Unit({q.w + (d.w*.5f - beta*s.w)*dt, q.x + (d.x*.5f - beta*s.x)*dt, q.y + (d.y*.5f - beta*s.y)*dt, q.z + (d.z*.5f - beta*s.z)*dt}); } };
struct Mahony : Gyro { float kp, ki; V3 in; Mahony(float p, float i) : kp(p), ki(i) {} void Up(V3 w, V3 a, float dt) override { V3 f = a * -1.f; f = f * (1 / std::max(Norm(f), 1e-6f)); if (!on) q = fusion::Between(f, {0, 0, 1}), on = true; const V3 e = Cross(f, fusion::Back(q, {0, 0, 1})); in = in + e * (ki * dt); q = fusion::Unit(q * fusion::Turned((w + e * kp + in) * dt)); } };
struct Xio : Algo { FusionAhrs h; Xio() { FusionAhrsInitialise(&h); FusionAhrsSettings s = fusionAhrsDefaultSettings; s.sampleRate = 200; s.convention = FusionConventionNwu; s.gain = .5f; s.gyroscopeRange = 2000; s.accelerationRejection = 10; s.rejectionTimeout = 5; FusionAhrsSetSettings(&h, &s); } void Up(V3 w, V3 a, float) override { FusionVector g{{w.x*57.29578f, w.y*57.29578f, w.z*57.29578f}}, c{{-a.x, -a.y, -a.z}}; FusionAhrsUpdateNoMagnetometer(&h, g, c); } Quat Q() override { auto q = FusionAhrsGetQuaternion(&h); return {q.element.w, q.element.x, q.element.y, q.element.z}; } };
struct Jibb : Algo { GamepadMotion m; Jibb() { m.SetCalibrationMode(GamepadMotionHelpers::CalibrationMode::Stillness | GamepadMotionHelpers::CalibrationMode::SensorFusion); } void Up(V3 w, V3 a, float dt) override { m.ProcessMotion(w.x*57.29578f, w.y*57.29578f, w.z*57.29578f, -a.x, -a.y, -a.z, dt); } Quat Q() override { float w, x, y, z; m.GetOrientation(w, x, y, z); return fusion::Turned({1.5707963f, 0, 0}) * Quat{w, x, y, z}; } };
double Tilt(Quat q, const Rot& r) { const V3 u = fusion::Back(q, {0, 0, 1}); const D3 t = tmul(r, {0, 0, 1}); const double d = u.x*t.x + u.y*t.y + u.z*t.z, c = std::hypot(std::hypot(u.y*t.z-u.z*t.y, u.z*t.x-u.x*t.z), u.x*t.y-u.y*t.x); return std::atan2(c, d) * DEG; }
double Head(Quat q, const Rot& r) { double s = 0, c = 0; for (int k = 0; k < 3; ++k) { const V3 v{k==0?1.f:0.f,k==1?1.f:0.f,k==2?1.f:0.f}; const V3 a = Rotate(q, v); const D3 b = mul(r, {v.x, v.y, v.z}); s += a.y*b.x - a.x*b.y; c += a.x*b.x + a.y*b.y; } return std::atan2(s, c); }
struct Err { const char* n; double bias; double acc; double scale; bool wander; };
struct Score { std::vector<float> tilt; std::vector<double> head; double worst = 0; };
int main(int argc, char** argv) {
  using ES = fusion::Estimator; std::map<std::string, float*> knob{{"noise",&ES::kGyroNoise},{"scale",&ES::kScale},{"pace",&ES::kPace},{"pacet",&ES::kPaceTime},{"arm",&ES::kArm},{"clip",&ES::kClipped},{"mem",&ES::kMemory},{"easy",&ES::kEasy},{"owalk",&ES::kOffsetWalk}};
  bool detail = false, brief = false; for (int i = 1; i < argc; ++i) { std::string a = argv[i]; if (a == "d") detail = true; else if (a == "b") brief = true; else { const auto e = a.find('='); *knob.at(a.substr(0, e)) = std::stof(a.substr(e + 1)); } }
  const Err errs[] = {{"ideal", .04, 0, 0, false}, {"typical", .10, .05, .005, false}, {"poor", .30, .10, .015, false}, {"faulty acc", .10, 1.7, .005, true}};
  const struct { const char* n; double k, w; } hands[] = {{"steady", .03, .1}, {"normal", .06, .4}, {"shaky", .12, 1.0}};
  const std::vector<std::pair<const char*, std::function<Algo*()>>> full = {{"gyro only", [] { return new Gyro; }}, {"Madgwick 0.04", [] { return new Madgwick(.041f); }}, {"Madgwick 0.1", [] { return new Madgwick(.1f); }}, {"Mahony 0.5", [] { return new Mahony(.5f, 0); }}, {"Mahony 1/.02", [] { return new Mahony(1, .02f); }}, {"xio Fusion", [] { return new Xio; }}, {"GamepadMotion", [] { return new Jibb; }}, {"v1.5 tracker", [] { return new Old; }}, {"ESKF", [] { return new New; }}, {"v1.9 tracker", [] { return new NewRest; }}, {"v1.9, known", [] { return new Known; }}};
  auto algos = full; if (brief) algos = {full[8]};
  std::map<std::string, Score> all; std::mutex lock; std::atomic<int> next{0}; struct Job { int e, h, s, seed; }; std::vector<Job> jobs;
  for (int e = 0; e < 4; ++e) for (int h = 0; h < 3; ++h) for (int s = 0; s < 6; ++s) for (int seed = 1; seed <= 2; ++seed) jobs.push_back({e, h, s, seed});
  std::vector<std::thread> pool;
  for (int t = 0; t < 6; ++t) pool.emplace_back([&] { while (true) { const int j = next++; if (j >= (int)jobs.size()) return; const Job job = jobs[j]; const Err& e = errs[job.e]; const auto& h = hands[job.h]; Sport q = Sports(h.k, h.w)[job.s]; std::mt19937 g(job.seed * 97 + job.s * 7 + job.h); std::normal_distribution<double> N; auto unit = [&] { D3 v{N(g), N(g), N(g)}; const double n = std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z); return D3{v.x/n, v.y/n, v.z/n}; };
    const D3 b = unit(), o = unit(), sc = unit(); Body y{q, {b.x*e.bias/DEG*1.4, b.y*e.bias/DEG*1.4, b.z*e.bias/DEG*1.4}}; y.rng.seed(job.seed);
    std::vector<std::unique_ptr<Algo>> A; for (auto& a : algos) A.emplace_back(a.second()); if (auto* known = dynamic_cast<Known*>(A.back().get())) known->t.Know({float(y.bias.x * .8), float(y.bias.y * .8), float(y.bias.z * .8)}); std::vector<double> off(A.size()), worst(A.size()); std::vector<std::vector<float>> tilt(A.size()); const D3 o2 = unit();
    for (int i = 0; i < int(q.secs * 200); ++i) { const double s = i * .005 + .001; Reading r = y.Read(s); const double k = e.wander ? 1 + .15 * std::sin(s * .035) : 1, k2 = e.wander ? .1 * std::sin(s * .021) : 0;
      const V3 w{r.w[0]*float(1 + e.scale*sc.x), r.w[1]*float(1 + e.scale*sc.y), r.w[2]*float(1 + e.scale*sc.z)}; V3 a{r.a[0] - float(e.acc*(o.x*k + o2.x*k2)), r.a[1] - float(e.acc*(o.y*k + o2.y*k2)), r.a[2] - float(e.acc*(o.z*k + o2.z*k2))}; a = {std::clamp(a.x, -8.f, 8.f), std::clamp(a.y, -8.f, 8.f), std::clamp(a.z, -8.f, 8.f)};
      const Rot at = i % 10 == 0 ? y.At(s) : Rot{};
      for (size_t n = 0; n < A.size(); ++n) { A[n]->Up(w, a, .005f); if (i % 10) continue; const Quat Q = A[n]->Q(); if (i == 400) off[n] = Head(Q, at); if (i < 400) continue; tilt[n].push_back((float)Tilt(Q, at)); worst[n] = std::max(worst[n], std::fabs(wrapd(Head(Q, at) - off[n])) * DEG); } }
    std::lock_guard<std::mutex> l(lock); for (size_t n = 0; n < A.size(); ++n) { for (const std::string& key : {std::string(e.n) + "|" + algos[n].first, std::string(e.n) + "/" + q.n + "|" + algos[n].first}) { Score& sc = all[key]; sc.tilt.insert(sc.tilt.end(), tilt[n].begin(), tilt[n].end()); sc.head.push_back(worst[n]); } } } });
  for (auto& t : pool) t.join();
  auto print = [&](const std::string& group) { std::printf("%s\n  %-15s %8s %8s %8s | %9s %9s\n", group.c_str(), "", "tilt p50", "p95", "worst", "head mean", "worst"); for (auto& a : algos) { Score& s = all[group + "|" + a.first]; std::sort(s.tilt.begin(), s.tilt.end()); double m = 0, w = 0; for (double h : s.head) m += h, w = std::max(w, h); std::printf("  %-15s %8.2f %8.2f %8.2f | %9.2f %9.2f\n", a.first, s.tilt[s.tilt.size()/2], s.tilt[s.tilt.size()*95/100], s.tilt.back(), m / s.head.size(), w); } };
  if (brief) { for (int i = 1; i < argc; ++i) std::printf("%s ", argv[i]); for (auto& e : errs) { Score& s = all[std::string(e.n) + "|ESKF"]; std::sort(s.tilt.begin(), s.tilt.end()); double m = 0; for (double h : s.head) m += h; std::printf(" | %5.2f %5.2f %5.1f", s.tilt[s.tilt.size()/2], s.tilt[s.tilt.size()*95/100], m / s.head.size()); } std::puts(""); return 0; }
  for (auto& e : errs) { print(e.n); if (detail) for (auto& q : Sports(.06, .4)) print(std::string(e.n) + "/" + q.n); }
}
