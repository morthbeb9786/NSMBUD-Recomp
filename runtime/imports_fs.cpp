// nn::fs (rom: and save: mounts mapped onto host folders) and the small nn::util helpers.
#include "host.h"
#include <filesystem>
#include <unordered_map>
#include <fstream>
#include <algorithm>
namespace fs = std::filesystem;

struct FileRec { FILE* f = nullptr; };
struct DirRec { std::vector<fs::directory_entry> ents; size_t pos = 0; };
static std::unordered_map<uint32_t, FileRec*> g_files;
static std::unordered_map<uint32_t, DirRec*> g_dirs;
static uint32_t g_next_handle = 0x100;
static std::unordered_map<std::string, std::string> g_mounts;     // "rom" -> host folder

// "rom:/a/b" -> host path; returns false if the mount is unknown
static bool host_path(const std::string& gp, std::string& out) {
    size_t k = gp.find(':'); if (k == std::string::npos) return false;
    auto it = g_mounts.find(gp.substr(0, k)); if (it == g_mounts.end()) return false;
    std::string rest = gp.substr(k + 1);
    while (!rest.empty() && (rest[0] == '/' || rest[0] == '\\')) rest.erase(0, 1);
    if (rest.find("..") != std::string::npos) return false;
    out = it->second + (rest.empty() ? "" : "/" + rest);
    return true;
}
IMPORT("nn::fs::MountRom(char const*, void*, unsigned int)") { g_mounts[GS(c->r[0])] = g_cfg.romfs_dir; RET(c, 0); }
IMPORT("nn::fs::QueryMountRomCacheSize(unsigned int*)") { WR32(c->r[0], 0x10000); RET(c, 0); }
IMPORT("nn::fs::QueryMountSystemDataCacheSize(unsigned int*, nn::ncm::SystemDataId)") { WR32(c->r[0], 0x10000); RET(c, 0); }
IMPORT("nn::fs::MountSystemData(char const*, nn::ncm::SystemDataId, void*, unsigned int)") {
    std::string name = GS(c->r[0]);
    if (name == "MiiResource") {
        // The console's Mii model files come with its firmware, not with the game. Until there is a real Mii renderer, offer empty
        // stand-ins of the right names so the game's loader can finish (it just reads them into memory).
        std::error_code ec; fs::path dir = fs::path(g_cfg.save_dir).parent_path() / "system_mii"; fs::create_directories(dir, ec);
        const char* names[2] = {"NXTextureMidSRGB.dat", "ShapeHigh.dat"};
        for (const char* n : names) { fs::path f = dir / n; if (!fs::exists(f, ec)) { if (FILE* fp = fopen(f.string().c_str(), "wb")) { fseek(fp, (4 << 20) - 1, SEEK_SET); fputc(0, fp); fclose(fp); } } }
        g_mounts[name] = dir.string(); host_log("fs: MountSystemData '%s': using empty stand-in files in %s", name.c_str(), dir.string().c_str()); RET(c, 0); return;
    }
    host_log("fs: MountSystemData '%s' is not available", name.c_str()); RET(c, RESULT_FS_PATH_NOT_FOUND);
}
IMPORT("nn::fs::MountSaveData(char const*, nn::account::Uid const&)") {
    std::error_code ec; fs::create_directories(g_cfg.save_dir, ec); g_mounts[GS(c->r[0])] = g_cfg.save_dir; RET(c, 0);
}
IMPORT("nn::fs::Unmount(char const*)") { g_mounts.erase(GS(c->r[0])); }
IMPORT("nn::fs::CommitSaveData(char const*)") { RET(c, 0); }

IMPORT("nn::fs::GetEntryType(nn::fs::DirectoryEntryType*, char const*)") {
    std::string p; if (!host_path(GS(c->r[1]), p)) { RET(c, RESULT_FS_PATH_NOT_FOUND); return; }
    std::error_code ec;
    if (fs::is_directory(p, ec)) { WR32(c->r[0], 0); RET(c, 0); }
    else if (fs::is_regular_file(p, ec)) { WR32(c->r[0], 1); RET(c, 0); }
    else RET(c, RESULT_FS_PATH_NOT_FOUND);
}
IMPORT("nn::fs::OpenFile(nn::fs::FileHandle*, char const*, int)") {
    std::string gp = GS(c->r[1]), p; int mode = (int)c->r[2];
    if (!host_path(gp, p)) { host_log("fs: OpenFile '%s': unknown mount", gp.c_str()); RET(c, RESULT_FS_PATH_NOT_FOUND); return; }
    FILE* f = fopen(p.c_str(), (mode & 2) ? "r+b" : "rb");
    if (!f) { if (g_log_level >= 1) host_log("fs: OpenFile '%s' not found", gp.c_str()); RET(c, RESULT_FS_PATH_NOT_FOUND); return; }
    { static int opened = 0; if (++opened <= 400) host_log("fs: open '%s'", gp.c_str()); }   // see what the game loads
    FileRec* r = new FileRec(); r->f = f; uint32_t h = g_next_handle++; g_files[h] = r; WR32(c->r[0], h); RET(c, 0);
}
IMPORT("nn::fs::CloseFile(nn::fs::FileHandle)") { auto it = g_files.find(c->r[0]); if (it != g_files.end()) { fclose(it->second->f); delete it->second; g_files.erase(it); } }
IMPORT("nn::fs::GetFileSize(long long*, nn::fs::FileHandle)") {
    uint32_t out = c->r[0]; auto it = g_files.find(c->r[1]); if (it == g_files.end()) { RET(c, 1); return; }
    FILE* f = it->second->f; long cur = ftell(f); fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, cur, SEEK_SET); WR64(out, (uint64_t)sz); RET(c, 0);
}
static uint32_t do_read(uint32_t h, int64_t off, uint32_t buf, uint32_t n, uint32_t* got) {
    auto it = g_files.find(h); if (it == g_files.end()) return 1;
    FILE* f = it->second->f; fseek(f, (long)off, SEEK_SET); size_t r = fread(HP(buf), 1, n, f); if (got) *got = (uint32_t)r;
    if (trace_on()) host_log("[trace] ReadFile h=%u off=%lld -> buf %08x..%08x (n=%u, got=%zu) lr=%08x", h, (long long)off, buf, buf + n, n, r, 0u);
    return 0;
}
IMPORT("nn::fs::ReadFile(nn::fs::FileHandle, long long, void*, unsigned int)") {
    Args a(c); uint32_t h = a.u32(); int64_t off = a.i64(); uint32_t b = a.u32(), n = a.u32(); uint32_t got = 0;
    uint32_t r = do_read(h, off, b, n, &got); if (!r && got != n) r = 0x1; RET(c, r);
}
IMPORT("nn::fs::ReadFile(unsigned int*, nn::fs::FileHandle, long long, void*, unsigned int)") {
    Args a(c); uint32_t outp = a.u32(), h = a.u32(); int64_t off = a.i64(); uint32_t b = a.u32(), n = a.u32(); uint32_t got = 0;
    uint32_t r = do_read(h, off, b, n, &got); WR32(outp, got); RET(c, r);
}
IMPORT("nn::fs::ReadFile(unsigned int*, nn::fs::FileHandle, long long, void*, unsigned int, nn::fs::ReadOption const&)") {
    Args a(c); uint32_t outp = a.u32(), h = a.u32(); int64_t off = a.i64(); uint32_t b = a.u32(), n = a.u32(); uint32_t got = 0;
    uint32_t r = do_read(h, off, b, n, &got); WR32(outp, got); RET(c, r);
}
IMPORT("nn::fs::WriteFile(nn::fs::FileHandle, long long, void const*, unsigned int, nn::fs::WriteOption const&)") {
    Args a(c); uint32_t h = a.u32(); int64_t off = a.i64(); uint32_t b = a.u32(), n = a.u32();
    auto it = g_files.find(h); if (it == g_files.end()) { RET(c, 1); return; }
    FILE* f = it->second->f; fseek(f, (long)off, SEEK_SET); fwrite(HP(b), 1, n, f); RET(c, 0);
}
IMPORT("nn::fs::FlushFile(nn::fs::FileHandle)") { auto it = g_files.find(c->r[0]); if (it != g_files.end()) fflush(it->second->f); RET(c, 0); }
IMPORT("nn::fs::SetFileSize(nn::fs::FileHandle, long long)") { RET(c, 0); }
IMPORT("nn::fs::CreateFile(char const*, long long)") {
    Args a(c); std::string p; if (!host_path(GS(a.u32()), p)) { RET(c, RESULT_FS_PATH_NOT_FOUND); return; }
    std::error_code ec; if (fs::exists(p, ec)) { RET(c, RESULT_FS_PATH_ALREADY_EXISTS); return; }
    FILE* f = fopen(p.c_str(), "wb"); if (!f) { RET(c, RESULT_FS_PATH_NOT_FOUND); return; } fclose(f); RET(c, 0);
}
IMPORT("nn::fs::DeleteFile(char const*)") { std::string p; if (!host_path(GS(c->r[0]), p)) { RET(c, RESULT_FS_PATH_NOT_FOUND); return; } std::error_code ec; RET(c, fs::remove(p, ec) ? 0 : RESULT_FS_PATH_NOT_FOUND); }
IMPORT("nn::fs::CreateDirectory(char const*)") {
    std::string p; if (!host_path(GS(c->r[0]), p)) { RET(c, RESULT_FS_PATH_NOT_FOUND); return; }
    std::error_code ec; if (fs::exists(p, ec)) { RET(c, RESULT_FS_PATH_ALREADY_EXISTS); return; } fs::create_directories(p, ec); RET(c, 0);
}
IMPORT("nn::fs::OpenDirectory(nn::fs::DirectoryHandle*, char const*, int)") {
    std::string p; if (!host_path(GS(c->r[1]), p)) { RET(c, RESULT_FS_PATH_NOT_FOUND); return; }
    std::error_code ec; if (!fs::is_directory(p, ec)) { RET(c, RESULT_FS_PATH_NOT_FOUND); return; }
    int mode = (int)c->r[2]; DirRec* d = new DirRec();
    for (auto& e : fs::directory_iterator(p, ec)) { bool isd = e.is_directory(ec); if ((isd && (mode & 1)) || (!isd && (mode & 2))) d->ents.push_back(e); }
    std::sort(d->ents.begin(), d->ents.end(), [](const fs::directory_entry& a, const fs::directory_entry& b) { return a.path().filename().string() < b.path().filename().string(); });
    uint32_t h = g_next_handle++; g_dirs[h] = d; WR32(c->r[0], h); RET(c, 0);
}
IMPORT("nn::fs::ReadDirectory(long long*, nn::fs::DirectoryEntry*, nn::fs::DirectoryHandle, long long)") {
    Args a(c); uint32_t cnt = a.u32(), ents = a.u32(), h = a.u32(); int64_t maxn = a.i64();
    auto it = g_dirs.find(h); if (it == g_dirs.end()) { RET(c, 1); return; }
    DirRec* d = it->second; int64_t n = 0; std::error_code ec;
    while (n < maxn && d->pos < d->ents.size()) {
        auto& e = d->ents[d->pos++]; uint32_t o = ents + (uint32_t)n * 0x310; memset(HP(o), 0, 0x310);
        std::string nm = e.path().filename().string(); strncpy(HP(o), nm.c_str(), 0x300);
        bool isd = e.is_directory(ec); g_mem[o + 0x304] = isd ? 0 : 1; WR64(o + 0x308, isd ? 0 : (uint64_t)e.file_size(ec)); n++;
    }
    WR64(cnt, (uint64_t)n); RET(c, 0);
}
IMPORT("nn::fs::CloseDirectory(nn::fs::DirectoryHandle)") { auto it = g_dirs.find(c->r[0]); if (it != g_dirs.end()) { delete it->second; g_dirs.erase(it); } }

// ============================================================================ nn::util ===========
IMPORT("nn::util::ConvertCharacterUtf8ToUtf32(unsigned int*, char const*)") {
    const uint8_t* s = (const uint8_t*)HP(c->r[1]); uint32_t cp = s[0];
    if (cp >= 0xf0) cp = ((cp & 7) << 18) | ((s[1] & 0x3f) << 12) | ((s[2] & 0x3f) << 6) | (s[3] & 0x3f);
    else if (cp >= 0xe0) cp = ((cp & 15) << 12) | ((s[1] & 0x3f) << 6) | (s[2] & 0x3f);
    else if (cp >= 0xc0) cp = ((cp & 31) << 6) | (s[1] & 0x3f);
    WR32(c->r[0], cp); RET(c, 0);
}
IMPORT("nn::util::PickOutCharacterFromUtf8String(char*, char const**)") {
    uint32_t out = c->r[0], pp = c->r[1], s = RD32(pp); uint8_t b = g_mem[s]; int n = b >= 0xf0 ? 4 : b >= 0xe0 ? 3 : b >= 0xc0 ? 2 : 1;
    for (int i = 0; i < n; i++) g_mem[out + i] = g_mem[s + i]; g_mem[out + n] = 0; WR32(pp, s + n); RET(c, 0);
}
IMPORT("nn::util::ReferSymbol(void const*)") { RET(c, 0); }
IMPORT("nn::util::BinaryBlockHeader::GetBlockSize() const") { RET(c, RD32(c->r[0] + 8)); }
IMPORT("nn::util::BinaryFileHeader::GetAlignment() const") { RET(c, 1u << g_mem[c->r[0] + 0x0e]); }
IMPORT("nn::util::BinaryFileHeader::IsAlignmentValid() const") { RET(c, 1); }
IMPORT("nn::util::BinaryFileHeader::IsEndianReverse() const") { uint16_t bo; memcpy(&bo, HP(c->r[0] + 0x0c), 2); RET(c, bo != 0xFEFF); }
IMPORT("nn::util::BinaryFileHeader::IsRelocated() const") { uint16_t fl; memcpy(&fl, HP(c->r[0] + 0x14), 2); RET(c, fl & 1); }
IMPORT("nn::util::BinaryFileHeader::IsSignatureValid(long long) const") { Args a(c); uint32_t self = a.u32(); uint64_t sig = a.u64(); RET(c, RD64(self) == sig); }
static uint32_t first_block(uint32_t self) { uint16_t o; memcpy(&o, HP(self + 0x16), 2); return o ? self + o : 0; }
IMPORT("nn::util::BinaryFileHeader::GetFirstBlock()") {
    if (trace_on()) { char sg[9] = {0}; memcpy(sg, HP(c->r[0]), 8); for (auto& ch : sg) if (ch < 32 || ch > 126) ch = '.'; host_log("[trace] GetFirstBlock(%08x) sig=%s fl=%04x first=%04x lr=%08x", c->r[0], sg, RD32(c->r[0] + 0x14) & 0xffff, RD32(c->r[0] + 0x14) >> 16, c->r[14]); }
    if (trace_on()) { uint32_t b = first_block(c->r[0]); if (b) { char l[400]; int n = 0; for (int i = 0; i < 16; i++) n += snprintf(l + n, sizeof l - n, " %08x", RD32(b + 4 * i)); host_log("[trace]   block %08x:%s", b, l);
        uint32_t t = RD32(b + 0x20); if (t > 0x1000 && t < 0xfffff000u) { n = 0; for (int i = 0; i < 12; i++) n += snprintf(l + n, sizeof l - n, " %08x", RD32(t + 4 * i)); host_log("[trace]   [b+0x20]=%08x:%s", t, l); } } }
    RET(c, first_block(c->r[0])); }
IMPORT("nn::util::BinaryFileHeader::GetFirstBlock() const") { RET(c, first_block(c->r[0])); }
IMPORT("nn::util::BinaryFileHeader::GetRelocationTable()") { uint32_t o = RD32(c->r[0] + 0x18); RET(c, o ? c->r[0] + o : 0); }
IMPORT("nn::util::RelocationTable::Relocate()") {
    // Nintendo's binary resource files (bfres, bntx, ...) store pointers as 64-bit offsets from the file start;
    // this turns them into real pointers.  Layout: "_RLT", position, sectionCount, pad, then 0x18-byte
    // sections {u64 pointer, u32 position, u32 size, u32 entryIndex, u32 entryCount} and 8-byte entries
    // {u32 position, u16 structCount, u8 offsetCount, u8 paddingCount}.
    uint32_t t = c->r[0];
    if (RD32(t) != 0x544c525fu) { host_log("util: RelocationTable at 0x%08x has no _RLT signature", t); return; }
    uint32_t base = t - RD32(t + 4), nsec = RD32(t + 8), sec0 = t + 0x10, ent0 = sec0 + nsec * 0x18;
    for (uint32_t i = 0; i < nsec; i++) {
        uint32_t s = sec0 + i * 0x18, pos = RD32(s + 8), eidx = RD32(s + 0x10), ecnt = RD32(s + 0x14);
        WR64(s, (uint64_t)base + pos);
        for (uint32_t e = eidx; e < eidx + ecnt; e++) {
            uint32_t ea = ent0 + e * 8, epos = RD32(ea); uint16_t structs; memcpy(&structs, HP(ea + 4), 2);
            uint32_t offs = g_mem[ea + 6], pad = g_mem[ea + 7];
            uint32_t a = base + epos;
            for (uint32_t k = 0; k < structs; k++) {
                for (uint32_t o = 0; o < offs; o++) { uint32_t pa = a + o * 8; uint64_t v = RD64(pa); if (v) WR64(pa, (uint64_t)base + v); }  // 0 stays null
                a += (offs + pad) * 8;
            }
        }
    }
    uint16_t fl; memcpy(&fl, HP(base + 0x14), 2); fl |= 1; memcpy(HP(base + 0x14), &fl, 2);
}

// ---- zlib inflate (the game decompresses assets with nn::util::DecompressZlib) --------------
namespace {
struct Bits { const uint8_t* p; size_t n, pos = 0; uint32_t bit = 0, cnt = 0;
  int get(int k) { while (cnt < (uint32_t)k) { if (pos >= n) return -1; bit |= (uint32_t)p[pos++] << cnt; cnt += 8; } int v = bit & ((1u << k) - 1); bit >>= k; cnt -= k; return v; } };
struct Huff { uint16_t count[16], sym[288]; };
void build(Huff& h, const uint8_t* len, int n) {
    memset(h.count, 0, sizeof h.count); for (int i = 0; i < n; i++) h.count[len[i]]++; h.count[0] = 0;
    uint16_t offs[16]; offs[1] = 0; for (int i = 1; i < 15; i++) offs[i + 1] = offs[i] + h.count[i];
    for (int i = 0; i < n; i++) if (len[i]) h.sym[offs[len[i]]++] = (uint16_t)i;
}
int decode(Bits& b, const Huff& h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l <= 15; l++) { int x = b.get(1); if (x < 0) return -1; code |= x; int c = h.count[l]; if (code - c < first) return h.sym[index + (code - first)]; index += c; first += c; first <<= 1; code <<= 1; }
    return -1;
}
bool inflate_raw(const uint8_t* src, size_t sn, uint8_t* dst, size_t dn, size_t& outn) {
    static const uint16_t lb[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258}, le[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const uint16_t db[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577}, de[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    Bits b{src, sn}; size_t o = 0; int last;
    do {
        last = b.get(1); int t = b.get(2); if (last < 0 || t < 0) return false;
        if (t == 0) { b.bit = 0; b.cnt = 0; if (b.pos + 4 > sn) return false; unsigned len = src[b.pos] | (src[b.pos + 1] << 8); b.pos += 4; if (o + len > dn || b.pos + len > sn) return false; memcpy(dst + o, src + b.pos, len); o += len; b.pos += len; }
        else if (t == 3) return false;
        else {
            Huff lh, dh;
            if (t == 1) { uint8_t l[288]; int i = 0; for (; i < 144; i++) l[i] = 8; for (; i < 256; i++) l[i] = 9; for (; i < 280; i++) l[i] = 7; for (; i < 288; i++) l[i] = 8; build(lh, l, 288); uint8_t d[30]; memset(d, 5, 30); build(dh, d, 30); }
            else {
                int nl = b.get(5) + 257, nd = b.get(5) + 1, nc = b.get(4) + 4; static const uint8_t ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15}; uint8_t cl[19] = {0};
                for (int i = 0; i < nc; i++) cl[ord[i]] = (uint8_t)b.get(3); Huff ch; build(ch, cl, 19); uint8_t ln[320] = {0}; int i = 0;
                while (i < nl + nd) { int s = decode(b, ch); if (s < 0) return false; if (s < 16) ln[i++] = (uint8_t)s; else { int rep, v = 0; if (s == 16) { if (!i) return false; v = ln[i - 1]; rep = 3 + b.get(2); } else if (s == 17) rep = 3 + b.get(3); else rep = 11 + b.get(7); if (i + rep > nl + nd) return false; while (rep--) ln[i++] = (uint8_t)v; } }
                build(lh, ln, nl); build(dh, ln + nl, nd);
            }
            for (;;) {
                int s = decode(b, lh); if (s < 0) return false; if (s == 256) break;
                if (s < 256) { if (o >= dn) return false; dst[o++] = (uint8_t)s; continue; }
                s -= 257; if (s >= 29) return false; int len = lb[s] + b.get(le[s]); int ds = decode(b, dh); if (ds < 0 || ds >= 30) return false; size_t dist = db[ds] + b.get(de[ds]);
                if (dist > o || o + len > dn) return false; while (len--) { dst[o] = dst[o - dist]; o++; }
            }
        }
    } while (!last);
    outn = o; return true;
}
}
IMPORT("nn::util::DecompressZlib(void*, unsigned int, void const*, unsigned int, void*, unsigned int)") {
    Args a(c); uint32_t dst = a.u32(), dn = a.u32(), src = a.u32(), sn = a.u32(); size_t out = 0;
    const uint8_t* s = (const uint8_t*)HP(src); size_t skip = (sn > 2 && (s[0] & 0x0f) == 8 && ((s[0] << 8 | s[1]) % 31) == 0) ? 2 : 0;
    if (!inflate_raw(s + skip, sn - skip, (uint8_t*)HP(dst), dn, out)) { host_log("util: DecompressZlib failed"); RET(c, 0); return; }
    RET(c, (uint32_t)out);
}
