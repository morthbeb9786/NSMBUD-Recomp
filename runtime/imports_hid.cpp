// nn::hid - controllers, touch screen and vibration.
// Controller 1 is a Switch Pro Controller to the game; it is fed from the keyboard and from any Xbox-style (XInput) pad.
// The vibration classes do nothing.
// What matters here is the ARM C++ ABI rule that constructors and destructors RETURN `this` in r0;
// the game uses that return value, so a stub that returns 0 makes it write to address 0.
#include "host.h"
#include "pause_menu.h"
#include "btnicons.h"
#include <mutex>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define HID_NOOP(sig)  IMPORT(sig) { }
#define HID_ZERO(sig)  IMPORT(sig) { RET(c, 0); }
#define HID_THIS(sig)  IMPORT(sig) { /* r0 already holds `this` */ }


// ---- real input: keyboard and XInput pads, reported as Npad 1 in Pro Controller ("full key") style ----------------------
// Button bits as the Switch SDK numbers them
enum : uint64_t {
    NB_A = 1ull << 0, NB_B = 1ull << 1, NB_X = 1ull << 2, NB_Y = 1ull << 3, NB_STICK_L = 1ull << 4, NB_STICK_R = 1ull << 5,
    NB_L = 1ull << 6, NB_R = 1ull << 7, NB_ZL = 1ull << 8, NB_ZR = 1ull << 9, NB_PLUS = 1ull << 10, NB_MINUS = 1ull << 11,
    NB_LEFT = 1ull << 12, NB_UP = 1ull << 13, NB_RIGHT = 1ull << 14, NB_DOWN = 1ull << 15,
    NB_LS_LEFT = 1ull << 16, NB_LS_UP = 1ull << 17, NB_LS_RIGHT = 1ull << 18, NB_LS_DOWN = 1ull << 19,
    NB_MISC = 1ull << 30,      /* patch 324: Xbox Series Share / Switch Capture / PlayStation touch pad: only ever opens the menu, never reaches the game */
    NB_RS_LEFT = 1ull << 20, NB_RS_UP = 1ull << 21, NB_RS_RIGHT = 1ull << 22, NB_RS_DOWN = 1ull << 23,
};
struct XPad { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
struct XState { DWORD packet; XPad pad; };
typedef DWORD (WINAPI *XGetStateFn)(DWORD, XState*);
static XGetStateFn g_xget = nullptr; static bool g_xtried = false;
static bool pad_state(XPad* out) {
    static std::mutex xmu; { std::lock_guard<std::mutex> lk(xmu); if (!g_xtried) {      // patch 286: the window thread reads the pad too (for the Esc menu)
        g_xtried = true;
        const char* dlls[3] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
        for (const char* d : dlls) if (HMODULE m = LoadLibraryA(d)) { g_xget = (XGetStateFn)GetProcAddress(m, "XInputGetState"); if (g_xget) break; }
        host_log("input: %s", g_xget ? "XInput found: Xbox-style pads will work" : "no XInput: keyboard only");
    } }
    if (!g_xget) return false;
    XState st;
    for (DWORD i = 0; i < 4; i++) if (g_xget(i, &st) == 0) { *out = st.pad; btn_set_pad(PAD_KIND_XBOX); return true; }      // patch 295: the game's button pictures follow the pad
    return false;
}
static bool window_has_focus() {
    HWND f = GetForegroundWindow(); if (!f) return false;
    DWORD pid = 0; GetWindowThreadProcessId(f, &pid);
    return pid == GetCurrentProcessId();
}
static int32_t stick_axis(int v, int dead) {
    int a = v < 0 ? -v : v; if (a <= dead) return 0;
    int s = (int)((double)(a - dead) * 32767.0 / (32767 - dead)); if (s > 32767) s = 32767;
    return v < 0 ? -s : s;
}
struct NpadSample { uint64_t buttons; int32_t lx, ly, rx, ry; };

// ---- SDL2 pads: DualShock 4 / PS4, DualSense (PS5), Switch Pro, and any other pad SDL2 knows (patch 270) ------------------
// SDL2 (zlib licence, libsdl.org) is loaded at run time from SDL2.dll when that file is there: next to the game, or in a tools folder beside it.
// Without the file nothing changes: keyboard and Xbox-style (XInput) pads still work. The face buttons are asked for by POSITION (as on an Xbox pad),
// so the bottom button is the Switch's B on every pad: a Switch Pro, a PS4 Cross and an Xbox A all do the same thing.
#include <mutex>
#include <string>
namespace {
struct SdlApi {
    int (*InitSubSystem)(uint32_t); int (*SetHint)(const char*, const char*); void (*PumpEvents)(); void (*GCUpdate)(); int (*GCEventState)(int);
    int (*NumJoysticks)(); int (*IsGameController)(int); int (*GCTypeForIndex)(int); void* (*GCOpen)(int); void (*GCClose)(void*); int (*GCAttached)(void*);
    uint8_t (*GCButton)(void*, int); int16_t (*GCAxis)(void*, int); const char* (*GCName)(void*); const char* (*GetError)();
};
}
static std::string exe_folder() { char b[MAX_PATH]; DWORD n = GetModuleFileNameA(nullptr, b, MAX_PATH); std::string s(b, n); size_t k = s.find_last_of("\\/"); return k == std::string::npos ? std::string() : s.substr(0, k + 1); }
static HMODULE load_sdl2() {
    std::string d = exe_folder();
    static const char* const where[] = {"", "..\\tools\\", "..\\..\\tools\\", "tools\\"};      // beside the game; the tools folder next to the game folder; the project's tools folder
    for (const char* w : where) {
        std::string p = d + w + "SDL2.dll";
        if (GetFileAttributesA(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        if (HMODULE m = LoadLibraryExA(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) { host_log("input: SDL2 loaded from %s", p.c_str()); return m; }
        host_log("input: %s exists but could not be loaded (Windows error %lu)", p.c_str(), (unsigned long)GetLastError());
    }
    return nullptr;
}
static bool sdl_pad(NpadSample* out, bool xinputPresent) {
    static std::mutex mu; std::lock_guard<std::mutex> lk(mu);
    static bool tried = false, ok = false; static SdlApi A; static void* gc = nullptr; static DWORD lastScan = 0; static int kind = PAD_KIND_NONE;
    if (!tried) {
        tried = true; HMODULE m = load_sdl2();
        if (!m) { host_log("input: no SDL2.dll found: keyboard and Xbox-style pads only (DualShock 4, DualSense and Switch Pro pads need SDL2.dll in the tools folder)"); return false; }
        bool bad = false;
#define SDLF(f, n) A.f = (decltype(A.f))GetProcAddress(m, n); if (!A.f) { bad = true; host_log("input: SDL2.dll has no %s", n); }
        SDLF(InitSubSystem, "SDL_InitSubSystem") SDLF(SetHint, "SDL_SetHint") SDLF(PumpEvents, "SDL_PumpEvents") SDLF(GCUpdate, "SDL_GameControllerUpdate") SDLF(GCEventState, "SDL_GameControllerEventState")
        SDLF(NumJoysticks, "SDL_NumJoysticks") SDLF(IsGameController, "SDL_IsGameController") SDLF(GCTypeForIndex, "SDL_GameControllerTypeForIndex") SDLF(GCOpen, "SDL_GameControllerOpen")
        SDLF(GCClose, "SDL_GameControllerClose") SDLF(GCAttached, "SDL_GameControllerGetAttached") SDLF(GCButton, "SDL_GameControllerGetButton") SDLF(GCAxis, "SDL_GameControllerGetAxis")
        SDLF(GCName, "SDL_GameControllerName") SDLF(GetError, "SDL_GetError")
#undef SDLF
        if (bad) return false;
        static const char* const hints[][2] = {{"SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1"}, {"SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "0"}, {"SDL_JOYSTICK_HIDAPI", "1"},
            {"SDL_JOYSTICK_HIDAPI_PS4", "1"}, {"SDL_JOYSTICK_HIDAPI_PS5", "1"}, {"SDL_JOYSTICK_HIDAPI_SWITCH", "1"}, {"SDL_JOYSTICK_HIDAPI_JOY_CONS", "1"}};
        for (auto& h : hints) A.SetHint(h[0], h[1]);
        if (A.InitSubSystem(0x200 | 0x2000) != 0) { host_log("input: SDL2 could not start its controller part: %s", A.GetError()); return false; }      // SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER
        A.GCEventState(0);       // SDL_IGNORE: this program reads the pad directly and never reads SDL's event queue
        ok = true; host_log("input: SDL2 started: DualShock 4, DualSense and Switch Pro pads will work");
    }
    if (!ok) return false;
    A.PumpEvents(); A.GCUpdate();
    if (gc && !A.GCAttached(gc)) { host_log("input: the SDL pad was unplugged"); A.GCClose(gc); gc = nullptr; btn_set_sdl_pad(PAD_KIND_NONE); }
    if (!gc) {
        DWORD now = GetTickCount(); if (now - lastScan < 1000) return false; lastScan = now;
        int n = A.NumJoysticks(), pick = -1;
        for (int pass = 0; pass < 2 && pick < 0; pass++)
            for (int i = 0; i < n && pick < 0; i++) {
                if (!A.IsGameController(i)) continue;
                int ty = A.GCTypeForIndex(i);               // 1 = Xbox 360, 2 = Xbox One: the XInput code above already reads those
                if (pass == 0 && xinputPresent && (ty == 1 || ty == 2)) continue;
                pick = i;
            }
        if (pick < 0) return false;
        gc = A.GCOpen(pick);
        if (!gc) { host_log("input: SDL could not open pad %d: %s", pick, A.GetError()); return false; }
        int ty = A.GCTypeForIndex(pick);
        // SDL_GameControllerType: 3 PS3, 4 PS4, 7 PS5 = PlayStation; 5 Switch Pro, 11 / 12 / 13 Joy-Cons = Switch; everything else has Xbox-style buttons
        kind = (ty == 3 || ty == 4 || ty == 7) ? PAD_KIND_PLAYSTATION : (ty == 5 || ty == 11 || ty == 12 || ty == 13) ? PAD_KIND_SWITCH : PAD_KIND_XBOX;
        const char* nm = A.GCName(gc); host_log("input: SDL pad opened: %s (SDL type %d)", nm ? nm : "?", ty);
    }
    auto btn = [&](int b) { return A.GCButton(gc, b) != 0; };
    uint64_t b = 0;
    if (btn(0)) b |= NB_B;  if (btn(1)) b |= NB_A;  if (btn(2)) b |= NB_Y;  if (btn(3)) b |= NB_X;      // south, east, west, north
    if (btn(4)) b |= NB_MINUS; if (btn(6)) b |= NB_PLUS; if (btn(7)) b |= NB_STICK_L; if (btn(8)) b |= NB_STICK_R;
    if (btn(9)) b |= NB_L; if (btn(10)) b |= NB_R;
    if (btn(15) || btn(20)) b |= NB_MISC;      // patch 324: SDL's 'misc 1' (Xbox Series Share, Switch Capture) and the PlayStation touch pad
    if (btn(11)) b |= NB_UP; if (btn(12)) b |= NB_DOWN; if (btn(13)) b |= NB_LEFT; if (btn(14)) b |= NB_RIGHT;
    if (A.GCAxis(gc, 4) > 12000) b |= NB_ZL;  if (A.GCAxis(gc, 5) > 12000) b |= NB_ZR;                 // the triggers are axes in SDL (a Switch Pro's are buttons that read 0 or full)
    btn_set_sdl_pad(kind);
    out->buttons = b;
    out->lx = stick_axis(A.GCAxis(gc, 0), 7849); out->ly = -stick_axis(A.GCAxis(gc, 1), 7849);          // SDL's up is negative
    out->rx = stick_axis(A.GCAxis(gc, 2), 8689); out->ry = -stick_axis(A.GCAxis(gc, 3), 8689);
    return true;
}
// patch 286: the Esc menu can be used from a pad.  The window thread asks for the pad's state as menu keys (see pause_menu.h); only while the game window has focus.
uint32_t hid_menu_pad() {
    // patch 324: this no longer needs the game window to have focus. The game itself reads the pad whether or not the window has focus (so it kept playing and saw the View button as the
    // game's - button), but the menu would not open: View and Esc seemed to "sometimes" do nothing whenever the window had lost focus. The menu now opens from the pad either way.
    const bool foc = window_has_focus();
    uint64_t b = 0; int lx = 0, ly = 0; bool xb = false, sb = false;
    XPad p;
    if (pad_state(&p)) {
        if (p.buttons & 0x1000) b |= NB_B;  if (p.buttons & 0x2000) b |= NB_A;  if (p.buttons & 0x4000) b |= NB_Y;  if (p.buttons & 0x8000) b |= NB_X;
        if (p.buttons & 0x0010) b |= NB_PLUS; if (p.buttons & 0x0020) b |= NB_MINUS;
        if (p.buttons & 0x0001) b |= NB_UP;   if (p.buttons & 0x0002) b |= NB_DOWN; if (p.buttons & 0x0004) b |= NB_LEFT; if (p.buttons & 0x0008) b |= NB_RIGHT;
        lx = stick_axis(p.lx, 7849); ly = stick_axis(p.ly, 7849);
        xb = (p.buttons & 0x0030) != 0;
    }
    NpadSample sp = {0, 0, 0, 0, 0};
    if (sdl_pad(&sp, g_xget != nullptr)) { b |= sp.buttons; sb = (sp.buttons & (NB_PLUS | NB_MINUS | NB_MISC)) != 0; if (sp.lx || sp.ly) { lx = sp.lx; ly = sp.ly; } }
    {   // patch 324: every press of View (-), Menu (+) or Share is written to the log (the first 80), with which reader saw it and whether the window had focus
        static uint64_t last = 0; static int nlog = 0; const uint64_t mask = NB_PLUS | NB_MINUS | NB_MISC;
        if (((b ^ last) & mask) && nlog < 80) { nlog++; host_log("input: pad buttons View(-)=%d Menu(+)=%d Share=%d  (seen by: XInput %d, SDL %d; window focus %d)", (b & NB_MINUS) ? 1 : 0, (b & NB_PLUS) ? 1 : 0, (b & NB_MISC) ? 1 : 0, xb ? 1 : 0, sb ? 1 : 0, foc ? 1 : 0); }
        last = b;
    }
    uint32_t m = 0;
    if ((b & NB_UP) || ly > 16000) m |= PAD_UP;      if ((b & NB_DOWN) || ly < -16000) m |= PAD_DOWN;
    if ((b & NB_LEFT) || lx < -16000) m |= PAD_LEFT; if ((b & NB_RIGHT) || lx > 16000) m |= PAD_RIGHT;
    if (b & (NB_A | NB_B)) m |= PAD_CONFIRM;
    if (b & (NB_X | NB_Y | NB_PLUS | NB_MINUS | NB_MISC)) m |= PAD_BACK;
    if (b & (NB_MINUS | NB_MISC)) m |= PAD_MENU;
    return m;
}
static NpadSample read_input() {
    NpadSample n = {0, 0, 0, 0, 0};
    static uint32_t s_close_seen = 0; static bool s_guard = false;      // after the menu closes, keys and pad buttons that are still held do not reach the game until they are let go
    { uint32_t cc = menu_close_count(); if (cc != s_close_seen) { s_close_seen = cc; s_guard = true; } }
    if (menu_is_open()) { if (menu_plus_active()) n.buttons |= NB_PLUS; return n; }   // patch 279: while the Esc menu is open the game gets no keys or pad, only the + that pauses it
    const bool foc = window_has_focus();
    {   // an Xbox pad works whether or not the window has focus; the keyboard only counts when it does
        auto key = [foc](int vk) { return foc && (GetAsyncKeyState(vk) & 0x8000) != 0; };
        if (!foc) { static int nf = 0; static DWORD last = 0; DWORD now = GetTickCount();
            if (nf < 6 && now - last > 2000 && ((GetAsyncKeyState('Q') | GetAsyncKeyState('E') | GetAsyncKeyState(VK_RETURN) | GetAsyncKeyState('K') | GetAsyncKeyState('X') | GetAsyncKeyState(VK_SPACE)) & 0x8000)) { nf++; last = now; host_log("input: a game key is down, but the game window does not have focus (click on the game window first)"); } }
        // keyboard: arrows = D-pad, WASD = left stick; K/X = A, J/Z/Space = B, I/V = X, U/C = Y, Q/E = L/R, 1/3 = ZL/ZR, Enter = +, Backspace = -
        if (key(VK_LEFT)) n.buttons |= NB_LEFT;   if (key(VK_RIGHT)) n.buttons |= NB_RIGHT;
        if (key(VK_UP)) n.buttons |= NB_UP;       if (key(VK_DOWN)) n.buttons |= NB_DOWN;
        if (key('A')) n.lx -= 32767;  if (key('D')) n.lx += 32767;
        if (key('W')) n.ly += 32767;  if (key('S')) n.ly -= 32767;
        if (key('K') || key('X')) n.buttons |= NB_A;
        if (key('J') || key('Z') || key(VK_SPACE)) n.buttons |= NB_B;
        if (key('I') || key('V')) n.buttons |= NB_X;
        if (key('U') || key('C')) n.buttons |= NB_Y;
        if (key('Q')) n.buttons |= NB_L;   if (key('E')) n.buttons |= NB_R;
        if (key('1')) n.buttons |= NB_ZL;  if (key('3')) n.buttons |= NB_ZR;
        if (key(VK_RETURN)) n.buttons |= NB_PLUS;
        if (key(VK_BACK) || key(VK_TAB)) n.buttons |= NB_MINUS;
        XPad p;
        if (pad_state(&p)) {
            // an Xbox pad is mapped by position: the bottom face button (Xbox A) is the Switch's B, and so on
            if (p.buttons & 0x1000) n.buttons |= NB_B;  if (p.buttons & 0x2000) n.buttons |= NB_A;
            if (p.buttons & 0x4000) n.buttons |= NB_Y;  if (p.buttons & 0x8000) n.buttons |= NB_X;
            if (p.buttons & 0x0100) n.buttons |= NB_L;  if (p.buttons & 0x0200) n.buttons |= NB_R;
            if (p.lt > 100) n.buttons |= NB_ZL;         if (p.rt > 100) n.buttons |= NB_ZR;
            if (p.buttons & 0x0010) n.buttons |= NB_PLUS; if (p.buttons & 0x0020) n.buttons |= NB_MINUS;
            if (p.buttons & 0x0040) n.buttons |= NB_STICK_L; if (p.buttons & 0x0080) n.buttons |= NB_STICK_R;
            if (p.buttons & 0x0001) n.buttons |= NB_UP;   if (p.buttons & 0x0002) n.buttons |= NB_DOWN;
            if (p.buttons & 0x0004) n.buttons |= NB_LEFT; if (p.buttons & 0x0008) n.buttons |= NB_RIGHT;
            int lx = stick_axis(p.lx, 7849), ly = stick_axis(p.ly, 7849), rx = stick_axis(p.rx, 8689), ry = stick_axis(p.ry, 8689);
            if (lx || ly) { n.lx = lx; n.ly = ly; }
            n.rx = rx; n.ry = ry;
        }
        { NpadSample sp = {0, 0, 0, 0, 0};      // patch 270: DualShock 4, DualSense, Switch Pro (through SDL2); works whether or not the window has focus
          if (sdl_pad(&sp, g_xget != nullptr)) { n.buttons |= (sp.buttons & ~NB_MISC); if (sp.lx || sp.ly) { n.lx = sp.lx; n.ly = sp.ly; } if (sp.rx || sp.ry) { n.rx = sp.rx; n.ry = sp.ry; } } }
        if (n.lx > 32767) n.lx = 32767; if (n.lx < -32767) n.lx = -32767; if (n.ly > 32767) n.ly = 32767; if (n.ly < -32767) n.ly = -32767;
        // the sticks also report as buttons, like on the real thing
        if (n.lx < -16000) n.buttons |= NB_LS_LEFT;  if (n.lx > 16000) n.buttons |= NB_LS_RIGHT;
        if (n.ly > 16000) n.buttons |= NB_LS_UP;     if (n.ly < -16000) n.buttons |= NB_LS_DOWN;
        if (n.rx < -16000) n.buttons |= NB_RS_LEFT;  if (n.rx > 16000) n.buttons |= NB_RS_RIGHT;
        if (n.ry > 16000) n.buttons |= NB_RS_UP;     if (n.ry < -16000) n.buttons |= NB_RS_DOWN;
    }
    if (s_guard) { if (n.buttons == 0 && n.lx == 0 && n.ly == 0 && n.rx == 0 && n.ry == 0) s_guard = false; else n = NpadSample{0, 0, 0, 0, 0}; }
    if (menu_plus_active()) n.buttons |= NB_PLUS;   // patch 279: the menu just closed: the + that lets the game carry on
    return n;
}
// The game reads a short history of states, newest first, each with a rising sampling number.
static NpadSample g_ring[16]; static uint64_t g_ring_no[16]; static uint32_t g_ring_n = 0; static uint64_t g_sample_no = 0, g_last_tick = 0;
static void npad_sample_now() {
    LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
    uint64_t now = (uint64_t)(t.QuadPart * 1000 / f.QuadPart);                 // ms
    if (g_ring_n && now - g_last_tick < 4) return;
    g_last_tick = now;
    NpadSample s = read_input();
    static uint64_t last_logged = ~0ull; static int logged = 0;
    if (s.buttons != last_logged && logged < 60) { logged++; last_logged = s.buttons; host_log("input: buttons %06llx stick %d,%d", (unsigned long long)s.buttons, s.lx, s.ly); }
    for (int i = 15; i > 0; i--) { g_ring[i] = g_ring[i - 1]; g_ring_no[i] = g_ring_no[i - 1]; }
    g_ring[0] = s; g_ring_no[0] = ++g_sample_no; if (g_ring_n < 16) g_ring_n++;
}
IMPORT("nn::hid::GetNpadStyleSet(unsigned int const&)") { uint32_t id = c->r[0] ? RD32(c->r[0]) : 0xffff; static int n; if (n++ < 6) host_log("input: game asked which styles controller %u has", id); RET(c, id == 0 ? 1u : 0u); }    // controller 1 is a Pro Controller (bit 0); the others are not connected
IMPORT("nn::hid::GetNpadStates(nn::hid::NpadFullKeyState*, int, unsigned int const&)") {
    uint32_t out = c->r[0]; int count = (int)c->r[1]; uint32_t id = c->r[2] ? RD32(c->r[2]) : 0xffff;
    { static int n; static uint64_t calls, last_report; calls++; if (n++ < 6) {
        std::string chain; int cnt = 0;      // which game code is asking: return addresses on the guest stack
        for (uint32_t a = c->r[13]; a < c->r[13] + 0x400 && cnt < 10; a += 4) {
            uint32_t v = RD32(a);
            if (v > 0x60000000u && v < 0x609ae990u && (v & 3) == 0) { uint32_t pv = RD32(v - 4);
                if ((pv & 0x0f000000) == 0x0b000000 || (pv & 0x0ffffff0) == 0x012fff30) { char b[16]; snprintf(b, sizeof b, " %08x", v); chain += b; cnt++; } }
        }
        host_log("input: game reads up to %d states of controller %u (output %08x, called from %08x; stack:%s)", count, id, out, c->r[14], chain.c_str()); }
      if (GetTickCount64() - last_report > 10000) { last_report = GetTickCount64(); host_log("input: %llu state reads so far", (unsigned long long)calls); } }
    if (id != 0 || !out || count <= 0) { RET(c, 0); return; }
    npad_sample_now();
    int n = count < (int)g_ring_n ? count : (int)g_ring_n;
    for (int i = 0; i < n; i++) {            // NpadFullKeyState, 40 bytes: sampling number, buttons, left stick x/y, right stick x/y, attributes
        uint32_t p = out + 40u * i;
        WR64(p, g_ring_no[i]); WR64(p + 8, g_ring[i].buttons);
        WR32(p + 16, (uint32_t)g_ring[i].lx); WR32(p + 20, (uint32_t)g_ring[i].ly); WR32(p + 24, (uint32_t)g_ring[i].rx); WR32(p + 28, (uint32_t)g_ring[i].ry);
        WR32(p + 32, 1u); WR32(p + 36, 0);   // attributes: connected
    }
    RET(c, (uint32_t)n);
}

// ---- controller set-up and state: report nothing connected --------------------------------------
HID_NOOP("nn::hid::InitializeNpad()")
IMPORT("nn::hid::SetSupportedNpadIdType(unsigned int const*, unsigned int)") {
    uint32_t p = c->r[0], n = c->r[1]; char buf[128]; int k = 0; buf[0] = 0;
    for (uint32_t i = 0; i < n && i < 8 && p && recomp_readable(p + 4 * i, 4); i++) k += snprintf(buf + k, sizeof buf - k, " %u", RD32(p + 4 * i));
    host_log("input: game supports controller ids:%s", buf);
}
IMPORT("nn::hid::SetSupportedNpadStyleSet(nn::util::BitFlagSet<32, nn::hid::NpadStyleTag>)") { host_log("input: game supports controller styles %08x (1 = Pro Controller, 2 = handheld, 4 = two Joy-Con, 8/16 = single Joy-Con)", c->r[0]); }
HID_NOOP("nn::hid::SetNpadJoyHoldType(nn::hid::NpadJoyHoldType)")
HID_NOOP("nn::hid::SwapNpadAssignment(unsigned int const&, unsigned int const&)")
HID_NOOP("nn::hid::StartLrAssignmentMode()")
HID_NOOP("nn::hid::StopLrAssignmentMode()")
HID_NOOP("nn::hid::InitializeTouchScreen()")
HID_ZERO("nn::hid::GetNpadStates(nn::hid::NpadHandheldState*, int, unsigned int const&)")
HID_ZERO("nn::hid::GetNpadStates(nn::hid::NpadJoyDualState*, int, unsigned int const&)")
HID_ZERO("nn::hid::GetNpadStates(nn::hid::NpadJoyLeftState*, int, unsigned int const&)")
HID_ZERO("nn::hid::GetNpadStates(nn::hid::NpadJoyRightState*, int, unsigned int const&)")
HID_ZERO("nn::hid::GetSixAxisSensorHandles(nn::hid::SixAxisSensorHandle*, int, unsigned int const&, nn::util::BitFlagSet<32, nn::hid::NpadStyleTag>)")
HID_NOOP("nn::hid::GetSixAxisSensorStates(nn::hid::SixAxisSensorState*, int, nn::hid::SixAxisSensorHandle const&)")
HID_NOOP("nn::hid::StartSixAxisSensor(nn::hid::SixAxisSensorHandle const&)")
HID_ZERO("nn::hid::GetVibrationDeviceHandles(nn::hid::VibrationDeviceHandle*, int, unsigned int const&, nn::util::BitFlagSet<32, nn::hid::NpadStyleTag>)")
HID_NOOP("nn::hid::InitializeVibrationDevice(nn::hid::VibrationDeviceHandle const&)")
HID_NOOP("nn::hid::SendVibrationValue(nn::hid::VibrationDeviceHandle const&, nn::hid::VibrationValue const&)")
HID_ZERO("nn::hid::ShowControllerSupport(nn::hid::ControllerSupportResultInfo*, nn::hid::ControllerSupportArg const&)")
// touch screen: no samples (sampling number 0, count 0)
IMPORT("void nn::hid::GetTouchScreenState<1u>(nn::hid::TouchScreenState<1u>*)") { uint32_t p = c->r[0]; if (p) { WR64(p, 0); WR32(p + 8, 0); WR32(p + 12, 0); } }

// ---- vibration classes: objects that exist and do nothing ---------------------------------------
HID_THIS("nn::hid::VibrationNode::VibrationNode()")
HID_THIS("nn::hid::VibrationNode::~VibrationNode()")
HID_NOOP("nn::hid::VibrationNode::Update()")
HID_THIS("nn::hid::VibrationMixer::VibrationMixer()")
HID_THIS("nn::hid::VibrationMixer::~VibrationMixer()")
HID_NOOP("nn::hid::VibrationMixer::OnNextSampleRequired(nn::hid::VibrationValue*, nn::util::IntrusiveList<nn::hid::VibrationNodeConnection, nn::util::IntrusiveListBaseNodeTraits<nn::hid::VibrationNodeConnection, nn::hid::VibrationNodeConnection> >*)")
HID_THIS("nn::hid::VibrationNodeConnection::VibrationNodeConnection()")
HID_THIS("nn::hid::VibrationNodeConnection::~VibrationNodeConnection()")
HID_NOOP("nn::hid::VibrationNodeConnection::Connect(nn::hid::VibrationNode*, nn::hid::VibrationNode*)")
HID_NOOP("nn::hid::VibrationNodeConnection::SetModulation(nn::hid::VibrationModulation const&)")
HID_THIS("nn::hid::VibrationPlayer::VibrationPlayer()")
HID_THIS("nn::hid::VibrationPlayer::~VibrationPlayer()")
HID_ZERO("nn::hid::VibrationPlayer::IsLoaded() const")
HID_ZERO("nn::hid::VibrationPlayer::IsPlaying() const")
HID_NOOP("nn::hid::VibrationPlayer::Load(void const*, unsigned int)")
HID_NOOP("nn::hid::VibrationPlayer::Unload()")
HID_NOOP("nn::hid::VibrationPlayer::Play()")
HID_NOOP("nn::hid::VibrationPlayer::Stop()")
HID_NOOP("nn::hid::VibrationPlayer::SetCurrentPosition(int)")
HID_NOOP("nn::hid::VibrationPlayer::OnNextSampleRequired(nn::hid::VibrationValue*, nn::util::IntrusiveList<nn::hid::VibrationNodeConnection, nn::util::IntrusiveListBaseNodeTraits<nn::hid::VibrationNodeConnection, nn::hid::VibrationNodeConnection> >*)")
HID_THIS("nn::hid::VibrationTarget::VibrationTarget()")
HID_THIS("nn::hid::VibrationTarget::~VibrationTarget()")
HID_NOOP("nn::hid::VibrationTarget::SetVibrationDeviceHandle(nn::hid::VibrationDeviceHandle const&)")
HID_NOOP("nn::hid::VibrationTarget::UnsetVibrationDeviceHandle()")
HID_THIS("nn::hid::VibrationWriter::VibrationWriter()")
HID_NOOP("nn::hid::VibrationWriter::Write(nn::hid::VibrationValue const&)")
