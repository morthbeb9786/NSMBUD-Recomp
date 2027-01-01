#include "display.h"
void gpu_report_mode_on();   // gpu_vk.cpp: F6 turns on the saving of pictures and textures for a report
void gpu_zip_screenshots();   // gpu_vk.cpp: bundle the pictures in the screenshots folder into screenshots.zip
#include "gpu.h"
#include "gfx_vk.h"
#include "pause_menu.h"
#include <atomic>
#include <cstdio>
#include <cmath>
#include <cstdarg>
#include <vector>
#include <algorithm>
#include <string>

DisplayOptions g_display_opt;
void host_log(const char* fmt, ...);

static std::atomic<uint32_t> g_clear_rgb{0};
static std::atomic<uint64_t> g_frame{0};

static uint8_t to_byte(float v) {
    if (!(v > 0.0f)) return 0;           // also catches NaN
    if (v >= 1.0f) return 255;
    return (uint8_t)(v * 255.0f + 0.5f);
}
void display_set_clear(float r, float g, float b) {
    gfx_set_clear(r, g, b);
    g_clear_rgb.store((uint32_t)to_byte(r) | ((uint32_t)to_byte(g) << 8) | ((uint32_t)to_byte(b) << 16), std::memory_order_relaxed);
}
void display_present(uint64_t frame) {
    g_frame.store(frame, std::memory_order_relaxed);
    if (gfx_active()) gfx_present(frame);
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

// patch 189: a message that stands out in the console window - white on a green bar, with a short beep - for things the person is waiting for
void host_log_hi(const char* fmt, ...) {
    char msg[300]; va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE); CONSOLE_SCREEN_BUFFER_INFO info; bool con = h != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h, &info);
    host_log("********************************************************************");
    if (con) SetConsoleTextAttribute(h, BACKGROUND_GREEN | FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY);
    host_log("***  %s", msg);
    if (con) SetConsoleTextAttribute(h, info.wAttributes);
    host_log("********************************************************************");
    MessageBeep(MB_OK);
}
#include <thread>
#include <string>
// patch 368: a loud, clear beep for the keys the person presses and cannot otherwise tell worked (Windows' own MessageBeep is silent on many sound schemes): 1 = picture saved (F12), 2 = quick save done (F5), 3 = quick save failed
void host_beep(int kind) {
    std::thread([kind] { if (kind == 1) Beep(1400, 140); else if (kind == 2) { Beep(1000, 110); Beep(1600, 200); } else if (kind == 4) { Beep(800, 90); } else if (kind == 5) { Beep(700, 90); Beep(1100, 90); } else if (kind == 6) { Beep(900, 70); Beep(900, 70); } else { Beep(400, 350); } }).detach();      // patch 391: 4 = a developer key was received (short), 5 = a draw finder started or stopped (two rising notes), 6 = F6 (two short beeps)
}

static HWND g_hwnd = nullptr;
static bool g_fullscreen = false;
static LONG g_saved_style = 0;
static RECT g_saved_rect = {0, 0, 0, 0};
static std::atomic<int> g_state{0};      // 0 starting, 1 window is up, -1 failed

// patch 283: the chosen resolution (0 = the default: a 1280x720 window, or the desktop resolution in fullscreen) and the display mode changes that go with it.
static int g_res_w = 0, g_res_h = 0;
static bool g_mode_changed = false;
struct ResEntry { int w, h, hz; };
static std::vector<ResEntry> g_res;
static void refresh_res_list(HWND h) {
    g_res.clear();
    MONITORINFOEXW mi; ZeroMemory(&mi, sizeof mi); mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), (MONITORINFO*)&mi)) return;
    DEVMODEW dm; ZeroMemory(&dm, sizeof dm); dm.dmSize = sizeof dm;
    for (DWORD i = 0; EnumDisplaySettingsW(mi.szDevice, i, &dm); i++) {
        if (dm.dmBitsPerPel < 32 || dm.dmPelsWidth < 800 || dm.dmPelsHeight < 450) continue;
        bool found = false;
        for (auto& e : g_res) if (e.w == (int)dm.dmPelsWidth && e.h == (int)dm.dmPelsHeight) { found = true; if ((int)dm.dmDisplayFrequency > e.hz) e.hz = (int)dm.dmDisplayFrequency; }
        if (!found) g_res.push_back({(int)dm.dmPelsWidth, (int)dm.dmPelsHeight, (int)dm.dmDisplayFrequency});
    }
    std::sort(g_res.begin(), g_res.end(), [](const ResEntry& a, const ResEntry& b) { return a.w != b.w ? a.w > b.w : a.h > b.h; });
}
int display_res_list(int* wh, int maxn) {
    if (g_hwnd) refresh_res_list(g_hwnd);
    int n = 0;
    for (auto& e : g_res) { if (n >= maxn) break; wh[n * 2] = e.w; wh[n * 2 + 1] = e.h; n++; }
    return n;
}
bool display_is_fullscreen() { return g_fullscreen; }

// fullscreen: a borderless window over the monitor; with a chosen resolution the monitor is switched to that mode first (temporary: Windows puts the desktop
// back when the game ends)
static void enter_fullscreen_mode(HWND h) {
    MONITORINFOEXW mi; ZeroMemory(&mi, sizeof mi); mi.cbSize = sizeof mi;
    HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    GetMonitorInfoW(mon, (MONITORINFO*)&mi);
    if (g_res_w > 0 && g_res_h > 0) {
        refresh_res_list(h);
        int hz = 0; for (auto& e : g_res) if (e.w == g_res_w && e.h == g_res_h) hz = e.hz;
        DEVMODEW dm; ZeroMemory(&dm, sizeof dm); dm.dmSize = sizeof dm;
        dm.dmPelsWidth = (DWORD)g_res_w; dm.dmPelsHeight = (DWORD)g_res_h; dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        if (hz > 0) { dm.dmDisplayFrequency = (DWORD)hz; dm.dmFields |= DM_DISPLAYFREQUENCY; }
        LONG r = ChangeDisplaySettingsExW(mi.szDevice, &dm, nullptr, CDS_FULLSCREEN, nullptr);
        if (r == DISP_CHANGE_SUCCESSFUL) { g_mode_changed = true; host_log("window: screen switched to %dx%d at %d Hz", g_res_w, g_res_h, hz); }
        else { host_log("window: the screen would not switch to %dx%d (code %ld); using the desktop resolution", g_res_w, g_res_h, (long)r); ChangeDisplaySettingsExW(mi.szDevice, nullptr, nullptr, 0, nullptr); g_mode_changed = false; }
    } else if (g_mode_changed) { ChangeDisplaySettingsExW(mi.szDevice, nullptr, nullptr, 0, nullptr); g_mode_changed = false; }
    GetMonitorInfoW(mon, (MONITORINFO*)&mi);      // the monitor's rectangle may have changed
    SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}
static void leave_mode(HWND h) {
    if (!g_mode_changed) return;
    MONITORINFOEXW mi; ZeroMemory(&mi, sizeof mi); mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), (MONITORINFO*)&mi);
    ChangeDisplaySettingsExW(mi.szDevice, nullptr, nullptr, 0, nullptr); g_mode_changed = false;
}
// windowed: the picture area (client area) gets the chosen size, kept inside the screen, centred
static void apply_windowed_size(HWND h) {
    int cw = g_res_w > 0 ? g_res_w : 1280, ch = g_res_h > 0 ? g_res_h : 720;
    if (IsZoomed(h)) ShowWindow(h, SW_RESTORE);
    MONITORINFO mi; mi.cbSize = sizeof mi; GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
    RECT r = {0, 0, cw, ch}; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top, aw = mi.rcWork.right - mi.rcWork.left, ah = mi.rcWork.bottom - mi.rcWork.top;
    if (ww > aw) ww = aw;
    if (wh > ah) wh = ah;
    int x = mi.rcWork.left + (aw - ww) / 2, y = mi.rcWork.top + (ah - wh) / 2;
    SetWindowPos(h, HWND_NOTOPMOST, x, y, ww, wh, SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
}

static void set_fullscreen(HWND h, bool fs) {
    if (fs == g_fullscreen) return;
    if (fs) {
        g_saved_style = GetWindowLongW(h, GWL_STYLE);
        GetWindowRect(h, &g_saved_rect);
        SetWindowLongW(h, GWL_STYLE, g_saved_style & ~(LONG)WS_OVERLAPPEDWINDOW);
        enter_fullscreen_mode(h);
    } else {
        leave_mode(h);
        SetWindowLongW(h, GWL_STYLE, g_saved_style);
        SetWindowPos(h, HWND_NOTOPMOST, g_saved_rect.left, g_saved_rect.top, g_saved_rect.right - g_saved_rect.left,
                     g_saved_rect.bottom - g_saved_rect.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    g_fullscreen = fs;
    menu_note_fullscreen(fs);
}
// the Options screen: fullscreen on / off and the resolution
void display_apply_video(bool fs, int w, int h) {
    HWND hw = g_hwnd; if (!hw) return;
    g_res_w = w; g_res_h = h;
    if (fs) {
        if (g_fullscreen) enter_fullscreen_mode(hw);      // already fullscreen: only the resolution changed
        else set_fullscreen(hw, true);
    } else {
        if (g_fullscreen) { set_fullscreen(hw, false); }
        apply_windowed_size(hw);
    }
    host_log("window: %s, resolution %s", fs ? "fullscreen" : "windowed", w > 0 ? (std::to_string(w) + "x" + std::to_string(h)).c_str() : "default");
}

static void paint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT cr; GetClientRect(h, &cr);
    int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
    if (cw > 0 && ch > 0) {
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, cw, ch);
        HGDIOBJ old = SelectObject(mem, bmp);
        // black bars everywhere, then the 16:9 picture area in the middle (never stretched)
        HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(mem, &cr, black);
        DeleteObject(black);
        int w = cw, hh = (int)((long long)cw * 9 / 16);
        if (hh > ch) { hh = ch; w = (int)((long long)ch * 16 / 9); }
        RECT pic; pic.left = (cw - w) / 2; pic.top = (ch - hh) / 2; pic.right = pic.left + w; pic.bottom = pic.top + hh;
        uint32_t rgb = g_clear_rgb.load(std::memory_order_relaxed);
        HBRUSH fill = CreateSolidBrush(RGB(rgb & 255, (rgb >> 8) & 255, (rgb >> 16) & 255));
        FillRect(mem, &pic, fill);
        DeleteObject(fill);
        HBRUSH edge = CreateSolidBrush(RGB(70, 70, 70));   // thin outline so the picture area shows even when the game clears to black
        FrameRect(mem, &pic, edge);
        DeleteObject(edge);

        static ULONGLONG last_tick = 0; static uint64_t last_frame = 0; static double fps = 0;
        uint64_t fr = g_frame.load(std::memory_order_relaxed);
        ULONGLONG now = GetTickCount64();
        if (last_tick == 0) { last_tick = now; last_frame = fr; }
        else if (now - last_tick >= 500) { fps = (double)(fr - last_frame) * 1000.0 / (double)(now - last_tick); last_tick = now; last_frame = fr; }

        char line[160];
        SelectObject(mem, GetStockObject(ANSI_FIXED_FONT));
        SetBkMode(mem, TRANSPARENT);
        int y = pic.top + 8, x = pic.left + 10;
        SetTextColor(mem, RGB(255, 255, 255));
        int n = snprintf(line, sizeof line, "NSMBUD - native recomp"); TextOutA(mem, x, y, line, n); y += 18;
        n = snprintf(line, sizeof line, "frames presented: %llu   (%.1f per second)", (unsigned long long)fr, fps); TextOutA(mem, x, y, line, n); y += 18;
        n = snprintf(line, sizeof line, "colour of the game's latest clear: %u %u %u", rgb & 255, (rgb >> 8) & 255, (rgb >> 16) & 255); TextOutA(mem, x, y, line, n); y += 18;
        n = snprintf(line, sizeof line, "drawing is not hooked up yet.   F11 / Alt+Enter: fullscreen   F10: quit"); TextOutA(mem, x, y, line, n);

        BitBlt(dc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
    }
    EndPaint(h, &ps);
}

// patch 279: the pause menu's buttons.  Restart starts a second copy of the game with the same options and asks it (--wait-pid) to wait until this one has closed,
// so the log and the save files are free again; the game carries on from its last save.
static void restart_game() {
    wchar_t exe[MAX_PATH]; DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) { host_log("menu: restart failed, the program's own path is not known"); return; }
    std::wstring cmd = GetCommandLineW();
    cmd += L" --wait-pid " + std::to_wstring((unsigned long)GetCurrentProcessId());
    STARTUPINFOW si; ZeroMemory(&si, sizeof si); si.cb = sizeof si; PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof pi);
    if (!CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { host_log("menu: restart failed (%lu)", GetLastError()); return; }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    host_log("menu: restarting the game"); gpu_zip_screenshots(); ExitProcess(0);
}
static void menu_do(int action) {
    if (action == MENU_RETURN) menu_close();
    else if (action == MENU_RESTART) restart_game();
    else if (action == MENU_EXIT) { host_log("menu: exit game"); gpu_zip_screenshots(); ExitProcess(0); }
}
static void menu_mouse_msg(HWND h, int ev, LPARAM lp) {
    RECT cr; GetClientRect(h, &cr);
    int act = menu_mouse(ev, (short)LOWORD(lp), (short)HIWORD(lp), (uint32_t)(cr.right - cr.left), (uint32_t)(cr.bottom - cr.top));
    if (ev == 1 && menu_dragging()) SetCapture(h);
    if (ev == 2) ReleaseCapture();
    if (act) menu_do(act);
}

// patch 286: pad control of the Esc menu.  The window thread looks at the pad every loop (about every 16 ms): the - button (Back / Select / Share) opens the menu;
// inside it the D-pad or left stick moves (holding repeats), A or B confirms, X, Y, + or - go back (like Esc).
static void pad_tick() {
    static uint32_t prev = 0; static ULONGLONG hold_since[4] = {0, 0, 0, 0}, next_rep[4] = {0, 0, 0, 0};
    const uint32_t m = hid_menu_pad(), pressed = m & ~prev; prev = m;
    if (!menu_is_open()) {
        if (pressed & PAD_MENU) {
            static int nlog = 0;
            if (!gfx_active()) { if (nlog++ < 20) host_log("menu: View/Share pressed on the pad but the picture is not ready yet, so the menu did not open"); return; }
            if (nlog++ < 40) host_log("menu: opened from the pad (View / Share button; window focus %d)", GetForegroundWindow() == g_hwnd ? 1 : 0);
            if (g_hwnd && GetForegroundWindow() != g_hwnd) SetForegroundWindow(g_hwnd);      // patch 324: bring the window forward if Windows lets us, so the menu can be seen
            menu_open();
        }
        return;
    }
    auto act = [](int a) { if (a) menu_do(a); };
    if (pressed & PAD_CONFIRM) act(menu_key(0x0d));
    if (pressed & PAD_BACK) { act(menu_key(0x1b)); return; }
    const uint32_t bit[4] = {PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT}; const unsigned vk[4] = {0x26, 0x28, 0x25, 0x27};
    const ULONGLONG now = GetTickCount64();
    for (int i = 0; i < 4; i++) {
        if (!(m & bit[i])) { hold_since[i] = 0; continue; }
        if (pressed & bit[i]) { hold_since[i] = now; next_rep[i] = now + 380; act(menu_key(vk[i])); }
        else if (hold_since[i] && now >= next_rep[i]) { next_rep[i] = now + (i >= 2 ? 90 : 170); act(menu_key(vk[i])); }
    }
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_CLOSE:
            host_log("window closed: exiting");
            ExitProcess(0);
            return 0;
        case WM_ACTIVATEAPP: { static int nlog = 0; if (nlog++ < 60) host_log("window: %s", wp ? "the game window has focus" : "the game window lost focus (keyboard keys, including Esc, go to the other window; the pad menu still works)"); break; }   // patch 324
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            if (gfx_active()) { ValidateRect(h, nullptr); return 0; }   // Vulkan owns the picture
            paint(h); return 0;
        case WM_MOUSEMOVE: if (menu_is_open()) { menu_mouse_msg(h, 0, lp); return 0; } break;
        case WM_LBUTTONDOWN: if (menu_is_open()) { menu_mouse_msg(h, 1, lp); return 0; } break;
        case WM_LBUTTONUP: if (menu_is_open()) { menu_mouse_msg(h, 2, lp); return 0; } break;
        case WM_KEYDOWN:
            if (menu_is_open() && wp != VK_F11 && wp != VK_F10 && wp != VK_F12) {   // while the pause menu is open it takes the keys
                if (wp == VK_ESCAPE || wp == VK_UP || wp == VK_DOWN || wp == VK_LEFT || wp == VK_RIGHT || wp == VK_RETURN || wp == VK_SPACE) { int act = menu_key((unsigned)wp); if (act) menu_do(act); }
                return 0;
            }
            if (wp == VK_ESCAPE) { static int nlog = 0; if (nlog++ < 40) host_log("menu: Esc pressed (picture ready %d)", gfx_active() ? 1 : 0); }
            if (wp == VK_ESCAPE && gfx_active()) { SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32512))); menu_open(); return 0; }   // patch 279: Esc opens the pause menu
            if (wp == VK_F11) { set_fullscreen(h, !g_fullscreen); return 0; }
            if (wp == VK_F7) { hid_tilt_set(0, !hid_tilt_get(0)); menu_save_settings(); host_beep(4); host_log("F7: tilt platforms now turn %s", hid_tilt_get(0) ? "the other way" : "the normal way"); return 0; }      // patch 337
            if (false && wp == VK_F9) { g_gpu_prefer_preview = !g_gpu_prefer_preview; host_log("F9: showing the scene preview = %d", (int)g_gpu_prefer_preview); return 0; }
            if (wp == VK_F5) { extern void fs_quicksave_snapshot(); fs_quicksave_snapshot(); return 0; }      // patch 358: quick save, research step (the old wrap-mode test on F5 is gone)
            if (false && wp == VK_OEM_3) { extern volatile int g_strip; g_strip = 240; host_log("`: the next 240 frames will each get one line in the log"); return 0; }
            if (false && wp == VK_OEM_2) { extern volatile int g_hold_off; g_hold_off = !g_hold_off; host_log("/: a frame that draws nothing new now %s", g_hold_off ? "shows black like before" : "keeps the last picture"); return 0; }
            if (wp == VK_OEM_1) { extern volatile int g_burst; extern volatile int g_strip; g_burst = 200; g_strip = 240; host_log(";: small pictures of the next 200 frames will be saved, and each frame is logged"); return 0; }
            if (false && wp == VK_F1) { extern volatile int g_shine_off; g_shine_off = !g_shine_off; host_log("F1: the ring-shaped glow inside the red ring is now %s", g_shine_off ? "left out" : "drawn"); return 0; }
            if (false && wp == VK_F4) { extern volatile int g_glow_var; g_glow_var = (g_glow_var + 1) % 4; host_log("F4: power-up glow test %d (0 as the game draws it, 1 glow alpha from its red channel, 2 plain glow draw left out, 3 other glow draw left out)", (int)g_glow_var); return 0; }
            if (false && wp == VK_F2) { extern volatile int g_leaf_at; g_leaf_at = !g_leaf_at; host_log("F2: leaf cut-out experiment is now %s", g_leaf_at ? "ON" : "OFF"); return 0; }
            if (getenv("NSMBUD_DEBUG") && wp == VK_F2) { extern volatile int g_sweep_req; g_sweep_req = 2; host_log("F2: the manual draw finder was asked to start or stop"); return 0; }   // patch 259
            if (getenv("NSMBUD_DEBUG") && (wp == VK_NEXT || wp == VK_PRIOR || wp == VK_END)) { extern volatile int g_sweep_step; g_sweep_step = (wp == VK_NEXT) ? 1 : (wp == VK_PRIOR) ? -1 : 99; return 0; }
            if (getenv("NSMBUD_DEBUG") && wp == VK_F3) { extern volatile int g_sweep_req; g_sweep_req = 1; host_log("F3: the draw finder was asked to start or stop"); return 0; }
            if (wp == VK_F12) { extern volatile int g_shot_req; g_shot_req = 1; host_beep(1); host_log("F12: a picture of the window will be saved to the screenshots folder"); return 0; }
            if (wp == VK_F6) { gpu_report_mode_on(); extern volatile int g_atlas_req; g_atlas_req = 1; g_gpu_trace_req = 1; host_log("F6: every draw of the next frame will be listed in the log"); return 0; }
            if (wp == VK_F8) { hid_tilt_set(1, !hid_tilt_get(1)); menu_save_settings(); host_beep(4); host_log("F8: tilt gravity sign is now %s", hid_tilt_get(1) ? "flipped" : "normal"); return 0; }      // patch 337
            if (getenv("NSMBUD_DEBUG") && (wp == VK_OEM_4 || wp == VK_OEM_6 || wp == VK_OEM_5)) {   // [ ] \ : draw stepper for finding which draw makes a wrong picture
                int step = (GetKeyState(VK_SHIFT) & 0x8000) ? 10 : 1, cur = g_gpu_draw_limit;
                if (wp == VK_OEM_5) cur = -1; else if (cur < 0) cur = 60; else cur += (wp == VK_OEM_6) ? step : -step;
                if (cur < -1) cur = 0; g_gpu_draw_limit = cur; host_log("draw stepper: limit = %d (-1 means no limit)", cur); return 0;
            }
            if (wp == VK_F10 || wp == VK_ESCAPE) { host_log("%s: exiting", wp == VK_ESCAPE ? "Esc" : "F10"); gpu_zip_screenshots(); ExitProcess(0); }
            break;
        case WM_SYSCHAR:
            if (wp == VK_RETURN) return 0;      // no beep for Alt+Enter
            break;
        case WM_SYSKEYDOWN:
            if (wp == VK_RETURN) { set_fullscreen(h, !g_fullscreen); return 0; }
            if (wp == VK_F10) { host_log("F10: exiting"); gpu_zip_screenshots(); ExitProcess(0); }      // F10 is a 'system' key in Windows
            break;
        case WM_SETCURSOR:
            if (menu_is_open() && LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32512))); return TRUE; }
            if (g_fullscreen && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
            break;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void display_thread() {
    SetProcessDPIAware();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc; ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc; wc.style = CS_HREDRAW | CS_VREDRAW; wc.lpfnWndProc = wnd_proc; wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); wc.lpszClassName = L"NsmbudRecompWindow";
    if (!RegisterClassExW(&wc)) { host_log("window: RegisterClass failed (%lu)", GetLastError()); g_state = -1; return; }
    RECT r = {0, 0, 1280, 720};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"NSMBUD (recomp)", WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!h) { host_log("window: CreateWindow failed (%lu)", GetLastError()); g_state = -1; return; }
    g_hwnd = h;
    ShowWindow(h, SW_SHOW);
    {   // patch 283: the saved choice from options.ini (the --fullscreen option still forces fullscreen)
        bool sfs = false; int sw = 0, sh = 0; menu_startup_video(&sfs, &sw, &sh);
        g_res_w = sw; g_res_h = sh;
        if (g_display_opt.fullscreen || sfs) set_fullscreen(h, true);
        else if (sw > 0) apply_windowed_size(h);
    }
    g_state = 1;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        pad_tick();
        if (gfx_active()) {
            // the picture comes from Vulkan; show the frame rate in the title bar
            static ULONGLONG last_tick = 0; static uint64_t last_frame = 0;
            ULONGLONG now = GetTickCount64(); uint64_t fr = g_frame.load(std::memory_order_relaxed);
            if (last_tick == 0) { last_tick = now; last_frame = fr; }
            else if (now - last_tick >= 500) {
                wchar_t t[200];
                swprintf(t, 200, L"NSMBUD (recomp) - %.0f fps - F11 fullscreen, F12 picture, F7 flip tilt, Esc menu", (double)(fr - last_frame) * 1000.0 / (double)(now - last_tick));
                SetWindowTextW(h, t);
                last_tick = now; last_frame = fr;
            }
        } else InvalidateRect(h, nullptr, FALSE);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 16, QS_ALLINPUT);
    }
}

void display_start() {
    menu_init();   // patch 279: the saved volume
    if (!g_display_opt.enabled) return;
    std::thread(display_thread).detach();
    for (int i = 0; i < 300 && g_state.load() == 0; i++) Sleep(10);   // wait up to 3 s for the window
    if (g_state.load() != 1) { host_log("window: did not open; carrying on without one"); return; }
    if (!gfx_init(g_hwnd)) host_log("vulkan: not available, using the plain placeholder window");
}
#else
bool display_is_fullscreen() { return false; }
void display_apply_video(bool, int, int) {}
int display_res_list(int*, int) { return 0; }
void display_start() {}
#endif
