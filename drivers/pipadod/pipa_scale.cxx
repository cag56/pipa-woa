/******************************Module*Header*******************************\
* Module Name: pipa_scale.cxx
*
* pipadod: stretched source modes for PresentDisplayOnly (stage 4).
*   x2   (900x1440  -> 1800x2880): pixel/row duplication (NEON vst2q, no arithmetic)
*   x1.5 (1200x1920 -> 1800x2880): bilinear 2->3, samples at 0, 2/3, 4/3 of a source pixel
*        Z[3b] = S[2b], Z[3b+1] = (85*S[2b] + 171*S[2b+1]) / 256, Z[3b+2] = (171*S[2b+1] + 85*S[2b+2]) / 256
*        per channel with rounding, the same weights vertically (NEON vld2q/vst3q + vmull/vmlal/vrshrn).
* Scaling and the path rotation are done in one pass over the dirty rectangle: every scaled row goes to
* a small line buffer and from there straight into the frame buffer, contiguously for identity rotation,
* with the stock GetRowStart/GetPitches addressing for 90/180/270. Move rects are redrawn like dirty rects
* (as in the stock blthw.cxx), so dirty/move rect handling is kept.
*
* IRQL/FPU: called only from HwExecutePresentDisplayOnly at PASSIVE_LEVEL, synchronously (a scaled mode
* forces synchronous present). On ARM64 the kernel keeps the whole FP/SIMD register file across interrupts
* and context switches, and the WDK implements KeSaveFloatingPointState as an inline no-op (wdm.h, _ARM64_
* branch); XSTATE_SAVE is a dummy there and KeSaveExtendedProcessorState only covers SVE. The save/restore
* pair below is kept for the record and for other architectures; integer NEON only, no FP math.
*
* Fork of microsoft/Windows-driver-samples video/KMDOD (MS-PL, see LICENSE-MS-PL.txt).
\**************************************************************************/

#include "bdd.hxx"

// MSVC ARM64 (the CI build): arm64_neon.h already comes with intrin.h from the WDK headers.
// clang in MSVC mode (offline syntax check with WDK headers): scalar only, the WDK NEON types clash with clang's.
// Native aarch64 (tools/scaletest, Linux): ACLE arm_neon.h, same code path as MSVC.
#if defined(PIPA_SCALAR_ONLY)
#define PIPA_NEON 0
#elif defined(_M_ARM64) && defined(_MSC_VER) && !defined(__clang__)
#define PIPA_NEON 1
#elif defined(__aarch64__) && !defined(_MSC_VER)
#define PIPA_NEON 1
#include <arm_neon.h>
#else
#define PIPA_NEON 0
#endif

#pragma code_seg("PAGE")

// (85*a + 171*b + 128) >> 8 per 8-bit channel
static FORCEINLINE UINT32 PipaMix(UINT32 a, UINT32 b)
{
    UINT32 r = 0;
    for (UINT sh = 0; sh < 32; sh += 8)
    {
        UINT32 x = ((a >> sh) & 0xFF) * 85u + ((b >> sh) & 0xFF) * 171u + 128u;
        r |= ((x >> 8) & 0xFF) << sh;
    }
    return r;
}

// MSVC arm64_neon.h macros cast the pointer argument without parentheses ((__int32*)p + k): every pointer
// argument below is parenthesized so the cast applies to the whole expression.
#if PIPA_NEON
static FORCEINLINE uint8x16_t PipaMixV(uint8x16_t a, uint8x16_t b)
{
    const uint8x8_t wa = vdup_n_u8(85);
    const uint8x8_t wb = vdup_n_u8(171);
    uint16x8_t lo = vmull_u8(vget_low_u8(a), wa);
    lo = vmlal_u8(lo, vget_low_u8(b), wb);
    uint16x8_t hi = vmull_u8(vget_high_u8(a), wa);
    hi = vmlal_u8(hi, vget_high_u8(b), wb);
    return vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8));
}
#endif

// d[2i] = d[2i+1] = s[i], i < n
static VOID PipaDup2(_Out_writes_(2 * n) UINT32* d, _In_reads_(n) CONST UINT32* s, UINT n)
{
    PAGED_CODE();
    UINT i = 0;
#if PIPA_NEON
    for (; i + 4 <= n; i += 4)
    {
        uint32x4_t v = vld1q_u32((s + i));
        uint32x4x2_t z;
        z.val[0] = v;
        z.val[1] = v;
        vst2q_u32((d + 2 * i), z);
    }
#endif
    for (; i < n; ++i)
    {
        d[2 * i] = s[i];
        d[2 * i + 1] = s[i];
    }
}

// Horizontal 2->3: n (even) source pixels -> 3n/2; Next = the pixel right after s[n-1] (clamped by the caller).
static VOID PipaH15(_Out_writes_(n / 2 * 3) UINT32* d, _In_reads_(n) CONST UINT32* s, UINT n, UINT32 Next)
{
    PAGED_CODE();
    UINT nb = n / 2;
    UINT b = 0;
#if PIPA_NEON
    for (; b + 4 < nb; b += 4)   // reads s[2b .. 2b+8], 2b+8 < n
    {
        uint32x4x2_t eo = vld2q_u32((s + 2 * b));                               // E = s[2b+2k], O = s[2b+2k+1]
        uint32x4_t nx = vextq_u32(eo.val[0], vld1q_dup_u32((s + 2 * b + 8)), 1); // N = s[2b+2k+2]
        uint32x4x3_t z;
        z.val[0] = eo.val[0];
        z.val[1] = vreinterpretq_u32_u8(PipaMixV(vreinterpretq_u8_u32(eo.val[0]), vreinterpretq_u8_u32(eo.val[1])));
        z.val[2] = vreinterpretq_u32_u8(PipaMixV(vreinterpretq_u8_u32(nx), vreinterpretq_u8_u32(eo.val[1])));
        vst3q_u32((d + 3 * b), z);
    }
#endif
    for (; b < nb; ++b)
    {
        UINT32 e = s[2 * b];
        UINT32 o = s[2 * b + 1];
        UINT32 nx = ((2 * b + 2) < n) ? s[2 * b + 2] : Next;
        d[3 * b] = e;
        d[3 * b + 1] = PipaMix(e, o);
        d[3 * b + 2] = PipaMix(nx, o);
    }
}

// d[i] = (85*a[i] + 171*b[i]) / 256 per channel
static VOID PipaMixRow(_Out_writes_(n) UINT32* d, _In_reads_(n) CONST UINT32* a, _In_reads_(n) CONST UINT32* b, UINT n)
{
    PAGED_CODE();
    UINT i = 0;
#if PIPA_NEON
    for (; i + 4 <= n; i += 4)
    {
        uint8x16_t va = vreinterpretq_u8_u32(vld1q_u32((a + i)));
        uint8x16_t vb = vreinterpretq_u8_u32(vld1q_u32((b + i)));
        vst1q_u32((d + i), vreinterpretq_u32_u8(PipaMixV(va, vb)));
    }
#endif
    for (; i < n; ++i)
    {
        d[i] = PipaMix(a[i], b[i]);
    }
}

// Scaled row (desktop coordinates zx0..zx0+n-1, row zy) -> frame buffer with the path rotation.
static VOID PipaPutRow(_In_ CONST PIPA_SCALE_JOB* pJob, _In_ CONST BLT_INFO* pDst, LONG PixelPitch,
                       UINT zx0, UINT zy, _In_reads_(n) CONST UINT32* pLine, UINT n)
{
    PAGED_CODE();

    if (pJob->Rotation == D3DKMDT_VPPR_IDENTITY)
    {
        RtlCopyMemory(pJob->pDst + (SIZE_T)zy * pJob->DstPitch + (SIZE_T)zx0 * 4, pLine, (SIZE_T)n * 4);
        return;
    }

    RECT r;
    r.left = (LONG)zx0;
    r.top = (LONG)zy;
    r.right = (LONG)(zx0 + n);
    r.bottom = (LONG)(zy + 1);
    BYTE* p = GetRowStart(pDst, &r);
    if (p == NULL)
    {
        return;
    }
    for (UINT i = 0; i < n; ++i)
    {
        *(UINT32 UNALIGNED*)p = pLine[i];
        p += PixelPitch;
    }
}

static FORCEINLINE CONST UINT32* PipaSrcRow(_In_ CONST PIPA_SCALE_JOB* pJob, UINT y)
{
    return reinterpret_cast<CONST UINT32*>(pJob->pSrc + (SIZE_T)y * (SIZE_T)pJob->SrcPitch);
}

VOID PipaScaleRect(_In_ CONST PIPA_SCALE_JOB* pJob, _In_ CONST RECT* pRect)
{
    PAGED_CODE();

    if ((pJob->pLines == NULL) || (pJob->pDst == NULL) || (pJob->pSrc == NULL) ||
        ((pJob->ScaleX2 != 3) && (pJob->ScaleX2 != 4)))
    {
        return;
    }

    // The scaled desktop image must cover the frame buffer exactly (else never write out of bounds).
    UINT ZW = pJob->SrcW * pJob->ScaleX2 / 2;
    UINT ZH = pJob->SrcH * pJob->ScaleX2 / 2;
    BOOLEAN Swap = (pJob->Rotation == D3DKMDT_VPPR_ROTATE90) || (pJob->Rotation == D3DKMDT_VPPR_ROTATE270);
    if ((Swap ? (ZW != pJob->DstH || ZH != pJob->DstW) : (ZW != pJob->DstW || ZH != pJob->DstH)) ||
        (ZW > PIPA_SCALE_LINE_PX) || ((pJob->ScaleX2 == 3) && (((pJob->SrcW | pJob->SrcH) & 1) != 0)))
    {
        return;
    }

    // Clamp the dirty rect to the source.
    LONG L = max(pRect->left, 0L);
    LONG T = max(pRect->top, 0L);
    LONG R = min(pRect->right, (LONG)pJob->SrcW);
    LONG B = min(pRect->bottom, (LONG)pJob->SrcH);
    if ((L >= R) || (T >= B))
    {
        return;
    }

    BLT_INFO Dst;
    Dst.pBits = pJob->pDst;
    Dst.Pitch = pJob->DstPitch;
    Dst.BitsPerPel = 32;
    Dst.Offset.x = 0;
    Dst.Offset.y = 0;
    Dst.Rotation = pJob->Rotation;
    Dst.Width = pJob->DstW;
    Dst.Height = pJob->DstH;
    LONG PixelPitch = 0;
    LONG RowPitch = 0;
    GetPitches(&Dst, &PixelPitch, &RowPitch);

    KFLOATING_SAVE FloatSave;
    NTSTATUS FpStatus = KeSaveFloatingPointState(&FloatSave);   // ARM64: inline no-op (see header comment)
    if (!NT_SUCCESS(FpStatus))
    {
        return;
    }

    UINT32* pLine0 = pJob->pLines;

    if (pJob->ScaleX2 == 4)
    {
        // x2: one duplicated line per source row, written to two scaled rows.
        UINT n = (UINT)(R - L);
        for (LONG y = T; y < B; ++y)
        {
            PipaDup2(pLine0, PipaSrcRow(pJob, (UINT)y) + L, n);
            PipaPutRow(pJob, &Dst, PixelPitch, (UINT)L * 2, (UINT)y * 2, pLine0, n * 2);
            PipaPutRow(pJob, &Dst, PixelPitch, (UINT)L * 2, (UINT)y * 2 + 1, pLine0, n * 2);
        }
    }
    else
    {
        // x1.5: align to 2x2 source blocks; the block before the first changed one also changes
        // (its third column/row samples the first changed pixel).
        L &= ~1L;
        if (L >= 2)
        {
            L -= 2;
        }
        T &= ~1L;
        if (T >= 2)
        {
            T -= 2;
        }
        R = min((R + 1) & ~1L, (LONG)pJob->SrcW);
        B = min((B + 1) & ~1L, (LONG)pJob->SrcH);

        UINT n = (UINT)(R - L);                     // even
        UINT m = n / 2 * 3;                         // scaled pixels per row
        UINT zx0 = (UINT)L / 2 * 3;
        UINT32* h0 = pLine0;
        UINT32* h1 = pLine0 + PIPA_SCALE_LINE_PX;
        UINT32* h2 = pLine0 + 2 * PIPA_SCALE_LINE_PX;
        UINT32* mx = pLine0 + 3 * PIPA_SCALE_LINE_PX;
        BOOLEAN H0Valid = FALSE;

        for (LONG y = T; y < B; y += 2)
        {
            UINT y0 = (UINT)y;
            UINT y1 = y0 + 1;
            UINT y2 = ((y0 + 2) < pJob->SrcH) ? (y0 + 2) : y1;   // clamp at the bottom edge

            CONST UINT32* s;
            if (!H0Valid)
            {
                s = PipaSrcRow(pJob, y0);
                PipaH15(h0, s + L, n, ((UINT)R < pJob->SrcW) ? s[R] : s[R - 1]);
            }
            s = PipaSrcRow(pJob, y1);
            PipaH15(h1, s + L, n, ((UINT)R < pJob->SrcW) ? s[R] : s[R - 1]);
            s = PipaSrcRow(pJob, y2);
            PipaH15(h2, s + L, n, ((UINT)R < pJob->SrcW) ? s[R] : s[R - 1]);

            UINT zy = y0 / 2 * 3;
            PipaPutRow(pJob, &Dst, PixelPitch, zx0, zy, h0, m);
            PipaMixRow(mx, h0, h1, m);
            PipaPutRow(pJob, &Dst, PixelPitch, zx0, zy + 1, mx, m);
            PipaMixRow(mx, h2, h1, m);
            PipaPutRow(pJob, &Dst, PixelPitch, zx0, zy + 2, mx, m);

            // next block starts at row y0 + 2 = this block's y2 (unless clamped, which is the last block)
            UINT32* t = h0;
            h0 = h2;
            h2 = t;
            H0Valid = (y2 == y0 + 2);
        }
    }

    KeRestoreFloatingPointState(&FloatSave);
}
