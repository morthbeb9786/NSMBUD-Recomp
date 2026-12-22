// Loads the game's own files (exefs/main, and exefs/sdk for its constant tables) into the
// guest address space and applies the dynamic relocations, exactly as the console's loader
// does. Nothing from the game is stored in this program; it all comes from the user's files.
#include "host.h"
#include <deque>
#include <map>
#include <unordered_map>
#include <set>
#include "shader_xlate.h"
#include <cstdlib>

HostConfig g_cfg;
int g_log_level = 1;
void host_log(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr);
}
void host_fatal(const char* fmt, ...) {
    fputs("FATAL: ", stderr);
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr);
    std::fflush(stderr); std::abort();
}

// ---------------------------------------------------------------------------------------
static bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
    out.resize((size_t)n);
    size_t got = n ? std::fread(out.data(), 1, (size_t)n, f) : 0;
    std::fclose(f);
    return got == (size_t)n;
}
// ---- SHA-256 (to make sure this is the game version the translated code was made from) ----
namespace {
struct Sha256 {
    uint32_t h[8]; uint64_t len = 0; uint8_t buf[64]; size_t fill = 0;
    Sha256() { static const uint32_t i0[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}; memcpy(h, i0, 32); }
    static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4*i] << 24 | p[4*i+1] << 16 | p[4*i+2] << 8 | p[4*i+3];
        for (int i = 16; i < 64; i++) { uint32_t s0 = ror(w[i-15],7) ^ ror(w[i-15],18) ^ (w[i-15] >> 3), s1 = ror(w[i-2],17) ^ ror(w[i-2],19) ^ (w[i-2] >> 10); w[i] = w[i-16] + s0 + w[i-7] + s1; }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t t1 = hh + (ror(e,6) ^ ror(e,11) ^ ror(e,25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            uint32_t t2 = (ror(a,2) ^ ror(a,13) ^ ror(a,22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    void update(const uint8_t* p, size_t n) {
        len += n;
        while (n) { size_t k = 64 - fill; if (k > n) k = n; memcpy(buf + fill, p, k); fill += k; p += k; n -= k; if (fill == 64) { block(buf); fill = 0; } }
    }
    std::string hex() {
        uint64_t bits = len * 8; uint8_t pad = 0x80; update(&pad, 1); uint8_t z = 0; while (fill != 56) update(&z, 1);
        uint8_t l[8]; for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i)); update(l, 8);
        char s[65]; for (int i = 0; i < 8; i++) snprintf(s + 8 * i, 9, "%08x", h[i]); return s;
    }
};
// ---- LZ4 block decompression ----
bool lz4_block(const uint8_t* src, size_t n, uint8_t* dst, size_t cap) {
    size_t i = 0, o = 0;
    while (i < n) {
        uint8_t tok = src[i++];
        size_t lit = tok >> 4;
        if (lit == 15) { uint8_t b; do { if (i >= n) return false; b = src[i++]; lit += b; } while (b == 255); }
        if (i + lit > n || o + lit > cap) return false;
        memcpy(dst + o, src + i, lit); i += lit; o += lit;
        if (i >= n) break;
        if (i + 2 > n) return false;
        size_t off = src[i] | (src[i + 1] << 8); i += 2;
        size_t ml = tok & 15;
        if (ml == 15) { uint8_t b; do { if (i >= n) return false; b = src[i++]; ml += b; } while (b == 255); }
        ml += 4;
        if (off == 0 || off > o || o + ml > cap) return false;
        for (size_t k = 0; k < ml; k++) { dst[o] = dst[o - off]; o++; }
    }
    return o == cap;
}
struct NsoInfo { uint32_t end = 0; uint32_t seg_mem[3], seg_size[3], bss = 0; };
// Unpacks an NSO into dst (which must have room for `end` bytes).
bool nso_unpack(const std::vector<uint8_t>& f, std::vector<uint8_t>& image, NsoInfo& ni) {
    if (f.size() < 0x100 || memcmp(f.data(), "NSO0", 4)) return false;
    auto u32 = [&](size_t o) { uint32_t v; memcpy(&v, f.data() + o, 4); return v; };
    uint32_t flags = u32(0xC);
    uint32_t end = 0;
    for (int i = 0; i < 3; i++) { ni.seg_mem[i] = u32(0x10 + 0x10 * i + 4); ni.seg_size[i] = u32(0x10 + 0x10 * i + 8); end = std::max(end, ni.seg_mem[i] + ni.seg_size[i]); }
    ni.bss = u32(0x3C); ni.end = end + ni.bss;
    image.assign(ni.end, 0);
    for (int i = 0; i < 3; i++) {
        uint32_t fo = u32(0x10 + 0x10 * i), csz = u32(0x60 + 4 * i);
        if ((size_t)fo + csz > f.size()) return false;
        if (flags & (1u << i)) { if (!lz4_block(f.data() + fo, csz, image.data() + ni.seg_mem[i], ni.seg_size[i])) return false; }
        else memcpy(image.data() + ni.seg_mem[i], f.data() + fo, std::min<size_t>(csz, ni.seg_size[i]));
    }
    return true;
}
} // namespace

// ---------------------------------------------------------------------------------------
// Imports
// ---------------------------------------------------------------------------------------
struct ImportInfo { std::string mangled, demangled; ImportFn fn = nullptr; bool is_data = false; bool warned = false; };
static std::deque<ImportInfo> g_imports;      // a deque: handlers may add imports while one is running
static std::unordered_map<std::string, ImportFn>& handlers() { static std::unordered_map<std::string, ImportFn> m; return m; }
void register_import(const char* d, ImportFn fn) { handlers()[d] = fn; }

extern const char* const g_import_names[][2];       // generated: {mangled, demangled}
extern const uint32_t g_import_name_count;

uint32_t g_slot_count = 0;
const char* g_last_import = "(none yet)";
uint32_t g_last_sp = 0, g_last_lr = 0;   // the guest stack pointer and return address at the last import (for crash reports)
static std::set<std::string> g_missing_seen;
static uint32_t g_first_calls = 0;
static uint64_t g_calls[4096]; static const char* g_call_names[4096];   // for the watchdog
static uint64_t g_ticks[4096];      // patch 287: processor ticks spent inside each system function (see loader_prof_report)
// --capture-nvn N: write every NVN call of frames N and N+1 (with the first stack arguments too), and every shader
// program the game sets up, to logs\nvn-capture.txt, then exit.  This shows what the game really asks the GPU to do.
extern uint64_t g_frames;
FILE* g_cap = nullptr; uint64_t g_cap_from = ~0ull, g_cap_to = 0;
static void capture_hex(const char* label, uint32_t addr, uint32_t n) {
    fprintf(g_cap, "    %s %08x:", label, addr);
    for (uint32_t i = 0; i < n; i += 4) fprintf(g_cap, " %08x", RD32(addr + i));
    fprintf(g_cap, "\n");
}
static void capture_call(Ctx* c, const std::string& n) {
    bool in = g_frames >= g_cap_from && g_frames < g_cap_to;
    bool prog = n == "nvnProgramSetShaders";
    if (!in && !prog) {
        if (g_frames >= g_cap_to && g_cap) { fclose(g_cap); g_cap = nullptr; host_log("capture written to logs\\nvn-capture.txt; exiting"); fflush(stderr); std::_Exit(0); }
        return;
    }
    if (!g_cap) { g_cap = fopen("logs/nvn-capture.txt", "w"); if (!g_cap) { g_cap_from = ~0ull; return; } }
    uint32_t sp = c->r[13];
    fprintf(g_cap, "f%llu %s(%08x %08x %08x %08x | %08x %08x %08x %08x)\n", (unsigned long long)g_frames, n.c_str(), c->r[0], c->r[1], c->r[2], c->r[3], RD32(sp), RD32(sp + 4), RD32(sp + 8), RD32(sp + 12));
    if (prog) {
        uint32_t cnt = c->r[1], arr = c->r[2];
        for (uint32_t i = 0; i < cnt && i < 6; i++) {
            capture_hex("shader entry", arr + 16 * i, 16);
            uint32_t ctl = RD32(arr + 16 * i + 8);
            if (ctl) capture_hex("control", ctl, 0x80);
            // keep the raw shader for the translator: 0x100 bytes of control, then the whole code starting at the
            // data address. Each shader is saved once. Its end is the 'bra to self' that closes every Maxwell program.
            static std::set<uint32_t> seen;
            static int dumped = 0;
            uint32_t lo = RD32(arr + 16 * i), hi = RD32(arr + 16 * i + 4);
            if (dumped < 400 && ctl && lo && hi == 0 && !seen.count(ctl) && recomp_readable(ctl, 0x100) && recomp_readable(lo, 0x1000)) {
                seen.insert(ctl);
                uint32_t avail = 0x1000;
                while (avail < 0x40000 && recomp_readable(lo + avail, 0x1000)) avail += 0x1000;
                uint32_t keep = avail;
                for (uint32_t off = 0x80; off + 8 <= avail; off += 8) {
                    if (((off - 0x80) / 8) % 4 == 0) continue;             // scheduling word
                    uint64_t w = RD32(lo + off) | ((uint64_t)RD32(lo + off + 4) << 32);
                    if ((w & 0xfff0000000000020ull) != 0xe240000000000000ull) continue;   // bra, direct
                    int32_t rel = (int32_t)((uint32_t)((w >> 20) & 0xffffff) << 8) >> 8;
                    if (rel + 8 == 0 || rel + 8 == -8) { keep = off + 0x40 < avail ? off + 0x40 : avail; break; }
                }
                char fn[96]; snprintf(fn, sizeof fn, "logs/shaders/shader_%04d_ctl%08x.bin", dumped, ctl);
                FILE* sf = fopen(fn, "wb");
                if (sf) { fwrite(HP(ctl), 1, 0x100, sf); fwrite(HP(lo), 1, keep, sf); fclose(sf); dumped++; }
            }
        }
    }
}
static inline uintptr_t host_rbp() { uintptr_t x; __asm__ volatile("movq %%rbp, %0" : "=r"(x)); return x; }
static inline void set_host_rbp(uintptr_t x) { __asm__ volatile("movq %0, %%rbp" :: "r"(x)); }
void sched_note_ctx(Ctx* c);
void import_dispatch(Ctx* c, uint32_t idx) {
    ImportInfo& im = g_imports[idx];
    sched_note_ctx(c);
    if (im.demangled.size() == 20 && im.demangled == "nvnProgramSetShaders") shader_program_set(c);
    if (g_cap_from != ~0ull && im.demangled.compare(0, 3, "nvn") == 0) capture_call(c, im.demangled);
    if (idx < 4096) {
        sched_count_call(c);
        if (g_calls[idx]++ == 0 && g_log_level >= 1 && im.demangled.compare(0, 3, "nvn") != 0)   // nvn calls log themselves
            host_log("[sys] first call #%u: %s", (unsigned)(++g_first_calls), im.demangled.c_str());
        g_call_names[idx] = im.demangled.c_str();
    }
    g_last_import = im.demangled.c_str(); g_last_sp = c->r[13]; g_last_lr = c->r[14];
    if (g_log_level >= 2) host_log("[import] %s", im.demangled.c_str());
    if (im.fn) {
        const uint64_t t0 = (idx < 4096) ? __builtin_ia32_rdtsc() : 0;
        uintptr_t rb0 = host_rbp(); im.fn(c); uintptr_t rb1 = host_rbp();
        if (idx < 4096) g_ticks[idx] += __builtin_ia32_rdtsc() - t0;
        if (rb0 != rb1) { static int n; if (n++ < 20) host_log("[HOST BUG] system function %s returned with the host frame pointer changed (%p -> %p); repaired", im.demangled.c_str(), (void*)rb0, (void*)rb1); set_host_rbp(rb0); }
        return; }
    if (!im.warned) {
        im.warned = true;
        host_log("[missing import] %s   (r0=%08x r1=%08x r2=%08x r3=%08x) returning 0", im.demangled.c_str(), c->r[0], c->r[1], c->r[2], c->r[3]);
        if (std::getenv("RECOMP_STRICT")) host_fatal("strict mode: unimplemented import");
    }
    // A constructor or destructor must hand `this` back in r0 (the ARM C++ rules); everything else answers 0.
    { const std::string& n = im.demangled; size_t par = n.find('(');
      if (par != std::string::npos) { std::string pre = n.substr(0, par); size_t k = pre.rfind("::");
        if (k != std::string::npos) { std::string last = pre.substr(k + 2), rest = pre.substr(0, k); size_t k2 = rest.rfind("::");
            std::string cls = k2 == std::string::npos ? rest : rest.substr(k2 + 2);
            if (last == cls || (!last.empty() && last[0] == '~')) return; } } }
    c->r[0] = 0;
}

// Functions the game asks for by name at run time (the graphics API's procedure loader).
static std::map<std::string, uint32_t> g_dynamic_imports;
uint32_t loader_add_import(const std::string& name, ImportFn fn) {
    auto it = g_dynamic_imports.find(name); if (it != g_dynamic_imports.end()) return it->second;
    ImportInfo im; im.mangled = name; im.demangled = name; im.fn = fn;
    uint32_t a = GUEST_SLOT_BASE + (uint32_t)g_imports.size() * GUEST_SLOT_SIZE;
    g_imports.push_back(im); g_slot_count = (uint32_t)g_imports.size();
    recomp_commit(a, GUEST_SLOT_SIZE);
    g_dynamic_imports[name] = a; return a;
}

// ---------------------------------------------------------------------------------------
static uint32_t g_exports_nnMain = 0;
static std::map<std::string, uint32_t> g_exports;
static std::vector<uint32_t> g_init_array;
uint32_t loader_find_export(const char* name) { auto it = g_exports.find(name); return it == g_exports.end() ? 0 : it->second; }
uint32_t loader_init_array(std::vector<uint32_t>& out) { out = g_init_array; return (uint32_t)out.size(); }

static uint32_t g_internal_next = GUEST_INTERNAL, g_internal_committed = GUEST_INTERNAL;
uint32_t internal_alloc(uint32_t size, uint32_t align) {
    uint32_t a = (g_internal_next + align - 1) & ~(align - 1);
    if (a + size > GUEST_INTERNAL_END) host_fatal("internal arena exhausted");
    g_internal_next = a + size;
    while (g_internal_committed < g_internal_next) { recomp_commit(g_internal_committed, 0x100000); g_internal_committed += 0x100000; }
    return a;
}

static const char* EXPECTED_MAIN_SHA256 = "03e4fde420f3fd5fecb73cecf4ae94ff033f5f9197139a3401a4e3c35daf7512";

bool loader_load_game() {
    std::vector<uint8_t> file;
    if (!read_file(g_cfg.main_nso, file)) { host_log("cannot read %s", g_cfg.main_nso.c_str()); return false; }
    { Sha256 s; s.update(file.data(), file.size()); std::string h = s.hex();
      if (h != EXPECTED_MAIN_SHA256) { host_log("this is not the game version the translated code was made from.\n  expected %s\n  found    %s", EXPECTED_MAIN_SHA256, h.c_str()); if (!std::getenv("RECOMP_NO_VERIFY")) return false; } }
    std::vector<uint8_t> img; NsoInfo ni;
    if (!nso_unpack(file, img, ni)) { host_log("cannot unpack %s", g_cfg.main_nso.c_str()); return false; }
    uint32_t image_span = (ni.end + 0xfff) & ~0xfffu;
    // commit the image and one slot per import (count known after reading the symbol table)
    recomp_commit(GUEST_IMAGE_BASE, image_span);
    memcpy(g_mem + GUEST_IMAGE_BASE, img.data(), img.size());

    auto rd = [&](uint32_t off) { uint32_t v; memcpy(&v, img.data() + off, 4); return v; };
    uint32_t mod0 = rd(4);
    if (memcmp(img.data() + mod0, "MOD0", 4)) { host_log("module header not found"); return false; }
    uint32_t dyn = mod0 + rd(mod0 + 4);
    std::map<uint32_t, uint32_t> tags;
    for (uint32_t o = dyn;; o += 8) { uint32_t t = rd(o), v = rd(o + 4); if (!t) break; tags[t] = v; }
    uint32_t symtab = tags[6], strtab = tags[5], hash = tags[4];
    uint32_t nsyms = rd(hash + 4);

    struct Sym { std::string name; uint32_t value, size; uint8_t info; uint16_t shndx; };
    std::vector<Sym> syms(nsyms);
    for (uint32_t i = 0; i < nsyms; i++) {
        uint32_t o = symtab + 16 * i;
        uint32_t nm = rd(o); syms[i].value = rd(o + 4); syms[i].size = rd(o + 8);
        syms[i].info = img[o + 12]; uint16_t sh; memcpy(&sh, img.data() + o + 14, 2); syms[i].shndx = sh;
        syms[i].name = (const char*)(img.data() + strtab + nm);
    }
    // import slots: one per undefined symbol, in symbol order
    std::unordered_map<std::string, std::string> demangle;
    for (uint32_t i = 0; i < g_import_name_count; i++) demangle[g_import_names[i][0]] = g_import_names[i][1];
    std::vector<uint32_t> slot_of(nsyms, 0);
    for (uint32_t i = 1; i < nsyms; i++) {
        if (syms[i].shndx == 0 && !syms[i].name.empty()) {
            ImportInfo im; im.mangled = syms[i].name;
            auto it = demangle.find(im.mangled); im.demangled = it != demangle.end() ? it->second : im.mangled;
            auto h = handlers().find(im.demangled); if (h != handlers().end()) im.fn = h->second;
            slot_of[i] = GUEST_SLOT_BASE + (uint32_t)g_imports.size() * GUEST_SLOT_SIZE;
            g_imports.push_back(im);
        } else if (syms[i].shndx != 0 && !syms[i].name.empty()) {
            g_exports[syms[i].name] = GUEST_IMAGE_BASE + syms[i].value;
        }
    }
    g_slot_count = (uint32_t)g_imports.size();
    recomp_commit(GUEST_SLOT_BASE, g_slot_count * GUEST_SLOT_SIZE);
    // relocations
    uint32_t nrel = 0;
    auto apply = [&](uint32_t table, uint32_t bytes) {
        for (uint32_t o = 0; o + 8 <= bytes; o += 8) {
            uint32_t off = rd(table + o), info = rd(table + o + 4), type = info & 0xff, si = info >> 8;
            uint32_t loc = GUEST_IMAGE_BASE + off;
            uint32_t S = 0;
            if (si) S = syms[si].shndx ? GUEST_IMAGE_BASE + syms[si].value : slot_of[si];
            uint32_t cur = RD32(loc);
            switch (type) {
                case 23: WR32(loc, cur + GUEST_IMAGE_BASE); break;      // R_ARM_RELATIVE
                case 2:  WR32(loc, S + cur); break;                      // R_ARM_ABS32
                case 21: case 22: WR32(loc, S); break;                   // GLOB_DAT, JUMP_SLOT
                default: host_log("relocation type %u at 0x%08x ignored", type, loc);
            }
            nrel++;
        }
    };
    apply(tags[17], tags[18]);
    apply(tags[23], tags[2]);
    // constructors
    uint32_t ia = tags[25], ias = tags[27];
    for (uint32_t o = 0; o < ias; o += 4) g_init_array.push_back(RD32(GUEST_IMAGE_BASE + ia + o));

    // constant tables the game links against live in the sdk module: copy them out
    std::vector<uint8_t> sfile, simg; NsoInfo sni;
    if (!g_cfg.sdk_nso.empty() && read_file(g_cfg.sdk_nso, sfile) && nso_unpack(sfile, simg, sni)) {
        auto srd = [&](uint32_t off) { uint32_t v; memcpy(&v, simg.data() + off, 4); return v; };
        uint32_t smod0 = srd(4), sdyn = smod0 + srd(smod0 + 4);
        std::map<uint32_t, uint32_t> st;
        for (uint32_t o = sdyn;; o += 8) { uint32_t t = srd(o), v = srd(o + 4); if (!t) break; st[t] = v; }
        uint32_t sn = srd(st[4] + 4), ssym = st[6], sstr = st[5];
        std::unordered_map<std::string, size_t> want;
        for (size_t i = 0; i < g_imports.size(); i++) want[g_imports[i].mangled] = i;
        uint32_t copied = 0;
        for (uint32_t i = 1; i < sn; i++) {
            uint32_t o = ssym + 16 * i; uint32_t nm = srd(o), val = srd(o + 4), sz = srd(o + 8); uint8_t info = simg[o + 12];
            uint16_t sh; memcpy(&sh, simg.data() + o + 14, 2);
            if (!sh || (info & 0xf) != 1 || sz == 0 || sz > GUEST_SLOT_SIZE) continue;
            auto it = want.find((const char*)(simg.data() + sstr + nm));
            if (it == want.end()) continue;
            memcpy(g_mem + GUEST_SLOT_BASE + it->second * GUEST_SLOT_SIZE, simg.data() + val, sz);
            g_imports[it->second].is_data = true; copied++;
        }
        host_log("loader: %u data tables copied from the sdk module", copied);
    } else host_log("loader: sdk module not available; the game's math tables will be empty");
    // the vtables of the C++ runtime's type_info classes hold sdk code pointers: not usable here
    for (size_t ii = 0; ii < g_imports.size(); ii++)
        if (g_imports[ii].demangled.rfind("vtable for __cxxabiv1::", 0) == 0) {
            uint32_t a = GUEST_SLOT_BASE + (uint32_t)ii * GUEST_SLOT_SIZE;
            for (int k = 0; k < 10; k++) WR32(a + 4 * k, 0);
        }
    host_log("loader: image 0x%08x..0x%08x, %u relocations, %u imports, %zu constructors",
             GUEST_IMAGE_BASE, GUEST_IMAGE_BASE + ni.end, nrel, g_slot_count, g_init_array.size());
    return true;
}

// the slot a data import lives in (for hand-written fix-ups such as the vibration interval)
uint32_t loader_import_slot(const char* demangled) {
    for (size_t i = 0; i < g_imports.size(); i++) if (g_imports[i].demangled == demangled) return GUEST_SLOT_BASE + (uint32_t)i * GUEST_SLOT_SIZE;
    return 0;
}

// A watchdog: every few seconds say whether the game is still making system calls and which ones.
// A silent console can mean "stuck" or "running happily with nothing to show yet"; this tells them apart.
#include <thread>
#include <chrono>
void sched_dump(); void mq_dump(); void mx_dump();
extern uint64_t g_frames;
void loader_start_watchdog() {
    std::thread([] {
        static uint64_t prev[4096]; uint64_t last_total = 0;
        for (int tick = 1;; tick++) {
            std::this_thread::sleep_for(std::chrono::seconds(3));
            uint64_t total = 0; uint32_t n = g_slot_count < 4096 ? g_slot_count : 4096;
            uint32_t top[12] = {0}; uint64_t topd[12] = {0};
            for (uint32_t i = 0; i < n; i++) {
                total += g_calls[i]; uint64_t d = g_calls[i] - prev[i]; prev[i] = g_calls[i];
                for (int k = 0; k < 12; k++) if (d > topd[k]) { for (int j = 11; j > k; j--) { top[j] = top[j-1]; topd[j] = topd[j-1]; } top[k] = i; topd[k] = d; break; }
            }
            host_log("[watchdog %ds] frames presented: %llu; %llu system calls (+%llu in 3s); last: %s", tick * 3, (unsigned long long)g_frames, (unsigned long long)total, (unsigned long long)(total - last_total), g_last_import);
            if (total != last_total) { for (int k = 0; k < 12 && topd[k]; k++) host_log("    %8llu x %s", (unsigned long long)topd[k], g_call_names[top[k]] ? g_call_names[top[k]] : "?"); }
            else host_log("    no system calls at all in 3 s: the game is stuck inside its own code (or waiting)");
            static uint64_t last_frames = ~0ull; bool no_frames = g_frames == last_frames && g_frames > 0; last_frames = g_frames;
            if (no_frames) host_log("    no new frame was presented in the last 3 s: the picture is frozen");
            if (tick <= 10 || tick % 5 == 0 || total == last_total || no_frames) { sched_dump(); mq_dump(); mx_dump(); }
            if (tick <= 3 || tick % 10 == 0) {   // where in the game was the last system call made from? (guest return addresses on that stack)
                std::string chain; int cnt = 0;
                for (uint32_t a = g_last_sp; g_last_sp && a < g_last_sp + 0x2000 && cnt < 16; a += 4) {
                    uint32_t v; memcpy(&v, g_mem + a, 4);
                    if (v > 0x60000000u && v < 0x609ae990u && (v & 3) == 0) { uint32_t pv; memcpy(&pv, g_mem + v - 4, 4);
                        if ((pv & 0x0f000000) == 0x0b000000 || (pv & 0x0ffffff0) == 0x012fff30) { char b[16]; snprintf(b, sizeof b, " %08x", v); chain += b; cnt++; } }
                }
                host_log("    last call came from guest code:%s", chain.c_str());
            }
            last_total = total;
        }
    }).detach();
}


// patch 287: where does a frame go?  Called with every "gpu:" timing line (every 3 s).  Times are INSIDE the game's calls into the system, so a call that waits for
// another thread (sleep, event, mutex) also counts the other thread's work; the graphics (nvn) calls never wait, so those numbers are honest.
// "game code" = what is left of a frame once the system calls are taken out: the translated game itself.
void loader_prof_report(double frames, double fps) {
    static uint64_t last_tsc = 0, last_calls = 0; static std::chrono::steady_clock::time_point last_t;
    auto now = std::chrono::steady_clock::now(); uint64_t tsc = __builtin_ia32_rdtsc();
    if (!last_tsc) { last_tsc = tsc; last_t = now; for (int i = 0; i < 4096; i++) g_ticks[i] = 0; last_calls = 0; for (int i = 0; i < 4096; i++) last_calls += g_calls[i]; return; }
    double ms = std::chrono::duration<double, std::milli>(now - last_t).count(); double tpm = (double)(tsc - last_tsc) / (ms > 1 ? ms : 1);
    last_tsc = tsc; last_t = now;
    double nvn = 0, submit = 0, other = 0; uint64_t calls = 0; for (int i = 0; i < 4096; i++) calls += g_calls[i];
    int top[6] = {-1, -1, -1, -1, -1, -1};
    for (int i = 0; i < 4096; i++) {
        if (!g_ticks[i]) continue; const char* nm = g_call_names[i] ? g_call_names[i] : "?"; double t = (double)g_ticks[i] / tpm;
        if (!strcmp(nm, "nvnQueueSubmitCommands")) submit += t; else if (!strncmp(nm, "nvn", 3)) nvn += t; else other += t;
        for (int k = 0; k < 6; k++) { if (top[k] < 0 || g_ticks[i] > g_ticks[top[k]]) { for (int j = 5; j > k; j--) top[j] = top[j - 1]; top[k] = i; break; } }
    }
    double n = frames > 0 ? frames : 1, frame_ms = fps > 0 ? 1000.0 / fps : 0, sysms = (nvn + submit + other) / n;
    char tb[600] = ""; for (int k = 0; k < 6 && top[k] >= 0; k++) { char q[100]; snprintf(q, sizeof q, " %s %.2f;", g_call_names[top[k]] ? g_call_names[top[k]] : "?", (double)g_ticks[top[k]] / tpm / n); if (strlen(tb) + strlen(q) < sizeof tb) strcat(tb, q); }
    host_log("prof: frame %.1f ms = system calls %.1f (graphics calls %.1f, submit incl. drawing replay %.1f, other %.1f) + game code and waiting %.1f | %.0f system calls per frame | biggest (ms/frame):%s",
             frame_ms, sysms, nvn / n, submit / n, other / n, frame_ms - sysms, (double)(calls - last_calls) / n, tb);
    last_calls = calls; for (int i = 0; i < 4096; i++) g_ticks[i] = 0;
}
