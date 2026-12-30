// The Esc pause menu (patch 279) and its Options page (patch 283).  Drawn by the CPU with plain GDI into a memory bitmap, in the colours of the launcher
// (sky blue, red / yellow / blue buttons, dark blue outlines) - no game art.
// Settings live in options.ini next to the game exe: volume, fullscreen, resolution and anti-aliasing (patch 292).  The picture is always sharpened with AMD FSR 1.0 (the "scaler" line in options.ini can
// switch it off for troubleshooting; it is not in the menu).
#include "host.h"
#include "pause_menu.h"
#include "upscale.h"
#include "btnicons.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
void audio_out_set_volume(int percent);

namespace {
std::atomic<bool> g_open{false};
std::atomic<int> g_volume{100};          // percent
std::atomic<int> g_page{0};              // 0 = main page, 1 = Options
std::atomic<int> g_sel{1};               // main: 0 volume, 1 return, 2 options, 3 restart, 4 exit.  options: 0 fullscreen, 1 resolution, 2 render scale, 3 anti-aliasing, 4 upscaler, 5 sharpness, 6 buttons, 7 back
std::atomic<bool> g_drag{false};
std::atomic<uint32_t> g_ver{1};          // goes up whenever the picture has to be drawn again
std::atomic<uint32_t> g_closes{0};
std::atomic<uint64_t> g_plus_until{0};   // GetTickCount64() time until which the game is sent a + press
void send_plus();

// these three are only touched on the window thread
bool g_fs = false;
int g_resW = 0, g_resH = 0;
std::vector<int> g_list;                 // w,h pairs

std::string exe_dir();
std::string options_path() { std::string d = exe_dir(); return d.empty() ? std::string("options.ini") : d + "options.ini"; }
void save_settings() {
    FILE* f = fopen(options_path().c_str(), "wb"); if (!f) return;
    fprintf(f, "; NSMBUD (recomp) - settings.  The game's Esc menu writes this file; you can also edit it by hand.\r\n");
    fprintf(f, "; width / height 0 = default (a 1280x720 window, or your desktop resolution in fullscreen).\r\n; aa: 1 = edge anti-aliasing on (normal), 0 = off.\r\n; scaler (not in the menu): 2 = AMD FSR 1.0 (normal), 1 = sharp, 0 = plain stretch - use 0 if the picture ever looks wrong.\r\n");
    fprintf(f, "; buttons (patch 295): 0 = auto (Xbox or PlayStation pictures when that kind of pad is in use), 1 = Xbox, 2 = PlayStation, 3 = the game's own Switch pictures.\r\n");
    fprintf(f, "; sharpness (patch 301): how hard the AMD FSR sharpening works: 0 = soft, 1 = normal, 2 = sharp.  The scaler and sharpness are also in the Options screen.\r\n");
    fprintf(f, "; render scale (patch 305): how many times bigger the game draws its picture: 1, 2, 3, 4 or 6.  Takes effect the next time the game starts.  Costs graphics memory and speed.\r\n");
    fprintf(f, "version=6\r\nvolume=%d\r\nfullscreen=%d\r\nwidth=%d\r\nheight=%d\r\naa=%d\r\nscaler=%d\r\nsharpness=%d\r\nrenderscale=%d\r\nbuttons=%d\r\n", g_volume.load(), g_fs ? 1 : 0, g_resW, g_resH, upscale_aa() ? 1 : 0, upscale_mode(), upscale_sharp(), upscale_render_scale(), btn_style());
    fprintf(f, "; tilt (patch 337): platforms that need the controller tilted (Boarding the Airship).  A PlayStation 4 / 5 or Switch Pro pad tilts them with its own gyro; the right stick and the , . keys work on any pad.\r\n");
    fprintf(f, "; tilt_invert: 1 = turn the other way (F7 in the game).  tilt_gravity: 1 = flip the gravity sign (F8 in the game).  tilt_range: degrees of tilt at full right stick (10 to 90).\r\n");
    fprintf(f, "tilt_invert=%d\r\ntilt_gravity=%d\r\ntilt_range=%d\r\n", hid_tilt_get(0), hid_tilt_get(1), hid_tilt_get(2));
    fclose(f);
}
void set_volume(int v) {
    v = std::max(0, std::min(100, v));
    if (v == g_volume.load()) return;
    g_volume = v; audio_out_set_volume(v); g_ver++;
}
int res_count() { return (int)g_list.size() / 2 + 1; }          // entry 0 is "default"
int res_index() {
    if (g_resW <= 0) return 0;
    for (size_t i = 0; i + 1 < g_list.size(); i += 2) if (g_list[i] == g_resW && g_list[i + 1] == g_resH) return (int)i / 2 + 1;
    return 0;
}
void refresh_list() {
    int buf[128 * 2]; int n = display_res_list(buf, 128);
    g_list.assign(buf, buf + n * 2);
}
void toggle_fullscreen() { g_fs = !g_fs; display_apply_video(g_fs, g_resW, g_resH); save_settings(); g_ver++; }
void toggle_aa() { upscale_set_aa(!upscale_aa()); save_settings(); g_ver++; }
void step_render(int dir) {      // patch 305: 1x 2x 3x 4x 6x; it takes effect the next time the game starts
    static const int steps[5] = {1, 2, 3, 4, 6}; int cur = 0; for (int i = 0; i < 5; i++) if (steps[i] <= upscale_render_scale()) cur = i;
    upscale_set_render_scale(steps[((cur + dir) % 5 + 5) % 5]); save_settings(); g_ver++;
}
void step_scaler(int dir) { upscale_set_mode(((upscale_mode() + dir) % SCALER_COUNT + SCALER_COUNT) % SCALER_COUNT); save_settings(); g_ver++; }
void step_sharp(int dir) { upscale_set_sharp(((upscale_sharp() + dir) % 3 + 3) % 3); save_settings(); g_ver++; }
void step_buttons(int dir) { btn_set_style(((btn_style() + dir) % 4 + 4) % 4); save_settings(); g_ver++; }
void step_resolution(int dir) {
    refresh_list();
    int n = res_count(), i = ((res_index() + dir) % n + n) % n;
    if (i == 0) { g_resW = g_resH = 0; } else { g_resW = g_list[(i - 1) * 2]; g_resH = g_list[(i - 1) * 2 + 1]; }
    display_apply_video(g_fs, g_resW, g_resH); save_settings(); g_ver++;
}
void enter_options() { refresh_list(); g_page = 1; g_sel = 0; g_ver++; }
void leave_options() { g_page = 0; g_sel = 2; g_ver++; }
}  // namespace

void menu_init() {
    FILE* f = fopen(options_path().c_str(), "rb");
    bool have = f != nullptr;
    if (!f && !g_cfg.save_dir.empty()) f = fopen((g_cfg.save_dir + "/nsmbud-settings.ini").c_str(), "rb");   // the volume from before options.ini existed
    if (f) {
        char line[128]; int scaler = -1, version = 0, aa = -1;
        while (fgets(line, sizeof line, f)) {
            int v;
            if (sscanf(line, "version=%d", &v) == 1) version = v;
            else if (sscanf(line, "volume=%d", &v) == 1) g_volume = std::max(0, std::min(100, v));
            else if (sscanf(line, "fullscreen=%d", &v) == 1) g_fs = v != 0;
            else if (sscanf(line, "width=%d", &v) == 1) g_resW = std::max(0, std::min(16384, v));
            else if (sscanf(line, "height=%d", &v) == 1) g_resH = std::max(0, std::min(16384, v));
            else if (sscanf(line, "aa=%d", &v) == 1) aa = v;
            else if (sscanf(line, "scaler=%d", &v) == 1) scaler = v;
            else if (sscanf(line, "sharpness=%d", &v) == 1) upscale_set_sharp(v);
            else if (sscanf(line, "renderscale=%d", &v) == 1) upscale_set_render_scale(v);
            else if (sscanf(line, "buttons=%d", &v) == 1) btn_set_style(v);
            else if (sscanf(line, "tilt_invert=%d", &v) == 1) hid_tilt_set(0, v);
            else if (sscanf(line, "tilt_gravity=%d", &v) == 1) hid_tilt_set(1, v);
            else if (sscanf(line, "tilt_range=%d", &v) == 1) hid_tilt_set(2, v);
        }
        fclose(f);
        if (version >= 3 && aa >= 0) upscale_set_aa(aa != 0);              // an options.ini from before anti-aliasing existed keeps the new default (on)
        if (version >= 2 && scaler >= 0) upscale_set_mode(scaler);      // an options.ini from before FSR became the default keeps the new default
    }
    if (g_resW <= 0 || g_resH <= 0) g_resW = g_resH = 0;
    audio_out_set_volume(g_volume.load());
    host_log("menu: settings from %s%s: volume %d%%, fullscreen %d, resolution %dx%d, anti-aliasing %s, picture scaler %s, render scale %dx, buttons %d (Esc opens the menu)", options_path().c_str(), have ? "" : " (not there yet)",
             g_volume.load(), g_fs ? 1 : 0, g_resW, g_resH, upscale_aa() ? "on" : "off", upscale_name(upscale_mode()), upscale_render_scale(), btn_style());
    if (!have) save_settings();
}
void menu_save_settings() { save_settings(); }      // patch 337
void menu_startup_video(bool* fs, int* w, int* h) { *fs = g_fs; *w = g_resW; *h = g_resH; }
void menu_note_fullscreen(bool fs) { if (fs == g_fs) return; g_fs = fs; save_settings(); g_ver++; }
bool menu_is_open() { return g_open.load(); }
void menu_open() { if (g_open.exchange(true)) return; g_page = 0; g_sel = 1; g_drag = false; g_ver++; send_plus(); host_log("menu: opened (+ sent to the game: it pauses itself)"); }
uint32_t menu_close_count() { return g_closes.load(); }
void menu_close() { if (!g_open.exchange(false)) return; g_closes++; g_drag = false; g_page = 0; save_settings(); send_plus(); host_log("menu: closed (+ sent to the game: it carries on)"); }
bool menu_dragging() { return g_drag.load(); }

int menu_key(unsigned vk) {
    // 0x26 up, 0x28 down, 0x25 left, 0x27 right, 0x0d enter, 0x20 space, 0x1b escape (Windows virtual-key codes)
    const int page = g_page.load(), sel = g_sel.load(), n = page == 1 ? 8 : 5;
    switch (vk) {
        case 0x1b: if (page == 1) { leave_options(); return MENU_NONE; } return MENU_RETURN;
        case 0x26: g_sel = (sel + n - 1) % n; g_ver++; return MENU_NONE;
        case 0x28: g_sel = (sel + 1) % n; g_ver++; return MENU_NONE;
        case 0x25: case 0x27: {
            int dir = vk == 0x27 ? 1 : -1;
            if (page == 0) { if (sel == 0) { set_volume(g_volume.load() + 5 * dir); save_settings(); } }
            else if (sel == 0) toggle_fullscreen(); else if (sel == 1) step_resolution(dir); else if (sel == 2) step_render(dir); else if (sel == 3) toggle_aa(); else if (sel == 4) step_scaler(dir); else if (sel == 5) step_sharp(dir); else if (sel == 6) step_buttons(dir);
            return MENU_NONE;
        }
        case 0x0d: case 0x20:
            if (page == 0) {
                if (sel == 1) return MENU_RETURN;
                if (sel == 2) { enter_options(); return MENU_NONE; }
                return sel == 3 ? MENU_RESTART : sel == 4 ? MENU_EXIT : MENU_NONE;
            }
            if (sel == 0) toggle_fullscreen(); else if (sel == 1) step_resolution(1); else if (sel == 2) step_render(1); else if (sel == 3) toggle_aa(); else if (sel == 4) step_scaler(1); else if (sel == 5) step_sharp(1); else if (sel == 6) step_buttons(1); else leave_options();
            return MENU_NONE;
    }
    return MENU_NONE;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {
void send_plus() { g_plus_until = GetTickCount64() + 130; }   // about eight frames: long enough for the game to see the press
std::string exe_dir() {
    char p[MAX_PATH]; DWORD n = GetModuleFileNameA(nullptr, p, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return std::string();
    std::string s(p, n); size_t k = s.find_last_of("\\/");
    return k == std::string::npos ? std::string() : s.substr(0, k + 1);
}
}
bool menu_plus_active() { return GetTickCount64() < g_plus_until.load(); }

namespace {
const COLORREF RED_ = RGB(208, 43, 43), YEL_ = RGB(255, 201, 28), BLUE_ = RGB(47, 111, 208), NAVY_ = RGB(20, 36, 88), WHITE_ = RGB(255, 255, 255);

struct Lay { int pw, ph; double s; RECT title, volLabel, volRow, track, btn[4], opt[7], back, hint; };
Lay layout(uint32_t cw, uint32_t ch) {
    double s = ch / 720.0;
    s = std::max(0.6, std::min(3.0, s));
    if (560.0 * s > cw * 0.96) s = std::max(0.4, cw * 0.96 / 560.0);
    const double panelH = g_page.load() == 1 ? 556.0 : 450.0;      // the Options page has more rows
    if (panelH * s > ch * 0.96) s = std::max(0.4, ch * 0.96 / panelH);
    Lay L; L.s = s; L.pw = (int)(560 * s); L.ph = (int)(panelH * s);
    auto R = [&](double l, double t, double r, double b) { RECT q = {(LONG)(l * s), (LONG)(t * s), (LONG)(r * s), (LONG)(b * s)}; return q; };
    L.title = R(0, 14, 560, 82);
    L.volLabel = R(44, 92, 516, 124);
    L.volRow = R(30, 88, 530, 170);
    L.track = R(44, 134, 516, 154);
    for (int i = 0; i < 4; i++) L.btn[i] = R(70, 184 + i * 60, 490, 232 + i * 60);
    for (int i = 0; i < 7; i++) L.opt[i] = R(30, 86 + i * 50, 530, 86 + i * 50 + 44);
    L.back = g_page.load() == 1 ? R(70, 448, 490, 494) : R(70, 352, 490, 400);
    L.hint = g_page.load() == 1 ? R(20, 516, 540, 540) : R(20, 420, 540, 440);
    return L;
}
bool in(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

void fillr(HDC dc, RECT r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b); }
void framer(HDC dc, RECT r, COLORREF c, int t) {
    fillr(dc, {r.left, r.top, r.right, r.top + t}, c); fillr(dc, {r.left, r.bottom - t, r.right, r.bottom}, c);
    fillr(dc, {r.left, r.top, r.left + t, r.bottom}, c); fillr(dc, {r.right - t, r.top, r.right, r.bottom}, c);
}
HFONT font(int px, int weight, const char* face) {
    return CreateFontA(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}
void text(HDC dc, const char* t, RECT r, COLORREF c, UINT fmt, HFONT f) {
    HGDIOBJ old = SelectObject(dc, f); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, c);
    DrawTextA(dc, t, -1, &r, fmt | DT_SINGLELINE | DT_NOPREFIX); SelectObject(dc, old);
}

HDC g_dc = nullptr; HBITMAP g_bmp = nullptr; void* g_bits = nullptr; int g_w = 0, g_h = 0; uint32_t g_drawn_ver = 0;

void button(HDC dc, const Lay& L, RECT b, const char* label, COLORREF fillc, COLORREF textc, bool selected, HFONT mid) {
    double s = L.s;
    RECT shadow = b; OffsetRect(&shadow, (int)(4 * s), (int)(4 * s)); fillr(dc, shadow, NAVY_);
    fillr(dc, b, NAVY_); RECT f = {b.left + (LONG)(3 * s), b.top + (LONG)(3 * s), b.right - (LONG)(3 * s), b.bottom - (LONG)(3 * s)}; fillr(dc, f, fillc);
    text(dc, label, b, textc, DT_CENTER | DT_VCENTER, mid);
    if (selected) { RECT o = {b.left - (LONG)(5 * s), b.top - (LONG)(5 * s), b.right + (LONG)(5 * s), b.bottom + (LONG)(5 * s)}; framer(dc, o, WHITE_, std::max(2, (int)(4 * s))); }
}
void option_row(HDC dc, const Lay& L, RECT r, const char* label, const char* value, bool selected, HFONT mid) {
    double s = L.s;
    RECT sh = r; OffsetRect(&sh, (int)(3 * s), (int)(3 * s)); fillr(dc, sh, NAVY_);
    fillr(dc, r, NAVY_); RECT f = {r.left + (LONG)(3 * s), r.top + (LONG)(3 * s), r.right - (LONG)(3 * s), r.bottom - (LONG)(3 * s)}; fillr(dc, f, WHITE_);
    RECT lr = f; lr.left += (LONG)(14 * s); text(dc, label, lr, NAVY_, DT_LEFT | DT_VCENTER, mid);
    RECT vr = f; vr.right -= (LONG)(14 * s);
    std::string v = std::string("<  ") + value + "  >";
    text(dc, v.c_str(), vr, RED_, DT_RIGHT | DT_VCENTER, mid);
    if (selected) { RECT o = {r.left - (LONG)(5 * s), r.top - (LONG)(5 * s), r.right + (LONG)(5 * s), r.bottom + (LONG)(5 * s)}; framer(dc, o, YEL_, std::max(2, (int)(4 * s))); }
}

void render(const Lay& L) {
    HDC dc = g_dc; double s = L.s; int pw = L.pw, ph = L.ph;
    uint32_t* px = (uint32_t*)g_bits;
    for (int y = 0; y < ph; y++) {      // sky gradient
        int r = 92 + (190 - 92) * y / ph, g = 184 + (232 - 184) * y / ph, b = 238 + (255 - 238) * y / ph;
        uint32_t c = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        for (int x = 0; x < pw; x++) px[(size_t)y * pw + x] = c;
    }
    int t = std::max(2, (int)(4 * s));
    RECT all = {0, 0, pw, ph};
    framer(dc, all, NAVY_, t); RECT in1 = {t, t, pw - t, ph - t}; framer(dc, in1, WHITE_, std::max(1, (int)(2 * s)));
    HFONT big = font((int)(56 * s), FW_HEAVY, "Arial Black"), mid = font((int)(24 * s), FW_HEAVY, "Arial Black"), small_ = font((int)(15 * s), FW_NORMAL, "Segoe UI");
    // patch 301: one font size for every Options row, the biggest that still lets the longest label + value pair fit side by side
    HFONT optf = nullptr;
    {
        static const char* worst[][2] = {{"BUTTONS", "AUTO (PLAYSTATION)"}, {"ANTI-ALIASING", "OFF"}, {"RESOLUTION", "7680 x 4320"}, {"SHARPNESS", "NORMAL (FSR ONLY)"}, {"UPSCALER", "AMD FSR 1.0"}, {"FULLSCREEN", "OFF"}, {"RENDER SCALE", "6X (USING 4X)"}};
        const int avail = (int)((500 - 6 - 28 - 24) * s);      // row width inside its frame, less the two 14-unit margins and a gap between label and value
        for (int px = (int)(22 * s); px >= 8; px--) {
            HFONT f = font(px, FW_HEAVY, "Arial Black"); HGDIOBJ old = SelectObject(dc, f); bool ok = true;
            for (auto& w : worst) {
                std::string v = std::string("<  ") + w[1] + "  >"; SIZE a, b;
                GetTextExtentPoint32A(dc, w[0], (int)strlen(w[0]), &a); GetTextExtentPoint32A(dc, v.c_str(), (int)v.size(), &b);
                if (a.cx + b.cx > avail) { ok = false; break; }
            }
            SelectObject(dc, old);
            if (ok || px == 8) { optf = f; break; }
            DeleteObject(f);
        }
    }
    int off = std::max(2, (int)(3 * s));
    const int page = g_page.load(), sel = g_sel.load();
    const char* ttl = page == 0 ? "PAUSED" : "OPTIONS";
    RECT sh = L.title; OffsetRect(&sh, off, off);
    text(dc, ttl, sh, NAVY_, DT_CENTER | DT_VCENTER, big); text(dc, ttl, L.title, YEL_, DT_CENTER | DT_VCENTER, big);
    if (page == 0) {
        int vol = g_volume.load();
        if (sel == 0) framer(dc, L.volRow, WHITE_, std::max(2, (int)(3 * s)));
        text(dc, "VOLUME", L.volLabel, NAVY_, DT_LEFT | DT_VCENTER, mid);
        char pct[16]; snprintf(pct, sizeof pct, "%d%%", vol);
        text(dc, pct, L.volLabel, NAVY_, DT_RIGHT | DT_VCENTER, mid);
        RECT tr = L.track; fillr(dc, tr, NAVY_);
        RECT inner = {tr.left + (LONG)(2 * s), tr.top + (LONG)(2 * s), tr.right - (LONG)(2 * s), tr.bottom - (LONG)(2 * s)};
        fillr(dc, inner, WHITE_);
        int kx = tr.left + (int)((tr.right - tr.left) * vol / 100.0);
        RECT fl = inner; fl.right = std::max((int)inner.left, std::min((int)inner.right, kx)); fillr(dc, fl, YEL_);
        int kr = (int)(17 * s), cy = (tr.top + tr.bottom) / 2;
        HBRUSH kb = CreateSolidBrush(RED_); HPEN kp = CreatePen(PS_SOLID, std::max(2, (int)(3 * s)), NAVY_);
        HGDIOBJ ob = SelectObject(dc, kb), op = SelectObject(dc, kp);
        Ellipse(dc, kx - kr, cy - kr, kx + kr, cy + kr);
        SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(kb); DeleteObject(kp);
        const char* names[4] = {"RETURN TO GAME", "OPTIONS", "RESTART GAME", "EXIT GAME"};
        COLORREF fillc[4] = {YEL_, WHITE_, BLUE_, RED_}, textc[4] = {NAVY_, NAVY_, WHITE_, WHITE_};
        for (int i = 0; i < 4; i++) button(dc, L, L.btn[i], names[i], fillc[i], textc[i], sel == i + 1, mid);
        text(dc, "Esc or pad X: back to the game      Up / Down: choose      Left / Right: volume", L.hint, NAVY_, DT_CENTER | DT_VCENTER, small_);
    } else {
        char rv[48]; int ri = res_index();
        if (ri == 0) snprintf(rv, sizeof rv, "DEFAULT"); else snprintf(rv, sizeof rv, "%d x %d", g_list[(ri - 1) * 2], g_list[(ri - 1) * 2 + 1]);
        option_row(dc, L, L.opt[0], "FULLSCREEN", g_fs ? "ON" : "OFF", sel == 0, optf);
        option_row(dc, L, L.opt[1], "RESOLUTION", rv, sel == 1, optf);
        { int want = upscale_render_scale(), w0 = 0, act = upscale_render_active(&w0); char rs[40];
          if (act == 0) snprintf(rs, sizeof rs, "%dX", want); else if (want != w0) snprintf(rs, sizeof rs, "%dX - RESTART", want); else if (act != want) snprintf(rs, sizeof rs, "%dX (USING %dX)", want, act); else snprintf(rs, sizeof rs, "%dX", want);
          option_row(dc, L, L.opt[2], "RENDER SCALE", rs, sel == 2, optf); }
        option_row(dc, L, L.opt[3], "ANTI-ALIASING", upscale_aa() ? "ON" : "OFF", sel == 3, optf);
        option_row(dc, L, L.opt[4], "UPSCALER", upscale_name(upscale_mode()), sel == 4, optf);
        { static const char* sn[3] = {"SOFT", "NORMAL", "SHARP"}; char sv[40]; snprintf(sv, sizeof sv, "%s%s", sn[std::max(0, std::min(2, upscale_sharp()))], upscale_mode() == SCALER_FSR1 ? "" : " (FSR ONLY)");
          option_row(dc, L, L.opt[5], "SHARPNESS", sv, sel == 5, optf); }
        { int bs = btn_style(), sh = btn_shown(); const char* bv = bs == BTN_XBOX ? "XBOX" : bs == BTN_PLAYSTATION ? "PLAYSTATION" : bs == BTN_SWITCH ? "SWITCH" : sh == 1 ? "AUTO (XBOX)" : sh == 2 ? "AUTO (PLAYSTATION)" : "AUTO";
          option_row(dc, L, L.opt[6], "BUTTONS", bv, sel == 6, optf); }
        button(dc, L, L.back, "BACK", YEL_, NAVY_, sel == 7, mid);
        text(dc, "Esc or pad X: back      Up / Down: choose      Left / Right or Enter: change", L.hint, NAVY_, DT_CENTER | DT_VCENTER, small_);
    }
    DeleteObject(big); DeleteObject(mid); DeleteObject(small_); if (optf) DeleteObject(optf);
    GdiFlush();
}
}  // namespace

const uint32_t* menu_picture(uint32_t cw, uint32_t ch, int* x, int* y, uint32_t* w, uint32_t* h) {
    if (!g_open.load() || cw < 160 || ch < 120) return nullptr;
    Lay L = layout(cw, ch);
    if (!g_dc) g_dc = CreateCompatibleDC(nullptr);
    if (!g_dc) return nullptr;
    if (g_w != L.pw || g_h != L.ph || !g_bmp) {
        if (g_bmp) { SelectObject(g_dc, GetStockObject(DEFAULT_GUI_FONT)); DeleteObject(g_bmp); g_bmp = nullptr; }
        BITMAPINFO bi; ZeroMemory(&bi, sizeof bi);
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = L.pw; bi.bmiHeader.biHeight = -L.ph;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        g_bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, &g_bits, nullptr, 0);
        if (!g_bmp || !g_bits) { g_bmp = nullptr; return nullptr; }
        SelectObject(g_dc, g_bmp); g_w = L.pw; g_h = L.ph; g_drawn_ver = 0;
    }
    uint32_t v = g_ver.load();
    if (v != g_drawn_ver) { render(L); g_drawn_ver = v; }
    *x = ((int)cw - L.pw) / 2; *y = ((int)ch - L.ph) / 2; *w = (uint32_t)L.pw; *h = (uint32_t)L.ph;
    return (const uint32_t*)g_bits;
}

int menu_mouse(int event, int x, int y, uint32_t cw, uint32_t ch) {
    if (!g_open.load()) return MENU_NONE;
    Lay L = layout(cw, ch);
    int ox = ((int)cw - L.pw) / 2, oy = ((int)ch - L.ph) / 2, mx = x - ox, my = y - oy;
    const int page = g_page.load();
    auto slider_to = [&](int px) { int span = L.track.right - L.track.left; if (span > 0) set_volume((int)((px - L.track.left) * 100.0 / span + 0.5)); };
    if (event == 2) { if (g_drag.exchange(false)) save_settings(); return MENU_NONE; }
    if (event == 0 && g_drag.load()) { slider_to(mx); return MENU_NONE; }
    int hit = -1;
    if (page == 0) {
        if (in(L.volRow, mx, my)) hit = 0;
        for (int i = 0; i < 4; i++) if (in(L.btn[i], mx, my)) hit = i + 1;
    } else {
        for (int i = 0; i < 7; i++) if (in(L.opt[i], mx, my)) hit = i;
        if (in(L.back, mx, my)) hit = 7;
    }
    if (event == 0) { if (hit >= 0 && hit != g_sel.load()) { g_sel = hit; g_ver++; } return MENU_NONE; }
    if (event == 1 && hit >= 0) {
        if (page == 0) {
            if (hit == 0) { g_sel = 0; g_drag = true; slider_to(mx); g_ver++; return MENU_NONE; }
            if (hit == 1) return MENU_RETURN;
            if (hit == 2) { enter_options(); return MENU_NONE; }
            return hit == 3 ? MENU_RESTART : MENU_EXIT;
        }
        g_sel = hit; g_ver++;
        if (hit == 7) { leave_options(); return MENU_NONE; }
        if (hit == 0) { toggle_fullscreen(); return MENU_NONE; }
        if (hit == 3) { toggle_aa(); return MENU_NONE; }
        const RECT& r = L.opt[hit];
        int dir = mx < r.left + (r.right - r.left) * 3 / 4 ? -1 : 1;     // the left half of the value is "previous", the right half "next"
        if (mx < r.left + (r.right - r.left) / 2) dir = 0;               // the label itself only selects the row
        if (dir) { if (hit == 2) step_render(dir); else if (hit == 4) step_scaler(dir); else if (hit == 5) step_sharp(dir); else if (hit == 6) step_buttons(dir); else step_resolution(dir); }
    }
    return MENU_NONE;
}
#else
namespace { void send_plus() {} std::string exe_dir() { return std::string(); } }
bool menu_plus_active() { return false; }
const uint32_t* menu_picture(uint32_t, uint32_t, int*, int*, uint32_t*, uint32_t*) { return nullptr; }
int menu_mouse(int, int, int, uint32_t, uint32_t) { return MENU_NONE; }
#endif
