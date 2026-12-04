// tools/scaletest/test.cpp - reference check for PipaScaleRect (see run.sh)
#include "bdd.hxx"
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include <time.h>
static double nowms() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static uint32_t mix(uint32_t a, uint32_t b) {   // (85a + 171b + 128) >> 8 per channel
    uint32_t r = 0;
    for (int s = 0; s < 32; s += 8) r |= ((((a >> s) & 255) * 85 + ((b >> s) & 255) * 171 + 128) >> 8 & 255) << s;
    return r;
}
// reference: scaled desktop pixel (zx, zy) straight from the definition
static uint32_t refZ(const std::vector<uint32_t>& S, int W, int H, int k2, int zx, int zy) {
    if (k2 == 4) return S[(zy / 2) * W + zx / 2];
    auto H1 = [&](int y, int zx) -> uint32_t {
        int b = zx / 3, ph = zx % 3, e = 2 * b, o = 2 * b + 1, n = std::min(2 * b + 2, W - 1);
        const uint32_t* r = &S[y * W];
        return ph == 0 ? r[e] : ph == 1 ? mix(r[e], r[o]) : mix(r[n], r[o]);
    };
    int b = zy / 3, ph = zy % 3, y0 = 2 * b, y1 = 2 * b + 1, y2 = std::min(2 * b + 2, H - 1);
    uint32_t a0 = H1(y0, zx), a1 = H1(y1, zx), a2 = H1(y2, zx);
    // vertical mix is per channel on the horizontally scaled rows (same rounding as the driver)
    return ph == 0 ? a0 : ph == 1 ? mix(a0, a1) : mix(a2, a1);
}
static void refFrame(std::vector<uint32_t>& F, int FW, int FH, D3DKMDT_VIDPN_PRESENT_PATH_ROTATION rot,
                     const std::vector<uint32_t>& S, int W, int H, int k2) {
    int ZW = W * k2 / 2, ZH = H * k2 / 2;
    BLT_INFO d = { F.data(), (UINT)(FW * 4), 32, {0, 0}, rot, (UINT)FW, (UINT)FH };
    for (int zy = 0; zy < ZH; ++zy) for (int zx = 0; zx < ZW; ++zx) {
        RECT r = { zx, zy, zx + 1, zy + 1 };
        *(uint32_t*)GetRowStart(&d, &r) = refZ(S, W, H, k2, zx, zy);
    }
}
static uint32_t rnd() { return (uint32_t)rand() * 2654435761u ^ (uint32_t)rand(); }

int main() {
    srand(1);
    const int FW = 1800, FH = 2880;
    std::vector<uint32_t> lines(PIPA_SCALE_LINE_PX * PIPA_SCALE_LINES);
    int fails = 0, cases = 0;
    D3DKMDT_VIDPN_PRESENT_PATH_ROTATION rots[] = { D3DKMDT_VPPR_IDENTITY, D3DKMDT_VPPR_ROTATE90, D3DKMDT_VPPR_ROTATE180, D3DKMDT_VPPR_ROTATE270 };
    for (int k2 : { 3, 4 }) for (auto rot : rots) {
        bool sw = rot == D3DKMDT_VPPR_ROTATE90 || rot == D3DKMDT_VPPR_ROTATE270;
        int W = (sw ? FH : FW) * 2 / k2, H = (sw ? FW : FH) * 2 / k2;   // desktop-oriented source
        int pitchPx = W + 16;                                           // padded DWM pitch
        std::vector<uint32_t> A(W * H), Bimg(W * H);
        for (auto& p : A) p = rnd();
        Bimg = A;
        std::vector<uint32_t> srcbuf(pitchPx * H), F(FW * FH, 0xDEADBEEF), R(FW * FH, 0);
        auto load = [&](const std::vector<uint32_t>& I) { for (int y = 0; y < H; ++y) memcpy(&srcbuf[y * pitchPx], &I[y * W], W * 4); };
        PIPA_SCALE_JOB j = { (BYTE*)F.data(), (UINT)(FW * 4), (UINT)FW, (UINT)FH, rot, (const BYTE*)srcbuf.data(), pitchPx * 4,
                             (UINT)W, (UINT)H, (UINT)k2, lines.data() };
        // 1) full frame
        load(A);
        RECT full = { 0, 0, W, H };
        PipaScaleRect(&j, &full);
        refFrame(R, FW, FH, rot, A, W, H, k2);
        ++cases; if (F != R) { ++fails; printf("FAIL full k2=%d rot=%d\n", k2, rot); }
        // 2) 40 random dirty rects, incremental
        for (int t = 0; t < 40; ++t) {
            int l = rand() % W, tp = rand() % H, r = std::min(W, l + 1 + rand() % 300), bt = std::min(H, tp + 1 + rand() % 300);
            for (int y = tp; y < bt; ++y) for (int x = l; x < r; ++x) Bimg[y * W + x] = rnd();
            load(Bimg);
            RECT d = { l, tp, r, bt };
            PipaScaleRect(&j, &d);
        }
        refFrame(R, FW, FH, rot, Bimg, W, H, k2);
        ++cases; if (F != R) {
            ++fails; size_t i = 0; while (F[i] == R[i]) ++i;
            printf("FAIL dirty k2=%d rot=%d first diff at fb (%zu,%zu)\n", k2, rot, i % FW, i / FW);
        }
    }
    // 3) out-of-bounds guard: wrong source size must write nothing
    {
        std::vector<uint32_t> F(FW * FH, 7), S(1000 * 1000, 1);
        PIPA_SCALE_JOB j = { (BYTE*)F.data(), (UINT)(FW * 4), (UINT)FW, (UINT)FH, D3DKMDT_VPPR_IDENTITY, (const BYTE*)S.data(), 4000, 1000, 1000, 3, lines.data() };
        RECT r = { 0, 0, 1000, 1000 };
        PipaScaleRect(&j, &r);
        ++cases; for (auto v : F) if (v != 7) { ++fails; printf("FAIL guard\n"); break; }
    }
    // 4) timing of one full frame on this CPU (SM8250 under Linux = same Kryo 585 cores as Windows)
    {
        std::vector<uint32_t> F(FW * FH), S(FH * FH);
        for (auto& p : S) p = rnd();
        D3DKMDT_VIDPN_PRESENT_PATH_ROTATION rr[] = { D3DKMDT_VPPR_IDENTITY, D3DKMDT_VPPR_ROTATE90 };
        for (int k2 : { 3, 4 }) for (auto rot : rr) {
            bool sw = rot == D3DKMDT_VPPR_ROTATE90;
            int W = (sw ? FH : FW) * 2 / k2, H = (sw ? FW : FH) * 2 / k2;
            PIPA_SCALE_JOB j = { (BYTE*)F.data(), (UINT)(FW * 4), (UINT)FW, (UINT)FH, rot, (const BYTE*)S.data(), W * 4, (UINT)W, (UINT)H, (UINT)k2, lines.data() };
            RECT full = { 0, 0, W, H };
            double best = 1e9;
            for (int it = 0; it < 8; ++it) { double t0 = nowms(); PipaScaleRect(&j, &full); best = std::min(best, nowms() - t0); }
            printf("time full frame k2=%d rot=%d src %dx%d: %.2f ms\n", k2, rot, W, H, best);
        }
        double best = 1e9;
        for (int it = 0; it < 8; ++it) { double t0 = nowms(); for (int y = 0; y < FH; ++y) memcpy(&F[y * FW], &S[y * FW], FW * 4); best = std::min(best, nowms() - t0); }
        printf("time full frame native row memcpy 1800x2880: %.2f ms\n", best);
    }
    printf("%d cases, %d failures\n", cases, fails);
    return fails ? 1 : 0;
}
