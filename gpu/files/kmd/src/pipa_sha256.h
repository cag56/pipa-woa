/* SHA-256 (FIPS 180-4), for one check of one file */
#pragma once

static ULONG ShaRotr(ULONG v, ULONG n)
{
    return (v >> n) | (v << (32u - n));
}

static VOID Sha256(const UCHAR *data, ULONG length, UCHAR out[32])
{
    static const ULONG k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    ULONG h[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
    ULONG blocks = length / 64u + (length % 64u >= 56u ? 2u : 1u), b, i;

    for (b = 0; b < blocks; b++) {
        ULONG w[64], v[8];

        for (i = 0; i < 64u; i++) {                 /* the data, 0x80, zeros, the length in bits */
            ULONG at = b * 64u + i;
            UCHAR c = at < length ? data[at] : at == length ? 0x80u : 0u;

            if (at >= blocks * 64u - 8u) {
                c = (UCHAR)(((ULONGLONG)length * 8u) >> (8u * (blocks * 64u - 1u - at)));
            }
            w[i / 4u] = (i % 4u == 0 ? 0u : w[i / 4u] << 8) | c;
        }
        for (i = 16; i < 64u; i++) {
            w[i] = w[i - 16] + w[i - 7] + (ShaRotr(w[i - 15], 7) ^ ShaRotr(w[i - 15], 18) ^ (w[i - 15] >> 3)) +
                   (ShaRotr(w[i - 2], 17) ^ ShaRotr(w[i - 2], 19) ^ (w[i - 2] >> 10));
        }
        for (i = 0; i < 8u; i++) v[i] = h[i];
        for (i = 0; i < 64u; i++) {
            ULONG t1 = v[7] + (ShaRotr(v[4], 6) ^ ShaRotr(v[4], 11) ^ ShaRotr(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            ULONG t2 = (ShaRotr(v[0], 2) ^ ShaRotr(v[0], 13) ^ ShaRotr(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));

            v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1;
            v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
        }
        for (i = 0; i < 8u; i++) h[i] += v[i];
    }
    for (i = 0; i < 32u; i++) out[i] = (UCHAR)(h[i / 4u] >> (24u - 8u * (i % 4u)));
}
