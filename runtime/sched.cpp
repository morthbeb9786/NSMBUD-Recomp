// Cooperative scheduler: guest threads are host threads, but exactly one runs guest code at
// a time and control changes hands only where the game blocks, sleeps or yields. That keeps
// the "exclusive store always succeeds" model of the lifted atomics correct.
#include "host.h"
#include <thread>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <deque>
#include <algorithm>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <pthread.h>
#endif

const int64_t TICK_FREQ = 19200000;
static int64_t mono_ns() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
int64_t host_ticks() {
    static const int64_t t0 = mono_ns();
    int64_t ns = mono_ns() - t0 + 1000000000ll;     // never start at zero
    return (ns / 1000) * TICK_FREQ / 1000000;
}

enum { TS_READY, TS_RUNNING, TS_BLOCKED, TS_FINISHED };
struct GThread {
    Ctx ctx;
    int id = 0, state = TS_READY;
    std::string name;
    uint32_t entry = 0, arg = 0, stack_top = 0;
    bool (*pred)(void*) = nullptr; void* parg = nullptr;
    int64_t deadline = -1; bool timed_out = false; const char* what = nullptr;
    uint64_t calls = 0, prev_calls = 0;      // system calls made by this thread (for the watchdog)
    Ctx* live = nullptr;                     // the context of this thread's latest system call (guest_call works on a copy)
    std::condition_variable cv;
    std::unique_lock<std::mutex>* lk = nullptr;
};

static std::mutex g_big;
static std::condition_variable g_idle_cv;
static std::vector<GThread*> g_threads;
static GThread* g_owner = nullptr;
static thread_local GThread* t_cur = nullptr;
static std::mutex g_exit_mu; static std::condition_variable g_exit_cv; static bool g_exit = false;

GThread* sched_current() { return t_cur; }
extern volatile int g_quicksave_run; extern volatile uint32_t g_task_watch; void quicksave_poll(Ctx* c); void quicksave_watch(Ctx* c);      // patch 368: imports_fs.cpp
void sched_count_call(Ctx* c) { if (t_cur) { t_cur->calls++; t_cur->live = c; } if (g_quicksave_run) quicksave_poll(c); if (g_task_watch) quicksave_watch(c); }

static void switch_away(GThread* me, std::unique_lock<std::mutex>& lk) {
    bool reported = false;
    for (;;) {
        int64_t now = mono_ns(), next_deadline = -1;
        size_t n = g_threads.size();
        size_t start = 0;
        for (size_t i = 0; i < n; i++) if (g_threads[i] == me) start = i + 1;
        GThread* pick = nullptr; size_t alive = 0;
        for (size_t k = 0; k < n; k++) {
            GThread* t = g_threads[(start + k) % n];
            if (t->state == TS_FINISHED) continue;
            alive++;
            if (t->state == TS_BLOCKED) {
                if (t->pred && t->pred(t->parg)) { t->state = TS_READY; t->timed_out = false; }
                else if (t->deadline >= 0) {
                    if (now >= t->deadline) { t->state = TS_READY; t->timed_out = true; }
                    else if (next_deadline < 0 || t->deadline < next_deadline) next_deadline = t->deadline;
                }
            }
            if (t->state == TS_READY && !pick) pick = t;
        }
        if (pick) { pick->state = TS_RUNNING; g_owner = pick; if (pick != me) pick->cv.notify_one(); return; }
        if (alive == 0) return;
        if (next_deadline >= 0) {
            g_idle_cv.wait_for(lk, std::chrono::nanoseconds(next_deadline - now));
        } else if (g_idle_cv.wait_for(lk, std::chrono::seconds(8)) == std::cv_status::timeout && !reported) {
            reported = true;
            host_log("scheduler: every guest thread is blocked and nothing can wake them. Threads:");
            for (GThread* t : g_threads)
                if (t->state != TS_FINISHED) host_log("  thread %d '%s' waiting on: %s", t->id, t->name.c_str(), t->what ? t->what : "?");
        }
    }
}

bool sched_wait(const char* what, int64_t timeout_ns, bool (*pred)(void*), void* arg) {
    GThread* me = t_cur;
    if (pred && pred(arg)) return true;
    if (timeout_ns == 0) return false;
    me->pred = pred; me->parg = arg; me->what = what; me->timed_out = false;
    me->deadline = timeout_ns < 0 ? -1 : mono_ns() + timeout_ns;
    me->state = TS_BLOCKED;
    switch_away(me, *me->lk);
    me->cv.wait(*me->lk, [&] { return g_owner == me; });
    me->what = nullptr; me->pred = nullptr;
    return !me->timed_out;
}
void sched_sleep_ns(int64_t ns) { if (ns <= 0) { guest_yield(); return; } sched_wait("sleep", ns, nullptr, nullptr); }
void guest_yield() {
    GThread* me = t_cur;
    me->state = TS_READY;
    switch_away(me, *me->lk);
    me->cv.wait(*me->lk, [&] { return g_owner == me; });
}
void sched_notify() { g_idle_cv.notify_all(); }

// ---- host thread creation with a chosen stack size ---------------------------------------
struct StartInfo { void (*fn)(void*); void* arg; };
#ifdef _WIN32
static DWORD WINAPI host_thread_tramp(LPVOID p) { StartInfo s = *(StartInfo*)p; delete (StartInfo*)p; s.fn(s.arg); return 0; }
static void spawn_host_thread(void (*fn)(void*), void* arg, size_t stack) {
    HANDLE h = CreateThread(nullptr, stack, host_thread_tramp, new StartInfo{fn, arg}, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) host_fatal("cannot create a host thread");
    CloseHandle(h);
}
#else
static void* host_thread_tramp(void* p) { StartInfo s = *(StartInfo*)p; delete (StartInfo*)p; s.fn(s.arg); return nullptr; }
static void spawn_host_thread(void (*fn)(void*), void* arg, size_t stack) {
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, stack);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    if (pthread_create(&th, &at, host_thread_tramp, new StartInfo{fn, arg})) host_fatal("cannot create a host thread");
}
#endif

void (*g_boot)(Ctx*) = nullptr;
static int g_next_id = 1;
static const size_t HOST_STACK = 256u << 20;     // the lifted code recurses like the original

static void thread_body(void* p) {
    GThread* t = (GThread*)p;
    std::unique_lock<std::mutex> lk(g_big);
    t_cur = t; t->lk = &lk;
    t->cv.wait(lk, [&] { return g_owner == t; });
    t->ctx.r[13] = t->stack_top; t->ctx.r[0] = t->arg; t->ctx.r[14] = 0;
    if (t->entry == 0 && g_boot) g_boot(&t->ctx); else call_guest(&t->ctx, t->entry);
    t->state = TS_FINISHED;
    if (t->id == 1) {                      // the main guest thread returned: the game is done
        host_log("main thread finished");
        std::fflush(stdout); std::fflush(stderr);
        std::_Exit(0);
    }
    switch_away(t, lk);
}

GThread* sched_create(uint32_t entry, uint32_t arg, uint32_t stack_top, const char* name) {
    GThread* t = new GThread();
    t->id = g_next_id++; t->entry = entry; t->arg = arg; t->stack_top = stack_top; t->name = name ? name : "";
    memset(&t->ctx, 0, sizeof t->ctx);
    t->state = TS_READY;
    g_threads.push_back(t);
    spawn_host_thread(thread_body, t, HOST_STACK);
    return t;
}
bool sched_finished(GThread* t) { return t->state == TS_FINISHED; }
int sched_id(GThread* t) { return t->id; }
void sched_set_name(GThread* t, const char* n) { t->name = n ? n : ""; }

void sched_run_main(uint32_t entry, uint32_t arg, uint32_t stack_top) {
    {
        std::unique_lock<std::mutex> lk(g_big);
        GThread* t = new GThread();
        t->id = g_next_id++; t->entry = entry; t->arg = arg; t->stack_top = stack_top; t->name = "main";
        memset(&t->ctx, 0, sizeof t->ctx);
        t->state = TS_RUNNING; g_owner = t;
        g_threads.push_back(t);
        spawn_host_thread(thread_body, t, HOST_STACK);
    }
    std::unique_lock<std::mutex> lk(g_exit_mu);
    g_exit_cv.wait(lk, [] { return g_exit; });
}

void sched_note_ctx(Ctx* c) { if (t_cur) t_cur->live = c; }
static std::string chain_of(const Ctx& lc, int maxn) {   // return addresses on a guest stack
    std::string chain; int cnt = 0; uint32_t sp = lc.r[13];
    for (uint32_t a = sp; sp && a < sp + 0x8000 && cnt < maxn; a += 4) {
        uint32_t v; memcpy(&v, g_mem + a, 4);
        if (v > 0x60000000u && v < 0x609ae990u && (v & 3) == 0) { uint32_t pv; memcpy(&pv, g_mem + v - 4, 4);
            if ((pv & 0x0f000000) == 0x0b000000 || (pv & 0x0ffffff0) == 0x012fff30) { char b[16]; snprintf(b, sizeof b, " %08x", v); chain += b; cnt++; } }
    }
    return chain;
}
std::string sched_chain_now(int maxn) { return (t_cur && t_cur->live) ? chain_of(*t_cur->live, maxn) : std::string(" (no context)"); }
const char* ev_describe(void* p);
void ev_dump_similar(uint32_t init_lr); uint32_t ev_init_lr(void* p); void job_ring_dump();
void sched_dump() {   // diagnostics only: read without the lock
    static const char* st[] = {"ready", "running", "blocked", "finished"};
    for (size_t ti = 0; ti < g_threads.size(); ti++) {   // patch 311: index loop with a null check. The game starts threads while this report runs, and the old range loop read a stale list and crashed the game.
        GThread* t = g_threads[ti];
        if (!t || t->state == TS_FINISHED) continue;
        std::string chain;      // return addresses on this thread's guest stack as of its last system call
        const Ctx& lc = t->live ? *t->live : t->ctx;
        { char b[24]; snprintf(b, sizeof b, " [sp %08x]", lc.r[13]); chain += b; }
        chain += chain_of(lc, 24);
        uint64_t dc = t->calls - t->prev_calls; t->prev_calls = t->calls;
        host_log("    thread %d '%s' (entry %08x): %s%s%s  +%llu calls  in:%s", t->id, t->name.c_str(), t->entry, st[t->state], t->what ? " on " : "", t->what ? t->what : "", (unsigned long long)dc, chain.c_str());
        if (t->state == TS_BLOCKED && t->what && !strcmp(t->what, "event") && t->parg) host_log("        waiting for %s; timeout: %s; lr %08x", ev_describe(t->parg), t->deadline < 0 ? "none" : "yes", lc.r[14]);
        if (t->state == TS_BLOCKED && t->what && !strcmp(t->what, "event") && t->parg) { ev_dump_similar(ev_init_lr(t->parg)); static bool ring_done = false; if (!ring_done) { ring_done = true; job_ring_dump(); } }
    }
}
