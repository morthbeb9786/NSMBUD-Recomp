// Host side of the recompilation: loader, import dispatch, threads and helpers that the
// hand-written implementations of the game's imports (nn::os, nn::fs, libc, ...) share.
#pragma once
#include "recomp.h"
#include <string>
#include <vector>
#include <cstdio>
#include <cstdarg>

// ---------------------------------------------------------------------------------------
// Guest memory map
// ---------------------------------------------------------------------------------------
enum : uint32_t {
    GUEST_IMAGE_BASE   = 0x60000000u,   // the game's main module (relocated in place)
    GUEST_SLOT_BASE    = 0x60cd2000u,   // one 4 KiB slot per imported symbol (code and data)
    GUEST_SLOT_SIZE    = 0x1000u,
    GUEST_INTERNAL     = 0x68000000u,   // host-owned objects the guest holds pointers to
    GUEST_INTERNAL_END = 0x6c000000u,
    GUEST_HEAP         = 0x70000000u,   // nn::os memory heap (SetMemoryHeapSize / AllocateMemoryBlock)
    GUEST_STACKS       = 0x10000000u,   // stacks for threads whose creator gave none
};

inline char* HP(uint32_t guest) { return (char*)(g_mem + guest); }     // guest pointer -> host pointer
inline std::string GS(uint32_t guest) { return guest ? std::string(HP(guest)) : std::string("(null)"); }

// ---------------------------------------------------------------------------------------
// Calling convention helpers (AAPCS, hard-float, as used by the Switch's 32-bit mode)
// ---------------------------------------------------------------------------------------
struct Args {
    Ctx* c; uint32_t ncrn = 0, nsaa, ns = 0;
    explicit Args(Ctx* ctx) : c(ctx), nsaa(ctx->r[13]) {}
    uint32_t u32() { if (ncrn < 4) return c->r[ncrn++]; uint32_t v = RD32(nsaa); nsaa += 4; return v; }
    uint64_t u64() {
        if (ncrn < 4) { if (ncrn & 1) ncrn++; if (ncrn < 4) { uint64_t v = c->r[ncrn] | ((uint64_t)c->r[ncrn + 1] << 32); ncrn += 2; return v; } }
        ncrn = 4; nsaa = (nsaa + 7) & ~7u; uint64_t v = RD64(nsaa); nsaa += 8; return v;
    }
    int32_t i32() { return (int32_t)u32(); }
    int64_t i64() { return (int64_t)u64(); }
    float f32() { if (ns < 16) { float f; memcpy(&f, &c->v.s[ns++], 4); return f; } uint32_t v = RD32(nsaa); nsaa += 4; float f; memcpy(&f, &v, 4); return f; }
    double f64() { if (ns < 16) { ns = (ns + 1) & ~1u; double d; memcpy(&d, &c->v.s[ns], 8); ns += 2; return d; } nsaa = (nsaa + 7) & ~7u; double d; uint64_t v = RD64(nsaa); memcpy(&d, &v, 8); nsaa += 8; return d; }
};
// Variadic arguments: core registers and stack only (floats are passed as doubles in core regs).
struct VaList {
    Ctx* c = nullptr; uint32_t ncrn = 0, nsaa = 0;
    static VaList from_regs(Ctx* c, uint32_t fixed_words) { VaList v; v.c = c; v.ncrn = fixed_words; v.nsaa = c->r[13]; return v; }
    static VaList from_ap(uint32_t ap) { VaList v; v.ncrn = 4; v.nsaa = ap; return v; }
    uint32_t u32() { if (c && ncrn < 4) return c->r[ncrn++]; uint32_t x = RD32(nsaa); nsaa += 4; return x; }
    uint64_t u64() {
        if (c && ncrn < 4) { if (ncrn & 1) ncrn++; if (ncrn < 4) { uint64_t x = c->r[ncrn] | ((uint64_t)c->r[ncrn + 1] << 32); ncrn += 2; return x; } }
        ncrn = 4; nsaa = (nsaa + 7) & ~7u; uint64_t x = RD64(nsaa); nsaa += 8; return x;
    }
    double f64() { uint64_t x = u64(); double d; memcpy(&d, &x, 8); return d; }
};
inline void RET(Ctx* c, uint32_t v) { c->r[0] = v; }
inline void RET64(Ctx* c, uint64_t v) { c->r[0] = (uint32_t)v; c->r[1] = (uint32_t)(v >> 32); }
inline void RETF(Ctx* c, float f) { memcpy(&c->v.s[0], &f, 4); }
inline void RETD(Ctx* c, double d) { memcpy(&c->v.d[0], &d, 8); }

// ---------------------------------------------------------------------------------------
// Imports: handlers register under the demangled signature of the function they replace.
// ---------------------------------------------------------------------------------------
typedef void (*ImportFn)(Ctx*);
extern const char* g_last_import;
#include <cstdlib>
inline bool trace_on() { static const bool t = std::getenv("RECOMP_TRACE") != nullptr; return t; }   // debug logging, off unless RECOMP_TRACE is set        // demangled name of the import being served
void register_import(const char* demangled, ImportFn fn);
uint32_t loader_add_import(const std::string& name, ImportFn fn);   // new callable address for a function the game looked up by name
struct ImportReg { ImportReg(const char* d, ImportFn f) { register_import(d, f); } };
#define IMPORT_CAT2(a, b) a##b
#define IMPORT_CAT(a, b) IMPORT_CAT2(a, b)
#define IMPORT_I(sig, n) \
    static void IMPORT_CAT(imp_, n)(Ctx* c); \
    static ImportReg IMPORT_CAT(impreg_, n)(sig, IMPORT_CAT(imp_, n)); \
    static void IMPORT_CAT(imp_, n)(Ctx* c)
#define IMPORT(sig) IMPORT_I(sig, __COUNTER__)

// nn::Result values (module | description << 9)
enum : uint32_t { RESULT_OK = 0, RESULT_FS_PATH_NOT_FOUND = 0x202, RESULT_FS_PATH_ALREADY_EXISTS = 0x402, RESULT_GENERIC_ERROR = 0x1 };

// ---------------------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------------------
extern int g_log_level;      // 0 quiet, 1 normal, 2 trace every import call
void host_log(const char* fmt, ...);
RC_NORETURN void host_fatal(const char* fmt, ...);

// ---------------------------------------------------------------------------------------
// Configuration (set by main.cpp from the command line / launcher settings)
// ---------------------------------------------------------------------------------------
struct HostConfig {
    std::string main_nso, sdk_nso;     // the user's own game files
    std::string romfs_dir;             // extracted romfs folder, mounted as "rom:"
    std::string save_dir;              // host folder used for "save:"
    std::string language = "en-US";
};
extern HostConfig g_cfg;

// ---------------------------------------------------------------------------------------
// Loader / startup
// ---------------------------------------------------------------------------------------
bool loader_load_game();            // maps the module, applies relocations, fills import slots
uint32_t loader_find_export(const char* mangled);   // address of a symbol the game itself exports (0 if none)
uint32_t loader_init_array(std::vector<uint32_t>& out);
bool recomp_init_memory();
bool recomp_commit(uint32_t addr, uint32_t size);
bool recomp_readable(uint32_t addr, uint32_t size);
extern uint64_t g_readable_calls, g_readable_queries;   // for the timing lines

// Host-owned guest memory ("internal" arena): bump allocator for objects the game gets pointers to.
uint32_t internal_alloc(uint32_t size, uint32_t align = 16);

// ---------------------------------------------------------------------------------------
// Heap used for nn::mem::StandardAllocator and friends (operates on a guest memory range)
// ---------------------------------------------------------------------------------------
struct GuestHeap;
GuestHeap* heap_create(uint32_t base, uint32_t size);
uint32_t   heap_alloc(GuestHeap* h, uint32_t size, uint32_t align);
void       heap_free(GuestHeap* h, uint32_t ptr);
uint32_t   heap_realloc(GuestHeap* h, uint32_t ptr, uint32_t size);
uint32_t   heap_usable_size(GuestHeap* h, uint32_t ptr);

// ---------------------------------------------------------------------------------------
// Threads and synchronisation. Guest threads are host threads that take turns: exactly one
// runs guest code at a time and switches only where the game blocks (see sched.cpp).
// ---------------------------------------------------------------------------------------
struct GThread;
GThread* sched_current();
void sched_count_call(Ctx* c);      // the watchdog counts system calls per thread
void sched_run_main(uint32_t entry, uint32_t arg, uint32_t stack_top);   // runs the main guest thread to completion
void guest_yield();
void sched_sleep_ns(int64_t ns);
// Waits until pred() is true (checked under the scheduler lock) or the timeout passes. ns < 0 waits forever.
bool sched_wait(const char* what, int64_t timeout_ns, bool (*pred)(void*), void* arg);
void sched_notify();
int64_t host_ticks();        // 19.2 MHz system tick, like the Switch
extern const int64_t TICK_FREQ;

// Thread management used by the nn::os implementation (sched.cpp).
GThread* sched_create(uint32_t entry, uint32_t arg, uint32_t stack_top, const char* name);
bool sched_finished(GThread* t);
int  sched_id(GThread* t);
void sched_set_name(GThread* t, const char* name);
