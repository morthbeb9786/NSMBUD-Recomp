// Runtime support for the lifted game code.
// Everything the generated C++ needs lives here, so the generated files stay small.
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <atomic>
#define DMB() std::atomic_thread_fence(std::memory_order_seq_cst)

#if defined(_MSC_VER)
#pragma warning(disable : 4102 4101 4189 4100 4065 4702)
#define RC_NORETURN __declspec(noreturn)
#define RC_INLINE __forceinline
#else
#pragma GCC diagnostic ignored "-Wunused-label"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#define RC_NORETURN __attribute__((noreturn))
#define RC_INLINE inline __attribute__((always_inline))
#endif

// ---- guest CPU state shared between lifted functions --------------------
struct Ctx {
    uint32_t r[16];                 // r0..r12, sp, lr, (pc unused)
    union { uint64_t d[32]; uint32_t s[64]; } v;   // VFP/NEON: d0..d31, s0..s31 overlay d0..d15
    uint32_t fpscr;                 // only the NZCV bits and the rounding/flush bits are kept
    uint32_t excl_addr;             // exclusive monitor (single threaded for now)
};

typedef void (*GuestFn)(Ctx*);

struct FuncEntry { uint32_t addr; GuestFn fn; };
extern const FuncEntry g_funcs[];
extern const uint32_t g_func_count;

// ---- guest memory: a flat 4 GiB window, guest address == offset ------------
extern uint8_t* g_mem;
RC_INLINE uint32_t RD32(uint32_t a) { uint32_t v; memcpy(&v, g_mem + a, 4); return v; }
RC_INLINE uint32_t RD16(uint32_t a) { uint16_t v; memcpy(&v, g_mem + a, 2); return v; }
RC_INLINE uint32_t RD8 (uint32_t a) { return g_mem[a]; }
RC_INLINE uint32_t RDS16(uint32_t a) { return (uint32_t)(int32_t)(int16_t)RD16(a); }
RC_INLINE uint32_t RDS8 (uint32_t a) { return (uint32_t)(int32_t)(int8_t)g_mem[a]; }
RC_INLINE void WR32(uint32_t a, uint32_t v) { memcpy(g_mem + a, &v, 4); }
RC_INLINE void WR16(uint32_t a, uint32_t v) { uint16_t t = (uint16_t)v; memcpy(g_mem + a, &t, 2); }
RC_INLINE void WR8 (uint32_t a, uint32_t v) { g_mem[a] = (uint8_t)v; }
RC_INLINE uint64_t RD64(uint32_t a) { uint64_t v; memcpy(&v, g_mem + a, 8); return v; }
RC_INLINE void WR64(uint32_t a, uint64_t v) { memcpy(g_mem + a, &v, 8); }

// ---- services implemented in runtime.cpp ---------------------------------------
void call_guest(Ctx* c, uint32_t addr);                         // call any guest address (function table, imports)
RC_NORETURN void recomp_unimpl(uint32_t addr, const char* what);   // lifter could not translate this instruction
RC_NORETURN void recomp_bad_jump(uint32_t from, uint32_t to);      // computed jump to somewhere we cannot reach
void recomp_svc(Ctx* c, uint32_t imm);

// ---- register save/restore around calls --------------------------------------
#define DECL_REGS()                                                              \
    uint32_t r0 = c->r[0], r1 = c->r[1], r2 = c->r[2], r3 = c->r[3], r4 = c->r[4], \
             r5 = c->r[5], r6 = c->r[6], r7 = c->r[7], r8 = c->r[8], r9 = c->r[9], \
             r10 = c->r[10], r11 = c->r[11], r12 = c->r[12], sp = c->r[13],      \
             lr = c->r[14];                                                      \
    bool N = false, Z = false, C = false, V = false;                             \
    (void)N; (void)Z; (void)C; (void)V
#define SAVE_REGS()                                                              \
    do { c->r[0] = r0; c->r[1] = r1; c->r[2] = r2; c->r[3] = r3; c->r[4] = r4;   \
         c->r[5] = r5; c->r[6] = r6; c->r[7] = r7; c->r[8] = r8; c->r[9] = r9;   \
         c->r[10] = r10; c->r[11] = r11; c->r[12] = r12; c->r[13] = sp;          \
         c->r[14] = lr; } while (0)
#define LOAD_REGS()                                                              \
    do { r0 = c->r[0]; r1 = c->r[1]; r2 = c->r[2]; r3 = c->r[3]; r4 = c->r[4];   \
         r5 = c->r[5]; r6 = c->r[6]; r7 = c->r[7]; r8 = c->r[8]; r9 = c->r[9];   \
         r10 = c->r[10]; r11 = c->r[11]; r12 = c->r[12]; sp = c->r[13];          \
         lr = c->r[14]; } while (0)

// ---- ARM arithmetic and shifts ---------------------------------------------------
// result = a + b + cin, with the flags an ADDS/ADCS would set. SUB(a,b) is add(a,~b,1).
RC_INLINE uint32_t add_nzcv(uint32_t a, uint32_t b, uint32_t cin, bool& N, bool& Z, bool& C, bool& V) {
    uint64_t t = (uint64_t)a + (uint64_t)b + cin;
    uint32_t r = (uint32_t)t;
    C = (t >> 32) != 0;
    V = (((a ^ r) & (b ^ r)) >> 31) != 0;
    N = (r >> 31) != 0;
    Z = r == 0;
    return r;
}
RC_INLINE uint32_t add_plain(uint32_t a, uint32_t b, uint32_t cin) { return a + b + cin; }

// Shifts with the carry-out an ARM shifter produces. 'amt' is the full shift amount
// (0..255 for register shifts; immediate forms are normalised by the lifter).
RC_INLINE uint32_t lsl_c(uint32_t v, uint32_t amt, bool cin, bool* cout) {
    if (amt == 0) { *cout = cin; return v; }
    if (amt < 32) { *cout = (v >> (32 - amt)) & 1; return v << amt; }
    *cout = amt == 32 ? (v & 1) : false;
    return 0;
}
RC_INLINE uint32_t lsr_c(uint32_t v, uint32_t amt, bool cin, bool* cout) {
    if (amt == 0) { *cout = cin; return v; }
    if (amt < 32) { *cout = (v >> (amt - 1)) & 1; return v >> amt; }
    *cout = amt == 32 ? (v >> 31) & 1 : false;
    return 0;
}
RC_INLINE uint32_t asr_c(uint32_t v, uint32_t amt, bool cin, bool* cout) {
    if (amt == 0) { *cout = cin; return v; }
    if (amt < 32) { *cout = (v >> (amt - 1)) & 1; return (uint32_t)((int32_t)v >> amt); }
    *cout = (v >> 31) & 1;
    return (uint32_t)((int32_t)v >> 31);
}
RC_INLINE uint32_t ror_c(uint32_t v, uint32_t amt, bool cin, bool* cout) {
    if (amt == 0) { *cout = cin; return v; }
    uint32_t n = amt & 31;
    if (n == 0) { *cout = (v >> 31) & 1; return v; }
    uint32_t r = (v >> n) | (v << (32 - n));
    *cout = (r >> 31) & 1;
    return r;
}
RC_INLINE uint32_t rrx_c(uint32_t v, bool cin, bool* cout) {
    *cout = v & 1;
    return (v >> 1) | ((uint32_t)cin << 31);
}
RC_INLINE uint32_t ror32(uint32_t v, uint32_t n) { n &= 31; return n ? (v >> n) | (v << (32 - n)) : v; }

RC_INLINE uint32_t clz32(uint32_t v) {
    if (v == 0) return 32;
    uint32_t n = 0;
    while (!(v & 0x80000000u)) { v <<= 1; n++; }
    return n;
}
RC_INLINE uint32_t rbit32(uint32_t v) {
    v = ((v >> 1) & 0x55555555u) | ((v & 0x55555555u) << 1);
    v = ((v >> 2) & 0x33333333u) | ((v & 0x33333333u) << 2);
    v = ((v >> 4) & 0x0F0F0F0Fu) | ((v & 0x0F0F0F0Fu) << 4);
    v = ((v >> 8) & 0x00FF00FFu) | ((v & 0x00FF00FFu) << 8);
    return (v >> 16) | (v << 16);
}
RC_INLINE uint32_t rev32(uint32_t v) {
    return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
RC_INLINE uint32_t rev16_32(uint32_t v) { return ((v >> 8) & 0x00FF00FFu) | ((v << 8) & 0xFF00FF00u); }
RC_INLINE uint32_t revsh32(uint32_t v) { return (uint32_t)(int32_t)(int16_t)(uint16_t)(((v >> 8) & 0xFFu) | ((v & 0xFFu) << 8)); }
RC_INLINE uint32_t sdiv32(uint32_t a, uint32_t b) {
    int32_t x = (int32_t)a, y = (int32_t)b;
    if (y == 0) return 0;
    if (x == INT32_MIN && y == -1) return (uint32_t)INT32_MIN;
    return (uint32_t)(x / y);
}
RC_INLINE uint32_t udiv32(uint32_t a, uint32_t b) { return b ? a / b : 0; }
RC_INLINE uint32_t sat_s(int64_t v, uint32_t bits, bool& q) {      // signed saturate to 'bits' (1..32)
    int64_t hi = ((int64_t)1 << (bits - 1)) - 1, lo = -((int64_t)1 << (bits - 1));
    if (v > hi) { q = true; return (uint32_t)(int32_t)hi; }
    if (v < lo) { q = true; return (uint32_t)(int32_t)lo; }
    return (uint32_t)(int32_t)v;
}
RC_INLINE uint32_t sat_u(int64_t v, uint32_t bits, bool& q) {      // unsigned saturate to 'bits' (0..31)
    int64_t hi = ((int64_t)1 << bits) - 1;
    if (v > hi) { q = true; return (uint32_t)hi; }
    if (v < 0) { q = true; return 0; }
    return (uint32_t)v;
}

// ---- VFP ------------------------------------------------------------------------------
RC_INLINE float  gets(Ctx* c, int n) { float f; memcpy(&f, &c->v.s[n], 4); return f; }
RC_INLINE void   sets(Ctx* c, int n, float f) { memcpy(&c->v.s[n], &f, 4); }
RC_INLINE double getd(Ctx* c, int n) { double d; memcpy(&d, &c->v.d[n], 8); return d; }
RC_INLINE void   setd(Ctx* c, int n, double d) { memcpy(&c->v.d[n], &d, 8); }
// x86 returns a negative quiet NaN for an invalid operation (0/0, inf-inf, sqrt(-1)); ARM returns
// the positive default NaN. Applied to each arithmetic result, before any negation.
RC_INLINE float nfix(float f) {
    uint32_t b; memcpy(&b, &f, 4);
    if (b == 0xffc00000u) { b = 0x7fc00000u; memcpy(&f, &b, 4); }
    return f;
}
RC_INLINE double nfix(double d) {
    uint64_t b; memcpy(&b, &d, 8);
    if (b == 0xfff8000000000000ull) { b = 0x7ff8000000000000ull; memcpy(&d, &b, 8); }
    return d;
}

// ARM NaN rules for add/sub/mul/div (FPSCR.DN clear): a signalling NaN operand wins (first
// operand first), then a quiet NaN; the chosen NaN is quieted. An invalid operation with no NaN
// input gives the default NaN. x86 picks differently, so redo the choice whenever r is NaN.
template <class T> struct NanBits;
template <> struct NanBits<float> { typedef uint32_t U; static constexpr U quiet = 0x00400000u, dflt = 0x7fc00000u; };
template <> struct NanBits<double> { typedef uint64_t U; static constexpr U quiet = 0x0008000000000000ull, dflt = 0x7ff8000000000000ull; };
template <class T> RC_INLINE T arm_nan2(T a, T b) {
    typedef typename NanBits<T>::U U;
    U ua, ub; memcpy(&ua, &a, sizeof(T)); memcpy(&ub, &b, sizeof(T));
    bool na = a != a, nb = b != b;
    bool sa = na && !(ua & NanBits<T>::quiet), sb = nb && !(ub & NanBits<T>::quiet);
    U r;
    if (sa) r = ua; else if (sb) r = ub; else if (na) r = ua; else if (nb) r = ub; else r = NanBits<T>::dflt;
    r |= NanBits<T>::quiet;
    T out; memcpy(&out, &r, sizeof(T)); return out;
}
template <class T> RC_INLINE T fadd(T a, T b) { T r = a + b; return r == r ? r : arm_nan2(a, b); }
template <class T> RC_INLINE T fsub(T a, T b) { T r = a - b; return r == r ? r : arm_nan2(a, b); }
template <class T> RC_INLINE T fmul(T a, T b) { T r = a * b; return r == r ? r : arm_nan2(a, b); }
template <class T> RC_INLINE T fdiv(T a, T b) { T r = a / b; return r == r ? r : arm_nan2(a, b); }

RC_INLINE void vfp_compare(Ctx* c, double a, double b) {
    uint32_t f;
    if (std::isnan(a) || std::isnan(b)) f = 0x3;        // C and V
    else if (a == b) f = 0x6;                           // Z and C
    else if (a < b) f = 0x8;                            // N
    else f = 0x2;                                       // C
    c->fpscr = (c->fpscr & 0x0FFFFFFFu) | (f << 28);
}
// Float to integer with ARM saturation; NaN gives 0.
RC_INLINE uint32_t f2s32(double x, int mode) {          // mode 0: toward zero, 1: nearest even
    if (std::isnan(x)) return 0;
    double t = mode == 0 ? std::trunc(x) : std::nearbyint(x);
    if (t >= 2147483648.0) return 0x7FFFFFFFu;
    if (t <= -2147483649.0) return 0x80000000u;
    return (uint32_t)(int32_t)t;
}
RC_INLINE uint32_t f2u32(double x, int mode) {
    if (std::isnan(x)) return 0;
    double t = mode == 0 ? std::trunc(x) : std::nearbyint(x);
    if (t >= 4294967296.0) return 0xFFFFFFFFu;
    if (t <= 0.0) return 0;
    return (uint32_t)t;
}

// ---- extra integer helpers ---------------------------------------------------------------------
RC_INLINE uint32_t xtb16(uint32_t x, bool is_signed) {       // sxtb16 / uxtb16 (already rotated)
    if (is_signed)
        return ((uint32_t)(int32_t)(int8_t)x & 0xffffu) | ((uint32_t)(int32_t)(int8_t)(x >> 16) << 16);
    return x & 0x00ff00ffu;
}
RC_INLINE uint32_t add16(uint32_t a, uint32_t b) {
    return ((a + b) & 0xffffu) | ((((a >> 16) + (b >> 16)) & 0xffffu) << 16);
}

// ---- NEON (Advanced SIMD) ---------------------------------------------------------------------------
// Registers are named by D-register index. A Q register is two consecutive D registers, and
// 32-bit lane i of D register n lives in c->v.s[2*n + i].
enum { NV_ADD, NV_SUB, NV_MUL, NV_MLA, NV_MLS, NV_MAX, NV_MIN, NV_RECPS, NV_RSQRTS, NV_CEQ, NV_CGE, NV_CGT, NV_PADD };
enum { NL_AND, NL_BIC, NL_ORR, NL_ORN, NL_EOR, NL_BSL, NL_BIT, NL_BIF };

RC_INLINE float neon_max(float a, float b) {
    if (a != a) return a;
    if (b != b) return b;
    if (a == b) return std::signbit(a) ? b : a;
    return a > b ? a : b;
}
RC_INLINE float neon_min(float a, float b) {
    if (a != a) return a;
    if (b != b) return b;
    if (a == b) return std::signbit(a) ? a : b;
    return a < b ? a : b;
}
// Advanced SIMD always runs flush-to-zero with default-NaN: denormal inputs and results become
// zero (sign kept) and any NaN involved produces the default quiet NaN.
RC_INLINE float neon_ftz(float v) {
    return (std::fabs(v) < 1.17549435e-38f && v != 0.0f) ? std::copysign(0.0f, v) : v;
}
RC_INLINE float neon_f32_one_raw(Ctx* c, int op, int d, int i, float a, float b);
RC_INLINE float neon_f32_one(Ctx* c, int op, int d, int i, float a, float b) {
    float x = gets(c, 2 * d + i);
    a = neon_ftz(a); b = neon_ftz(b);
    bool nan = a != a || b != b || ((op == NV_MLA || op == NV_MLS) && x != x);
    if (nan) { uint32_t q = 0x7fc00000u; float f; memcpy(&f, &q, 4); return f; }
    float r = neon_ftz(neon_f32_one_raw(c, op, d, i, a, b));
    if (r != r) { uint32_t q = 0x7fc00000u; memcpy(&r, &q, 4); }
    return r;
}
RC_INLINE float neon_f32_one_raw(Ctx* c, int op, int d, int i, float a, float b) {
    float x = neon_ftz(gets(c, 2 * d + i));
    switch (op) {
        case NV_ADD: return nfix(a + b);
        case NV_SUB: return nfix(a - b);
        case NV_MUL: return nfix(a * b);
        case NV_MLA: return x + neon_ftz(a * b);
        case NV_MLS: return x - neon_ftz(a * b);
        case NV_MAX: return neon_max(a, b);
        case NV_MIN: return neon_min(a, b);
        case NV_RECPS:
            if ((std::isinf(a) && b == 0.0f) || (std::isinf(b) && a == 0.0f)) return 2.0f;
            return 2.0f - neon_ftz(a * b);
        case NV_RSQRTS:
            if ((std::isinf(a) && b == 0.0f) || (std::isinf(b) && a == 0.0f)) return 1.5f;
            return neon_ftz(3.0f - neon_ftz(a * b)) / 2.0f;
    }
    return 0.0f;
}
RC_INLINE void neon_f32_3(Ctx* c, int op, int d, int n, int m, int lanes) {
    uint32_t r[4];
    for (int i = 0; i < lanes; i++) {
        float a = gets(c, 2 * n + i), b = gets(c, 2 * m + i);
        switch (op) {
            case NV_CEQ: a = neon_ftz(a); b = neon_ftz(b); r[i] = a == b ? 0xffffffffu : 0; break;
            case NV_CGE: a = neon_ftz(a); b = neon_ftz(b); r[i] = a >= b ? 0xffffffffu : 0; break;
            case NV_CGT: a = neon_ftz(a); b = neon_ftz(b); r[i] = a > b ? 0xffffffffu : 0; break;
            default: { float f = neon_f32_one(c, op, d, i, a, b); memcpy(&r[i], &f, 4); }
        }
    }
    for (int i = 0; i < lanes; i++) c->v.s[2 * d + i] = r[i];
}
RC_INLINE float neon_f32_one_raw2(float a, float b) {
    a = neon_ftz(a); b = neon_ftz(b);
    float r;
    if (a != a || b != b) { uint32_t q = 0x7fc00000u; memcpy(&r, &q, 4); return r; }
    r = neon_ftz(a + b);
    if (r != r) { uint32_t q = 0x7fc00000u; memcpy(&r, &q, 4); }
    return r;
}
RC_INLINE void neon_f32_padd(Ctx* c, int d, int n, int m) {
    float a = neon_f32_one_raw2(gets(c, 2 * n), gets(c, 2 * n + 1));
    float b = neon_f32_one_raw2(gets(c, 2 * m), gets(c, 2 * m + 1));
    sets(c, 2 * d, a); sets(c, 2 * d + 1, b);
}
RC_INLINE void neon_f32_scalar(Ctx* c, int op, int d, int n, int mreg, int lane, int lanes) {
    float b = gets(c, 2 * mreg + lane);
    float r[4];
    for (int i = 0; i < lanes; i++) r[i] = neon_f32_one(c, op, d, i, gets(c, 2 * n + i), b);
    for (int i = 0; i < lanes; i++) sets(c, 2 * d + i, r[i]);
}
RC_INLINE void neon_logic(Ctx* c, int op, int d, int n, int m, int dwords) {
    uint64_t r[2];
    for (int i = 0; i < dwords; i++) {
        uint64_t a = c->v.d[n + i], b = c->v.d[m + i], x = c->v.d[d + i];
        switch (op) {
            case NL_AND: r[i] = a & b; break;
            case NL_BIC: r[i] = a & ~b; break;
            case NL_ORR: r[i] = a | b; break;
            case NL_ORN: r[i] = a | ~b; break;
            case NL_EOR: r[i] = a ^ b; break;
            case NL_BSL: r[i] = (x & a) | (~x & b); break;
            case NL_BIT: r[i] = (a & b) | (x & ~b); break;
            default:     r[i] = (a & ~b) | (x & b); break;   // NL_BIF
        }
    }
    for (int i = 0; i < dwords; i++) c->v.d[d + i] = r[i];
}
RC_INLINE void neon_ext(Ctx* c, int d, int n, int m, int imm, int q) {
    uint8_t t[32];
    int sz = q ? 16 : 8;
    memcpy(t, &c->v.d[n], sz);
    memcpy(t + sz, &c->v.d[m], sz);
    memcpy(&c->v.d[d], t + imm, sz);
}
// vrev64/vrev32/vrev16: reverse the elements (1<<size bytes each) inside every group of 8, 4 or 2 bytes (op 0, 1, 2)
RC_INLINE void neon_rev(Ctx* c, int d, int m, int q, int size, int op) {
    int eb = 1 << size, cb = 8 >> op;
    for (int k = 0; k < (q ? 2 : 1); k++) {
        uint8_t in[8], out[8]; memcpy(in, &c->v.d[m + k], 8);
        for (int i = 0; i < 8; i++) {
            int g = i / cb, j = i % cb, e = j / eb, b = j % eb;
            out[g * cb + (cb / eb - 1 - e) * eb + b] = in[i];
        }
        memcpy(&c->v.d[d + k], out, 8);
    }
}
RC_INLINE void neon_zip32(Ctx* c, int d, int m, int q) {
    uint32_t a[4], b[4];
    int n = q ? 4 : 2;
    for (int i = 0; i < n; i++) { a[i] = c->v.s[2 * d + i]; b[i] = c->v.s[2 * m + i]; }
    if (!q) { c->v.s[2*d] = a[0]; c->v.s[2*d+1] = b[0]; c->v.s[2*m] = a[1]; c->v.s[2*m+1] = b[1]; return; }
    c->v.s[2*d] = a[0]; c->v.s[2*d+1] = b[0]; c->v.s[2*d+2] = a[1]; c->v.s[2*d+3] = b[1];
    c->v.s[2*m] = a[2]; c->v.s[2*m+1] = b[2]; c->v.s[2*m+2] = a[3]; c->v.s[2*m+3] = b[3];
}
RC_INLINE void neon_uzp32(Ctx* c, int d, int m, int q) {
    uint32_t a[4], b[4];
    int n = q ? 4 : 2;
    for (int i = 0; i < n; i++) { a[i] = c->v.s[2 * d + i]; b[i] = c->v.s[2 * m + i]; }
    if (!q) { c->v.s[2*d] = a[0]; c->v.s[2*d+1] = b[0]; c->v.s[2*m] = a[1]; c->v.s[2*m+1] = b[1]; return; }
    c->v.s[2*d] = a[0]; c->v.s[2*d+1] = a[2]; c->v.s[2*d+2] = b[0]; c->v.s[2*d+3] = b[2];
    c->v.s[2*m] = a[1]; c->v.s[2*m+1] = a[3]; c->v.s[2*m+2] = b[1]; c->v.s[2*m+3] = b[3];
}
RC_INLINE void neon_trn32(Ctx* c, int d, int m, int q) {
    uint32_t a[4], b[4];
    int n = q ? 4 : 2;
    for (int i = 0; i < n; i++) { a[i] = c->v.s[2 * d + i]; b[i] = c->v.s[2 * m + i]; }
    if (!q) { c->v.s[2*d] = a[0]; c->v.s[2*d+1] = b[0]; c->v.s[2*m] = a[1]; c->v.s[2*m+1] = b[1]; return; }
    c->v.s[2*d] = a[0]; c->v.s[2*d+1] = b[0]; c->v.s[2*d+2] = a[2]; c->v.s[2*d+3] = b[2];
    c->v.s[2*m] = a[1]; c->v.s[2*m+1] = b[1]; c->v.s[2*m+2] = a[3]; c->v.s[2*m+3] = b[3];
}
RC_INLINE void neon_dup32(Ctx* c, int d, int mreg, int lane, int q) {
    uint32_t v = c->v.s[2 * mreg + lane];
    for (int i = 0; i < (q ? 4 : 2); i++) c->v.s[2 * d + i] = v;
}
RC_INLINE void neon_tbl(Ctx* c, int d, int n, int len, int m, int ext) {
    uint8_t tab[32], idx[8], out[8];
    for (int i = 0; i <= len; i++) memcpy(tab + 8 * i, &c->v.d[(n + i) & 31], 8);
    memcpy(idx, &c->v.d[m], 8);
    if (ext) memcpy(out, &c->v.d[d], 8); else memset(out, 0, 8);
    for (int i = 0; i < 8; i++) if (idx[i] < 8 * (len + 1)) out[i] = tab[idx[i]];
    memcpy(&c->v.d[d], out, 8);
}
RC_INLINE void neon_imm(Ctx* c, int d, uint64_t v, int q) {
    c->v.d[d] = v;
    if (q) c->v.d[d + 1] = v;
}
// shift left by an immediate; esize is 8, 16, 32 or 64
RC_INLINE void neon_shl(Ctx* c, int esize, int d, int m, int sh, int q) {
    int bytes = q ? 16 : 8;
    uint8_t in[16], out[16];
    memcpy(in, &c->v.d[m], bytes);
    for (int off = 0; off < bytes; off += esize / 8) {
        uint64_t v = 0;
        memcpy(&v, in + off, esize / 8);
        v = esize == 64 ? (v << sh) : ((v << sh) & ((1ull << esize) - 1));
        memcpy(out + off, &v, esize / 8);
    }
    memcpy(&c->v.d[d], out, bytes);
}
RC_INLINE void neon_ld_lane(Ctx* c, int d, int ebytes, int lane, uint32_t ea) { memcpy((uint8_t*)&c->v.d[d] + lane * ebytes, g_mem + ea, ebytes); }
RC_INLINE void neon_st_lane(Ctx* c, int d, int ebytes, int lane, uint32_t ea) { memcpy(g_mem + ea, (uint8_t*)&c->v.d[d] + lane * ebytes, ebytes); }
RC_INLINE void neon_ld_all(Ctx* c, int d, int ebytes, int two, uint32_t ea) {
    uint8_t one[4]; memcpy(one, g_mem + ea, ebytes);
    for (int r = 0; r <= two; r++) {
        uint8_t* p = (uint8_t*)&c->v.d[d + r];
        for (int o = 0; o < 8; o += ebytes) memcpy(p + o, one, ebytes);
    }
}

// Reciprocal and reciprocal-square-root estimates, bit-exact with the ARM definition.
RC_INLINE int recip_estimate_(int input) {          // input in [256, 512)
    int a = input * 2 + 1;
    int b = (1 << 19) / a;
    return (b + 1) >> 1;
}
RC_INLINE int recip_sqrt_estimate_(int a) {         // a in [128, 512)
    if (a < 256) a = a * 2 + 1; else { a = (a >> 1) << 1; a = (a + 1) * 2; }
    int b = 512;
    while (a * (b + 1) * (b + 1) < (1 << 28)) b++;
    return (b + 1) / 2;
}
RC_INLINE uint32_t f32_recpe(uint32_t x) {
    uint32_t sign = x & 0x80000000u;
    int exp = (x >> 23) & 0xff;
    uint32_t frac = x & 0x7fffff;
    if (exp == 0xff && frac) return x | 0x400000u;            // NaN: quieten
    if (exp == 0xff) return sign;                             // infinity -> zero
    if (exp == 0 && (x & 0x7fffffffu) < (1u << 21)) return sign | 0x7f800000u;   // zero / tiny -> infinity
    if (exp == 0) {                                           // denormal
        if (!(frac & 0x400000u)) { exp = -1; frac = (frac << 2) & 0x7fffff; }
        else frac = (frac << 1) & 0x7fffff;
    }
    int scaled = 256 + (int)((frac >> 15) & 0xff);
    int est = recip_estimate_(scaled);
    int rexp = 253 - exp;
    uint32_t rfrac = (uint32_t)(est & 0xff) << 15;
    if (rexp == 0) rfrac = (rfrac >> 1) | 0x400000u;
    else if (rexp == -1) { rfrac = (rfrac >> 2) | 0x200000u; rexp = 0; }
    return sign | ((uint32_t)rexp << 23) | rfrac;
}
RC_INLINE uint32_t f32_rsqrte(uint32_t x) {
    uint32_t sign = x & 0x80000000u;
    int exp = (x >> 23) & 0xff;
    uint32_t frac = x & 0x7fffff;
    if (exp == 0xff && frac) return x | 0x400000u;
    if (exp == 0 && frac == 0) return sign | 0x7f800000u;     // zero -> infinity
    if (sign) return 0x7fc00000u;                             // negative -> default NaN
    if (exp == 0xff) return 0;                                // +infinity -> 0
    if (exp == 0) {
        while (!(frac & 0x400000u)) { frac <<= 1; exp--; }
        frac = (frac & 0x3fffffu) << 1;
    }
    int scaled = (exp & 1) == 0 ? 256 + (int)((frac >> 15) & 0xff) : 128 + (int)((frac >> 16) & 0x7f);
    int est = recip_sqrt_estimate_(scaled);
    int rexp = (380 - exp) / 2;
    return ((uint32_t)rexp << 23) | ((uint32_t)(est & 0xff) << 15);
}
enum { NU_RECPE, NU_RSQRTE, NU_CVT_F_S, NU_CVT_F_U, NU_CVT_S_F, NU_CVT_U_F, NU_CGT0, NU_CGE0, NU_CEQ0, NU_CLE0, NU_CLT0, NU_ABS, NU_NEG };
RC_INLINE void neon_f32_2(Ctx* c, int op, int d, int m, int lanes) {
    uint32_t r[4];
    for (int i = 0; i < lanes; i++) {
        uint32_t bits = c->v.s[2 * m + i];
        float f; memcpy(&f, &bits, 4);
        uint32_t out = 0;
        switch (op) {
            case NU_RECPE: out = f32_recpe(bits); break;
            case NU_RSQRTE: out = f32_rsqrte(bits); break;
            case NU_CVT_F_S: { float v = (float)(int32_t)bits; memcpy(&out, &v, 4); break; }
            case NU_CVT_F_U: { float v = (float)bits; memcpy(&out, &v, 4); break; }
            case NU_CVT_S_F: out = f2s32((double)f, 0); break;
            case NU_CVT_U_F: out = f2u32((double)f, 0); break;
            case NU_CGT0: out = f > 0 ? 0xffffffffu : 0; break;
            case NU_CGE0: out = f >= 0 ? 0xffffffffu : 0; break;
            case NU_CEQ0: out = f == 0 ? 0xffffffffu : 0; break;
            case NU_CLE0: out = f <= 0 ? 0xffffffffu : 0; break;
            case NU_CLT0: out = f < 0 ? 0xffffffffu : 0; break;
            case NU_ABS: out = bits & 0x7fffffffu; break;
            default: out = bits ^ 0x80000000u; break;
        }
        r[i] = out;
    }
    for (int i = 0; i < lanes; i++) c->v.s[2 * d + i] = r[i];
}
