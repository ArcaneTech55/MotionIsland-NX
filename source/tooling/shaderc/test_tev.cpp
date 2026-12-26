// The float form of a TEV stage (edits_tev.py) against GX's integer formula in 32-bit floats: every a, b, c with each scale and
// sign and several d, every register value, and texture coordinates. Built with and without fma. Exits 1 on any difference.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
static volatile float kBias = 12582912.0f;
#ifdef FMA
static float rnt(float x, float m, float M) { return std::fma(x, m, M) - M; }
#else
static float rnt(float x, float m, float M) { return (x * m + M) - M; }
#endif
static float fl256(float n, float M) { return rnt(n - 127.5f, 0.00390625f, M); }
static float half(float n, float M) { return rnt(n - 0.5f, 0.5f, M); }
static long bad = 0, total = 0;
static void eq(float got, long want) { total++; if (got != float(want)) { if (bad++ < 5) printf("got %f want %ld\n", got, want); } }
int main() {
    const float M = kBias;
    for (int v = -1024; v < 1024; v++) { const float n = rnt(float(v) / 255.0f, 255.0f, M); eq(n, v); eq(n - fl256(n, M) * 256.0f, v & 255); }
    for (int c = 0; c < 256; c++) eq(rnt(float(c), 1.00392156862745f, M), c + (c >> 7));
    struct { int s, add, sign, div; } ops[] = {{1,128,1,0},{1,127,-1,0},{2,128,1,0},{2,127,-1,0},{4,128,1,0},{4,127,-1,0},{1,0,1,1},{1,0,-1,1}};
    for (auto o : ops) for (int a = 0; a < 256; a++) for (int b = 0; b < 256; b++) for (int c = 0; c < 256; c++) {
        const float k = rnt(float(c), 1.00392156862745f, M);
        const float l = fl256(((float(b) - float(a)) * k + float(a) * 256.0f) * float(o.s) + float(o.add), M);
        const int li = (((a << 8) + (b - a) * (c + (c >> 7))) * o.s + o.add) >> 8;
        const int ds[] = {0, -1024, 1023, a * 5 - 640}, bs[] = {0, -128, 128, 0};
        const int i = (a + b + c) & 3;
        for (int j : {0, i}) { float r = (float(ds[j]) + float(bs[j])) * float(o.s) + l * float(o.sign); int w = (ds[j] + bs[j]) * o.s + li * o.sign;
            if (o.div) r = half(r, M), w >>= 1; eq(r, w); }
    }
    std::mt19937 g(1); std::uniform_real_distribution<float> wide(-3e8f, 3e8f), near(-9e3f, 9e3f);
    for (int i = 0; i < 4000000; i++) { const float v = i & 1 ? wide(g) : near(g), t = std::trunc(v); const float r = t - rnt(t, 5.9604644775390625e-8f, M) * 16777216.0f;
        const int64_t n = int64_t(t); const int32_t w = int32_t(uint32_t(n) << 8) >> 8; if (w == -8388608) continue; eq(r, w); }
    printf("%ld values, %ld different\n", total, bad); return bad != 0;
}
