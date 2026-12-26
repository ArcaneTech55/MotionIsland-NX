// Native replacements for the guest work behind the 0.7 s pause of every scene change (measured 2026-12-22: the game
// thread was busy the whole time, two thirds of it here). They run through the linker's --wrap seam like
// wsports_natives.cpp and write exactly what the translated code writes: all arithmetic is on singles, one rounding
// per operation, as Broadway does it.
//   802ADBA8  welds a shadow model's vertices: each index becomes the nearest earlier vertex within an epsilon (n^2)
//   80346C88  walks the triangles of a collision cell; 803479B8 tests one against a sphere (most miss at once)
//   80372AF4  measures a spline: evaluates it at 500 points a segment, twice, rebuilding the segment every time
// On a Wii the sound interrupt also gets through while this runs. Here the sound thread needs the guest core handed to
// it, which only OS calls did, and none of these makes one: music stopped. PreemptPoint is that interrupt.
#include "isa/ppc_isa_context.h"
#include "memory.h"
#include "os_host_thread.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <vector>

// Built with -fno-fast-math -ffp-contract=off (runtime/cmake/PublicProducts.cmake). The pragmas for it do not stop clang
// from reordering under -ffast-math: 1526 of 4096 spline points were off in the last bit.
#ifdef __FAST_MATH__
#error wsports_loading.cpp needs -fno-fast-math
#endif

extern std::atomic<uint32_t> kartpad_audio_due;  // audio.cpp
extern "C" void kartpad_audio_interrupt_tick();

namespace {
using MemoryInline::FlatRead16;
using MemoryInline::FlatRead32;

inline float F(uint32_t a) { return std::bit_cast<float>(FlatRead32(a)); }
inline void PutF(uint32_t a, float v) { MemoryInline::FlatWrite32(a, std::bit_cast<uint32_t>(v)); }
inline void Put(uint32_t a, uint32_t v) { MemoryInline::FlatWrite32(a, v); }
struct V3 { float x, y, z; };
inline V3 Vec3(uint32_t a) { return {F(a), F(a + 4), F(a + 8)}; }
// fmuls; fmadds; fmadds, in the order 803479B8 has them.
inline float Dot(V3 d, V3 n) { return std::fma(d.z, n.z, std::fma(d.x, n.x, d.y * n.y)); }

inline void PreemptPoint() {
  using namespace OsHostThread;
  if (g_hostedWants.load(std::memory_order_relaxed) != 0 && t_ilDepth == 0 && t_coreHeld && t_hostedThread == 0)
    CoreYieldSlow();
#ifndef WSPORTS_VERIFY_LOADING  // there both versions run on the same input: nothing may come between them
  // Without hosting: the sound interrupt itself, when the sound queue runs low (audio.cpp makes all the checks).
  if (kartpad_audio_due.load(std::memory_order_relaxed) != 0) [[unlikely]] kartpad_audio_interrupt_tick();
#endif
}
}  // namespace

extern "C" {
void func_80045A60(CpuContext* ctx);  // length of a vector
void func_801C1DF0(CpuContext* ctx);  // allocates
void func_8037280C(CpuContext* ctx);  // spline point at t
void __real_func_802ADBA8(CpuContext* ctx);
void __real_func_803479B8(CpuContext* ctx);
void __real_func_80346C88(CpuContext* ctx);
void __real_func_80372AF4(CpuContext* ctx);

// (vertex list {data, u16 count}, u16 index[count])
static void Weld(CpuContext* ctx) {
  const uint32_t list = ctx->gpr[3], index = ctx->gpr[4], n = FlatRead16(list + 4);
  if (n < 2) return;
  const float eps = F(ctx->gpr[2] - 14264);
  const uint32_t data = FlatRead32(list);
  std::vector<float> px, py, pz;  // not static: PreemptPoint may let another guest thread weld in between
  std::vector<uint16_t> to;
  px.resize(n); py.resize(n); pz.resize(n); to.resize(n);
  for (uint32_t i = 0; i < n; ++i) {
    const V3 v = Vec3(data + i * 12);
    px[i] = v.x; py[i] = v.y; pz[i] = v.z;
  }
  // The guest runs i and j downwards and re-points i at the first j that is near: the largest j below i. When j's own
  // turn comes, everything pointing at it moves on with it.
  for (uint32_t i = 0; i < n; ++i) {
    const float x = px[i], y = py[i], z = pz[i];
    int32_t j = static_cast<int32_t>(i) - 1;
    const auto near = [&](int32_t k) {
      const float dx = px[k] - x, dy = py[k] - y, dz = pz[k] - z;
      // ps_mul x and y, ps_madd z on the x lane, ps_sum0: (z*z + x*x) + y*y
      return std::fma(dz, dz, dx * dx) + dy * dy <= eps;
    };
    while (j >= 0) {
      // Eight at a time: only skip a block when none in it is near.
      if (j >= 7) {
        int hit = 0;
        const float *a = &px[j - 7], *b = &py[j - 7], *c = &pz[j - 7];
        for (int k = 0; k < 8; ++k) {
          const float dx = a[k] - x, dy = b[k] - y, dz = c[k] - z;
          hit |= std::fma(dz, dz, dx * dx) + dy * dy <= eps;
        }
        if (!hit) { j -= 8; continue; }
      }
      if (near(j)) break;
      --j;
    }
    to[i] = j >= 0 ? to[j] : static_cast<uint16_t>(i);
    if ((i & 255) == 255) PreemptPoint();
  }
  for (uint32_t i = 0; i < n; ++i) MemoryInline::FlatWrite16(index + i * 2, to[i]);
  // Downwards in place, and to[i] <= i: every source is still the original.
  for (uint32_t i = n; i-- > 0;) {
    const uint32_t k = to[i], at = data + i * 12;
    PutF(at, px[k]); PutF(at + 4, py[k]); PutF(at + 8, pz[k]);
  }
}

// ({grid, triangle, position}, centre, out, radius): the misses, which are nearly all; a hit runs the game's code.
static void Sphere(CpuContext* ctx) {
  const uint32_t it = ctx->gpr[3], centre = ctx->gpr[4], tri = FlatRead32(it + 4);
  const uint32_t normals = FlatRead32(FlatRead32(it) + 4);
  const float radius = static_cast<float>(ctx->fpr[1].d);
  const V3 d{F(centre) - F(it + 8), F(centre + 4) - F(it + 12), F(centre + 8) - F(it + 16)};
  const auto normal = [&](uint32_t at) { return Vec3(normals + FlatRead16(tri + at) * 12u); };
  if (Dot(d, normal(8)) >= radius || Dot(d, normal(10)) >= radius || Dot(d, normal(12)) - F(tri) >= radius) {
    ctx->gpr[3] = 0;
    return;
  }
  __real_func_803479B8(ctx);
}

// (walker): next triangle of the cells under the point, or 0. 80347600 is inlined.
static void Walk(CpuContext* ctx) {
  const uint32_t walker = ctx->gpr[3];
  PreemptPoint();
  for (uint32_t it = FlatRead32(walker + 0x18); it >= FlatRead32(walker); it = FlatRead32(walker + 0x18)) {
    if (uint32_t entry = FlatRead32(it + 0x24)) {
      entry += 2;
      Put(it + 0x24, entry);
      if (const uint32_t id = FlatRead16(entry)) {
        const uint32_t grid = FlatRead32(it), tri = FlatRead32(grid + 8) + id * 16;
        Put(it + 4, grid);
        Put(it + 8, tri);
        const V3 v = Vec3(FlatRead32(grid) + FlatRead16(tri + 4) * 12u), at = Vec3(it + 0x18);
        PutF(it + 0xC, v.x + at.x); PutF(it + 0x10, v.y + at.y); PutF(it + 0x14, v.z + at.z);
        ctx->gpr[3] = it + 4;
        return;
      }
    }
    Put(walker + 0x18, it - 0x28);
  }
  ctx->gpr[3] = 0;
}

#ifdef WSPORTS_VERIFY_LOADING
static uint32_t g_splineWritten;  // entries of the table; a short spline leaves the rest as the heap had them
#endif
// (spline, points, flags): its length, and the t of every 1/count of it.
static void Spline(CpuContext* ctx) {
  const uint32_t self = ctx->gpr[3], points = ctx->gpr[4], flags = ctx->gpr[5], r2 = ctx->gpr[2], sp = ctx->gpr[1];
  const float one = F(r2 - 0x2250), density = (flags & 2) ? F(r2 - 0x2254) : one, zero = F(r2 - 0x2270);
  const float step = F(r2 - 0x224C) * (one / density);
  Put(self + 0x10, flags);
  Put(self, points);
  const uint32_t n = FlatRead16(points);
  Put(self + 0x14, n);
  if ((flags & 1) && n > 0) {  // closed: a last point equal to the first does not count
    const uint32_t data = FlatRead32(points + 0x18);
    const V3 a = Vec3(data + (n - 1) * 20), b = Vec3(data);
    if (a.x == b.x && a.y == b.y && a.z == b.z) Put(self + 0x14, n - 1);
  }
  const int32_t used = static_cast<int32_t>(FlatRead32(self + 0x14)), last = (flags & 1) ? used : used - 3;
  const int32_t count = static_cast<int32_t>(static_cast<float>(used >= 100 ? 0x1000 : 0x400) * density);
  Put(self + 0x18, static_cast<uint32_t>(count));
  PutF(self + 4, zero);

  ctx->gpr[1] = sp - 0x40;  // out +0x10, difference +0x20
  const uint32_t out = sp - 0x30, diff = sp - 0x20;
  const float hOne = F(r2 - 0x6E08), hThree = F(r2 - 0x6E00);
  int32_t segment = 0;
  bool have = false;
  V3 p1{}, c1{}, c2{}, p2{};
  const auto point = [&](float t) -> V3 {
    const int32_t k = static_cast<int32_t>(t);
    if (!have || k != segment) {
      ctx->gpr[3] = out; ctx->gpr[4] = self; ctx->gpr[5] = 0;
      ctx->fpr[1].d = t;
      func_8037280C(ctx);
      const uint32_t frame = ctx->gpr[1] - 0xE0;  // its segment is still in its (now free) stack frame
      p1 = Vec3(frame + 0x8C); c1 = Vec3(frame + 0x44); c2 = Vec3(frame + 0x38); p2 = Vec3(frame + 0x80);
      segment = k;
      have = true;
      return Vec3(out);
    }
    const float u = t - static_cast<float>(k);  // 8013BA60
    const float uu = u * u, v = hOne - u, uuu = uu * u, vv = v * v;
    const float wB = hThree * (vv * u), wC = hThree * (uu * v), wA = vv * v;
    const auto mix = [&](float a, float b, float c, float d) { return uuu * d + (wC * c + (wA * a + wB * b)); };
    return {mix(p1.x, c1.x, c2.x, p2.x), mix(p1.y, c1.y, c2.y, p2.y), mix(p1.z, c1.z, c2.z, p2.z)};
  };
  // Both passes of the game visit the same points; the second only needs the distances of the first.
  std::vector<std::pair<float, float>> steps;  // not static: the allocation below may switch guest threads
  steps.reserve(static_cast<size_t>(std::max(last, 0)) * 512);
  const float end = static_cast<float>(last);
  float length = zero;
  V3 from = point(zero);
  for (float t = zero; t < end; t += step) {
    const V3 to = point(t);
    PutF(diff, to.x - from.x); PutF(diff + 4, to.y - from.y); PutF(diff + 8, to.z - from.z);
    ctx->gpr[3] = diff;
    func_80045A60(ctx);
    const float moved = static_cast<float>(ctx->fpr[1].d);
    steps.emplace_back(t, moved);
    length = length + moved;
    from = to;
    if ((steps.size() & 255) == 0) PreemptPoint();
  }
  PutF(self + 4, length);
  const float part = length / static_cast<float>(count);
  PutF(self + 8, part);
  ctx->gpr[3] = static_cast<uint32_t>(count + 1) * 4;
  func_801C1DF0(ctx);
  const uint32_t table = ctx->gpr[3];
  Put(self + 0xC, table);
  float sum = zero;
  int32_t i = 0;
  for (const auto& [t, moved] : steps) {
    sum = sum + moved;
    if (sum >= part * static_cast<float>(i)) {
      PutF(table + static_cast<uint32_t>(i) * 4, t);
      if (++i == count) break;
    }
  }
  PutF(table + static_cast<uint32_t>(count) * 4, end - step);
#ifdef WSPORTS_VERIFY_LOADING
  g_splineWritten = static_cast<uint32_t>(i);
#endif
  ctx->gpr[1] = sp;
  ctx->gpr[3] = self;
}

#ifndef WSPORTS_VERIFY_LOADING
void __wrap_func_802ADBA8(CpuContext* ctx) { Weld(ctx); }
void __wrap_func_803479B8(CpuContext* ctx) { Sphere(ctx); }
void __wrap_func_80346C88(CpuContext* ctx) { Walk(ctx); }
void __wrap_func_80372AF4(CpuContext* ctx) { Spline(ctx); }
#else
// PC test build: the game's code and the native one on the same input, memory and result compared.
}
#include <cstdio>
#include <cstring>
#include <cstdlib>
namespace {
struct Range { uint32_t at, size; };
std::vector<uint8_t> Save(std::initializer_list<Range> r) {
  std::vector<uint8_t> v;
  for (auto [at, size] : r) for (uint32_t i = 0; i < size; ++i) v.push_back(Memory::Read8(at + i));
  return v;
}
void Load(std::initializer_list<Range> r, const std::vector<uint8_t>& v) {
  size_t n = 0;
  for (auto [at, size] : r) for (uint32_t i = 0; i < size; ++i) Memory::Write8(at + i, v[n++]);
}
void Tell(const char* what, bool same, uint64_t& runs, uint64_t& bad, uint64_t every) {
  ++runs;
  bad += !same;
  if (!same || runs % every == 1) std::fprintf(stderr, "[verify] %s runs %llu different %llu\n", what, (unsigned long long)runs, (unsigned long long)bad);
}
template <class Real, class Mine>
void Both(CpuContext* ctx, std::initializer_list<Range> r, Real real, Mine mine, const char* what, uint64_t& runs, uint64_t& bad, uint64_t every) {
  const CpuContext before = *ctx;
  const auto input = Save(r);
  real(ctx);
  const auto want = Save(r);
  const uint32_t result = ctx->gpr[3];
  Load(r, input);
  *ctx = before;
  mine(ctx);
  Tell(what, Save(r) == want && ctx->gpr[3] == result, runs, bad, every);
}
}
extern "C" {
void __wrap_func_802ADBA8(CpuContext* ctx) {
  static uint64_t runs, bad;
  const uint32_t n = FlatRead16(ctx->gpr[3] + 4), keep = ctx->gpr[3];
  Both(ctx, {{FlatRead32(keep), n * 12}, {ctx->gpr[4], n * 2}}, [&](CpuContext* c) { __real_func_802ADBA8(c); c->gpr[3] = 0; },
       [&](CpuContext* c) { Weld(c); c->gpr[3] = 0; }, "weld", runs, bad, 20);
}
void __wrap_func_803479B8(CpuContext* ctx) {
  static uint64_t runs, bad;
  const uint32_t out = ctx->gpr[5];
  Both(ctx, {{out, 12}, {out + 16, 2}}, __real_func_803479B8, Sphere, "sphere", runs, bad, 200000);
}
void __wrap_func_80346C88(CpuContext* ctx) {
  static uint64_t runs, bad;
  const uint32_t w = ctx->gpr[3], a = FlatRead32(w), b = FlatRead32(w + 0x18);
  Both(ctx, {{w, 0x1C}, {a, b >= a ? b - a + 0x28 : 0}}, __real_func_80346C88, Walk, "walk", runs, bad, 200000);
}
void __wrap_func_80372AF4(CpuContext* ctx) {
  static uint64_t runs, bad;
  const uint32_t self = ctx->gpr[3];
  const CpuContext before = *ctx;
  __real_func_80372AF4(ctx);
  const uint32_t count = FlatRead32(self + 0x18), wantResult = ctx->gpr[3];
  const auto head = Save({{self, 0xC}, {self + 0x10, 0xC}}), table = Save({{FlatRead32(self + 0xC), count * 4 + 4}});
  *ctx = before;
  Spline(ctx);
  const bool headSame = head == Save({{self, 0xC}, {self + 0x10, 0xC}});
  const auto mine = Save({{FlatRead32(self + 0xC), count * 4 + 4}});
  uint32_t wrong = 0, first = 0, rest = 0;
  for (uint32_t e = 0; e <= count; ++e) {
    if (std::memcmp(&mine[e * 4], &table[e * 4], 4) == 0) continue;
    if (e >= g_splineWritten && e != count) { ++rest; continue; }
    if (!wrong++) first = e;
  }
  std::fprintf(stderr, "[verify] spline count %u written %u: head %s, written entries different %u (first %u), never written and different %u\n",
               count, g_splineWritten, headSame ? "same" : "DIFFERENT", wrong, first, rest);
  Tell("spline", headSame && wrong == 0 && ctx->gpr[3] == wantResult, runs, bad, 10);
}
#endif
}
