#pragma once

// Resort, SP2E01. Included by wsports_loading.cpp to use its exact FP options.
// Both operations are called per model. No actor or visible primitive is dropped.
#include "native_matrix_kernel.h"
#include "isa/ppc_isa_cr.h"

extern "C" {
void __real_func_802A7E80(CpuContext*);
void __real_func_80044A50(CpuContext*);
void __real_func_80044B20(CpuContext*);
}

namespace ResortScene {
using MemoryInline::FlatRead8;
using MemoryInline::FlatRead16;
using MemoryInline::FlatRead32;
using MemoryInline::FlatReadFloat32;

struct V { float x, y, z; };
inline V Load(uint32_t p) {
    return {FlatReadFloat32(p), FlatReadFloat32(p + 4), FlatReadFloat32(p + 8)};
}
inline float Project(V v, V n) {
    return std::fma(v.z, n.z, std::fma(v.x, n.x, v.y * n.y));
}

// 802A962C. First test axis-aligned bounds. For each remaining plane choose
// its near corner exactly like fsel (both signs of zero pick the low end).
// ps_mul + ps_madd + ps_sum0 rounds z separately. Contracting z changes
// classification for boxes touching the plane.
inline bool BoxOutside(uint32_t view, uint32_t p, float limit, float& result) {
    const V lo = Load(p), hi = Load(p + 12);
    const V vmin = Load(view + 144), vmax = Load(view + 156);
    if ((result = lo.x) > vmax.x || (result = vmin.x) > hi.x ||
        (result = lo.y) > vmax.y || (result = vmin.y) > hi.y ||
        (result = lo.z) > vmax.z || (result = vmin.z) > hi.z) return true;
    for (uint32_t i = 0; i < 6; ++i) {
        const uint32_t plane = view + 168 + i * 16;
        const V n = Load(plane);
        const float x = n.x >= 0 ? lo.x : hi.x;
        const float y = n.y >= 0 ? lo.y : hi.y;
        const float z = n.z >= 0 ? lo.z : hi.z;
        result = FlatReadFloat32(plane + 12) + (std::fma(n.x, x, n.y * y) + n.z * z);
        if (result > limit) return true;
    }
    return false;
}

inline bool SphereOutside(uint32_t view, uint32_t p, float& radius) {
    radius = FlatReadFloat32(p);
    const V centre = Load(p + 4);
    const float z = Project(centre, Load(view + 32)) + FlatReadFloat32(view + 44);
    if (radius - z < FlatReadFloat32(view + 96)) return true;
    const float x = Project(centre, Load(view)) + FlatReadFloat32(view + 12);
    const float y = Project(centre, Load(view + 16)) + FlatReadFloat32(view + 28);
    for (uint32_t i = 0; i < 4; ++i) {
        if (Project({x, y, z}, Load(view + 264 + i * 12)) > radius) return true;
    }
    return false;
}

// Exact same per-part flags as the translated loop. Snapshot the stable
// table pointers once, loading each optional bound table only on first use.
inline void Visibility(CpuContext* ctx) {
    const uint32_t self = ctx->gpr[3], view = ctx->gpr[4];
    const uint32_t count = FlatRead16(self + 4);
    if (ctx->gqr[0] != 0 || !count || ctx->gpr[5] >= 8) [[unlikely]] {
        __real_func_802A7E80(ctx);
        return;
    }
    const uint32_t flags = FlatRead32(self + 8), parts = FlatRead32(self + 12);
    const uint32_t model = FlatRead32(FlatRead32(self) + 52);
    const uint8_t bit = static_cast<uint8_t>(1u << ctx->gpr[5]);
    uint32_t boxes = 0, spheres = 0, part = 0;
    float result = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t f = FlatRead8(flags + i);
        bool outside;
        if (f & 0x40u) {
            if (!spheres) spheres = FlatRead32(FlatRead32(model + 16) + 16);
            outside = SphereOutside(view, spheres + i * 16, result);
        } else {
            if (!boxes) boxes = FlatRead32(FlatRead32(model + 12) + 24);
            const uint32_t box = boxes + i * 24;
            outside = BoxOutside(view, box, FlatReadFloat32(ctx->gpr[2] - 14416), result);
            ctx->gpr[5] = box + 12;
        }
        part = FlatRead32(parts + i * 4);
        const uint32_t state = FlatRead32(part);
        MemoryInline::FlatWrite32(part, outside ? state | 2u : state & ~2u);
        MemoryInline::FlatWrite8(flags + i, static_cast<uint8_t>(outside ? f & ~bit : f | bit));
    }
    ctx->gpr[0] = ctx->lr;
    ctx->gpr[3] = count;
    ctx->gpr[4] = part;
    ctx->gpr[11] = ctx->gpr[1];
    ctx->fpr[1].d = result;
    SetCRResident(ctx->cr, ctx->xer, 0, count, count);
}

// Resort uses the same four-lane matrix arithmetic as KartPadNX, with
// different constant locations, stack frames and outgoing register order.
inline bool Overlap(uint32_t a, uint32_t n, uint32_t b, uint32_t m) {
    a &= 0x1fffffffu;
    b &= 0x1fffffffu;
    return a < b + m && b < a + n;
}

template<bool Array>
inline bool Concat(CpuContext* ctx) {
    using namespace NativeMatrix;
    const uint32_t count = Array ? ctx->gpr[6] : 1;
    const auto l = ctx->gpr[3], r = ctx->gpr[4], dst = ctx->gpr[5];
    const auto constants = Array ? ctx->gpr[13] - 32552u : 0x806F2798u;
    const uint32_t stack = ctx->gpr[1] - (Array ? 80u : 64u);
    if (ctx->gqr[0] != 0 || (Array && (count < 2 || count > 4096))) return false;
    const uint32_t bytes = count * 48;
    if ((r != dst && Overlap(r, bytes, dst, bytes)) ||
        Overlap(stack, 4, l, 48) || Overlap(stack, 4, r, bytes) ||
        Overlap(stack, 4, constants, 8) || Overlap(stack, 4, dst, bytes)) return false;
    auto* left = MemoryInline::ResolveRangeHost(l, 0, 48, true, false);
    auto* right = MemoryInline::ResolveRangeHost(r, 0, bytes, true, false);
    auto* out = MemoryInline::ResolveRangeHost(dst, 0, bytes, false, true);
    auto* coeff = MemoryInline::ResolveRangeHost(constants, 0, 8, true, false);
    if (!left || !right || !out || !coeff) return false;
    const auto a = NativeMatrix::Load(left);
    const auto c = LoadConstants(coeff);
    if (!Bounded(a) || !Bounded(c)) return false;
    // Check the entire input *before* writing, even for in-place arrays.
    // A later fallback must see original inputs, never a transformed prefix.
    for (uint32_t i = 0; i < count; ++i)
        if (!Bounded(NativeMatrix::Load(right + 48 * i))) return false;

    MemoryInline::FlatWriteRam32(stack, ctx->gpr[1]);
    Matrix b, result;
    for (uint32_t i = 0; i < count; ++i) {
        b = NativeMatrix::Load(right + 48 * i);
        result = NativeMatrix::Concat(a, b, c, Array);
        Store(out + 48 * i, result);
    }
    SetPairs(ctx, 0, a);
    ctx->fpr[1].d = PPC_PsToScalarInline(ctx->fpr[1].d);
    if constexpr (Array) {
        ctx->gpr[0] = count - 1;
        ctx->gpr[4] += bytes - 48;
        ctx->gpr[5] += bytes - 48;
        ctx->ctr = 0;
        ctx->fpr[6].d = Pack<1>(b.rows[1]);
        ctx->fpr[7].d = Pack<1>(b.rows[0]);
        ctx->fpr[8].d = Pack<0>(b.rows[1]);
        ctx->fpr[9].d = Pack<0>(b.rows[2]);
        ctx->fpr[10].d = Pack<1>(b.rows[2]);
        ctx->fpr[11].d = Pack<0>(result.rows[0]);
        ctx->fpr[13].d = Pack<0>(result.rows[1]);
    } else {
        SetPairs(ctx, 6, b);
        ctx->fpr[0].d = Pack<1>(result.rows[2]);
        ctx->fpr[2].d = Pack<0>(result.rows[2]);
        ctx->fpr[13].d = Pack<1>(result.rows[0]);
    }
    ctx->fpr[12].d = Array ? Pack<1>(result.rows[0]) : Pack<0>(result.rows[0]);
    ctx->gpr[6] = constants;
    return true;
}
} // namespace ResortScene

extern "C" void __wrap_func_802A7E80(CpuContext* ctx) { ResortScene::Visibility(ctx); }
extern "C" void __wrap_func_80044A50(CpuContext* ctx) {
    if (!ResortScene::Concat<false>(ctx)) __real_func_80044A50(ctx);
}
extern "C" void __wrap_func_80044B20(CpuContext* ctx) {
    if (!ResortScene::Concat<true>(ctx)) __real_func_80044B20(ctx);
}
