#pragma once

// Resort, SP2E01. Included by wsr_scene15.h's includer (wsports_loading.cpp: exact FP options).
// The search of a collision grid around a sphere, run for every fighter, sword and shadow each frame:
//   8034F1BC  clears the marks of the last search, then collects the triangles a sphere touches (80346C0C with 8034EFB0)
//   80346C0C  for each grid: the cells a box touches (80347344), down their octrees (80347008, 80346EC4), a callback
//             per triangle
// Same visits in the same order, same results in guest memory. Only dead stack below the caller's frame differs.
#include "abi_bridge.h"  // InvokeIndirectCpu

extern "C" {
void __real_func_8034F1BC(CpuContext*);
void __real_func_80346C0C(CpuContext*);
}

namespace ResortGrid {
using MemoryInline::FlatRead8;
using MemoryInline::FlatRead16;
using MemoryInline::FlatRead32;

struct Box { uint32_t lo[3], hi[3]; };

// fctiwz: truncates, saturates, NaN gives the lowest integer.
inline int32_t Trunc(float v) {
    if (std::isnan(v)) return INT32_MIN;
    if (v >= 2147483648.0f) return INT32_MAX;
    if (v <= -2147483648.0f) return INT32_MIN;
    return static_cast<int32_t>(v);
}
inline uint32_t Shl(uint32_t v, uint32_t n) { return (n & 32) ? 0 : v << (n & 31); }
inline uint32_t Shr(uint32_t v, uint32_t n) { return (n & 32) ? 0 : v >> (n & 31); }

// it: {grid, [grid, triangle, position] handed to the callback, origin}
template <class Visit> struct Search {
    Visit& visit;

    void Leaf(uint32_t list) {
        for (list += 2;; list += 2) {
            const uint32_t id = FlatRead16(list);
            if (id == 0) return;
            visit(id);
        }
    }
    void All(uint32_t block, uint32_t offset) {
        const uint32_t entry = FlatRead32(block + offset);
        if (entry & 0x80000000u) return Leaf(block + (entry & 0x7FFFFFFFu));
        for (uint32_t child = 0; child < 32; child += 4) All(block + entry, child);
    }
    // lo and hi are what is left of the box's coordinates inside this cell; an axis whose lo is -1 or hi is 0 misses it.
    void Cell(uint32_t block, uint32_t offset, const Box& b) {
        if ((b.lo[0] | b.lo[1] | b.lo[2]) == 0 && (b.hi[0] & b.hi[1] & b.hi[2]) == 0xFFFFFFFFu) return All(block, offset);
        for (int i = 0; i < 3; ++i) if (b.lo[i] == 0xFFFFFFFFu || b.hi[i] == 0) return;
        const uint32_t entry = FlatRead32(block + offset);
        if (entry & 0x80000000u) return Leaf(block + (entry & 0x7FFFFFFFu));
        uint32_t lo[3][2], hi[3][2];
        for (int i = 0; i < 3; ++i) {
            const uint32_t l = b.lo[i] << 1, h = b.hi[i] << 1;
            const bool lt = (l >> 31) != 0, ht = (h >> 31) != 0;
            lo[i][0] = lt ? 0xFFFFFFFFu : l; lo[i][1] = lt ? l : 0;
            hi[i][0] = ht ? 0xFFFFFFFFu : h; hi[i][1] = ht ? h : 0;
        }
        for (uint32_t k = 0; k < 8; ++k) {
            const uint32_t x = k & 1, y = (k >> 1) & 1, z = k >> 2;
            Cell(block + entry, k * 4, {{lo[0][x], lo[1][y], lo[2][z]}, {hi[0][x], hi[1][y], hi[2][z]}});
        }
    }
    // 80347344
    void Run(uint32_t it, uint32_t grid, const float* mn, const float* mx, float round) {
        uint32_t lo[3], hi[3], first[3], last[3];
        for (uint32_t i = 0; i < 3; ++i) {
            const float origin = F(it + 24 + i * 4), base = F(grid + 20 + i * 4);
            const int32_t a = Trunc((mn[i] - origin) - base), b = Trunc(round + ((mx[i] - origin) - base));
            const int32_t top = static_cast<int32_t>(~FlatRead32(grid + 32 + i * 4));
            const int32_t l = a < 0 ? 0 : a, h = b > top ? top : b;
            lo[i] = static_cast<uint32_t>(l); hi[i] = static_cast<uint32_t>(h);
        }
        for (int i = 0; i < 3; ++i) if (static_cast<int32_t>(lo[i]) >= static_cast<int32_t>(hi[i])) return;
        const uint32_t shift = FlatRead32(grid + 44), up = 31 - shift, root = FlatRead32(grid + 12);
        const uint32_t ys = FlatRead32(grid + 48), zs = FlatRead32(grid + 52);
        for (int i = 0; i < 3; ++i) {
            first[i] = Shr(lo[i], shift); last[i] = Shr(hi[i], shift);
            lo[i] = Shl(lo[i], up); hi[i] = Shl(hi[i], up);
        }
        for (uint32_t x = first[0]; x <= last[0]; ++x)
            for (uint32_t y = first[1]; y <= last[1]; ++y)
                for (uint32_t z = first[2]; z <= last[2]; ++z)
                    Cell(root, (x | Shl(z, zs) | Shl(y, ys)) << 2,
                         {{x == first[0] ? lo[0] : 0, y == first[1] ? lo[1] : 0, z == first[2] ? lo[2] : 0},
                          {x == last[0] ? hi[0] : ~0u, y == last[1] ? hi[1] : ~0u, z == last[2] ? hi[2] : ~0u}});
    }
};

// What 80347008 stores for each triangle before the callback.
inline V3 Present(uint32_t it, uint32_t grid, uint32_t id) {
    const uint32_t tri = FlatRead32(grid + 8) + id * 16;
    const V3 v = Vec3(FlatRead32(grid) + FlatRead16(tri + 4) * 12u), at = Vec3(it + 24);
    const V3 p{v.x + at.x, v.y + at.y, v.z + at.z};
    Put(it + 4, grid); Put(it + 8, tri);
    PutF(it + 12, p.x); PutF(it + 16, p.y); PutF(it + 20, p.z);
    return p;
}

// The grids of a walker, last to first. each(it, grid) searches one.
template <class Each> inline void Grids(uint32_t walker, Each each) {
    Put(walker + 24, FlatRead32(walker) + (FlatRead32(walker + 8) - 1) * 40);
    for (uint32_t it = FlatRead32(walker + 24); it >= FlatRead32(walker); it = FlatRead32(walker + 24)) {
        each(it, FlatRead32(it));
        Put(walker + 24, FlatRead32(walker + 24) - 40);
    }
}

// (walker, min, max, callback)
inline void Any(CpuContext* ctx) {
    if (ctx->gqr[0] != 0) [[unlikely]] return __real_func_80346C0C(ctx);
    const uint32_t callback = ctx->gpr[6], lr = ctx->lr;
    Put(ctx->gpr[1] + 4, lr);  // the save word in the caller's frame
    const V3 a = Vec3(ctx->gpr[4]), b = Vec3(ctx->gpr[5]);
    const float mn[3]{a.x, a.y, a.z}, mx[3]{b.x, b.y, b.z}, round = F(ctx->gpr[2] - 10552);
    Grids(ctx->gpr[3], [&](uint32_t it, uint32_t grid) {
        auto visit = [&](uint32_t id) {
            Present(it, grid, id);
            ctx->gpr[3] = it + 4;
            ctx->gpr[12] = ctx->ctr = callback;
            ctx->lr = 0x80346F48u;
            InvokeIndirectCpu(callback, ctx);
        };
        Search<decltype(visit)>{visit}.Run(it, grid, mn, mx, round);
    });
    ctx->lr = lr;
}

// (found {data, limit, end, -, centre, radius}, walker, centre, radius)
inline void Sphere(CpuContext* ctx) {
    if (ctx->gqr[0] != 0) [[unlikely]] return __real_func_8034F1BC(ctx);
    Put(ctx->gpr[1] + 4, ctx->lr);  // the save word in the caller's frame
    const uint32_t found = ctx->gpr[3], walker = ctx->gpr[4], centreAt = ctx->gpr[5];
    const uint32_t state = FlatRead32(ctx->gpr[13] - 11992), ring = FlatRead32(state + 16), marks = FlatRead32(state + 12);
    const uint32_t ringData = FlatRead32(ring), ringLast = FlatRead32(ring + 4);
    const auto next = [&](uint32_t at) { at += 2; return at <= ringLast ? at : ringData; };
    for (uint32_t at = FlatRead32(ring + 8), end = FlatRead32(ring + 12); at != end; at = next(at))
        MemoryInline::FlatWrite8(marks + FlatRead16(at), 0);
    Put(ring + 8, ringData); Put(ring + 12, ringData); Put(ring + 16, ringData);
    Put(state + 4, found); Put(state + 8, walker);
    const uint32_t foundData = FlatRead32(found), foundLimit = FlatRead32(found + 4);
    const V3 centre = Vec3(centreAt);
    const float radius = static_cast<float>(ctx->fpr[1].d);
    Put(found + 8, foundData);
    PutF(found + 16, centre.x); PutF(found + 20, centre.y); PutF(found + 24, centre.z); PutF(found + 28, radius);
    const float mn[3]{centre.x - radius, centre.y - radius, centre.z - radius};
    const float mx[3]{centre.x + radius, centre.y + radius, centre.z + radius};
    const float round = F(ctx->gpr[2] - 10552), front = F(ctx->gpr[2] - 10112);
    const uint32_t items = FlatRead32(walker);
    uint32_t end = foundData, queued = ringData;
    Grids(walker, [&](uint32_t it, uint32_t grid) {
        // Shifted by the grid's number like slw; only eight of them fit a mark.
        const uint32_t bit = Shl(1, static_cast<uint32_t>(static_cast<int32_t>(it - items) / 40) & 63u);
        const uint32_t vertices = FlatRead32(grid), normals = FlatRead32(grid + 4), triangles = FlatRead32(grid + 8);
        const V3 origin = Vec3(it + 24);
        uint32_t lastId = 0;
        auto visit = [&](uint32_t id) {
            lastId = id;
            const uint32_t mark = FlatRead8(marks + id);
            if ((mark & bit) != 0 || end > foundLimit) return;
            const uint32_t tri = triangles + id * 16;
            const V3 v = Vec3(vertices + FlatRead16(tri + 4) * 12u);
            const V3 p{v.x + origin.x, v.y + origin.y, v.z + origin.z};
            const V3 d{centre.x - p.x, centre.y - p.y, centre.z - p.z};
            const auto dot = [&](uint32_t at) { return Dot(d, Vec3(normals + FlatRead16(tri + at) * 12u)); };
            if (dot(8) >= radius || dot(10) >= radius || dot(12) - F(tri) >= radius) return;
            const float height = dot(6);
            if (height < front || radius <= height) return;
            Put(end, grid); Put(end + 4, tri);
            PutF(end + 8, p.x); PutF(end + 12, p.y); PutF(end + 16, p.z);
            end += 20;
            if (mark == 0 && ringData != next(queued)) {
                MemoryInline::FlatWrite16(queued, static_cast<uint16_t>(id));
                queued = next(queued);
            }
            MemoryInline::FlatWrite8(marks + id, static_cast<uint8_t>(mark | bit));
        };
        Search<decltype(visit)>{visit}.Run(it, grid, mn, mx, round);
        if (lastId) Present(it, grid, lastId);
    });
    Put(found + 8, end);
    Put(ring + 12, queued);
}
} // namespace ResortGrid

extern "C" void __wrap_func_8034F1BC(CpuContext* ctx) { ResortGrid::Sphere(ctx); }
extern "C" void __wrap_func_80346C0C(CpuContext* ctx) { ResortGrid::Any(ctx); }
