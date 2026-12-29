#include <csignal>
#include <filesystem>
#include <string>
#include <exception>
// Entry point: loads the user's own game files, starts the guest the way Horizon would
// (nninitStartup, static constructors, nnMain) and runs it until nnMain returns.
#include "host.h"
#include "display.h"
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#include <cpuid.h>
#if __has_include("buildinfo.h")
#include "buildinfo.h"
#endif
#ifndef NSMBUD_BUILD_PATCH
#define NSMBUD_BUILD_PATCH "patch unknown"
#endif
#ifndef NSMBUD_BUILD_VERSION
#define NSMBUD_BUILD_VERSION "unknown"
#endif
// What this PC is, written at the top of the run log, so a report from another machine says what it was run on.
static void log_system_info(const std::string& game, const std::string& save) {
    SetProcessDPIAware();
    char brand[49] = {0}; unsigned a, b, c, d;
    for (unsigned i = 0; i < 3; i++) if (__get_cpuid(0x80000002 + i, &a, &b, &c, &d)) memcpy(brand + i * 16, &a, 4), memcpy(brand + i * 16 + 4, &b, 4), memcpy(brand + i * 16 + 8, &c, 4), memcpy(brand + i * 16 + 12, &d, 4);
    typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*); OSVERSIONINFOW v = {sizeof v};
    if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) if (auto f = (RtlGetVersionFn)GetProcAddress(nt, "RtlGetVersion")) f(&v);
    MEMORYSTATUSEX m = {sizeof m}; GlobalMemoryStatusEx(&m); SYSTEM_INFO si; GetSystemInfo(&si);
    HDC dc = GetDC(nullptr); int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 0, hz = dc ? GetDeviceCaps(dc, VREFRESH) : 0; if (dc) ReleaseDC(nullptr, dc);
    host_log("system: Windows %lu.%lu build %lu, %u logical processors, %s", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, si.dwNumberOfProcessors, brand[0] ? brand : "unknown processor");
    host_log("system: %.1f GB of memory (%.1f GB free)", m.ullTotalPhys / 1073741824.0, m.ullAvailPhys / 1073741824.0);
    host_log("system: main screen %dx%d at %d dpi (%d%% scaling), %d Hz, %d screen(s)", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), dpi, dpi * 100 / 96, hz, GetSystemMetrics(SM_CMONITORS));
#ifdef __VERSION__
    host_log("system: built with %s", __VERSION__);
#endif
    host_log("system: build id: %s, release %s, compiled %s %s", NSMBUD_BUILD_PATCH, NSMBUD_BUILD_VERSION, __DATE__, __TIME__);   // patch 315: both come from patch.txt and the launcher version, written by the build
    { std::string sw; if (char* env = GetEnvironmentStringsA()) { for (char* e = env; *e; e += strlen(e) + 1) if (!strncmp(e, "NSMBUD_", 7)) { sw += e; sw += "  "; } FreeEnvironmentStringsA(env); }
      host_log("system: NSMBUD_ switches set in the environment: %s", sw.empty() ? "none" : sw.c_str()); }
    host_log("system: game folder %s, save folder %s", game.c_str(), save.c_str());
}
#endif
uint32_t g_mem_trace = 0;   // debugging aid: index of the last traced load (set by instrumented translated code)

// Debugging aid: instrumented translated functions record their arguments here on entry; a crash prints the last few.
struct EntryRec { uint32_t fn, r0, r1, r2, r3, lr; };
static EntryRec g_entries[96]; static unsigned g_entry_n = 0;
void entry_log(uint32_t fn, uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3, uint32_t lr) {
    EntryRec& e = g_entries[g_entry_n++ % 96]; e.fn = fn; e.r0 = r0; e.r1 = r1; e.r2 = r2; e.r3 = r3; e.lr = lr;
}
static void print_entries() {
    if (!g_entry_n) return;
    unsigned total = g_entry_n < 96 ? g_entry_n : 96;
    fprintf(stderr, "    recent calls into traced functions (newest first):\n");
    for (unsigned i = 0; i < total && i < 48; i++) {
        const EntryRec& e = g_entries[(g_entry_n - 1 - i) % 96];
        fprintf(stderr, "      f_%08x r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x\n", e.fn, e.r0, e.r1, e.r2, e.r3, e.lr);
    }
}

// Name the translated functions on a host call stack: every translated function is a real host function, so the
// host back-trace is the game's call chain.
static void print_guest_chain(void** frames, int n) {
    fprintf(stderr, "    call chain (innermost first):");
    uint32_t last = 0; int shown = 0;
    for (int i = 0; i < n && shown < 40; i++) {
        uintptr_t pc = (uintptr_t)frames[i], best = 0; uint32_t ga = 0;
        for (size_t k = 0; k < g_func_count; k++) { uintptr_t f = (uintptr_t)g_funcs[k].fn; if (f <= pc && f > best) { best = f; ga = g_funcs[k].addr; } }
        if (best && pc - best < 0x40000 && ga != last) { fprintf(stderr, " %08x", ga); last = ga; shown++; }
    }
    fprintf(stderr, "\n");
}
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <thread>
#include <chrono>
extern const char* g_last_import; extern uint32_t g_last_sp, g_last_lr;
// Name the function (and source line) holding a host address, using the .pdb that is built next to the .exe.
#include <dbghelp.h>
static bool g_sym_ok = false, g_sym_tried = false;
static void print_host_symbol(const char* label, uintptr_t pc) {
    uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr); if (pc < base) return;
    unsigned rva = (unsigned)(pc - base);
    if (!g_sym_tried) { g_sym_tried = true; SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS); g_sym_ok = SymInitialize(GetCurrentProcess(), nullptr, TRUE) != FALSE; }
    if (g_sym_ok) {
        alignas(8) char buf[sizeof(SYMBOL_INFO) + 300] = {}; SYMBOL_INFO* si = (SYMBOL_INFO*)buf; si->SizeOfStruct = sizeof(SYMBOL_INFO); si->MaxNameLen = 299;
        DWORD64 disp = 0;
        if (SymFromAddr(GetCurrentProcess(), (DWORD64)pc, &disp, si)) {
            IMAGEHLP_LINE64 ln = {}; ln.SizeOfStruct = sizeof ln; DWORD ld = 0;
            if (SymGetLineFromAddr64(GetCurrentProcess(), (DWORD64)pc, &ld, &ln)) fprintf(stderr, "    %s: %s + 0x%llx  (%s line %lu, exe offset 0x%x)\n", label, si->Name, (unsigned long long)disp, ln.FileName, (unsigned long)ln.LineNumber, rva);
            else fprintf(stderr, "    %s: %s + 0x%llx  (exe offset 0x%x)\n", label, si->Name, (unsigned long long)disp, rva);
            return;
        }
    }
    fprintf(stderr, "    %s: exe offset 0x%x (no symbol found: the .pdb is missing or does not cover this code)\n", label, rva);
}
// Windows closes a crashed console program without a word; say what happened instead.
static LONG WINAPI crash_report(EXCEPTION_POINTERS* ep) {
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    fprintf(stderr, "\n*** CRASH: exception 0x%08lx at host address %p\n", (unsigned long)r->ExceptionCode, r->ExceptionAddress);
#ifdef _WIN64
    if (ep->ContextRecord) { CONTEXT* x = ep->ContextRecord;
        fprintf(stderr, "    registers: rsp=%p rbp=%p rbx=%p rsi=%p rdi=%p r13=%p%s%s\n", (void*)x->Rsp, (void*)x->Rbp, (void*)x->Rbx, (void*)x->Rsi, (void*)x->Rdi, (void*)x->R13,
            (x->Rsp & 15) ? "  [rsp NOT 16-byte aligned]" : "", ((x->Rbp + 0xf0) & 15) ? "  [rbp+0xf0 NOT 16-byte aligned]" : ""); }
#endif
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        uintptr_t a = (uintptr_t)r->ExceptionInformation[1];
        const char* kind = r->ExceptionInformation[0] == 0 ? "read" : r->ExceptionInformation[0] == 1 ? "write" : "execute";
        fprintf(stderr, "    tried to %s host address 0x%p", kind, (void*)a);
        if (g_mem && a >= (uintptr_t)g_mem && a < (uintptr_t)g_mem + 0x100000000ull) fprintf(stderr, "  = GUEST address 0x%08x (memory not committed / not mapped)", (unsigned)(a - (uintptr_t)g_mem));
        fprintf(stderr, "\n");
    }
    {   // which translated function was running? the one whose code starts nearest below the crash address
        uintptr_t pc = (uintptr_t)r->ExceptionAddress, best = 0; uint32_t best_addr = 0;
        for (size_t i = 0; i < g_func_count; i++) { uintptr_t f = (uintptr_t)g_funcs[i].fn; if (f <= pc && f > best) { best = f; best_addr = g_funcs[i].addr; } }
        if (best && pc - best < 0x20000) fprintf(stderr, "    in translated function 0x%08x (+0x%x host bytes)\n", best_addr, (unsigned)(pc - best));
    }
    print_host_symbol("crashed in host function", (uintptr_t)r->ExceptionAddress);
    {   // rough back-trace of the faulting thread: values on its stack that point into our own code
        uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr); uintptr_t imgsz = 0; { auto* dos = (PIMAGE_DOS_HEADER)base; auto* nt = (PIMAGE_NT_HEADERS)(base + dos->e_lfanew); imgsz = nt->OptionalHeader.SizeOfImage; }
        const uintptr_t* sp = (const uintptr_t*)ep->ContextRecord->Rsp; int shown = 0; uintptr_t lastv = 0;
        for (int i = 0; i < 0x300 && shown < 14; i++) { uintptr_t v; if (IsBadReadPtr(sp + i, 8)) break; v = sp[i]; if (v > base && v < base + imgsz && v != lastv) { print_host_symbol("on its stack", v); lastv = v; shown++; } }
    }
    fprintf(stderr, "    last system call the game made: %s\n", g_last_import);
    if (g_mem_trace) fprintf(stderr, "    last traced load index: %u\n", g_mem_trace);
    print_entries();
    if (g_last_sp) {   // return addresses on the guest stack as of that call: a rough back-trace
        fprintf(stderr, "    guest stack at that call (lr=%08x):", g_last_lr);
        int n = 0;
        for (uint32_t a = g_last_sp; a < g_last_sp + 0x2000 && n < 24; a += 4) {
            uint32_t v; memcpy(&v, g_mem + a, 4);
            if (v > 0x60000000u && v < 0x609ae990u && (v & 3) == 0) {
                uint32_t prev; memcpy(&prev, g_mem + v - 4, 4);
                if ((prev & 0x0f000000) == 0x0b000000 || (prev & 0x0ffffff0) == 0x012fff30) { fprintf(stderr, " %08x", v); n++; }
            }
        }
        fprintf(stderr, "\n");
    }
    { void* fr[64]; int n = (int)CaptureStackBackTrace(0, 64, fr, nullptr); print_guest_chain(fr, n); }
    fprintf(stderr, "    guest window base %p\n", (void*)g_mem);
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

extern void (*g_boot)(Ctx*);
uint32_t guest_call(Ctx* c, uint32_t addr, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);
uint32_t loader_import_slot(const char* demangled);
void os_set_main_stack(uint32_t base, uint32_t size);

static void boot(Ctx* c) {
    const uint32_t stack_size = 8u << 20;
    os_set_main_stack(GUEST_STACKS, stack_size);

    // The SDK fills this in at start-up; our own SDK replacement does it here.  5 ms, as an int64 of nanoseconds.
    uint32_t vib = loader_import_slot("nn::hid::VibrationNode::DefaultVibrationSampleInterval");
    if (vib) WR64(vib, 5000000ull);
    // Controller ids are constants in the SDK: No1..No4 are 0..3.
    { static const char* const ids[4] = {"nn::hid::NpadId::No1", "nn::hid::NpadId::No2", "nn::hid::NpadId::No3", "nn::hid::NpadId::No4"};
      for (uint32_t i = 0; i < 4; i++) { uint32_t a = loader_import_slot(ids[i]); if (a) WR32(a, i); } }

    uint32_t init = loader_find_export("nninitStartup");
    uint32_t main_fn = loader_find_export("nnMain");
    if (!init || !main_fn) host_fatal("the game does not export nninitStartup / nnMain");

    host_log("boot: nninitStartup (0x%08x)", init);
    c->r[13] = GUEST_STACKS + stack_size;
    guest_call(c, init, 0, 0, 0, 0);

    std::vector<uint32_t> ctors; loader_init_array(ctors);
    host_log("boot: %zu static constructors", ctors.size());
    int n = 0;
    for (uint32_t f : ctors) {
        if (f == 0 || f == 0xffffffffu) continue;
        if (g_log_level >= 2) host_log("ctor %d: 0x%08x", n, f);
        c->r[13] = GUEST_STACKS + stack_size;
        guest_call(c, f, 0, 0, 0, 0); n++;
    }
    host_log("boot: nnMain (0x%08x)", main_fn);
    c->r[13] = GUEST_STACKS + stack_size;
    guest_call(c, main_fn, 0, 0, 0, 0);
    host_log("boot: nnMain returned");
}

#ifndef _WIN32
#include <csignal>
#include <execinfo.h>
#include <ucontext.h>
#include <unistd.h>
extern const char* g_last_import; extern uint32_t g_last_sp, g_last_lr;
static void segv_report(int, siginfo_t* si, void* uc_) {
    ucontext_t* uc = (ucontext_t*)uc_;
    uintptr_t pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP], a = (uintptr_t)si->si_addr;
    fprintf(stderr, "\n*** CRASH: signal at host address %p\n", (void*)pc);
    if (g_mem && a >= (uintptr_t)g_mem && a < (uintptr_t)g_mem + 0x100000000ull) fprintf(stderr, "    touched GUEST address 0x%08x\n", (unsigned)(a - (uintptr_t)g_mem));
    uintptr_t best = 0; uint32_t best_addr = 0;
    for (size_t i = 0; i < g_func_count; i++) { uintptr_t f = (uintptr_t)g_funcs[i].fn; if (f <= pc && f > best) { best = f; best_addr = g_funcs[i].addr; } }
    if (best && pc - best < 0x20000) fprintf(stderr, "    in translated function 0x%08x (+0x%x host bytes)\n", best_addr, (unsigned)(pc - best));
    fprintf(stderr, "    last system call the game made: %s\n    guest stack at that call (lr=%08x):", g_last_import, g_last_lr);
    int n = 0;
    for (uint32_t s = g_last_sp; s && s < g_last_sp + 0x2000 && n < 24; s += 4) {
        uint32_t v; memcpy(&v, g_mem + s, 4);
        if (v > 0x60000000u && v < 0x609ae990u && (v & 3) == 0) { uint32_t p; memcpy(&p, g_mem + v - 4, 4); if ((p & 0x0f000000) == 0x0b000000 || (p & 0x0ffffff0) == 0x012fff30) { fprintf(stderr, " %08x", v); n++; } }
    }
    fprintf(stderr, "\n");
    { void* fr[64]; int n = backtrace(fr, 64); print_guest_chain(fr, n); }
    _exit(139);
}
static void install_segv() {
    static char altstack[1 << 16]; stack_t ss; ss.ss_sp = altstack; ss.ss_size = sizeof altstack; ss.ss_flags = 0; sigaltstack(&ss, nullptr);
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = segv_report; sa.sa_flags = SA_SIGINFO | SA_ONSTACK; sigaction(SIGSEGV, &sa, nullptr);
}
#endif

#ifdef _WIN32
// Ways a program can vanish without the crash report above running: a stack overflow, a "fast fail" (the C library gave up), a damaged heap,
// abort(), an uncaught C++ exception, or a plain exit(). Each one now leaves a line in the log.
static LONG WINAPI fatal_first_chance(EXCEPTION_POINTERS* ep) {
    DWORD c = ep->ExceptionRecord->ExceptionCode;
    if (c == EXCEPTION_ACCESS_VIOLATION || c == EXCEPTION_ILLEGAL_INSTRUCTION || c == EXCEPTION_INT_DIVIDE_BY_ZERO) {   // our own code faulted: nothing recovers from that, and the normal crash hook was not called last time, so report it here
        HMODULE self = GetModuleHandleA(nullptr), at = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ep->ExceptionRecord->ExceptionAddress, &at) && at == self) { crash_report(ep); fflush(stderr); ExitProcess(0xC0000005); }
    }
    if (c == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 1 && ep->ExceptionRecord->ExceptionInformation[0] == 8) {   // patch 160: the program jumped to an address that holds no code (a bad function pointer): the normal crash hook did not run for this, so report it here, with the stack
        crash_report(ep); fflush(stderr); ExitProcess(0xC0000005);
    }
    if (c == EXCEPTION_ACCESS_VIOLATION) {   // a memcpy/memset inside the C runtime hit a bad address: that is our host code's bug, and the caller's stack is what we need
        HMODULE m = nullptr; char path[260] = "";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ep->ExceptionRecord->ExceptionAddress, &m) && m) GetModuleFileNameA(m, path, sizeof path);
        for (char* q = path; *q; q++) if (*q >= 'A' && *q <= 'Z') *q += 32;
        if (strstr(path, "vcruntime") || strstr(path, "ucrtbase") || strstr(path, "msvcp")) { crash_report(ep); fflush(stderr); ExitProcess(0xC0000005); }
    }
    if ((c & 0xF0000000) == 0xC0000000 && c != 0xC0000005 + 0x7fffffff) {   // any serious exception, even one something else may handle: say where it came from
        static volatile LONG nlog = 0; static void* seen[16]; LONG k = nlog;
        void* at = ep->ExceptionRecord->ExceptionAddress; bool dup = false; for (LONG i = 0; i < k && i < 16; i++) if (seen[i] == at) dup = true;
        if (!dup && k < 16) { seen[k] = at; InterlockedIncrement(&nlog); HMODULE m = nullptr; char mn[260] = "?"; if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)at, &m) && m) GetModuleFileNameA(m, mn, sizeof mn);
            fprintf(stderr, "\nexception 0x%08lx at host address %p in %s (first chance; the program may still handle it)\n", (unsigned long)c, at, mn); }
    }
    if (c == 0xC00000FD || c == 0xC0000409 || c == 0xC0000374 || c == 0xC000001D || c == 0xC0000094) {
        const char* what = c == 0xC00000FD ? "a stack overflow (a thread ran out of stack)" : c == 0xC0000409 ? "a fast-fail (the C library detected a corrupted stack or heap and gave up)" : c == 0xC0000374 ? "heap corruption" : c == 0xC000001D ? "an illegal instruction" : "an integer divide by zero";
        fprintf(stderr, "\n*** FATAL: Windows is ending the game because of %s: exception 0x%08lx at host address %p\n    last system call the game made: %s\n", what, (unsigned long)c, ep->ExceptionRecord->ExceptionAddress, g_last_import);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static void on_abort(int) { fprintf(stderr, "\n*** FATAL: abort() was called. Last system call the game made: %s\n", g_last_import); fflush(stderr); _exit(3); }
static void on_terminate() {
    try { auto e = std::current_exception(); if (e) std::rethrow_exception(e); } catch (const std::exception& x) { fprintf(stderr, "\n*** FATAL: an uncaught C++ exception: %s\n", x.what()); } catch (...) { fprintf(stderr, "\n*** FATAL: an uncaught C++ exception of unknown type\n"); }
    fprintf(stderr, "    last system call the game made: %s\n", g_last_import); fflush(stderr); _exit(4);
}
static void on_exit_note() { fprintf(stderr, "\nprocess exit: exit() ran (the program ended on its own, not through a crash). Last system call the game made: %s\n", g_last_import); }
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
    SetUnhandledExceptionFilter(crash_report);
    AddVectoredExceptionHandler(1, fatal_first_chance); signal(SIGABRT, on_abort); std::set_terminate(on_terminate); atexit(on_exit_note);
#else
    install_segv();
#endif
    setvbuf(stderr, nullptr, _IONBF, 0);
#ifdef _WIN32
    for (int i = 1; i + 1 < argc; i++) if (std::string(argv[i]) == "--wait-pid") {   // patch 279: started by the Restart game button: wait here until the old copy has closed, so the log and save files are free
        HANDLE ph = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(argv[i + 1], nullptr, 10));
        if (ph) { WaitForSingleObject(ph, 15000); CloseHandle(ph); }
    }
#endif
    for (int i = 1; i + 1 < argc; i++) if (std::string(argv[i]) == "--log") {     // write the log to a file (the installed shortcut uses this)
        std::string lp = argv[i + 1];
        try {
            std::filesystem::path p(lp);
            if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
            std::filesystem::path prev = p.parent_path() / "run-previous.log";
            std::error_code ec; if (std::filesystem::exists(p, ec)) { std::filesystem::remove(prev, ec); std::filesystem::rename(p, prev, ec); }
        } catch (...) {}
        if (freopen(lp.c_str(), "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0);
#ifdef _WIN32
        FreeConsole();
#endif
        break;
    }
    std::string game, save;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--game-dir" && i + 1 < argc) game = argv[++i];
        else if (a == "--save-dir" && i + 1 < argc) save = argv[++i];
        else if (a == "--language" && i + 1 < argc) g_cfg.language = argv[++i];
        else if (a == "--fullscreen") g_display_opt.fullscreen = true;
        else if (a == "--windowed") g_display_opt.fullscreen = false;
        else if (a == "--no-window") g_display_opt.enabled = false;
        else if (a == "--xlate-all") { extern bool g_xlate_all; g_xlate_all = true; }
        else if (a == "--capture-nvn" && i + 1 < argc) { extern uint64_t g_cap_from, g_cap_to; g_cap_from = strtoull(argv[++i], nullptr, 10); g_cap_to = g_cap_from + 2; }
        else if (a == "-v") g_log_level = 2;
        else if (a == "-q") g_log_level = 0;
        else if (a == "--log" && i + 1 < argc) ++i;       // handled above, before the other options
        else if (a == "--wait-pid" && i + 1 < argc) ++i;   // handled above (patch 279)
        else { fprintf(stderr, "usage: %s --game-dir <folder with exefs and romfs> [--save-dir <folder>] [--language en-US] [--fullscreen|--windowed] [--no-window] [--capture-nvn FRAME] [-v|-q]\n", argv[0]); return 2; }
    }
    if (game.empty()) { fprintf(stderr, "usage: %s --game-dir <folder with exefs and romfs> [--save-dir <folder>]\n", argv[0]); return 2; }
    if (save.empty()) save = game + "/save";
    g_cfg.main_nso = game + "/exefs/main"; g_cfg.sdk_nso = game + "/exefs/sdk";
    g_cfg.romfs_dir = game + "/romfs"; g_cfg.save_dir = save;
#ifdef _WIN32
    log_system_info(game, save);
#endif
    if (!recomp_init_memory()) return 1;
    if (!loader_load_game()) return 1;
    recomp_commit(GUEST_STACKS, (8u << 20) + 0x10000);   // a little slack above the top, in case the game reads past it
    g_boot = boot;
    display_start();
    { extern void loader_start_watchdog(); loader_start_watchdog(); }
#ifdef _WIN32
    if (getenv("NSMBUD_HEAPCHECK")) {   // patch 165: ask Windows every 250 ms whether the program's memory heap has been damaged, and say so the moment it has, with the frame and the last system call
        std::thread([] {
            extern uint64_t g_frames; bool said = false;
            for (;;) { std::this_thread::sleep_for(std::chrono::milliseconds(250));
                if (!said && !HeapValidate(GetProcessHeap(), 0, nullptr)) { said = true; fprintf(stderr, "\n*** HEAP DAMAGED: first noticed at frame %llu; last system call the game made: %s\n", (unsigned long long)g_frames, g_last_import ? g_last_import : "?"); fflush(stderr); } }
        }).detach();
        host_log("heap check is on (NSMBUD_HEAPCHECK): the heap is checked four times a second");
    }
#endif
    sched_run_main(0, 0, GUEST_STACKS + (8u << 20));
    return 0;
}
