// A small boundary-tag allocator that works inside a range of guest memory. Used for
// nn::mem::StandardAllocator and the malloc family the game builds on top of it.
#include "host.h"
#include <map>
#include <mutex>

struct GuestHeap { uint32_t base, size; uint32_t free_head; uint32_t used; };
// Block layout (all 16-byte aligned):  [u32 size|used][u32 prev_size][u32 next_free][u32 prev_free][payload...]
static const uint32_t HDR = 16, MINBLK = 32;
static inline uint32_t bsize(uint32_t b) { return RD32(b) & ~15u; }
static inline bool bused(uint32_t b) { return RD32(b) & 1; }

static void fl_remove(GuestHeap* h, uint32_t b) {
    uint32_t n = RD32(b + 8), p = RD32(b + 12);
    if (p) WR32(p + 8, n); else h->free_head = n;
    if (n) WR32(n + 12, p);
}
static void fl_insert(GuestHeap* h, uint32_t b) {
    WR32(b + 8, h->free_head); WR32(b + 12, 0);
    if (h->free_head) WR32(h->free_head + 12, b);
    h->free_head = b;
}
GuestHeap* heap_create(uint32_t base, uint32_t size) {
    GuestHeap* h = new GuestHeap();
    uint32_t b = (base + 15) & ~15u; size = (size - (b - base)) & ~15u;
    h->base = b; h->size = size; h->free_head = 0; h->used = 0;
    recomp_commit(b, size);
    WR32(b, size); WR32(b + 4, 0);
    fl_insert(h, b);
    return h;
}
uint32_t heap_alloc(GuestHeap* h, uint32_t size, uint32_t align) {
    if (align < 16) align = 16;
    uint32_t need = (size + HDR + 15) & ~15u; if (need < MINBLK) need = MINBLK;
    uint32_t extra = align > 16 ? align + HDR : 0;
    for (uint32_t b = h->free_head; b; b = RD32(b + 8)) {
        uint32_t bs = bsize(b);
        if (bs < need + extra) continue;
        fl_remove(h, b);
        uint32_t payload = b + HDR;
        if (extra) {
            // carve the leading part so the payload is aligned; keep it simple: leave it inside this block
            uint32_t aligned = (payload + align - 1) & ~(align - 1);
            if (aligned != payload) {
                // need space for a forwarding header just before `aligned`
                if (aligned - payload < HDR) aligned += align;
                if (bs < (aligned - payload) + need) { fl_insert(h, b); continue; }
                WR32(aligned - 4, 0xA11A0000u); WR32(aligned - 8, aligned - payload);
                payload = aligned;
            }
        }
        uint32_t blk_end_needed = (payload - HDR - b) + need;
        uint32_t take = blk_end_needed < bs ? blk_end_needed : bs;
        if (bs - take >= MINBLK) {
            uint32_t rest = b + take;
            WR32(rest, bs - take); WR32(rest + 4, take);
            uint32_t after = rest + (bs - take);
            if (after < h->base + h->size) WR32(after + 4, bs - take);
            fl_insert(h, rest);
        } else take = bs;
        WR32(b, take | 1);
        h->used += take;
        return payload;
    }
    return 0;
}
static uint32_t block_of(uint32_t ptr) {
    if (RD32(ptr - 4) == 0xA11A0000u && true) { uint32_t off = RD32(ptr - 8); return ptr - off - HDR; }
    return ptr - HDR;
}
void heap_free(GuestHeap* h, uint32_t ptr) {
    if (!ptr) return;
    uint32_t b = block_of(ptr), bs = bsize(b);
    if (!bused(b)) host_fatal("heap: double free of 0x%08x", ptr);
    h->used -= bs;
    // coalesce with the next block
    uint32_t nx = b + bs;
    if (nx < h->base + h->size && !bused(nx)) { fl_remove(h, nx); bs += bsize(nx); }
    // and with the previous one
    uint32_t ps = RD32(b + 4);
    if (ps && b > h->base) { uint32_t pb = b - ps; if (!bused(pb) && bsize(pb) == ps) { fl_remove(h, pb); b = pb; bs += ps; } }
    WR32(b, bs);
    uint32_t after = b + bs;
    if (after < h->base + h->size) WR32(after + 4, bs);
    fl_insert(h, b);
}
uint32_t heap_usable_size(GuestHeap*, uint32_t ptr) {
    if (!ptr) return 0;
    uint32_t b = block_of(ptr); return b + bsize(b) - ptr;
}
uint32_t heap_realloc(GuestHeap* h, uint32_t ptr, uint32_t size) {
    if (!ptr) return heap_alloc(h, size, 16);
    if (!size) { heap_free(h, ptr); return 0; }
    uint32_t old = heap_usable_size(h, ptr);
    if (size <= old) return ptr;
    uint32_t np = heap_alloc(h, size, 16);
    if (!np) return 0;
    memcpy(g_mem + np, g_mem + ptr, old);
    heap_free(h, ptr);
    return np;
}
