// Minimal runtime: guest memory, indirect call dispatch, failure reporting.
#include "recomp.h"
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

uint8_t* g_mem = nullptr;

// Reserve the 4 GiB guest window. On Linux the whole range is usable at once (untouched
// pages cost nothing); on Windows we reserve it and commit pieces with recomp_commit().
bool recomp_init_memory() {
#ifdef _WIN32
    g_mem = (uint8_t*)VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_READWRITE);
#else
    void* p = mmap(nullptr, 0x100000000ull, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    g_mem = p == MAP_FAILED ? nullptr : (uint8_t*)p;
    if (g_mem) mprotect(g_mem, 0x10000, PROT_NONE);   // like the Switch: reading or writing near address 0 is an error
#endif
    return g_mem != nullptr;
}
bool recomp_commit(uint32_t addr, uint32_t size) {
#ifdef _WIN32
    return VirtualAlloc(g_mem + addr, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
    (void)addr; (void)size; return true;
#endif
}

// True when every page of [addr, addr+size) is committed and readable (used by diagnostics that peek at guest memory).
// VirtualQuery is slow on the big committed heap (it walks the page tables), and the graphics replay asks several times per draw,
// so the committed ranges it finds are remembered. Guest memory is never decommitted, so a remembered range stays valid.
uint64_t g_readable_calls = 0, g_readable_queries = 0;
#ifdef _WIN32
static thread_local uint64_t t_rlo[16], t_rhi[16]; static thread_local int t_rn = 0, t_rnext = 0;
#endif
bool recomp_readable(uint32_t addr, uint32_t size) {
#ifdef _WIN32
    g_readable_calls++;
    uint64_t a = addr, end = a + size;
    while (a < end) {
        bool hit = false;
        for (int i = 0; i < t_rn; i++) if (a >= t_rlo[i] && a < t_rhi[i]) { a = t_rhi[i]; hit = true; break; }
        if (hit) continue;
        g_readable_queries++;
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(g_mem + a, &mbi, sizeof mbi)) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        uint64_t lo = (uint64_t)((uint8_t*)mbi.BaseAddress - g_mem), hi = lo + mbi.RegionSize;
        int slot = t_rn < 16 ? t_rn++ : (t_rnext++ & 15);
        t_rlo[slot] = lo; t_rhi[slot] = hi;
        a = hi;
    }
    return true;
#else
    (void)addr; (void)size; return true;
#endif
}

#include "host.h"
extern uint32_t g_slot_count;
void import_dispatch(Ctx* c, uint32_t idx);
static inline uintptr_t host_rbp() { uintptr_t x; __asm__ volatile("movq %%rbp, %0" : "=r"(x)); return x; }
static inline void set_host_rbp(uintptr_t x) { __asm__ volatile("movq %0, %%rbp" :: "r"(x)); }
void quicksave_note_call(Ctx* c); void quicksave_note_start(Ctx* c);      // patch 368: imports_fs.cpp
void call_guest(Ctx* c, uint32_t addr) {
    if (addr == 0x60826bf4u) quicksave_note_call(c);
    if (addr == 0x6082a20cu) quicksave_note_start(c);      // patch 368: who asks the game to start a save      // patch 368: the game's save-file job (load, save...): its arguments are noted for the F5 quick save
    if (addr - GUEST_SLOT_BASE < g_slot_count * GUEST_SLOT_SIZE) { import_dispatch(c, (addr - GUEST_SLOT_BASE) / GUEST_SLOT_SIZE); return; }
    uint32_t lo = 0, hi = g_func_count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (g_funcs[mid].addr < addr) lo = mid + 1; else hi = mid;
    }
    if (lo < g_func_count && g_funcs[lo].addr == addr) {
        // rbp must come back unchanged from any call; a translated function that breaks that is what has been crashing the game
        uintptr_t rb0 = host_rbp(); g_funcs[lo].fn(c); uintptr_t rb1 = host_rbp();
        if (rb0 != rb1) { static int n; if (n++ < 20) host_log("[HOST BUG] translated function %08x returned with the host frame pointer changed (%p -> %p); repaired", addr, (void*)rb0, (void*)rb1); set_host_rbp(rb0); }
        return; }
    std::fprintf(stderr, "call_guest: no function at 0x%08x  (lr=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x sp=0x%08x)\n", addr, c->r[14], c->r[0], c->r[1], c->r[2], c->r[3], c->r[13]);
    {   // debugging aid: the registers that survive the call, and what r4 points at (often "this")
        std::fprintf(stderr, "    r4=0x%08x r5=0x%08x r6=0x%08x r7=0x%08x r8=0x%08x\n", c->r[4], c->r[5], c->r[6], c->r[7], c->r[8]);
        uint32_t o = c->r[4]; if (o > 0x1000 && o < 0xfffff000u) {
            uint32_t m = RD32(o + 0x38); std::fprintf(stderr, "    [r4+0x38]=0x%08x", m);
            if (m > 0x1000 && m < 0xfffff000u) { uint32_t vt = RD32(m); std::fprintf(stderr, "  its vtable=0x%08x", vt); }
            std::fprintf(stderr, "\n");
            std::fprintf(stderr, "    [r4]=0x%08x  [[r4]+0x64]=0x%08x\n", RD32(o), RD32(RD32(o) + 0x64));
        }
    }
    {   uint32_t o = c->r[7]; if (o > 0x1000 && o < 0xfffff000u) { uint32_t q = RD32(o); std::fprintf(stderr, "    [r7]=0x%08x:", q); if (q > 0x1000 && q < 0xfffff000u) for (int i = 0; i < 10; i++) std::fprintf(stderr, " %08x", RD32(q + i * 4)); std::fprintf(stderr, "\n"); } }
    {   // a rough back-trace: words on the guest stack that look like return addresses
        std::fprintf(stderr, "    stack scan (return addresses):");
        int n = 0;
        for (uint32_t a = c->r[13]; a < c->r[13] + 0x1000 && n < 14; a += 4) {
            uint32_t v = RD32(a);
            if (v > GUEST_IMAGE_BASE && v < 0x609ae990u && (v & 3) == 0) {
                uint32_t prev = RD32(v - 4);
                if ((prev & 0x0f000000) == 0x0b000000 || (prev & 0x0ffffff0) == 0x012fff30) { std::fprintf(stderr, " %08x", v); n++; }
            }
        }
        std::fprintf(stderr, "\n");
    }
    std::abort();
}
void recomp_unimpl(uint32_t addr, const char* what) {
    std::fprintf(stderr, "recomp: untranslated instruction at 0x%08x: %s\n", addr, what);
    std::abort();
}
void recomp_bad_jump(uint32_t from, uint32_t to) {
    std::fprintf(stderr, "recomp: jump from 0x%08x to 0x%08x has no translation\n", from, to);
    std::abort();
}
void recomp_svc(Ctx*, uint32_t imm) {
    std::fprintf(stderr, "recomp: svc #%u is not supported\n", imm);
    std::abort();
}
