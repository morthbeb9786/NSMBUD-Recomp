#include <cstdarg>
// nn::os (threads, events, mutexes, queues, memory), nn::mem, nn::lmem, nn::diag, nn::time,
// nn::oe, nn::settings, nn::account, nn::prepo and the small nn::util helpers.
#include "host.h"
#include <unordered_map>
#include <deque>
#include <ctime>
#include <chrono>
#include <thread>

uint32_t guest_call(Ctx* c, uint32_t addr, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);
std::string guest_format(const char* fmt, VaList& va);

static int64_t ns_to_ticks(int64_t ns) { return (ns / 625) * 12 + (ns % 625) * 12 / 625; }
static int64_t ticks_to_ns(int64_t t) { return (t / 12) * 625 + (t % 12) * 625 / 12; }
static int64_t now_ns() { using namespace std::chrono; return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count(); }

// ================================================================================ memory ====
static uint32_t g_heap_size = 0, g_heap_used = 0;
IMPORT("nn::os::SetMemoryHeapSize(unsigned int)") {
    uint32_t sz = c->r[0];
    if (sz > 0x90000000u) { host_log("os: heap size 0x%x clamped", sz); sz = 0x90000000u; }
    recomp_commit(GUEST_HEAP, sz); g_heap_size = sz; RET(c, 0);
}
IMPORT("nn::os::AllocateMemoryBlock(unsigned int*, unsigned int)") {
    uint32_t out = c->r[0], sz = c->r[1];
    uint32_t aligned = (sz + 0x1fffff) & ~0x1fffffu;
    if (g_heap_used + aligned > g_heap_size) { host_log("os: AllocateMemoryBlock(0x%x) does not fit in the 0x%x byte heap", sz, g_heap_size); RET(c, 0x1); return; }
    WR32(out, GUEST_HEAP + g_heap_used); g_heap_used += aligned; RET(c, 0);
}
IMPORT("nn::os::QueryMemoryInfo(nn::os::MemoryInfo*)") {
    uint32_t p = c->r[0]; memset(HP(p), 0, 0x20);
    WR64(p + 0, 0x80000000ull); WR64(p + 8, g_heap_used + 0x1000000ull); WR64(p + 16, 0x11000000ull + g_heap_size); WR64(p + 24, 0x05000000ull + g_heap_used);
    RET(c, 0);
}

// ============================================================================= objects =====
struct EventObj { bool signaled = false, manual = false; int64_t period = 0, next = 0; uint32_t addr = 0, init_lr = 0; uint64_t signals = 0, waits = 0; int last_signaler = 0; std::string init_chain, wait_chain; int init_thread = 0; uint64_t created_seq = 0; };
std::string sched_chain_now(int maxn);
static std::unordered_map<uint32_t, EventObj*> g_events;
static uint64_t g_ev_seq = 0;       // job tracing: starts once the game has made 400 events; the newest 300 lines are kept and printed when a freeze is reported
static bool tr_on() { return g_ev_seq >= 400; }
static int cur_tid() { return sched_current() ? sched_id(sched_current()) : 0; }
static char g_ring[300][220]; static uint64_t g_ring_n = 0;
static void ring_add(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vsnprintf(g_ring[g_ring_n % 300], 220, fmt, ap); va_end(ap); g_ring_n++; }
void job_ring_dump() { uint64_t n = g_ring_n, from = n > 300 ? n - 300 : 0; host_log("    the last %llu job events before this report:", (unsigned long long)(n - from)); for (uint64_t i = from; i < n; i++) host_log("      [job] %s", g_ring[i % 300]); }
static void qtrace(const char* what, uint32_t qa, uint32_t v) {
    if (!tr_on() || qa == 0x752270bc || qa == 0x60cc8d58 || qa == 0x60cc8e0c) return;      // the frame-pacing queues are left out: they fire every frame
    ring_add("thread %d %s queue %08x value %08x", cur_tid(), what, qa, v); }
static EventObj* ev(uint32_t a) { auto& e = g_events[a]; if (!e) { e = new EventObj(); e->addr = a; } return e; }
static void ev_note_signal(EventObj* e) { if (tr_on()) { if (e->init_lr == 0x60907fd4 && e->created_seq >= 400) ring_add("thread %d signalled event %08x from%s", cur_tid(), e->addr, sched_chain_now(5).c_str()); else ring_add("thread %d signalled event %08x", cur_tid(), e->addr); } e->signals++; if (sched_current()) e->last_signaler = sched_id(sched_current()); }
const char* ev_describe(void* p) { static char b[900]; EventObj* e = (EventObj*)p; snprintf(b, sizeof b, "event %08x (created from guest code at %08x, %s, signalled %llu times so far, last by thread %d, waited on %llu times)\n        created in:%s\n        (created by thread %d)\n        waited in:%s", e->addr, e->init_lr, e->period ? "periodic" : e->manual ? "manual reset" : "auto reset", (unsigned long long)e->signals, e->last_signaler, (unsigned long long)e->waits, e->init_chain.c_str(), e->init_thread, e->wait_chain.c_str()); return b; }
uint32_t ev_init_lr(void* p) { return ((EventObj*)p)->init_lr; }
void ev_dump_similar(uint32_t init_lr) {   // diagnostics: what happened to the other events made by the same code
    int n = 0; for (auto& kv : g_events) { EventObj* e = kv.second; if (e->init_lr != init_lr) continue; if (n++ >= 40) break;
        host_log("        sibling event %08x: made by thread %d (#%llu), signalled %llu times (last by thread %d), waited on %llu times", e->addr, e->init_thread, (unsigned long long)e->created_seq, (unsigned long long)e->signals, e->last_signaler, (unsigned long long)e->waits); }
}
static bool ev_ready(void* p) {
    EventObj* e = (EventObj*)p;
    if (e->period) return now_ns() >= e->next;
    return e->signaled;
}
static void ev_consume(EventObj* e) {
    if (e->period) { int64_t n = now_ns(); e->next += e->period; if (e->next < n) e->next = n + e->period; return; }
    if (!e->manual) e->signaled = false;
}
static bool ev_wait(EventObj* e, int64_t timeout_ns) {
    if (e->period) {
        int64_t d = e->next - now_ns();
        if (d > 0) { if (timeout_ns >= 0 && timeout_ns < d) { sched_sleep_ns(timeout_ns); return false; } sched_sleep_ns(d); }
        ev_consume(e); return true;
    }
    e->waits++;
    if (!e->signaled) { e->wait_chain = sched_chain_now(16); if (tr_on()) ring_add("thread %d waits for event %08x", cur_tid(), e->addr); }
    if (!sched_wait("event", timeout_ns, ev_ready, e)) return false;
    ev_consume(e); return true;
}
// Event, LightEvent and SystemEvent share one implementation.
static void ev_init(Ctx* c) { EventObj* e = ev(c->r[0]); e->init_lr = c->r[14]; e->init_chain = sched_chain_now(8); e->init_thread = sched_current() ? sched_id(sched_current()) : 0; e->created_seq = ++g_ev_seq; e->signals = 0; e->waits = 0; e->signaled = c->r[1] & 0xff; e->manual = c->r[2] == 0; e->period = 0; }
IMPORT("nn::os::InitializeEvent(nn::os::EventType*, bool, nn::os::EventClearMode)") { ev_init(c); }
IMPORT("nn::os::InitializeLightEvent(nn::os::LightEventType*, bool, nn::os::EventClearMode)") { ev_init(c); }
IMPORT("nn::os::SignalEvent(nn::os::EventType*)") { EventObj* e = ev(c->r[0]); e->signaled = true; ev_note_signal(e); sched_notify(); }
IMPORT("nn::os::SignalLightEvent(nn::os::LightEventType*)") { EventObj* e = ev(c->r[0]); e->signaled = true; ev_note_signal(e); sched_notify(); }
IMPORT("nn::os::ClearEvent(nn::os::EventType*)") { ev(c->r[0])->signaled = false; }
IMPORT("nn::os::ClearLightEvent(nn::os::LightEventType*)") { ev(c->r[0])->signaled = false; }
IMPORT("nn::os::WaitEvent(nn::os::EventType*)") { ev_wait(ev(c->r[0]), -1); }
IMPORT("nn::os::WaitLightEvent(nn::os::LightEventType*)") { ev_wait(ev(c->r[0]), -1); }
IMPORT("nn::os::TryWaitEvent(nn::os::EventType*)") { EventObj* e = ev(c->r[0]); if (ev_ready(e)) { ev_consume(e); RET(c, 1); } else RET(c, 0); }
IMPORT("nn::os::FinalizeEvent(nn::os::EventType*)") { g_events.erase(c->r[0]); }
IMPORT("nn::os::FinalizeLightEvent(nn::os::LightEventType*)") { g_events.erase(c->r[0]); }
IMPORT("nn::os::WaitSystemEvent(nn::os::SystemEventType*)") { ev_wait(ev(c->r[0]), -1); }
IMPORT("nn::os::TimedWaitSystemEvent(nn::os::SystemEventType*, nn::TimeSpan)") { Args a(c); uint32_t p = a.u32(); int64_t t = a.i64(); RET(c, ev_wait(ev(p), t < 0 ? 0 : t) ? 1 : 0); }
IMPORT("nn::os::DestroySystemEvent(nn::os::SystemEventType*)") { g_events.erase(c->r[0]); }
uint32_t os_make_vsync_event(uint32_t addr) { EventObj* e = ev(addr); e->period = 16666667; e->next = now_ns() + e->period; return addr; }
uint32_t os_make_periodic_event(uint32_t addr, int64_t period_ns) { EventObj* e = ev(addr); e->signaled = false; e->manual = false; e->period = period_ns; e->next = now_ns() + e->period; return addr; }

struct MutexObj { GThread* owner = nullptr; int count = 0; bool recursive = true; };
static std::unordered_map<uint32_t, MutexObj*> g_mutexes;
static MutexObj* mx(uint32_t a) { auto& m = g_mutexes[a]; if (!m) m = new MutexObj(); return m; }
static bool mx_free(void* p) { return ((MutexObj*)p)->owner == nullptr; }
IMPORT("nn::os::InitializeMutex(nn::os::MutexType*, bool, int)") { MutexObj* m = mx(c->r[0]); m->recursive = c->r[1] & 0xff; m->owner = nullptr; m->count = 0; }
IMPORT("nn::os::FinalizeMutex(nn::os::MutexType*)") { g_mutexes.erase(c->r[0]); }
IMPORT("nn::os::LockMutex(nn::os::MutexType*)") {
    MutexObj* m = mx(c->r[0]); GThread* me = sched_current();
    if (m->owner == me) { if (!m->recursive) host_fatal("os: non-recursive mutex 0x%08x locked twice by one thread", c->r[0]); m->count++; return; }
    sched_wait("mutex", -1, mx_free, m); m->owner = me; m->count = 1;
}
IMPORT("nn::os::TryLockMutex(nn::os::MutexType*)") {
    MutexObj* m = mx(c->r[0]); GThread* me = sched_current();
    if (m->owner == me) { m->count++; RET(c, 1); } else if (!m->owner) { m->owner = me; m->count = 1; RET(c, 1); } else RET(c, 0);
}
IMPORT("nn::os::UnlockMutex(nn::os::MutexType*)") {
    MutexObj* m = mx(c->r[0]);
    if (m->owner != sched_current()) { host_log("os: UnlockMutex(0x%08x) by a thread that does not own it", c->r[0]); return; }
    if (--m->count == 0) { m->owner = nullptr; sched_notify(); }
}

struct QueueObj { std::deque<uint32_t> q; uint32_t cap = 0; uint64_t sends = 0, recvs = 0, prev_s = 0, prev_r = 0; };
static std::unordered_map<uint32_t, QueueObj*> g_queues;
static QueueObj* mq(uint32_t a) { auto& q = g_queues[a]; if (!q) q = new QueueObj(); return q; }
static bool mq_nonempty(void* p) { return !((QueueObj*)p)->q.empty(); }
static bool mq_notfull(void* p) { QueueObj* q = (QueueObj*)p; return q->q.size() < q->cap; }
IMPORT("nn::os::InitializeMessageQueue(nn::os::MessageQueueType*, unsigned int*, unsigned int)") { QueueObj* q = mq(c->r[0]); q->cap = c->r[2]; q->q.clear(); }
IMPORT("nn::os::FinalizeMessageQueue(nn::os::MessageQueueType*)") { g_queues.erase(c->r[0]); }
IMPORT("nn::os::SendMessageQueue(nn::os::MessageQueueType*, unsigned int)") { QueueObj* q = mq(c->r[0]); uint32_t v = c->r[1]; sched_wait("queue send", -1, mq_notfull, q); q->sends++; q->q.push_back(v); qtrace("sent to", c->r[0], v); sched_notify(); }
IMPORT("nn::os::TrySendMessageQueue(nn::os::MessageQueueType*, unsigned int)") { QueueObj* q = mq(c->r[0]); if (q->q.size() >= q->cap) { RET(c, 0); return; } q->sends++; q->q.push_back(c->r[1]); qtrace("try-sent to", c->r[0], c->r[1]); sched_notify(); RET(c, 1); }
IMPORT("nn::os::JamMessageQueue(nn::os::MessageQueueType*, unsigned int)") { QueueObj* q = mq(c->r[0]); uint32_t v = c->r[1]; sched_wait("queue jam", -1, mq_notfull, q); q->q.push_front(v); sched_notify(); }
IMPORT("nn::os::TryJamMessageQueue(nn::os::MessageQueueType*, unsigned int)") { QueueObj* q = mq(c->r[0]); if (q->q.size() >= q->cap) { RET(c, 0); return; } q->q.push_front(c->r[1]); sched_notify(); RET(c, 1); }
IMPORT("nn::os::ReceiveMessageQueue(unsigned int*, nn::os::MessageQueueType*)") { uint32_t out = c->r[0]; QueueObj* q = mq(c->r[1]); sched_wait("queue receive", -1, mq_nonempty, q); q->recvs++; WR32(out, q->q.front()); qtrace("received from", c->r[1], q->q.front()); q->q.pop_front(); sched_notify(); }
IMPORT("nn::os::TryReceiveMessageQueue(unsigned int*, nn::os::MessageQueueType*)") { uint32_t out = c->r[0]; QueueObj* q = mq(c->r[1]); if (q->q.empty()) { RET(c, 0); return; } q->recvs++; WR32(out, q->q.front()); q->q.pop_front(); sched_notify(); RET(c, 1); }

// ================================================================================ threads ====
struct ThreadRec { GThread* t = nullptr; uint32_t entry = 0, arg = 0, stack = 0, stack_size = 0; std::string name; int prio = 16; int core = 0; };
static std::unordered_map<uint32_t, ThreadRec*> g_thread_objs;          // by guest ThreadType address
static std::unordered_map<GThread*, uint32_t> g_obj_of;
static std::unordered_map<GThread*, std::pair<uint32_t, uint32_t>> g_stack_of;
void os_set_main_stack(uint32_t base, uint32_t size) { g_stack_of[sched_current()] = {base, size}; }

static void create_thread(Ctx* c, bool with_core) {
    Args a(c); uint32_t obj = a.u32(), fn = a.u32(), arg = a.u32(), stack = a.u32(), ssz = a.u32(); int prio = a.i32(); int core = with_core ? a.i32() : 0;
    ThreadRec* r = new ThreadRec(); r->entry = fn; r->arg = arg; r->stack = stack; r->stack_size = ssz; r->prio = prio; r->core = core >= 0 && core < 4 ? core : 0;
    g_thread_objs[obj] = r; host_log("os: thread object %08x created for entry %08x, ideal core %d", obj, fn, r->core); RET(c, 0);
}
IMPORT("nn::os::CreateThread(nn::os::ThreadType*, void (*)(void*), void*, void*, unsigned int, int)") { create_thread(c, false); }
IMPORT("nn::os::CreateThread(nn::os::ThreadType*, void (*)(void*), void*, void*, unsigned int, int, int)") { create_thread(c, true); }
IMPORT("nn::os::StartThread(nn::os::ThreadType*)") {
    uint32_t obj = c->r[0]; ThreadRec* r = g_thread_objs[obj];
    if (!r) host_fatal("os: StartThread on a thread that was never created");
    if (!r->stack) { host_log("os: thread without a stack; giving it 1 MiB"); r->stack = GUEST_STACKS + 0x2000000u + (uint32_t)g_thread_objs.size() * 0x100000u; r->stack_size = 0x100000; recomp_commit(r->stack, r->stack_size); }
    r->t = sched_create(r->entry, r->arg, (r->stack + r->stack_size) & ~7u, r->name.c_str());
    g_obj_of[r->t] = obj; g_stack_of[r->t] = {r->stack, r->stack_size};
    host_log("os: thread %d started: '%s' entry=%08x arg=%08x stack=%08x+%x object=%08x", sched_id(r->t), r->name.c_str(), r->entry, r->arg, r->stack, r->stack_size, obj);
    if (g_log_level >= 2) host_log("os: thread started: entry=0x%08x arg=0x%08x stack=0x%08x+0x%x prio=%d name='%s'", r->entry, r->arg, r->stack, r->stack_size, r->prio, r->name.c_str());
    sched_notify();
}
static bool thread_done(void* p) { return sched_finished(((ThreadRec*)p)->t); }
IMPORT("nn::os::WaitThread(nn::os::ThreadType*)") { ThreadRec* r = g_thread_objs[c->r[0]]; if (r && r->t) sched_wait("thread join", -1, thread_done, r); }
IMPORT("nn::os::DestroyThread(nn::os::ThreadType*)") { g_thread_objs.erase(c->r[0]); }
IMPORT("nn::os::GetCurrentThread()") {
    GThread* me = sched_current(); auto it = g_obj_of.find(me);
    if (it == g_obj_of.end()) { uint32_t o = internal_alloc(0x200, 16); memset(HP(o), 0, 0x200); g_obj_of[me] = o; ThreadRec* r = new ThreadRec(); r->t = me; r->name = "main"; g_thread_objs[o] = r; it = g_obj_of.find(me); }
    RET(c, it->second);
}
IMPORT("nn::os::GetThreadId(nn::os::ThreadType const*)") { RET64(c, 0x1000 + (c->r[0] >> 4 & 0xfff)); }
IMPORT("nn::os::ChangeThreadPriority(nn::os::ThreadType*, int)") { ThreadRec* r = g_thread_objs[c->r[0]]; int old = r ? r->prio : 16; if (r) r->prio = (int)c->r[1]; RET(c, (uint32_t)old); }
IMPORT("nn::os::GetThreadPriority(nn::os::ThreadType const*)") { ThreadRec* r = g_thread_objs[c->r[0]]; RET(c, (uint32_t)(r ? r->prio : 16)); }
IMPORT("nn::os::SetThreadName(nn::os::ThreadType*, char const*)") { ThreadRec* r = g_thread_objs[c->r[0]]; if (r) { r->name = GS(c->r[1]); if (r->t) sched_set_name(r->t, r->name.c_str()); } }
IMPORT("nn::os::SetThreadNamePointer(nn::os::ThreadType*, char const*)") { ThreadRec* r = g_thread_objs[c->r[0]]; if (r) { r->name = GS(c->r[1]); if (r->t) sched_set_name(r->t, r->name.c_str()); } }
IMPORT("nn::os::SetThreadCoreMask(nn::os::ThreadType*, int, unsigned long long)") {   // r0 = thread, r1 = ideal core, r2/r3 = 64-bit affinity mask
    ThreadRec* r = g_thread_objs[c->r[0]]; if (!r) return;
    int core = (int)c->r[1]; if (core < 0 || core > 3) { uint32_t m = c->r[2]; core = 0; for (int i = 0; i < 4; i++) if (m >> i & 1) { core = i; break; } }
    r->core = core; host_log("os: thread object %08x moved to core %d (mask %08x)", c->r[0], core, c->r[2]);
}
IMPORT("nn::os::GetThreadAvailableCoreMask()") { RET64(c, 7); }
IMPORT("nn::os::GetCurrentCoreNumber()") {   // each game thread reports the core it was created on; the game uses this to pick its slot in the job system
    auto it = g_obj_of.find(sched_current()); int core = 0;
    if (it != g_obj_of.end()) { auto t = g_thread_objs.find(it->second); if (t != g_thread_objs.end() && t->second) core = t->second->core; }
    RET(c, (uint32_t)core);
}
IMPORT("nn::os::YieldThread()") { guest_yield(); }
IMPORT("nn::os::SleepThread(nn::TimeSpan)") { Args a(c); sched_sleep_ns(a.i64()); }
IMPORT("nn::os::GetCurrentStackInfo(unsigned int*, unsigned int*)") {
    auto it = g_stack_of.find(sched_current()); uint32_t b = 0, s = 0; if (it != g_stack_of.end()) { b = it->second.first; s = it->second.second; }
    WR32(c->r[0], b); WR32(c->r[1], s);
}
static thread_local std::unordered_map<uint32_t, uint32_t> t_tls;
static uint32_t g_next_tls = 1;
IMPORT("nn::os::AllocateTlsSlot(nn::os::TlsSlot*, void (*)(unsigned int))") { if (trace_on()) host_log("[trace] AllocateTlsSlot -> %u (lr=%08x)", g_next_tls, c->r[14]); WR32(c->r[0], g_next_tls++); RET(c, 0); }
IMPORT("nn::os::FreeTlsSlot(nn::os::TlsSlot)") {}
IMPORT("nn::os::GetTlsValue(nn::os::TlsSlot)") { if (trace_on()) host_log("[trace] GetTlsValue(%u) = %08x (lr=%08x, host thread %p)", c->r[0], t_tls[c->r[0]], c->r[14], (void*)&t_tls); RET(c, t_tls[c->r[0]]); }
IMPORT("nn::os::SetTlsValue(nn::os::TlsSlot, unsigned int)") { if (trace_on()) host_log("[trace] SetTlsValue(%u, %08x) (lr=%08x, host thread %p)", c->r[0], c->r[1], c->r[14], (void*)&t_tls); t_tls[c->r[0]] = c->r[1]; }

// ================================================================================== time =====
IMPORT("nn::os::GetSystemTick()") {
    int64_t t = host_ticks(); WR64(c->r[0], (uint64_t)t);
    if (c->r[14] == 0x608ead84u) {   // the game's main frame function, just after its calculation step: what state does it think it is in?
        static int n = 0, logged = 0; uint32_t o = c->r[4];
        if (++n % 30 == 0 && logged++ < 40 && recomp_readable(o, 0x200)) host_log("os: frame object %08x: state[+0x28]=%u flags[+0x15a]=%02x [+0x15b]=%02x [+0x15c]=%02x last frame ticks=%llu (+0xa0) paused?[+0x159]=%02x", o, RD32(o + 0x28), g_mem[o + 0x15a], g_mem[o + 0x15b], g_mem[o + 0x15c], (unsigned long long)(RD32(o + 0xa0) | ((uint64_t)RD32(o + 0xa4) << 32)), g_mem[o + 0x159]);
    }
    { static uint64_t calls = 0; static int64_t last = 0; static int logged = 0;      // does the game's clock keep running, and how often does it look at it?
      if (++calls % 600 == 0 && logged++ < 60) { host_log("os: clock: %llu looks so far; %.1f ms since the last report (thread %d)", (unsigned long long)calls, last ? (double)(t - last) * 1000.0 / (double)TICK_FREQ : 0.0, sched_current() ? sched_id(sched_current()) : -1); last = t; } }
    guest_yield();
}
IMPORT("nn::os::GetSystemTickFrequency()") { RET64(c, (uint64_t)TICK_FREQ); }
IMPORT("nn::os::ConvertToTick(nn::TimeSpan)") { Args a(c); uint32_t out = a.u32(); int64_t ns = a.i64(); WR64(out, (uint64_t)ns_to_ticks(ns)); }
IMPORT("nn::os::ConvertToTimeSpan(nn::os::Tick)") { Args a(c); uint32_t out = a.u32(); int64_t t = a.i64(); WR64(out, (uint64_t)ticks_to_ns(t)); }
IMPORT("nn::os::GetHostArgc()") { RET(c, 0); }
IMPORT("nn::os::GetHostArgv()") { RET(c, 0); }
IMPORT("nn::time::Initialize()") { RET(c, 0); }
IMPORT("nn::time::IsInitialized()") { RET(c, 1); }
IMPORT("nn::time::StandardUserSystemClock::GetCurrentTime(nn::time::PosixTime*)") { WR64(c->r[0], (uint64_t)time(nullptr)); RET(c, 0); }
IMPORT("nn::time::ToCalendarTime(nn::time::CalendarTime*, nn::time::CalendarAdditionalInfo*, nn::time::PosixTime const&)") {
    uint32_t cal = c->r[0], info = c->r[1]; time_t t = (time_t)RD64(c->r[2]); struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    uint16_t y = (uint16_t)(tmv.tm_year + 1900); memcpy(HP(cal), &y, 2);
    g_mem[cal + 2] = (uint8_t)(tmv.tm_mon + 1); g_mem[cal + 3] = (uint8_t)tmv.tm_mday; g_mem[cal + 4] = (uint8_t)tmv.tm_hour; g_mem[cal + 5] = (uint8_t)tmv.tm_min; g_mem[cal + 6] = (uint8_t)tmv.tm_sec;
    if (info) { memset(HP(info), 0, 24); WR32(info, tmv.tm_wday); WR32(info + 4, tmv.tm_yday); memcpy(HP(info + 8), "local", 6); g_mem[info + 16] = tmv.tm_isdst > 0; }
    RET(c, 0);
}

// ================================================================================ allocators ==
struct AllocState { GuestHeap* heap = nullptr; };
static std::unordered_map<uint32_t, GuestHeap*> g_std_alloc;      // StandardAllocator object -> its heap
static GuestHeap* sa(uint32_t obj) { auto it = g_std_alloc.find(obj); if (it == g_std_alloc.end()) host_fatal("nn::mem::StandardAllocator used before Initialize (0x%08x)", obj); return it->second; }
IMPORT("nn::mem::StandardAllocator::StandardAllocator()") { RET(c, c->r[0]); }
IMPORT("nn::mem::StandardAllocator::StandardAllocator(void*, unsigned int)") { g_std_alloc[c->r[0]] = heap_create(c->r[1], c->r[2]); RET(c, c->r[0]); }
IMPORT("nn::mem::StandardAllocator::Initialize(void*, unsigned int)") { g_std_alloc[c->r[0]] = heap_create(c->r[1], c->r[2]); }
IMPORT("nn::mem::StandardAllocator::Allocate(unsigned int)") { RET(c, heap_alloc(sa(c->r[0]), c->r[1], 16)); }
IMPORT("nn::mem::StandardAllocator::Allocate(unsigned int, unsigned int)") { RET(c, heap_alloc(sa(c->r[0]), c->r[1], c->r[2])); }
IMPORT("nn::mem::StandardAllocator::Free(void*)") { heap_free(sa(c->r[0]), c->r[1]); }
IMPORT("nn::mem::StandardAllocator::Reallocate(void*, unsigned int)") { RET(c, heap_realloc(sa(c->r[0]), c->r[1], c->r[2])); }

struct FrameHeap { uint32_t base, size, cur; };
static std::unordered_map<uint32_t, FrameHeap> g_frame_heaps;
IMPORT("nn::lmem::CreateFrameHeap(void*, unsigned int, int)") { uint32_t b = c->r[0]; g_frame_heaps[b] = {b, c->r[1], b + 0x40}; RET(c, b); }
IMPORT("nn::lmem::AllocateFromFrameHeap(nn::lmem::detail::HeapHead*, unsigned int, int)") {
    FrameHeap& h = g_frame_heaps[c->r[0]]; int al = (int)c->r[2]; uint32_t align = al < 0 ? (uint32_t)-al : (uint32_t)al; if (align < 4) align = 4;
    uint32_t p = (h.cur + align - 1) & ~(align - 1);
    if (p + c->r[1] > h.base + h.size) { RET(c, 0); return; }
    h.cur = p + c->r[1]; RET(c, p);
}
IMPORT("nn::lmem::DestroyFrameHeap(nn::lmem::detail::HeapHead*)") { g_frame_heaps.erase(c->r[0]); }

// =================================================================================== diag ====
IMPORT("nn::diag::IsDebuggerAttached()") { RET(c, 0); }
IMPORT("nn::diag::detail::AbortImpl(char const*, char const*, char const*, int)") { host_fatal("game abort: %s  (%s, %s:%d)", GS(c->r[0]).c_str(), GS(c->r[1]).c_str(), GS(c->r[2]).c_str(), (int)c->r[3]); }
IMPORT("nn::diag::detail::AbortImpl(char const*, char const*, char const*, int, nn::Result const*, char const*, ...)") {
    Args a(c); std::string e = GS(a.u32()), f = GS(a.u32()), fl = GS(a.u32()); int line = a.i32(); uint32_t res = a.u32(); uint32_t fmt = a.u32();
    VaList va = VaList::from_regs(c, 0); va.ncrn = 4; va.nsaa = a.nsaa;
    std::string msg = fmt ? guest_format(HP(fmt), va) : "";
    host_fatal("game abort: %s  %s  (%s, %s:%d) result=0x%x", e.c_str(), msg.c_str(), f.c_str(), fl.c_str(), line, res ? RD32(res) : 0);
}
IMPORT("nn::diag::detail::OnAssertionFailure(nn::diag::AssertionType, char const*, char const*, char const*, int)") {
    Args a(c); a.u32(); std::string e = GS(a.u32()), f = GS(a.u32()), fl = GS(a.u32()); int line = a.i32();
    host_fatal("game assertion failed: %s  (%s, %s:%d)", e.c_str(), f.c_str(), fl.c_str(), line);
}
IMPORT("nn::diag::detail::LogImpl(nn::diag::LogMetaData const&, char const*, ...)") {
    VaList va = VaList::from_regs(c, 2); std::string s = guest_format(HP(c->r[1]), va);
    if (g_log_level >= 1) fprintf(stderr, "[game log] %s\n", s.c_str());
}
IMPORT("nn::detail::UnexpectedDefaultImpl(char const*, char const*, int)") { host_fatal("game: unexpected default case (%s, %s:%d)", GS(c->r[0]).c_str(), GS(c->r[1]).c_str(), (int)c->r[2]); }

// ============================================================================ applet / misc ===
IMPORT("nn::oe::Initialize()") {}
IMPORT("nn::oe::GetOperationMode()") { RET(c, 1); }                // 1 = console (docked) mode: the 1080p setup
IMPORT("nn::oe::GetPerformanceMode()") { RET(c, 0); }
IMPORT("nn::oe::TryPopNotificationMessage(unsigned int*)") { RET(c, 0); }
IMPORT("nn::oe::GetExpectedVolumeBalance(float*, float*)") { float one = 1.0f; memcpy(HP(c->r[0]), &one, 4); memcpy(HP(c->r[1]), &one, 4); }
IMPORT("nn::oe::SetExpectedVolumeBalance(float, float)") {}
IMPORT("nn::oe::SetFocusHandlingMode(nn::oe::FocusHandlingMode)") {}
IMPORT("nn::oe::SetOperationModeChangedNotificationEnabled(bool)") {}
IMPORT("nn::oe::SetPerformanceConfiguration(nn::oe::PerformanceMode, int)") {}
IMPORT("nn::oe::SetPerformanceModeChangedNotificationEnabled(bool)") {}
IMPORT("nn::oe::SetResumeNotificationEnabled(bool)") {}
IMPORT("nn::oe::EnterExitRequestHandlingSection()") {}
IMPORT("nn::oe::LeaveExitRequestHandlingSection()") {}
static int language_id(const std::string& s) {
    static const char* codes[] = {"ja","en-US","fr","de","it","es","zh-CN","ko","nl","pt","ru","zh-TW","en-GB","fr-CA","es-419","zh-Hans","zh-Hant"};
    for (int i = 0; i < 17; i++) if (s == codes[i]) return i;
    return 1;
}
// The game asks for the language as a nn::settings::LanguageCode: an 8 byte text such as "en-US" that is handed back through a pointer in r0
// (the game does mov r0, sp; bl GetDesiredLanguage, then compares it with LanguageCode::Make(each language)). Answering with a number left that
// text unset, nothing matched, and the game fell back to Japanese messages and fonts.
IMPORT("nn::oe::GetDesiredLanguage()") {
    static const char* codes[] = {"ja","en-US","fr","de","it","es","zh-CN","ko","nl","pt","ru","zh-TW","en-GB","fr-CA","es-419","zh-Hans","zh-Hant"};
    uint32_t out = c->r[0]; memset(HP(out), 0, 8); strncpy(HP(out), codes[language_id(g_cfg.language)], 8);
    static int n; if (n++ < 2) host_log("os: the game asked for the language: answered %s", codes[language_id(g_cfg.language)]);
    RET(c, out);
}
IMPORT("nn::settings::LanguageCode::Make(nn::settings::Language)") {
    static const char* codes[] = {"ja","en-US","fr","de","it","es","zh-CN","ko","nl","pt","ru","zh-TW","en-GB","fr-CA","es-419","zh-Hans","zh-Hant"};
    uint32_t out = c->r[0], l = c->r[1]; memset(HP(out), 0, 8); strncpy(HP(out), codes[l < 17 ? l : 1], 8); RET(c, out);
}
IMPORT("nn::settings::operator==(nn::settings::LanguageCode const&, nn::settings::LanguageCode const&)") { RET(c, memcmp(HP(c->r[0]), HP(c->r[1]), 8) == 0); }
IMPORT("nn::account::Initialize()") {}
IMPORT("nn::account::OpenPreselectedUser(nn::account::UserHandle*)") { memset(HP(c->r[0]), 0, 24); WR32(c->r[0], 0x1111); WR32(c->r[0] + 16, 1); RET(c, 0); }
IMPORT("nn::account::GetUserId(nn::account::Uid*, nn::account::UserHandle const&)") { WR64(c->r[0], 0x1111); WR64(c->r[0] + 8, 0x2222); RET(c, 0); }
IMPORT("nn::prepo::PlayReport::PlayReport()") { RET(c, c->r[0]); }
IMPORT("nn::prepo::PlayReport::Add(char const*, long long)") { RET(c, 0); }
IMPORT("nn::prepo::PlayReport::Save()") { RET(c, 0); }
IMPORT("nn::prepo::PlayReport::Save(nn::account::Uid const&)") { RET(c, 0); }
IMPORT("nn::prepo::PlayReport::SetBuffer(void*, unsigned int)") {}
IMPORT("nn::prepo::PlayReport::SetEventId(char const*)") { RET(c, 0); }

// ================================================================================ display =====
IMPORT("nn::vi::Initialize()") {}
IMPORT("nn::vi::OpenDefaultDisplay(nn::vi::Display**)") { static uint32_t d = 0; if (!d) { d = internal_alloc(0x100); } WR32(c->r[0], d); RET(c, 0); }
IMPORT("nn::vi::CreateLayer(nn::vi::Layer**, nn::vi::Display*)") { static uint32_t l = 0; if (!l) l = internal_alloc(0x100); WR32(c->r[0], l); RET(c, 0); }
IMPORT("nn::vi::GetNativeWindow(void**, nn::vi::Layer*)") { static uint32_t w = 0; if (!w) w = internal_alloc(0x100); WR32(c->r[0], w); RET(c, 0); }
IMPORT("nn::vi::SetLayerScalingMode(nn::vi::Layer*, nn::vi::ScalingMode)") { RET(c, 0); }
IMPORT("nn::vi::GetDisplayVsyncEvent(nn::os::SystemEventType*, nn::vi::Display*)") { os_make_vsync_event(c->r[0]); RET(c, 0); }
IMPORT("nv::InitializeGraphics(void*, unsigned int)") {}
IMPORT("nv::SetGraphicsAllocator(void* (*)(unsigned int, unsigned int, void*), void (*)(void*, void*), void* (*)(void*, unsigned int, void*), void*)") {}
IMPORT("nv::SetGraphicsDevtoolsAllocator(void* (*)(unsigned int, unsigned int, void*), void (*)(void*, void*), void* (*)(void*, unsigned int, void*), void*)") {}

// ---- diagnostics for the watchdog: which message queues are busy, and which mutexes are held -----------------------------
void mq_dump() {
    for (auto& kv : g_queues) { QueueObj* q = kv.second; uint64_t ds = q->sends - q->prev_s, dr = q->recvs - q->prev_r; q->prev_s = q->sends; q->prev_r = q->recvs;
        if (ds || dr || !q->q.empty()) host_log("    queue %08x: %zu waiting (capacity %u), +%llu sent, +%llu received", kv.first, q->q.size(), q->cap, (unsigned long long)ds, (unsigned long long)dr); }
}
void mx_dump() {
    for (auto& kv : g_mutexes) { MutexObj* m = kv.second; if (m->owner) host_log("    mutex %08x is held by thread %d (count %d)", kv.first, sched_id(m->owner), m->count); }
}
