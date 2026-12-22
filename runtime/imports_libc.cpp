// libc, libm, the ARM run-time helpers (__aeabi_*), C++ ABI hooks and text formatting.
#include "host.h"
#include <cmath>
#include <cstdlib>
#include <cctype>

// ---- helpers --------------------------------------------------------------------------------
// Calls a guest function from host code (e.g. the game's own operator new).
uint32_t guest_call(Ctx* c, uint32_t addr, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0) {
    Ctx t = *c;
    t.r[0] = a0; t.r[1] = a1; t.r[2] = a2; t.r[3] = a3; t.r[14] = 0;
    call_guest(&t, addr);
    return t.r[0];
}

std::string guest_format(const char* fmt, VaList& va) {
    std::string out;
    for (const char* p = fmt; *p; p++) {
        if (*p != '%') { out += *p; continue; }
        const char* start = p++;
        if (*p == '%') { out += '%'; continue; }
        std::string spec = "%";
        while (*p && strchr("-+ #0", *p)) spec += *p++;
        if (*p == '*') { char t[16]; snprintf(t, sizeof t, "%d", (int)va.u32()); spec += t; p++; } else while (isdigit((unsigned char)*p)) spec += *p++;
        if (*p == '.') { spec += *p++; if (*p == '*') { char t[16]; snprintf(t, sizeof t, "%d", (int)va.u32()); spec += t; p++; } else while (isdigit((unsigned char)*p)) spec += *p++; }
        int lng = 0; bool sz = false;
        for (;; p++) { if (*p == 'l') lng++; else if (*p == 'h') {} else if (*p == 'z' || *p == 't' || *p == 'j') sz = true; else if (*p == 'L' || *p == 'q') lng = 2; else break; }
        char conv = *p; if (!conv) break;
        char buf[512];
        switch (conv) {
            case 'd': case 'i': {
                long long v = (lng >= 2) ? (long long)va.u64() : (long long)(int32_t)va.u32();
                std::string s = spec + "lld"; snprintf(buf, sizeof buf, s.c_str(), v); out += buf; break; }
            case 'u': case 'x': case 'X': case 'o': {
                unsigned long long v = (lng >= 2) ? va.u64() : (unsigned long long)va.u32();
                std::string s = spec + "ll" + conv; snprintf(buf, sizeof buf, s.c_str(), v); out += buf; (void)sz; break; }
            case 'c': { std::string s = spec + "c"; snprintf(buf, sizeof buf, s.c_str(), (int)va.u32()); out += buf; break; }
            case 's': { uint32_t a = va.u32(); std::string s = spec + "s"; const char* str = a ? HP(a) : "(null)";
                        std::vector<char> big(strlen(str) + 600); snprintf(big.data(), big.size(), s.c_str(), str); out += big.data(); break; }
            case 'p': { snprintf(buf, sizeof buf, "0x%x", va.u32()); out += buf; break; }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
                double d = va.f64(); std::string s = spec + conv; snprintf(buf, sizeof buf, s.c_str(), d); out += buf; break; }
            case 'n': { va.u32(); break; }
            default: out.append(start, p - start + 1);
        }
    }
    return out;
}
static uint32_t put_string(uint32_t buf, uint32_t cap, const std::string& s) {
    if (cap) { size_t n = std::min<size_t>(s.size(), cap - 1); memcpy(HP(buf), s.data(), n); HP(buf)[n] = 0; }
    return (uint32_t)s.size();
}

// ---- printf family --------------------------------------------------------------------------
IMPORT("sprintf") { uint32_t buf = c->r[0]; VaList va = VaList::from_regs(c, 2); std::string s = guest_format(HP(c->r[1]), va); put_string(buf, 0x7fffffff, s); RET(c, (uint32_t)s.size()); }
IMPORT("nn::util::SNPrintf(char*, unsigned int, char const*, ...)") {
    VaList va = VaList::from_regs(c, 3); std::string s = guest_format(HP(c->r[2]), va); RET(c, put_string(c->r[0], c->r[1], s)); }
IMPORT("nn::util::VSNPrintf(char*, unsigned int, char const*, std::__va_list)") {
    VaList va = VaList::from_ap(c->r[3]); std::string s = guest_format(HP(c->r[2]), va); RET(c, put_string(c->r[0], c->r[1], s)); }

IMPORT("sscanf") {
    const char* in = HP(c->r[0]); const char* f = HP(c->r[1]); VaList va = VaList::from_regs(c, 2); int n = 0;
    for (; *f; f++) {
        if (isspace((unsigned char)*f)) { while (isspace((unsigned char)*in)) in++; continue; }
        if (*f != '%') { if (*in != *f) break; in++; continue; }
        f++; bool suppress = false; if (*f == '*') { suppress = true; f++; }
        int width = 0; while (isdigit((unsigned char)*f)) width = width * 10 + (*f++ - '0');
        int lng = 0; while (*f == 'l' || *f == 'h') { if (*f == 'l') lng++; f++; }
        char cv = *f; if (!cv) break;
        if (cv != 'c' && cv != '[' && cv != 'n') while (isspace((unsigned char)*in)) in++;
        if (cv == 'd' || cv == 'i' || cv == 'u' || cv == 'x') {
            char* e; long long v = cv == 'x' ? (long long)strtoull(in, &e, 16) : cv == 'u' ? (long long)strtoull(in, &e, 10) : strtoll(in, &e, cv == 'i' ? 0 : 10);
            if (e == in) break; in = e;
            if (!suppress) { uint32_t a = va.u32(); if (lng >= 2) { memcpy(HP(a), &v, 8); } else WR32(a, (uint32_t)v); n++; }
        } else if (cv == 'f' || cv == 'g' || cv == 'e') {
            char* e; double v = strtod(in, &e); if (e == in) break; in = e;
            if (!suppress) { uint32_t a = va.u32(); if (lng) memcpy(HP(a), &v, 8); else { float fv = (float)v; memcpy(HP(a), &fv, 4); } n++; }
        } else if (cv == 's') {
            if (!*in) break;
            uint32_t a = suppress ? 0 : va.u32(); int k = 0;
            while (*in && !isspace((unsigned char)*in) && (!width || k < width)) { if (a) HP(a)[k] = *in; in++; k++; }
            if (a) { HP(a)[k] = 0; n++; }
        } else if (cv == 'c') {
            if (!*in) break; uint32_t a = suppress ? 0 : va.u32(); if (a) { HP(a)[0] = *in; n++; } in++;
        } else if (cv == 'n') { uint32_t a = va.u32(); WR32(a, (uint32_t)(in - HP(c->r[0]))); }
        else break;
    }
    RET(c, (uint32_t)n);
}
IMPORT("atoi") { RET(c, (uint32_t)atoi(HP(c->r[0]))); }
IMPORT("tolower") { RET(c, (uint32_t)tolower((int)c->r[0])); }

// ---- strings and memory ---------------------------------------------------------------------
IMPORT("strlen") { RET(c, (uint32_t)strlen(HP(c->r[0]))); }
IMPORT("strcmp") { RET(c, (uint32_t)strcmp(HP(c->r[0]), HP(c->r[1]))); }
IMPORT("strncmp") { RET(c, (uint32_t)strncmp(HP(c->r[0]), HP(c->r[1]), c->r[2])); }
IMPORT("strcpy") { strcpy(HP(c->r[0]), HP(c->r[1])); }
IMPORT("strncpy") { strncpy(HP(c->r[0]), HP(c->r[1]), c->r[2]); }
IMPORT("strcat") { strcat(HP(c->r[0]), HP(c->r[1])); }
IMPORT("strncat") { strncat(HP(c->r[0]), HP(c->r[1]), c->r[2]); }
IMPORT("memcmp") { RET(c, (uint32_t)memcmp(HP(c->r[0]), HP(c->r[1]), c->r[2])); }
// __aeabi_memset takes (dest, count, value) - the last two swapped compared with memset
#define MEMCPY_LIKE(name) IMPORT(name) { memmove(HP(c->r[0]), HP(c->r[1]), c->r[2]); }
MEMCPY_LIKE("__aeabi_memcpy") MEMCPY_LIKE("__aeabi_memcpy4") MEMCPY_LIKE("__aeabi_memcpy8")
MEMCPY_LIKE("__aeabi_memmove") MEMCPY_LIKE("__aeabi_memmove4")
#define MEMSET_LIKE(name) IMPORT(name) { memset(HP(c->r[0]), (int)c->r[2], c->r[1]); }
MEMSET_LIKE("__aeabi_memset") MEMSET_LIKE("__aeabi_memset4") MEMSET_LIKE("__aeabi_memset8")
#define MEMCLR_LIKE(name) IMPORT(name) { memset(HP(c->r[0]), 0, c->r[1]); }
MEMCLR_LIKE("__aeabi_memclr") MEMCLR_LIKE("__aeabi_memclr4") MEMCLR_LIKE("__aeabi_memclr8")

// ---- 64-bit helpers (base-ABI: arguments in core registers) ----------------------------------
IMPORT("__aeabi_ldivmod") {
    int64_t a = (int64_t)(c->r[0] | ((uint64_t)c->r[1] << 32)), b = (int64_t)(c->r[2] | ((uint64_t)c->r[3] << 32));
    int64_t q = 0, r = 0;
    if (b == 0) { q = a < 0 ? INT64_MIN : (a > 0 ? INT64_MAX : 0); r = a; }
    else if (a == INT64_MIN && b == -1) { q = INT64_MIN; r = 0; }
    else { q = a / b; r = a % b; }
    RET64(c, (uint64_t)q); c->r[2] = (uint32_t)r; c->r[3] = (uint32_t)((uint64_t)r >> 32);
}
IMPORT("__aeabi_uldivmod") {
    uint64_t a = c->r[0] | ((uint64_t)c->r[1] << 32), b = c->r[2] | ((uint64_t)c->r[3] << 32), q = 0, r = a;
    if (b == 0) q = ~0ull; else { q = a / b; r = a % b; }
    RET64(c, q); c->r[2] = (uint32_t)r; c->r[3] = (uint32_t)(r >> 32);
}
static float bits_f(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static uint32_t f_bits(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
IMPORT("__aeabi_f2lz") { float f = bits_f(c->r[0]); int64_t v = f != f ? 0 : f >= 9.2233720368547758e18f ? INT64_MAX : f <= -9.2233720368547758e18f ? INT64_MIN : (int64_t)f; RET64(c, (uint64_t)v); }
IMPORT("__aeabi_f2ulz") { float f = bits_f(c->r[0]); uint64_t v = (f != f || f <= 0) ? 0 : f >= 1.8446744073709552e19f ? ~0ull : (uint64_t)f; RET64(c, v); }
IMPORT("__aeabi_l2f") { RET(c, f_bits((float)(int64_t)(c->r[0] | ((uint64_t)c->r[1] << 32)))); }
IMPORT("__aeabi_ul2f") { RET(c, f_bits((float)(c->r[0] | ((uint64_t)c->r[1] << 32)))); }

// ---- math (hard-float: arguments and results in s0/d0...) --------------------------------------
#define F1(name, expr) IMPORT(name) { Args a(c); float x = a.f32(); (void)x; RETF(c, (float)(expr)); }
#define F2(name, expr) IMPORT(name) { Args a(c); float x = a.f32(), y = a.f32(); (void)x; (void)y; RETF(c, (float)(expr)); }
#define D1(name, expr) IMPORT(name) { Args a(c); double x = a.f64(); (void)x; RETD(c, (double)(expr)); }
F1("sinf", sinf(x)) F1("cosf", cosf(x)) F1("tanf", tanf(x)) F1("acosf", acosf(x)) F1("asinf", asinf(x))
F1("expf", expf(x)) F1("exp2f", exp2f(x)) F1("logf", logf(x)) F1("sqrtf", sqrtf(x))
F2("atan2f", atan2f(x, y)) F2("powf", powf(x, y)) F2("fmodf", fmodf(x, y))
D1("sin", sin(x)) D1("cos", cos(x)) D1("tan", tan(x)) D1("logb", logb(x))
IMPORT("fmod") { Args a(c); double x = a.f64(), y = a.f64(); RETD(c, fmod(x, y)); }
IMPORT("hypot") { Args a(c); double x = a.f64(), y = a.f64(); RETD(c, hypot(x, y)); }
IMPORT("scalbn") { Args a(c); double x = a.f64(); int n = a.i32(); RETD(c, scalbn(x, n)); }

// ---- C++ ABI ----------------------------------------------------------------------------------
IMPORT("__cxa_guard_acquire") { uint32_t g = c->r[0]; if (g_mem[g]) RET(c, 0); else RET(c, 1); }
IMPORT("__cxa_guard_release") { g_mem[c->r[0]] = 1; }
IMPORT("__cxa_pure_virtual") { host_fatal("pure virtual function called"); }
IMPORT("__nnmusl_init_dso") { RET(c, 0); }
IMPORT("__nnmusl_fini_dso") { RET(c, 0); }
IMPORT("__errno_location") { static uint32_t loc = 0; if (!loc) loc = internal_alloc(16); RET(c, loc); }

// libc++ std::string::assign(const char*, size_t) on the 32-bit layout (12 bytes).
IMPORT("std::__1::basic_string<char, std::__1::char_traits<char>, std::__1::allocator<char> >::assign(char const*, unsigned int)") {
    uint32_t self = c->r[0], src = c->r[1], n = c->r[2];
    bool is_long = g_mem[self] & 1;
    uint32_t cap = is_long ? (RD32(self) & ~1u) - 1 : 10;
    if (n > cap) {
        uint32_t newcap = std::max<uint32_t>(n, cap * 2) | 15;   // allocate through the game's own operator new
        uint32_t onew = loader_find_export("_Znwj");
        uint32_t p = guest_call(c, onew, newcap + 1);
        memcpy(HP(p), HP(src), n); HP(p)[n] = 0;
        if (is_long) { uint32_t od = loader_find_export("_ZdlPv"); guest_call(c, od, RD32(self + 8)); }
        WR32(self, (newcap + 1) | 1); WR32(self + 4, n); WR32(self + 8, p);
    } else if (is_long) { memmove(HP(RD32(self + 8)), HP(src), n); HP(RD32(self + 8))[n] = 0; WR32(self + 4, n); }
    else { memmove(HP(self + 1), HP(src), n); HP(self + 1)[n] = 0; g_mem[self] = (uint8_t)(n << 1); }
    RET(c, self);
}
