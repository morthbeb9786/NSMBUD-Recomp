#include <stdint.h>
static const uint8_t kTrits[5][256] = {
{
    0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,0,
    0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,1,
    0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,
    0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,
    0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,0,
    0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,1,
    0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,
    0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,0,1,2,0,0,1,2,1,0,1,2,2,0,1,2,2,
},
{
    0,0,0,0,1,1,1,0,2,2,2,0,2,2,2,0,0,0,0,1,1,1,1,1,2,2,2,1,0,0,0,0,
    0,0,0,0,1,1,1,0,2,2,2,0,2,2,2,0,0,0,0,1,1,1,1,1,2,2,2,1,1,1,1,0,
    0,0,0,0,1,1,1,0,2,2,2,0,2,2,2,0,0,0,0,1,1,1,1,1,2,2,2,1,2,2,2,0,
    0,0,0,0,1,1,1,0,2,2,2,0,2,2,2,0,0,0,0,1,1,1,1,1,2,2,2,1,2,2,2,0,
    0,0,0,0,1,1,1,0,2,2,2,0,2,2,2,0,0,0,0,1,1,1,1,1,2,2,2,1,0,0,0,1,
    0,0,0,0,1,1,1,0,2,2,2,0,2,2,2,0,0,0,0,1,1,1,1,1,2,2,2,1,1,1,1,1,
    0,0,0,0,1,1,1,0,2,2,2,0,2,2,2,0,0,0,0,1,1,1,1,1,2,2,2,1,2,2,2,1,
    0,0,0,0,1,1,1,0,2,2,2,0,2,2,2,0,0,0,0,1,1,1,1,1,2,2,2,1,2,2,2,1,
},
{
    0,0,0,2,0,0,0,2,0,0,0,2,2,2,2,2,1,1,1,2,1,1,1,2,1,1,1,2,0,0,0,2,
    0,0,0,2,0,0,0,2,0,0,0,2,2,2,2,2,1,1,1,2,1,1,1,2,1,1,1,2,0,0,0,2,
    0,0,0,2,0,0,0,2,0,0,0,2,2,2,2,2,1,1,1,2,1,1,1,2,1,1,1,2,0,0,0,2,
    0,0,0,2,0,0,0,2,0,0,0,2,2,2,2,2,1,1,1,2,1,1,1,2,1,1,1,2,2,2,2,2,
    0,0,0,2,0,0,0,2,0,0,0,2,2,2,2,2,1,1,1,2,1,1,1,2,1,1,1,2,1,1,1,2,
    0,0,0,2,0,0,0,2,0,0,0,2,2,2,2,2,1,1,1,2,1,1,1,2,1,1,1,2,1,1,1,2,
    0,0,0,2,0,0,0,2,0,0,0,2,2,2,2,2,1,1,1,2,1,1,1,2,1,1,1,2,1,1,1,2,
    0,0,0,2,0,0,0,2,0,0,0,2,2,2,2,2,1,1,1,2,1,1,1,2,1,1,1,2,2,2,2,2,
},
{
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,2,2,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,2,2,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,2,2,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,
},
{
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,2,2,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,2,2,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
}
};
static const uint8_t kQuints[3][128] = {
{
    0,1,2,3,4,0,4,4,0,1,2,3,4,1,4,4,0,1,2,3,4,2,4,4,0,1,2,3,4,3,4,4,
    0,1,2,3,4,0,4,0,0,1,2,3,4,1,4,1,0,1,2,3,4,2,4,2,0,1,2,3,4,3,4,3,
    0,1,2,3,4,0,2,3,0,1,2,3,4,1,2,3,0,1,2,3,4,2,2,3,0,1,2,3,4,3,2,3,
    0,1,2,3,4,0,0,1,0,1,2,3,4,1,0,1,0,1,2,3,4,2,0,1,0,1,2,3,4,3,0,1,
},
{
    0,0,0,0,0,4,4,4,1,1,1,1,1,4,4,4,2,2,2,2,2,4,4,4,3,3,3,3,3,4,4,4,
    0,0,0,0,0,4,0,4,1,1,1,1,1,4,1,4,2,2,2,2,2,4,2,4,3,3,3,3,3,4,3,4,
    0,0,0,0,0,4,0,0,1,1,1,1,1,4,1,1,2,2,2,2,2,4,2,2,3,3,3,3,3,4,3,3,
    0,0,0,0,0,4,0,0,1,1,1,1,1,4,1,1,2,2,2,2,2,4,2,2,3,3,3,3,3,4,3,3,
},
{
    0,0,0,0,0,0,0,4,0,0,0,0,0,0,1,4,0,0,0,0,0,0,2,4,0,0,0,0,0,0,3,4,
    1,1,1,1,1,1,4,4,1,1,1,1,1,1,4,4,1,1,1,1,1,1,4,4,1,1,1,1,1,1,4,4,
    2,2,2,2,2,2,4,4,2,2,2,2,2,2,4,4,2,2,2,2,2,2,4,4,2,2,2,2,2,2,4,4,
    3,3,3,3,3,3,4,4,3,3,3,3,3,3,4,4,3,3,3,3,3,3,4,4,3,3,3,3,3,3,4,4,
}
};

// ---- ASTC (LDR, 2D) software decoder ------------------------------------------------------------
// The Switch's GPU decodes ASTC itself, but PC graphics cards usually cannot, so the game's ASTC
// textures are turned into plain RGBA8 here.  The layout follows the ASTC specification; HDR blocks and
// illegal blocks come out as the usual magenta error colour.
#include "astc.h"
#include <string.h>

namespace {
const int kWeightA[16] = {0, 0, 0, 3, 0, 5, 3, 0, 0, 0, 5, 3, 0, 5, 3, 0};      // 3 = trits, 5 = quints
const int kWeightB[16] = {0, 0, 1, 0, 2, 0, 1, 3, 0, 0, 1, 2, 4, 2, 3, 5};      // plain bits next to them
const int kCemA[19] = {0, 3, 5, 0, 3, 5, 0, 3, 5, 0, 3, 5, 0, 3, 5, 0, 3, 0, 0};
const int kCemB[19] = {8, 6, 5, 7, 5, 4, 6, 4, 3, 5, 3, 2, 4, 2, 1, 3, 1, 2, 1};

struct Bits { uint64_t w[2]; };
inline uint64_t getbits(const Bits& b, int bit, int len) {
    if (len <= 0) return 0;
    uint64_t mask = len >= 64 ? ~0ull : ((1ull << len) - 1);
    if (bit >= 128 || bit <= -64) return 0;
    if (bit < 0) return (b.w[0] << -bit) & mask;
    if (bit >= 64) return (b.w[1] >> (bit - 64)) & mask;
    if (bit + len <= 64) return (b.w[0] >> bit) & mask;
    return ((b.w[0] >> bit) | (b.w[1] << (64 - bit))) & mask;
}
inline uint64_t reverse_bits(uint64_t d, int n) {
    uint64_t r = 0;
    for (int i = 0; i < n; i++) { r = (r << 1) | (d & 1); d >>= 1; }
    return r;
}
inline int clamp255(int n) { return n < 0 ? 0 : n > 255 ? 255 : n; }

struct Seq { int bits, nonbits; };
// Reads `count` values of the "integer sequence encoding" (plain bits, or trits / quints plus bits).
void read_seq(const Bits& buf, int offset, int a, int b, int count, bool reverse, Seq* out) {
    static const int mt[] = {0, 2, 4, 5, 7};
    static const int mq[] = {0, 3, 5};
    if (count <= 0) return;
    int n = 0;
    if (a == 3) {
        int mask = (1 << b) - 1, blocks = (count + 4) / 5, lastCount = (count + 4) % 5 + 1;
        int blockSize = 8 + 5 * b, lastSize = (blockSize * lastCount + 4) / 5;
        for (int i = 0, p = offset; i < blocks; i++, p += reverse ? -blockSize : blockSize) {
            int now = i < blocks - 1 ? blockSize : lastSize;
            uint64_t d = reverse ? reverse_bits(getbits(buf, p - now, now), now) : getbits(buf, p, now);
            int x = (int)((d >> b & 3) | (d >> b * 2 & 0xc) | (d >> b * 3 & 0x10) | (d >> b * 4 & 0x60) | (d >> b * 5 & 0x80));
            for (int j = 0; j < 5 && n < count; j++, n++) out[n] = {(int)(d >> (mt[j] + b * j) & mask), kTrits[j][x]};
        }
    } else if (a == 5) {
        int mask = (1 << b) - 1, blocks = (count + 2) / 3, lastCount = (count + 2) % 3 + 1;
        int blockSize = 7 + 3 * b, lastSize = (blockSize * lastCount + 2) / 3;
        for (int i = 0, p = offset; i < blocks; i++, p += reverse ? -blockSize : blockSize) {
            int now = i < blocks - 1 ? blockSize : lastSize;
            uint64_t d = reverse ? reverse_bits(getbits(buf, p - now, now), now) : getbits(buf, p, now);
            int x = (int)((d >> b & 7) | (d >> b * 2 & 0x18) | (d >> b * 3 & 0x60));
            for (int j = 0; j < 3 && n < count; j++, n++) out[n] = {(int)(d >> (mq[j] + b * j) & mask), kQuints[j][x]};
        }
    } else {
        for (int p = reverse ? offset - b : offset; n < count; n++, p += reverse ? -b : b)
            out[n] = {(int)(reverse ? reverse_bits(getbits(buf, p, b), b) : getbits(buf, p, b)), 0};
    }
}

struct Block {
    int bw, bh, width, height, parts, dual, planeSel, weightRange, weightNum, cem[4], cemRange, endpointValues;
    int endpoints[4][8];
    int weights[144][2];
    int partition[144];
};
inline void bit_transfer_signed(int* a, int* b) {
    *b = (*b >> 1) | (*a & 0x80);
    *a = (*a >> 1) & 0x3f;
    if (*a & 0x20) *a -= 0x40;
}
inline void set_ep(int e[8], int r1, int g1, int b1, int a1, int r2, int g2, int b2, int a2) { e[0] = r1; e[1] = g1; e[2] = b1; e[3] = a1; e[4] = r2; e[5] = g2; e[6] = b2; e[7] = a2; }
inline void set_ep_clamp(int e[8], int r1, int g1, int b1, int a1, int r2, int g2, int b2, int a2) { set_ep(e, clamp255(r1), clamp255(g1), clamp255(b1), clamp255(a1), clamp255(r2), clamp255(g2), clamp255(b2), clamp255(a2)); }
inline void set_ep_blue(int e[8], int r1, int g1, int b1, int a1, int r2, int g2, int b2, int a2) { set_ep(e, (r1 + b1) >> 1, (g1 + b1) >> 1, b1, a1, (r2 + b2) >> 1, (g2 + b2) >> 1, b2, a2); }
inline void set_ep_blue_clamp(int e[8], int r1, int g1, int b1, int a1, int r2, int g2, int b2, int a2) { set_ep(e, clamp255((r1 + b1) >> 1), clamp255((g1 + b1) >> 1), clamp255(b1), clamp255(a1), clamp255((r2 + b2) >> 1), clamp255((g2 + b2) >> 1), clamp255(b2), clamp255(a2)); }

bool read_params(const uint8_t* buf, const Bits& bits, Block* d) {
    int b01 = buf[0] | buf[1] << 8;
    d->dual = !!(buf[1] & 4);
    d->weightRange = (buf[0] >> 4 & 1) | (buf[1] << 2 & 8);
    if (buf[0] & 3) {
        d->weightRange |= buf[0] << 1 & 6;
        switch (buf[0] & 0xc) {
        case 0: d->width = (b01 >> 7 & 3) + 4; d->height = (buf[0] >> 5 & 3) + 2; break;
        case 4: d->width = (b01 >> 7 & 3) + 8; d->height = (buf[0] >> 5 & 3) + 2; break;
        case 8: d->width = (buf[0] >> 5 & 3) + 2; d->height = (b01 >> 7 & 3) + 8; break;
        default:
            if (buf[1] & 1) { d->width = (buf[0] >> 7 & 1) + 2; d->height = (buf[0] >> 5 & 3) + 2; }
            else { d->width = (buf[0] >> 5 & 3) + 2; d->height = (buf[0] >> 7 & 1) + 6; }
        }
    } else {
        d->weightRange |= buf[0] >> 1 & 6;
        switch (b01 & 0x180) {
        case 0: d->width = 12; d->height = (buf[0] >> 5 & 3) + 2; break;
        case 0x80: d->width = (buf[0] >> 5 & 3) + 2; d->height = 12; break;
        case 0x100: d->width = (buf[0] >> 5 & 3) + 6; d->height = (buf[1] >> 1 & 3) + 6; d->dual = 0; d->weightRange &= 7; break;
        default: d->width = (buf[0] & 0x20) ? 10 : 6; d->height = (buf[0] & 0x20) ? 6 : 10;
        }
    }
    d->parts = (buf[1] >> 3 & 3) + 1;
    d->weightNum = d->width * d->height * (d->dual ? 2 : 1);
    if (d->weightNum > 64 || d->width > d->bw || d->height > d->bh) return false;
    if (d->dual && d->parts == 4) return false;
    int wb;
    switch (kWeightA[d->weightRange]) {
    case 3: wb = d->weightNum * kWeightB[d->weightRange] + (d->weightNum * 8 + 4) / 5; break;
    case 5: wb = d->weightNum * kWeightB[d->weightRange] + (d->weightNum * 7 + 2) / 3; break;
    default: wb = d->weightNum * kWeightB[d->weightRange];
    }
    if (wb < 24 || wb > 96) return false;
    int config, cemBase = 0;
    if (d->parts == 1) { d->cem[0] = (int)getbits(bits, 13, 4); config = 17; }
    else {
        cemBase = (int)getbits(bits, 23, 2);
        if (cemBase == 0) { int c = buf[3] >> 1 & 0xf; for (int i = 0; i < d->parts; i++) d->cem[i] = c; config = 29; }
        else {
            for (int i = 0; i < d->parts; i++) d->cem[i] = ((buf[3] >> (i + 1) & 1) + cemBase - 1) << 2;
            switch (d->parts) {
            case 2:
                d->cem[0] |= buf[3] >> 3 & 3;
                d->cem[1] |= (int)getbits(bits, 126 - wb, 2);
                break;
            case 3:
                d->cem[0] |= buf[3] >> 4 & 1;
                d->cem[0] |= (int)getbits(bits, 122 - wb, 2) & 2;
                d->cem[1] |= (int)getbits(bits, 124 - wb, 2);
                d->cem[2] |= (int)getbits(bits, 126 - wb, 2);
                break;
            case 4:
                for (int i = 0; i < 4; i++) d->cem[i] |= (int)getbits(bits, 120 + i * 2 - wb, 2);
                break;
            }
            config = 25 + d->parts * 3;
        }
    }
    if (d->dual) { config += 2; d->planeSel = (int)getbits(bits, cemBase ? 130 - wb - d->parts * 3 : 126 - wb, 2); }
    int remain = 128 - config - wb;
    d->endpointValues = 0;
    for (int i = 0; i < d->parts; i++) d->endpointValues += (d->cem[i] >> 1 & 6) + 2;
    if (d->endpointValues > 18) return false;
    d->cemRange = -1;
    for (int i = 0; i < 17; i++) {            // the two smallest ranges are not allowed
        int eb;
        switch (kCemA[i]) {
        case 3: eb = d->endpointValues * kCemB[i] + (d->endpointValues * 8 + 4) / 5; break;
        case 5: eb = d->endpointValues * kCemB[i] + (d->endpointValues * 7 + 2) / 3; break;
        default: eb = d->endpointValues * kCemB[i];
        }
        if (eb <= remain) { d->cemRange = i; break; }
    }
    return d->cemRange >= 0;
}

bool read_endpoints(const Bits& bits, Block* d) {
    static const int tritC[] = {0, 204, 93, 44, 22, 11, 5};
    static const int quintC[] = {0, 113, 54, 26, 13, 6};
    Seq seq[32]; int ev[32];
    int A = kCemA[d->cemRange], B = kCemB[d->cemRange];
    read_seq(bits, d->parts == 1 ? 17 : 29, A, B, d->endpointValues, false, seq);
    if (A == 3) {
        for (int i = 0, b, c = tritC[B]; i < d->endpointValues; i++) {
            int a = (seq[i].bits & 1) * 0x1ff, x = seq[i].bits >> 1;
            switch (B) {
            case 1: b = 0; break;
            case 2: b = 0b100010110 * x; break;
            case 3: b = x << 7 | x << 2 | x; break;
            case 4: b = x << 6 | x; break;
            case 5: b = x << 5 | x >> 2; break;
            default: b = x << 4 | x >> 4;
            }
            ev[i] = (a & 0x80) | ((seq[i].nonbits * c + b) ^ a) >> 2;
        }
    } else if (A == 5) {
        for (int i = 0, b, c = quintC[B]; i < d->endpointValues; i++) {
            int a = (seq[i].bits & 1) * 0x1ff, x = seq[i].bits >> 1;
            switch (B) {
            case 1: b = 0; break;
            case 2: b = 0b100001100 * x; break;
            case 3: b = x << 7 | x << 1 | x >> 1; break;
            case 4: b = x << 6 | x >> 1; break;
            default: b = x << 5 | x >> 3;
            }
            ev[i] = (a & 0x80) | ((seq[i].nonbits * c + b) ^ a) >> 2;
        }
    } else {
        for (int i = 0; i < d->endpointValues; i++) {
            int v = seq[i].bits;
            switch (B) {
            case 1: ev[i] = v * 0xff; break;
            case 2: ev[i] = v * 0x55; break;
            case 3: ev[i] = v << 5 | v << 2 | v >> 1; break;
            case 4: ev[i] = v << 4 | v; break;
            case 5: ev[i] = v << 3 | v >> 2; break;
            case 6: ev[i] = v << 2 | v >> 4; break;
            case 7: ev[i] = v << 1 | v >> 6; break;
            default: ev[i] = v;
            }
        }
    }
    int* v = ev;
    for (int p = 0; p < d->parts; v += (d->cem[p] / 4 + 1) * 2, p++) {
        int* e = d->endpoints[p];
        switch (d->cem[p]) {
        case 0: set_ep(e, v[0], v[0], v[0], 255, v[1], v[1], v[1], 255); break;
        case 1: { int l0 = (v[0] >> 2) | (v[1] & 0xc0); int l1 = clamp255(l0 + (v[1] & 0x3f)); set_ep(e, l0, l0, l0, 255, l1, l1, l1, 255); } break;
        case 4: set_ep(e, v[0], v[0], v[0], v[2], v[1], v[1], v[1], v[3]); break;
        case 5:
            bit_transfer_signed(&v[1], &v[0]); bit_transfer_signed(&v[3], &v[2]);
            v[1] += v[0];
            set_ep_clamp(e, v[0], v[0], v[0], v[2], v[1], v[1], v[1], v[2] + v[3]);
            break;
        case 6: set_ep(e, v[0] * v[3] >> 8, v[1] * v[3] >> 8, v[2] * v[3] >> 8, 255, v[0], v[1], v[2], 255); break;
        case 8:
            if (v[0] + v[2] + v[4] <= v[1] + v[3] + v[5]) set_ep(e, v[0], v[2], v[4], 255, v[1], v[3], v[5], 255);
            else set_ep_blue(e, v[1], v[3], v[5], 255, v[0], v[2], v[4], 255);
            break;
        case 9:
            bit_transfer_signed(&v[1], &v[0]); bit_transfer_signed(&v[3], &v[2]); bit_transfer_signed(&v[5], &v[4]);
            if (v[1] + v[3] + v[5] >= 0) set_ep_clamp(e, v[0], v[2], v[4], 255, v[0] + v[1], v[2] + v[3], v[4] + v[5], 255);
            else set_ep_blue_clamp(e, v[0] + v[1], v[2] + v[3], v[4] + v[5], 255, v[0], v[2], v[4], 255);
            break;
        case 10: set_ep(e, v[0] * v[3] >> 8, v[1] * v[3] >> 8, v[2] * v[3] >> 8, v[4], v[0], v[1], v[2], v[5]); break;
        case 12:
            if (v[0] + v[2] + v[4] <= v[1] + v[3] + v[5]) set_ep(e, v[0], v[2], v[4], v[6], v[1], v[3], v[5], v[7]);
            else set_ep_blue(e, v[1], v[3], v[5], v[7], v[0], v[2], v[4], v[6]);
            break;
        case 13:
            bit_transfer_signed(&v[1], &v[0]); bit_transfer_signed(&v[3], &v[2]); bit_transfer_signed(&v[5], &v[4]); bit_transfer_signed(&v[7], &v[6]);
            if (v[1] + v[3] + v[5] >= 0) set_ep_clamp(e, v[0], v[2], v[4], v[6], v[0] + v[1], v[2] + v[3], v[4] + v[5], v[6] + v[7]);
            else set_ep_blue_clamp(e, v[0] + v[1], v[2] + v[3], v[4] + v[5], v[6] + v[7], v[0], v[2], v[4], v[6]);
            break;
        default: return false;     // the HDR modes (2, 3, 7, 11, 14, 15)
        }
    }
    return true;
}

void read_weights(const Bits& bits, Block* d) {
    Seq seq[64]; int wv[256] = {};
    int A = kWeightA[d->weightRange], B = kWeightB[d->weightRange];
    read_seq(bits, 128, A, B, d->weightNum, true, seq);
    if (A == 0) {
        for (int i = 0; i < d->weightNum; i++) {
            int v = seq[i].bits;
            switch (B) {
            case 1: wv[i] = v ? 63 : 0; break;
            case 2: wv[i] = v << 4 | v << 2 | v; break;
            case 3: wv[i] = v << 3 | v; break;
            case 4: wv[i] = v << 2 | v >> 2; break;
            default: wv[i] = v << 1 | v >> 4;
            }
            if (wv[i] > 32) ++wv[i];
        }
    } else if (B == 0) {
        int s = A == 3 ? 32 : 16;
        for (int i = 0; i < d->weightNum; i++) wv[i] = seq[i].nonbits * s;
    } else {
        for (int i = 0; i < d->weightNum; i++) {
            if (A == 3) {
                switch (B) {
                case 1: wv[i] = seq[i].nonbits * 50; break;
                case 2: wv[i] = seq[i].nonbits * 23; if (seq[i].bits & 2) wv[i] += 0b1000101; break;
                default: wv[i] = seq[i].nonbits * 11 + ((seq[i].bits << 4 | seq[i].bits >> 1) & 0b1100011);
                }
            } else {
                switch (B) {
                case 1: wv[i] = seq[i].nonbits * 28; break;
                default: wv[i] = seq[i].nonbits * 13; if (seq[i].bits & 2) wv[i] += 0b1000010;
                }
            }
            int a = (seq[i].bits & 1) * 0x7f;
            wv[i] = (a & 0x20) | ((wv[i] ^ a) >> 2);
            if (wv[i] > 32) ++wv[i];
        }
    }
    int ds = (1024 + d->bw / 2) / (d->bw - 1), dt = (1024 + d->bh / 2) / (d->bh - 1), pn = d->dual ? 2 : 1;
    for (int t = 0, i = 0; t < d->bh; t++)
        for (int s = 0; s < d->bw; s++, i++) {
            int gs = (ds * s * (d->width - 1) + 32) >> 6, gt = (dt * t * (d->height - 1) + 32) >> 6;
            int fs = gs & 0xf, ft = gt & 0xf, v = (gs >> 4) + (gt >> 4) * d->width;
            int w11 = (fs * ft + 8) >> 4, w10 = ft - w11, w01 = fs - w11, w00 = 16 - fs - ft + w11;
            for (int p = 0; p < pn; p++) {
                int p00 = wv[v * pn + p], p01 = wv[(v + 1) * pn + p], p10 = wv[(v + d->width) * pn + p], p11 = wv[(v + d->width + 1) * pn + p];
                d->weights[i][p] = (p00 * w00 + p01 * w01 + p10 * w10 + p11 * w11 + 8) >> 4;
            }
        }
}

void pick_partitions(const Bits& bits, Block* d) {
    int seed = (int)(getbits(bits, 13, 10)) | (d->parts - 1) << 10;
    uint32_t r = (uint32_t)seed;
    r ^= r >> 15; r -= r << 17; r += r << 7; r += r << 4; r ^= r >> 5; r += r << 16; r ^= r >> 7; r ^= r >> 3; r ^= r << 6; r ^= r >> 17;
    int seeds[8];
    for (int i = 0; i < 8; i++) { seeds[i] = (r >> (i * 4)) & 0xF; seeds[i] *= seeds[i]; }
    int sh[2] = {seed & 2 ? 4 : 5, d->parts == 3 ? 6 : 5};
    if (seed & 1) for (int i = 0; i < 8; i++) seeds[i] >>= sh[i % 2];
    else for (int i = 0; i < 8; i++) seeds[i] >>= sh[1 - i % 2];
    bool small = d->bw * d->bh < 31;
    for (int y = 0, i = 0; y < d->bh; y++)
        for (int x = 0; x < d->bw; x++, i++) {
            int sx = small ? x << 1 : x, sy = small ? y << 1 : y;
            int a = (seeds[0] * sx + seeds[1] * sy + (r >> 14)) & 0x3f;
            int b = (seeds[2] * sx + seeds[3] * sy + (r >> 10)) & 0x3f;
            int c = d->parts < 3 ? 0 : (seeds[4] * sx + seeds[5] * sy + (r >> 6)) & 0x3f;
            int e = d->parts < 4 ? 0 : (seeds[6] * sx + seeds[7] * sy + (r >> 2)) & 0x3f;
            d->partition[i] = (a >= b && a >= c && a >= e) ? 0 : (b >= c && b >= e) ? 1 : (c >= e) ? 2 : 3;
        }
}

inline uint8_t mix(int v0, int v1, int w) {
    return (uint8_t)(((((v0 << 8 | v0) * (64 - w) + (v1 << 8 | v1) * w + 32) >> 6) * 255 + 32768) / 65536);
}
}  // namespace

bool astc_decode_block(const uint8_t* buf, int bw, int bh, uint8_t* out) {
    auto fill = [&](uint8_t r, uint8_t g, uint8_t b, uint8_t a) { for (int i = 0; i < bw * bh; i++) { out[i * 4] = r; out[i * 4 + 1] = g; out[i * 4 + 2] = b; out[i * 4 + 3] = a; } };
    if (buf[0] == 0xfc && (buf[1] & 1) == 1) {                 // one colour for the whole block
        if (buf[1] & 2) { fill(255, 0, 255, 255); return false; }   // HDR
        fill(buf[9], buf[11], buf[13], buf[15]);
        return true;
    }
    if (((buf[0] & 0xc3) == 0xc0 && (buf[1] & 1) == 1) || (buf[0] & 0xf) == 0) { fill(255, 0, 255, 255); return false; }
    Bits bits; memcpy(&bits.w[0], buf, 8); memcpy(&bits.w[1], buf + 8, 8);
    Block d; memset(&d, 0, sizeof d); d.bw = bw; d.bh = bh;
    if (!read_params(buf, bits, &d) || !read_endpoints(bits, &d)) { fill(255, 0, 255, 255); return false; }
    read_weights(bits, &d);
    if (d.parts > 1) pick_partitions(bits, &d);
    int ps[4] = {0, 0, 0, 0};
    if (d.dual) ps[d.planeSel] = 1;
    for (int i = 0; i < bw * bh; i++) {
        int p = d.parts > 1 ? d.partition[i] : 0;
        const int* e = d.endpoints[p];
        out[i * 4 + 0] = mix(e[0], e[4], d.weights[i][ps[0]]);
        out[i * 4 + 1] = mix(e[1], e[5], d.weights[i][ps[1]]);
        out[i * 4 + 2] = mix(e[2], e[6], d.weights[i][ps[2]]);
        out[i * 4 + 3] = mix(e[3], e[7], d.weights[i][ps[3]]);
    }
    return true;
}

// blocks: wBlocks*hBlocks*16 bytes in row-major block order.  out: w*h RGBA8.
uint32_t astc_decode_image(const uint8_t* blocks, uint32_t w, uint32_t h, int bw, int bh, uint8_t* out, uint32_t* firstBad, uint32_t* zeroBad) {
    uint32_t wb = (w + bw - 1) / bw, hb = (h + bh - 1) / bh, bad = 0; if (firstBad) *firstBad = ~0u; if (zeroBad) *zeroBad = 0;
    uint8_t tmp[12 * 12 * 4];
    for (uint32_t by = 0; by < hb; by++)
        for (uint32_t bx = 0; bx < wb; bx++) {
            const uint8_t* bp = blocks + ((size_t)by * wb + bx) * 16;
            if (!astc_decode_block(bp, bw, bh, tmp)) { bad++; if (firstBad && *firstBad == ~0u) *firstBad = by * wb + bx; if (zeroBad) { bool z = true; for (int k = 0; k < 16; k++) if (bp[k]) { z = false; break; } if (z) (*zeroBad)++; } }
            for (int y = 0; y < bh; y++) {
                uint32_t py = by * bh + y; if (py >= h) break;
                for (int x = 0; x < bw; x++) {
                    uint32_t px = bx * bw + x; if (px >= w) break;
                    memcpy(out + ((size_t)py * w + px) * 4, tmp + (y * bw + x) * 4, 4);
                }
            }
        }
    return bad;
}
