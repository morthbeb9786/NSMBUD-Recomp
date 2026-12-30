// NSMBUD launcher: pick the game file and the keys, save, make a desktop shortcut, play.
// Nothing here reads or copies prod.keys: only its location is stored (in launcher.ini next to the program).
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <exdisp.h>
#include <shellapi.h>
#include <commdlg.h>
#include <commctrl.h>
#include <cmath>
#include <array>
#include <cwctype>
#include <winhttp.h>
#include <filesystem>
#include <string>
#include <vector>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "winhttp.lib")

typedef std::wstring ws;

static ws g_root;     // where the game gets installed (default: where the launcher was unzipped)
static ws g_dir;      // where launcher.ini and the assets live (the project folder)
static ws g_exeDir;   // where this program is
static ws g_ini;
static HWND g_game, g_keys, g_where, g_log, g_wnd, g_install;
static bool g_busy = false;
static bool g_keepOn = false;
static HFONT g_font;
static void setStatus(const ws& s);
static bool g_updating = false;     // patch 324: the run in progress is an update (a rebuild without the game file), not a first install
static ws g_relaunch;               // patch 324: start this program when the window closes (the new launcher after an update)
static void applyMode();
static void setTitle(const ws& t, COLORREF c = RGB(30, 70, 160));

enum { ID_GAME = 100, ID_KEYS, ID_WHERE, ID_BR_GAME, ID_BR_KEYS, ID_INSTALL, ID_BR_WHERE, ID_SAVE, ID_PLAY, ID_CLOSE, ID_STATUS, ID_LOG, ID_KEEP };
enum { WM_LOGTEXT = WM_APP + 1, WM_INSTALLDONE };
enum { WM_UPDCHECK = WM_APP + 10, WM_UPDDL };      // patch 324: the update check and the update download finished

static bool exists(const ws& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static bool isFile(const ws& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static bool isDir(const ws& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static ws lower(ws s) { for (auto& c : s) c = (wchar_t)towlower(c); return s; }
static bool endsWith(const ws& s, const ws& e) { return s.size() >= e.size() && lower(s.substr(s.size() - e.size())) == lower(e); }
static ws join(const ws& a, const ws& b) { return (a.empty() || a.back() == L'\\') ? a + b : a + L"\\" + b; }
static ws parentOf(const ws& p) { size_t k = p.find_last_of(L"\\/"); return k == ws::npos ? ws() : p.substr(0, k); }

static ws getText(HWND h) { int n = GetWindowTextLengthW(h); std::vector<wchar_t> b(n + 2); GetWindowTextW(h, b.data(), n + 1); return ws(b.data()); }
static ws iniGet(const wchar_t* k) { wchar_t b[2048]; GetPrivateProfileStringW(L"launcher", k, L"", b, 2048, g_ini.c_str()); return b; }
static void iniSet(const wchar_t* k, const ws& v) { WritePrivateProfileStringW(L"launcher", k, v.c_str(), g_ini.c_str()); }

static ws toolsDir(); static ws shippedTools(); static ws gameRoot();
static ws findIcon() {
    for (ws d : {gameRoot(), join(toolsDir(), L"assets"), join(shippedTools(), L"assets"), join(g_root, L"assets"), g_root, join(g_dir, L"assets"), g_dir, g_exeDir}) { ws p = join(d, L"nsmbud.ico"); if (exists(p)) return p; }
    return ws();
}
static ws binDir();
static ws gameRoot();      // <root>\NSMBUD: the game itself (bin\, logs\, screenshots\, work\). save\ and tools\ sit BESIDE it, so they survive a reinstall
static ws toolsDir();       // <root>\NSMBUD\tools  (save, system_mii and tools live INSIDE the game folder)
static ws saveDir();        // <root>\NSMBUD\save
static ws shippedTools();   // the tools folder that came in the download, next to the launcher
static ws findGameExe() {
    for (ws p : {join(binDir(), L"nsmbud.exe"), join(g_root, L"nsmbud.exe"), join(g_exeDir, L"nsmbud.exe"), join(join(g_dir, L"build"), L"nsmbud.exe"), join(g_dir, L"nsmbud.exe")}) if (exists(p)) return p;
    return ws();
}
static ws findKeys() {
    wchar_t up[MAX_PATH]; DWORD n = GetEnvironmentVariableW(L"USERPROFILE", up, MAX_PATH);
    std::vector<ws> c;
    if (n) c.push_back(join(join(up, L".switch"), L"prod.keys"));
    c.push_back(join(g_dir, L"prod.keys"));
    return [&]() { for (auto& p : c) if (exists(p)) return p; return ws(); }();
}
static bool gameFolderOk(const ws& d) { return !d.empty() && exists(join(join(d, L"exefs"), L"main")) && isDir(join(d, L"romfs")); }

static bool browseFile(HWND owner, const wchar_t* filter, const wchar_t* title, ws& out) {
    wchar_t f[MAX_PATH * 2] = {0}; wcsncpy(f, out.c_str(), MAX_PATH * 2 - 1);
    OPENFILENAMEW o = {}; o.lStructSize = sizeof o; o.hwndOwner = owner; o.lpstrFilter = filter; o.lpstrFile = f; o.nMaxFile = MAX_PATH * 2;
    o.lpstrTitle = title; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&o)) return false; out = f; return true;
}
static bool browseFolder(HWND owner, const wchar_t* title, ws& out) {
    BROWSEINFOW b = {}; b.hwndOwner = owner; b.lpszTitle = title; b.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&b); if (!pidl) return false;
    wchar_t p[MAX_PATH]; bool ok = SHGetPathFromIDListW(pidl, p) != 0; CoTaskMemFree(pidl); if (ok) out = p; return ok;
}

static bool makeShortcut(ws& made, ws& err) {
    PWSTR desk = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desk))) { err = L"The desktop folder was not found."; return false; }
    ws lnk = join(desk, L"NSMBUD.lnk"); CoTaskMemFree(desk);
    wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
    ws gexe = findGameExe(), dir = iniGet(L"GameDir");
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) { err = L"Windows would not create a shortcut object."; return false; }
    { ws lc = join(gameRoot(), L"Play NSMBUD.exe"); sl->SetPath(exists(lc) ? lc.c_str() : self); sl->SetArguments(L""); }      // patch 324: the shortcut opens the launcher (Play / Update), not the game
    sl->SetWorkingDirectory(gameRoot().c_str());      // screenshots\ and logs\xlate\ are made relative to this folder
    sl->SetDescription(L"NSMBUD (recomp)");
    ws ico = findIcon(); if (!ico.empty()) sl->SetIconLocation(ico.c_str(), 0);
    IPersistFile* pf = nullptr; bool ok = false;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) { ok = SUCCEEDED(pf->Save(lnk.c_str(), TRUE)); pf->Release(); }
    sl->Release();
    if (!ok) { err = L"The shortcut could not be saved on the desktop."; return false; }
    made = lnk; return true;
}

static bool play(bool quiet, ws& err) {
    ws extr = iniGet(L"GameDir");
    if (!gameFolderOk(extr)) { err = L"The game folder is not set up yet. Open the launcher, choose the extracted game folder (it holds exefs and romfs) and press Save."; return false; }
    ws exe = findGameExe();
    if (exe.empty()) { err = L"nsmbud.exe was not found. Build the game first (Build-Game.bat)."; return false; }
    ws cmd = L"\"" + exe + L"\" --game-dir \"" + extr + L"\" --save-dir \"" + saveDir() + L"\" --log \"" + join(join(gameRoot(), L"logs"), L"run-latest.log") + L"\"";
    STARTUPINFOW si = {}; si.cb = sizeof si; PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> c(cmd.begin(), cmd.end()); c.push_back(0);
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, (isDir(gameRoot()) ? gameRoot() : g_dir).c_str(), &si, &pi)) { err = L"The game could not be started."; return false; }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); (void)quiet; return true;
}

static ws gameRoot() { return join(g_root, L"NSMBUD"); }
static ws toolsDir() { return join(gameRoot(), L"tools"); }
static ws saveDir() { return join(gameRoot(), L"save"); }
static ws shippedTools() { return join(g_exeDir, L"tools"); }
static ws binDir() { return join(gameRoot(), L"bin"); }          // the game program lives here ...
static ws installDir() { return join(binDir(), L"game"); }    // ... with its game files in bin\game\exefs and bin\game\romfs
static ws findTool(const wchar_t* name);
static ws findPrepare() { return findTool(L"prepare.exe"); }
static ws scanForHactool(const ws& root) {   // root\hactool.exe, or root\<any folder starting with hactool>\hactool.exe
    if (exists(join(root, L"hactool.exe"))) return join(root, L"hactool.exe");
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(join(root, L"hactool*").c_str(), &fd); ws found;
    if (f != INVALID_HANDLE_VALUE) { do { if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && exists(join(join(root, fd.cFileName), L"hactool.exe"))) { found = join(join(root, fd.cFileName), L"hactool.exe"); break; } } while (FindNextFileW(f, &fd)); FindClose(f); }
    return found;
}
static ws findHactool() {
    for (ws r : {join(toolsDir(), L"hactool"), toolsDir(), join(shippedTools(), L"hactool"), shippedTools(), join(g_dir, L"tools"), g_exeDir, ws(L"D:\\Work\\Tools")}) { ws p = scanForHactool(r); if (!p.empty()) return p; }
    return ws();
}
static ws findHactoolOld() {
    for (ws p : {join(join(g_dir, L"tools"), L"hactool.exe"), join(g_exeDir, L"hactool.exe"), join(join(g_exeDir, L"tools"), L"hactool.exe")}) if (exists(p)) return p;
    return ws();
}
static ws readSmall(const ws& p) {      // a small text file, trimmed; empty when it is not there
    FILE* f = _wfopen(p.c_str(), L"rb"); if (!f) return ws(); char b[256]; size_t n = fread(b, 1, sizeof b - 1, f); fclose(f);
    ws r; for (size_t i = 0; i < n; i++) if (b[i] >= 32 && b[i] < 127) r += (wchar_t)b[i]; return r;
}
static ws fromUtf8(const std::string& u) {
    if (u.empty()) return ws();
    int n = MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), nullptr, 0);
    ws w(n, L'\0'); MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), &w[0], n); return w;
}
static ws crlf(const ws& in) { ws o; for (size_t i = 0; i < in.size(); i++) { if (in[i] == L'\n' && (i == 0 || in[i - 1] != L'\r')) o += L'\r'; o += in[i]; } return o; }

// ------------------------------------------------------------------ the install pipeline
// Prepare the game files, analyse, translate, build, tidy up. Every step is a program run with no window; its messages go to the
// black box and to logs\install.log. The build tools run with a clean environment so tools that happen to be installed
// on this PC (Visual Studio, LLVM, ...) can never be picked up by mistake.
enum { WM_STAGE = WM_APP + 3, WM_PROGRESS };
struct Step { ws title; ws cmd; int p0, p1; bool ninja; };
static std::vector<Step> g_steps;
static ws g_workDir, g_cxxPath, g_logFile, g_expectExe, g_copyFrom;      // g_copyFrom: the shipped tools folder, copied next to the game when installing somewhere else
static bool g_cleanWork = true;
static int g_progress = 0;
static std::vector<wchar_t> g_env;

static ws findTool(const wchar_t* name) {
    for (ws d : {toolsDir(), shippedTools(), join(g_dir, L"tools"), join(join(g_dir, L"target"), L"release"), g_exeDir})
        { ws p = join(d, name); if (exists(p)) return p; }
    return ws();
}
static ws findCxx() { for (ws d : {join(toolsDir(), L"toolchain"), join(shippedTools(), L"toolchain"), join(g_dir, L"toolchain")}) { ws p = join(join(d, L"bin"), L"clang++.exe"); if (exists(p)) return p; } return ws(); }
static ws findSource() { for (ws d : {join(toolsDir(), L"source"), join(shippedTools(), L"source"), join(g_dir, L"source"), g_dir}) if (exists(join(join(d, L"runtime"), L"gpu_vk.cpp"))) return d; return ws(); }

static ws envVar(const wchar_t* n) { wchar_t b[4096]; DWORD k = GetEnvironmentVariableW(n, b, 4096); return k && k < 4096 ? ws(b) : ws(); }
static void makeEnv(const ws& cxx) {
    ws sys = envVar(L"SystemRoot"); if (sys.empty()) sys = L"C:\\Windows";
    ws path = parentOf(cxx) + L";" + (findTool(L"ninja.exe").empty() ? ws() : parentOf(findTool(L"ninja.exe"))) + L";" + join(sys, L"System32") + L";" + sys;
    std::vector<ws> kv = {L"SystemRoot=" + sys, L"windir=" + sys, L"TEMP=" + envVar(L"TEMP"), L"TMP=" + envVar(L"TMP"), L"PATH=" + path, L"USERPROFILE=" + envVar(L"USERPROFILE")};
    g_env.clear(); for (auto& e : kv) { g_env.insert(g_env.end(), e.begin(), e.end()); g_env.push_back(0); } g_env.push_back(0);
}
static void emit(FILE* lf, const ws& text) {      // to the black box and to the log file
    PostMessageW(g_wnd, WM_LOGTEXT, 0, (LPARAM)new ws(crlf(text)));
    if (lf) { int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr); std::string u(n, 0); WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), &u[0], n, nullptr, nullptr); fwrite(u.data(), 1, u.size(), lf); fflush(lf); }
}
static ws g_safeMkCmd;      // patch 288: the mkbuild step again with --safe-gpu: used when the compiler crashes on the optimised drawing code
static DWORD runStep(const Step& st, FILE* lf) {
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE }; HANDLE rd = nullptr, wr = nullptr; DWORD code = 98;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return code;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = nullptr;
    PROCESS_INFORMATION pi = {}; std::vector<wchar_t> c(st.cmd.begin(), st.cmd.end()); c.push_back(0);
    if (CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, g_env.empty() ? nullptr : g_env.data(), g_dir.c_str(), &si, &pi)) {
        CloseHandle(wr); wr = nullptr; CloseHandle(pi.hThread);
        char buf[2048]; DWORD got; std::string pend;
        auto flush = [&](bool all) {
            size_t k = all ? pend.size() : pend.find_last_of('\n'); if (k == std::string::npos) return;
            std::string chunk = pend.substr(0, all ? k : k + 1); pend.erase(0, all ? k : k + 1); if (chunk.empty()) return;
            if (st.ninja) {   // "[12/217] compile ..." drives the progress bar
                size_t q = chunk.rfind("\n["); size_t b = (chunk[0] == '[' && q == std::string::npos) ? 0 : (q == std::string::npos ? std::string::npos : q + 1);
                int n = 0, N = 0; if (b != std::string::npos && sscanf(chunk.c_str() + b, "[%d/%d]", &n, &N) == 2 && N > 0) PostMessageW(g_wnd, WM_PROGRESS, (WPARAM)(st.p0 + (st.p1 - st.p0) * n / N), 0);
            }
            emit(lf, fromUtf8(chunk + (chunk.back() == '\n' ? "" : "\n")));
        };
        while (ReadFile(rd, buf, sizeof buf, &got, nullptr) && got) { pend.append(buf, got); flush(false); }
        flush(true);
        WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess);
    } else emit(lf, L"This step's program could not be started: " + st.cmd + L"\n");
    if (wr) CloseHandle(wr); CloseHandle(rd); return code;
}
static int buildJobs0() {
    SYSTEM_INFO si; GetSystemInfo(&si); MEMORYSTATUSEX m = {sizeof m}; GlobalMemoryStatusEx(&m);
    int byRam = (int)((double)m.ullTotalPhys / (1024.0 * 1024 * 1024) / 2.5); if (byRam < 1) byRam = 1;
    int j = (int)si.dwNumberOfProcessors; if (j > byRam) j = byRam; return j < 1 ? 1 : j;
}
static ws sysInfoText() {   // the first lines of install.log: what this PC is
    typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*); OSVERSIONINFOW v = {sizeof v};
    if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) if (auto f = (RtlGetVersionFn)GetProcAddress(nt, "RtlGetVersion")) f(&v);
    MEMORYSTATUSEX m = {sizeof m}; GlobalMemoryStatusEx(&m); SYSTEM_INFO si; GetSystemInfo(&si);
    ULARGE_INTEGER fb = {}; GetDiskFreeSpaceExW(g_root.c_str(), &fb, nullptr, nullptr);
    wchar_t b[400]; swprintf(b, 400, L"System: Windows %lu.%lu build %lu, %lu logical processors, %.1f GB memory, %.1f GB free on the install drive\n",
        v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, si.dwNumberOfProcessors, m.ullTotalPhys / 1073741824.0, fb.QuadPart / 1073741824.0);
    return ws(b) + L"Install folder: " + g_root + L" (game in NSMBUD, saves in save, tools in tools)\nBuild jobs at once: " + std::to_wstring(buildJobs0()) + L"\n";
}
static DWORD WINAPI installThread(LPVOID) {
    FILE* lf = nullptr; { ws dir = join(gameRoot(), L"logs"); SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr); lf = _wfopen(join(dir, L"install.log").c_str(), L"wb"); }
    DWORD code = 0; size_t failed = 0;
    emit(lf, L"Install started\n" + sysInfoText());
    if (!g_cxxPath.empty()) emit(lf, L"Compiler used for the build: " + g_cxxPath + L"\n");
    bool copied = true;
    if (!g_copyFrom.empty()) {
        PostMessageW(g_wnd, WM_STAGE, (WPARAM)0, (LPARAM)new ws(L"Copying the build tools next to the game folder"));
        emit(lf, L"== Copying the build tools to " + toolsDir() + L" ==\n");
        std::error_code ec; std::filesystem::create_directories(std::filesystem::path(toolsDir()), ec);
        std::filesystem::copy(std::filesystem::path(g_copyFrom), std::filesystem::path(toolsDir()), std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) { emit(lf, L"The tools could not be copied: " + fromUtf8(ec.message()) + L"\n"); code = 96; copied = false; }
    }
    for (size_t i = 0; copied && i < g_steps.size(); i++) {
        const Step& st = g_steps[i];
        PostMessageW(g_wnd, WM_STAGE, (WPARAM)i, (LPARAM)new ws(st.title)); PostMessageW(g_wnd, WM_PROGRESS, (WPARAM)st.p0, 0);
        { SYSTEMTIME tm; GetLocalTime(&tm); wchar_t tb[40]; swprintf(tb, 40, L"[%02d:%02d:%02d] ", tm.wHour, tm.wMinute, tm.wSecond); emit(lf, ws(tb) + L"== " + st.title + L" ==\n"); }
        int tries = st.ninja ? 3 : 1;       // the compiler is known to crash now and then on one file: ninja carries on where it stopped
        for (int t = 0; t < tries; t++) { code = runStep(st, lf); if (code == 0) break; if (t + 1 < tries) emit(lf, L"The step stopped early. Trying again...\n"); }
        if (code != 0 && st.ninja && !g_safeMkCmd.empty()) {      // the compiler can crash on the optimised drawing code: build those two files the slow, safe way instead
            emit(lf, L"The build stopped. Trying once more with the safe graphics switches (the game will run a bit slower) ...\n");
            Step sf = {L"Getting ready to build (safe switches)", g_safeMkCmd, st.p0, st.p0, false};
            if (runStep(sf, lf) == 0) for (int t = 0; t < tries; t++) { code = runStep(st, lf); if (code == 0) break; }
        }
        if (code != 0) { failed = i + 1; break; }
        PostMessageW(g_wnd, WM_PROGRESS, (WPARAM)st.p1, 0);
    }
    { SYSTEMTIME tm; GetLocalTime(&tm); wchar_t tb[60]; swprintf(tb, 60, L"[%02d:%02d:%02d] steps finished, result code %lu\n", tm.wHour, tm.wMinute, tm.wSecond, (unsigned long)code); emit(lf, tb); }
    if (code == 0 && !g_expectExe.empty() && !exists(g_expectExe)) { emit(lf, L"The build finished but the game program was not made: " + g_expectExe + L"\n"); code = 97; failed = g_steps.size(); }
    if (code == 0 && g_cleanWork && !g_workDir.empty()) {
        emit(lf, L"== Tidying up ==\n"); std::error_code ec; std::filesystem::remove_all(std::filesystem::path(g_workDir), ec);
    }
    if (lf) fclose(lf);
    PostMessageW(g_wnd, WM_PROGRESS, code == 0 ? 100 : g_progress, 0);
    PostMessageW(g_wnd, WM_INSTALLDONE, (WPARAM)code, (LPARAM)failed);
    return 0;
}
static void setBusy(bool b) { g_busy = b; applyMode(); }

static bool copyRuntime(ws& err) {   // only when installing somewhere other than where the launcher was unzipped
    ws exe = findGameExe();
    if (exe.empty()) { err = L"nsmbud.exe was not found. Build the game first (Build-Game.bat)."; return false; }
    ws srcDir = parentOf(exe), dst = binDir();
    SHCreateDirectoryExW(nullptr, dst.c_str(), nullptr);
    // patch 275: Collect-Report.bat goes in the game folder; it zips the logs and F6 captures into one file on the Desktop
    { ws rb = join(shippedTools(), L"Collect-Report.bat"); if (!isFile(rb)) rb = join(toolsDir(), L"Collect-Report.bat"); if (!isFile(rb)) rb = join(g_dir, L"Collect-Report.bat"); CopyFileW(rb.c_str(), join(gameRoot(), L"Collect-Report.bat").c_str(), FALSE); }
    if (lower(srcDir) == lower(dst)) return true;
    if (!CopyFileW(exe.c_str(), join(dst, L"nsmbud.exe").c_str(), FALSE)) { err = L"nsmbud.exe could not be copied into the install folder. Is the game running?"; return false; }
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(join(srcDir, L"*.dll").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) { do { CopyFileW(join(srcDir, fd.cFileName).c_str(), join(dst, fd.cFileName).c_str(), FALSE); } while (FindNextFileW(f, &fd)); FindClose(f); }
    ws ico = findIcon(); if (!ico.empty()) CopyFileW(ico.c_str(), join(gameRoot(), L"nsmbud.ico").c_str(), FALSE);
    return true;
}

// patch 287 ---------------------------------------------------------------------------------------------------------------------------------
// Older installs kept save\, system_mii\ and tools\ BESIDE the game folder. They now live inside it: move them over (same drive, so instant).
static void migrateOldLayout() {
    if (lower(g_root) == lower(g_dir) || lower(g_root) == lower(g_exeDir)) return;      // a developer copy keeps everything where it is
    std::error_code ec; std::filesystem::create_directories(std::filesystem::path(gameRoot()), ec);
    for (const wchar_t* n : {L"save", L"system_mii", L"tools"}) {
        ws o = join(g_root, n), d = join(gameRoot(), n);
        if (!isDir(o) || exists(d) || lower(o) == lower(shippedTools())) continue;
        std::filesystem::rename(std::filesystem::path(o), std::filesystem::path(d), ec);
    }
}
// After a good install: a copy of this launcher goes inside the game folder as "Play NSMBUD.exe" (it starts the game at once; hold Shift to open the window).
static bool installLauncherCopy() {
    wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
    ws dst = join(gameRoot(), L"Play NSMBUD.exe");
    if (lower(ws(self)) != lower(dst) && !CopyFileW(self, dst.c_str(), FALSE)) return false;
    if (lower(g_ini) != lower(join(gameRoot(), L"launcher.ini"))) CopyFileW(g_ini.c_str(), join(gameRoot(), L"launcher.ini").c_str(), FALSE);
    ws ico = findIcon(); if (!ico.empty() && lower(ico) != lower(join(gameRoot(), L"nsmbud.ico"))) CopyFileW(ico.c_str(), join(gameRoot(), L"nsmbud.ico").c_str(), FALSE);
    CopyFileW(join(g_exeDir, L"README.txt").c_str(), join(gameRoot(), L"README.txt").c_str(), FALSE);
    return exists(dst);
}
// Removes the folder the download was unzipped to (the one holding this launcher), once the program is closed. Only ever that one folder, and only when it is a real
// download folder (it carries the build tools), is not the install itself and does not contain it.
// patch 288: the folder the download was unzipped INTO (the one holding the unzipped NSMBUD-Setup) when it holds nothing but that and the zip itself.
// Then the game folder is made one level higher, and this outer folder goes with the setup folder at the end. Anything else in it (Downloads, a Desktop, other files): empty string.
static ws setupOuter() {
    ws e = g_exeDir; while (!e.empty() && (e.back() == L'\\' || e.back() == L'/')) e.pop_back();
    ws o = parentOf(e); if (o.size() < 4 || o[1] != L':' || !isDir(o) || parentOf(o).size() < 3 || lower(parentOf(o)) == lower(o)) return ws();
    std::error_code ec; bool ok = true;
    for (auto& ent : std::filesystem::directory_iterator(std::filesystem::path(o), ec)) {
        ws n = ent.path().filename().wstring();
        if (lower(n) == lower(e.substr(o.size() + 1))) continue;
        if (!ent.is_directory(ec) && n.size() > 4 && lower(n.substr(n.size() - 4)) == L".zip") continue;
        ok = false; break;
    }
    return (ok && !ec) ? o : ws();
}
// The folder that gets removed after a good install, or empty when nothing should be removed (see the rules below).
static ws setupDeleteTarget() {
    ws outer = setupOuter(); ws d = outer.empty() ? g_exeDir : outer; while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();
    if (d.size() < 6 || d[1] != L':' || d.find(L'\\') == ws::npos) return ws();
    if (!exists(join(join(g_exeDir, L"tools"), L"toolchain"))) return ws();                       // not a download folder (developer copy)
    if (lower(gameRoot()).rfind(lower(d), 0) == 0 || lower(g_root) == lower(d) || lower(g_dir) != lower(g_exeDir)) return ws();   // the install is in it, or it is the install
    if (!exists(join(binDir(), L"nsmbud.exe")) || !exists(join(gameRoot(), L"Play NSMBUD.exe"))) return ws();   // never remove the way back unless the new copy is in place
    return d;
}
// patch 289: an Explorer window that is showing a folder which is about to be removed ends up on "Location is not available". Move every such window to the new game
// folder instead (and open that folder when there was none), and step out of the folder ourselves so nothing here keeps it in use.
static ws urlToPath(const wchar_t* u) {
    ws w = u ? u : L""; if (w.rfind(L"file:///", 0) != 0) return ws(); w = w.substr(8); ws o;
    for (size_t i = 0; i < w.size(); i++) {
        if (w[i] == L'%' && i + 2 < w.size() + 0 && iswxdigit(w[i + 1]) && iswxdigit(w[i + 2])) {      // %XX bytes of UTF-8
            std::string b; while (i + 2 < w.size() + 0 && w[i] == L'%' && iswxdigit(w[i + 1]) && iswxdigit(w[i + 2])) { b.push_back((char)wcstoul(w.substr(i + 1, 2).c_str(), nullptr, 16)); i += 3; } i--;
            o += fromUtf8(b); }
        else o.push_back(w[i] == L'/' ? L'\\' : w[i]);
    }
    return o;
}
static void moveExplorerAway(const ws& gone) {
    SetCurrentDirectoryW(gameRoot().c_str());
    int moved = 0; IShellWindows* sw = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_IShellWindows, (void**)&sw)) && sw) {
        long n = 0; sw->get_Count(&n);
        for (long i = n - 1; i >= 0; i--) {
            VARIANT v; VariantInit(&v); v.vt = VT_I4; v.lVal = i; IDispatch* d = nullptr;
            if (FAILED(sw->Item(v, &d)) || !d) continue;
            IWebBrowser2* wb = nullptr;
            if (SUCCEEDED(d->QueryInterface(IID_IWebBrowser2, (void**)&wb)) && wb) {
                BSTR url = nullptr;
                if (SUCCEEDED(wb->get_LocationURL(&url)) && url) {
                    ws p = lower(urlToPath(url)); ws g = lower(gone);
                    if (!p.empty() && p.rfind(g, 0) == 0 && (p.size() == g.size() || p[g.size()] == L'\\')) {
                        VARIANT t; VariantInit(&t); t.vt = VT_BSTR; t.bstrVal = SysAllocString(gameRoot().c_str()); VARIANT e; VariantInit(&e);
                        if (SUCCEEDED(wb->Navigate2(&t, &e, &e, &e, &e))) moved++; else wb->Quit();
                        VariantClear(&t);
                    }
                    SysFreeString(url);
                }
                wb->Release();
            }
            d->Release();
        }
        sw->Release();
    }
    if (!moved) ShellExecuteW(nullptr, L"open", gameRoot().c_str(), nullptr, nullptr, SW_SHOWNORMAL);      // show where the game is
}
static bool scheduleSetupDelete(ws& what) {
    ws d = setupDeleteTarget(); if (d.empty()) return false;
    moveExplorerAway(d);
    wchar_t tmp[MAX_PATH]; if (!GetTempPathW(MAX_PATH, tmp)) return false;
    ws bat = join(tmp, L"nsmbud-remove-setup.bat");
    FILE* f = _wfopen(bat.c_str(), L"wb"); if (!f) return false;
    auto oem = [](const ws& w) { std::string o; int n = WideCharToMultiByte(CP_OEMCP, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr); if (n > 1) { o.resize(n - 1); WideCharToMultiByte(CP_OEMCP, 0, w.c_str(), -1, &o[0], n, nullptr, nullptr); } return o; };   // a .bat is read in the console code page
    std::string u = oem(d), b = oem(bat);
    std::string t = "@echo off\r\nfor /l %%i in (1,1,90) do (\r\n  rmdir /s /q \"" + u + "\" >nul 2>&1\r\n  if not exist \"" + u + "\" goto done\r\n  ping -n 2 127.0.0.1 >nul\r\n)\r\n:done\r\ndel \"%~f0\"\r\n";
    fwrite(t.data(), 1, t.size(), f); fclose(f); (void)b;
    ws cmd = L"cmd.exe /c \"" + bat + L"\"";
    std::vector<wchar_t> c(cmd.begin(), cmd.end()); c.push_back(0);
    // CREATE_NO_WINDOW only: with DETACHED_PROCESS as well, every program the .bat starts (ping) would open its own visible console window
    STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, tmp, &si, &pi)) return false;
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); what = d; return true;
}

static ws qs(const ws& x) { return L"\"" + x + L"\""; }
static int buildJobs() { return buildJobs0(); }
static void startInstall(bool upd = false, bool confirmed = false) {      // upd: rebuild the installed game with new files; no game file or keys are needed
    ws game = getText(g_game), keys = getText(g_keys);
    if (!upd && (game.empty() || !exists(game))) { setStatus(L"Choose your game file (the .xci) first."); return; }
    if (!upd && !endsWith(game, L".xci")) { setStatus(L"The game file should end in .xci."); return; }
    if (!upd && (keys.empty() || !exists(keys))) { setStatus(L"Choose your prod.keys file first."); return; }
    ws root = getText(g_where); while (!root.empty() && (root.back() == L'\\' || root.back() == L'/' || root.back() == L' ')) root.pop_back();
    if (root.size() < 3 || root[1] != L':') { setStatus(L"Choose the folder to install into (for example D:\\Games\\NSMBUD)."); return; }
    g_root = root;      // from here on every folder (game, save, tools) is worked out from the chosen root
    ws prep = findPrepare(), an = findTool(L"analyze.exe"), lf = findTool(L"lift.exe"), mk = findTool(L"mkbuild.exe"), nj = findTool(L"ninja.exe"), cxx = findCxx(), src = findSource();
    bool full = !prep.empty() && !an.empty() && !lf.empty() && !mk.empty() && !nj.empty() && !cxx.empty() && !src.empty();
    bool legacy = !full && !prep.empty() && !findGameExe().empty();   // a developer copy with the game already built
    if (upd && (!full || !gameFolderOk(installDir()))) { setStatus(L"The update needs the build tools and the unpacked game (in bin\\game), and one of them is missing. Use Repair and give the game file and prod.keys again."); return; }
    if (!full && !legacy) { setStatus(L"Some files this install needs are missing (the tools folder that comes with the launcher). Please unzip the whole download again."); return; }
    if (SHCreateDirectoryExW(nullptr, root.c_str(), nullptr) != ERROR_SUCCESS && !isDir(root)) { setStatus(L"That install folder could not be created. Choose another one."); return; }
    ULARGE_INTEGER freeB = {}; ULONGLONG need = (full ? 8ULL : 4ULL) * 1024 * 1024 * 1024;
    if (GetDiskFreeSpaceExW(root.c_str(), &freeB, nullptr, nullptr) && freeB.QuadPart < need) { setStatus(full ? L"There is not enough free space there. About 8 GB is needed while it works. Choose another folder." : L"There is not enough free space there. About 4 GB is needed. Choose another folder."); return; }
    migrateOldLayout();
    g_copyFrom.clear();
    if (full && lower(toolsDir()) != lower(shippedTools()) && exists(join(shippedTools(), L"toolchain"))) {
        // copy the shipped tools next to the game when they are not there yet, or when this download is a newer one than the tools already there (release-id.txt differs)
        ws idNew = readSmall(join(shippedTools(), L"release-id.txt")), idOld = readSmall(join(toolsDir(), L"release-id.txt"));
        bool have = exists(join(join(join(toolsDir(), L"toolchain"), L"bin"), L"clang++.exe"));
        if (!have || idNew != idOld) g_copyFrom = shippedTools();
    }
    auto rt = [&](const ws& p) -> ws { if (!g_copyFrom.empty() && lower(p).rfind(lower(g_copyFrom), 0) == 0) return toolsDir() + p.substr(g_copyFrom.size()); return p; };
    prep = rt(prep); an = rt(an); lf = rt(lf); mk = rt(mk); nj = rt(nj); cxx = rt(cxx); src = rt(src);
    ws msg = L"The game will be installed in this folder:\n\n" + gameRoot() +
             L"\n\nThe save (save), the Mii data (system_mii) and the build tools (tools) are kept inside that same folder.\n" +
             L"\nYour game file and your prod.keys stay exactly where they are. They are only read, never copied.\n" +
             (full ? L"The game is built for your PC during the install. It needs about 8 GB of free space while it works and takes from about ten minutes to half an hour, depending on your PC.\n"
                   : L"This needs about 3 GB of free space while it works and takes a few minutes.\n") +
             L"When it finishes, a shortcut to the game is put on your desktop, and this setup folder (" + (setupOuter().empty() ? g_exeDir : setupOuter()) + L") is removed because it is no longer needed.\n\nPress OK to install, or Cancel to stop.";
    if (upd) msg = L"The game will be rebuilt for your PC with the new files, in this folder:\n\n" + gameRoot() + L"\n\nYour saved games, settings and game files stay as they are, and no game file or prod.keys is needed.\n\nIt takes from about ten minutes to half an hour and needs about 8 GB of free space while it works. Please close the game first.\nWhen it finishes, the shortcut on your desktop opens the launcher." + (setupDeleteTarget().empty() ? ws() : L" This setup folder (" + setupDeleteTarget() + L") is then removed because it is no longer needed.") + L"\n\nPress OK to start, or Cancel to stop.";
    if (!(upd && confirmed) && MessageBoxW(g_wnd, msg.c_str(), upd ? L"Update" : L"Install", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) { setStatus(L"Install cancelled."); return; }
    if (!upd) { iniSet(L"GameFile", game); iniSet(L"KeysFile", keys); } iniSet(L"InstallDir", g_root);
    bool keep = g_keepOn; iniSet(L"KeepWorkingFiles", keep ? L"1" : L"0"); g_cleanWork = !keep;
    g_steps.clear(); g_safeMkCmd.clear(); g_cxxPath.clear(); g_env.clear(); g_expectExe.clear(); g_workDir = join(gameRoot(), L"work");
    SHCreateDirectoryExW(nullptr, saveDir().c_str(), nullptr); SHCreateDirectoryExW(nullptr, gameRoot().c_str(), nullptr);
    ws hact = rt(findHactool());
    ws pcmd = qs(prep) + L" --xci " + qs(game) + L" --keys " + qs(keys) + L" --out " + qs(installDir()); if (keep) pcmd += L" --keep-nca"; if (!hact.empty()) pcmd += L" --hactool " + qs(hact);
    if (full) {
        ws analysis = join(g_workDir, L"analysis"), out = join(g_workDir, L"out"), bld = join(g_workDir, L"build"), nso = join(join(installDir(), L"exefs"), L"main");
        g_cxxPath = cxx; g_expectExe = join(binDir(), L"nsmbud.exe"); makeEnv(cxx); SHCreateDirectoryExW(nullptr, binDir().c_str(), nullptr);
        const bool quick = upd && g_copyFrom.empty() && exists(join(out, L"func_table.cpp")) && isDir(bld);      // an update that only changes the runtime keeps the translated code, if it was kept
        if (upd && !quick) { std::error_code ec0; std::filesystem::remove_all(std::filesystem::path(g_workDir), ec0); }
        if (!upd) g_steps.push_back({L"Unpacking your game file", pcmd, 0, 18, false});
        if (!quick) g_steps.push_back({L"Analysing the game", qs(an) + L" --nso " + qs(nso) + L" --out " + qs(analysis), 18, 22, false});
        if (!quick) g_steps.push_back({L"Translating the game for your PC", qs(lf) + L" --dir " + qs(analysis) + L" --out " + qs(out), 22, 28, false});
        g_safeMkCmd = qs(mk) + L" --root " + qs(g_workDir) + L" --gen " + qs(out) + L" --runtime " + qs(join(src, L"runtime")) + L" --include " + qs(join(join(src, L"third_party"), L"vulkan")) +
                      L" --build " + qs(bld) + L" --cxx " + qs(cxx) + L" --exe " + qs(join(binDir(), L"nsmbud.exe")) + L" --safe-gpu";
        g_steps.push_back({L"Getting ready to build", qs(mk) + L" --root " + qs(g_workDir) + L" --gen " + qs(out) + L" --runtime " + qs(join(src, L"runtime")) + L" --include " + qs(join(join(src, L"third_party"), L"vulkan")) +
                           L" --build " + qs(bld) + L" --cxx " + qs(cxx) + L" --exe " + qs(join(binDir(), L"nsmbud.exe")), 28, 29, false});
        g_steps.push_back({L"Building the game (the longest step)", qs(nj) + L" -C " + qs(bld) + L" -j " + std::to_wstring(buildJobs()), 29, 98, true});
    } else {
        ws err; if (!copyRuntime(err)) { setStatus(err); return; }
        g_steps.push_back({L"Unpacking your game file", pcmd, 0, 100, false});
    }
    g_progress = 0; g_updating = upd; setTitle(L""); InvalidateRect(g_wnd, nullptr, FALSE);
    SetWindowTextW(g_log, L""); setStatus(upd ? L"Updating... please keep this window open." : L"Installing... please keep this window open."); setBusy(true);
    HANDLE t = CreateThread(nullptr, 0, installThread, nullptr, 0, nullptr); if (t) CloseHandle(t); else { setBusy(false); setStatus(L"The install could not be started."); }
}

// ---------------------------------------------------------------- look and feel (all drawn here, no outside art)
// patch 324: the castle scene, drawn from rectangles on a 4 pixel grid: an explorer runs in, jumps and bumps a gold box, coins pop out, and he picks up a coin on the road.
static const COLORREF C_RED = RGB(208, 43, 43), C_DKRED = RGB(120, 20, 20), C_YEL = RGB(255, 201, 28), C_DKYEL = RGB(176, 120, 0),
                      C_BLUE = RGB(47, 111, 208), C_GRASS = RGB(59, 167, 53), C_GRASS2 = RGB(30, 110, 30),
                      C_BRICK = RGB(200, 76, 12), C_MORTAR = RGB(110, 40, 6), C_INK = RGB(40, 24, 8), C_WHITE = RGB(255, 255, 255);
static const int CW = 600, CH = 680, GROUND = 560;
static const wchar_t* const LAUNCHER_VERSION = L"Version: 0.7.7";   // shown top right and bottom left; bump when a release changes
static const wchar_t* const GH_API = L"https://api.github.com/repos/morthbeb9786/NSMBUD-Recomp/releases/latest";
static const wchar_t* const GH_PAGE = L"https://github.com/morthbeb9786/NSMBUD-Recomp/releases/latest";
static HFONT g_bold, g_big, g_title, g_small, g_f17, g_f14, g_f40, g_f20b, g_f16b;
static int g_frame = 0;
static int g_closeCount = 0;
static ws g_statusText, g_titleText, g_doneMsg; static COLORREF g_titleCol = RGB(30, 70, 160);
static const RECT g_statusRc = {24, 114, CW - 24, 202};
static const RECT PROG_RC = {24, 356, CW - 24, 376};

// the screens: 0 = set-up (game file and keys), 1 = play. Inside play, an available update changes the big button to UPDATE.
enum Act { A_NONE = 0, A_CHECK, A_UPDFILE, A_REPAIR, A_CLOSE, A_PLAYANY, A_WHATSNEW, A_UPDEXIST };
enum { ID_S1 = 150, ID_S2, ID_S3, ID_S4, ID_UPDATE };
static int g_mode = 0;
static bool g_updAvail = false, g_canUpdExisting = false;
static bool g_pending = false;      // patch 325: update files were copied into the game folder by hand (drag and drop); UPDATE only has to rebuild
static ws g_pendVer;
static ws g_updTag, g_updAsset, g_updPage, g_latest;
static Act g_slot[4] = {A_NONE, A_NONE, A_NONE, A_NONE};
static ws g_dlPath;

static void setStatus(const ws& s) { g_statusText = s; if (g_wnd) InvalidateRect(g_wnd, (RECT*)&g_statusRc, FALSE); }
static void setTitle(const ws& t, COLORREF c) { g_titleText = t; g_titleCol = c; if (g_wnd) InvalidateRect(g_wnd, (RECT*)&g_statusRc, FALSE); }
static const wchar_t* actLabel(int a) {
    switch (a) {
    case A_CHECK: return L"Check updates"; case A_UPDFILE: return L"Update file..."; case A_REPAIR: return L"Repair"; case A_CLOSE: return L"Close";
    case A_PLAYANY: return L"Play anyway"; case A_WHATSNEW: return L"What's new"; case A_UPDEXIST: return L"Update install";
    }
    return L"";
}
static void applyMode() {      // shows the controls that belong to the screen, and hides the rest
    if (!g_wnd) return;
    const bool play = g_mode == 1, upd = play && (g_updAvail || g_pending), inst = !play, idle = !g_busy;
    auto show = [](int id, bool on) { HWND c = GetDlgItem(g_wnd, id); if (c) ShowWindow(c, on ? SW_SHOW : SW_HIDE); };
    show(ID_PLAY, idle && play && !upd); show(ID_UPDATE, idle && upd); show(ID_INSTALL, idle && inst);
    for (int id : {ID_GAME, ID_KEYS, ID_BR_GAME, ID_BR_KEYS}) show(id, idle && inst);
    show(ID_LOG, g_busy);
    Act s[4] = {A_NONE, A_NONE, A_NONE, A_NONE};
    if (inst) { s[0] = g_canUpdExisting ? A_UPDEXIST : A_NONE; s[3] = A_CLOSE; }
    else if (upd && g_pending) { s[0] = A_PLAYANY; s[3] = A_CLOSE; }
    else if (upd) { s[0] = A_PLAYANY; s[1] = A_WHATSNEW; s[2] = A_UPDFILE; s[3] = A_CLOSE; }
    else { s[0] = A_CHECK; s[1] = A_UPDFILE; s[2] = A_REPAIR; s[3] = A_CLOSE; }
    for (int i = 0; i < 4; i++) {
        g_slot[i] = s[i]; HWND c = GetDlgItem(g_wnd, ID_S1 + i); if (!c) continue;
        if (s[i] != A_NONE) SetWindowTextW(c, actLabel(s[i]));
        ShowWindow(c, (idle && s[i] != A_NONE) ? SW_SHOW : SW_HIDE);
    }
    SetWindowTextW(g_wnd, play ? L"NSMBUD" : L"NSMBUD - install");
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// ---- drawing helpers
static void fillRc(HDC dc, int x, int y, int w, int h, COLORREF c) { SetDCBrushColor(dc, c); RECT r = {x, y, x + w, y + h}; FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH)); }
static void px(HDC dc, int x, int y, int w, int h, COLORREF c, int ox, int oy) { fillRc(dc, ox + x * 4, oy + y * 4, w * 4, h * 4, c); }
static void roundBox(HDC dc, RECT r, COLORREF fill, COLORREF border, int rad, int bw = 2) {
    HBRUSH b = CreateSolidBrush(fill); HPEN p = CreatePen(PS_SOLID, bw, border); HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad); SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b); DeleteObject(p);
}
static void ellipseC(HDC dc, int l, int t, int r, int b, COLORREF fill, COLORREF edge, int bw) {
    HBRUSH br = CreateSolidBrush(fill); HPEN p = edge == fill ? CreatePen(PS_NULL, 0, 0) : CreatePen(PS_SOLID, bw, edge); HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, p);
    Ellipse(dc, l, t, r, b); SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(br); DeleteObject(p);
}
static void textShadow(HDC dc, const ws& t, RECT r, UINT fl, COLORREF col, HFONT f, COLORREF sh = RGB(20, 30, 70)) {
    SelectObject(dc, f); SetBkMode(dc, TRANSPARENT); RECT s = r; OffsetRect(&s, 2, 2); SetTextColor(dc, sh); DrawTextW(dc, t.c_str(), -1, &s, fl); SetTextColor(dc, col); DrawTextW(dc, t.c_str(), -1, &r, fl);
}
static void sky(HDC dc) { for (int band = 0; band < GROUND; band += 16) { double t = double(band) / GROUND; fillRc(dc, 0, band, CW, 16, RGB((int)(92 + 110 * t), (int)(148 + 80 * t), 252)); } }
static void hills(HDC dc) {
    struct H { int cx, r; COLORREF c; } hs[3] = {{60, 150, RGB(70, 190, 70)}, {330, 110, RGB(60, 170, 60)}, {560, 170, RGB(70, 190, 70)}};
    for (auto& h : hs) ellipseC(dc, (int)(h.cx - h.r * 1.4), GROUND - h.r, (int)(h.cx + h.r * 1.4), GROUND + h.r, h.c, C_GRASS2, 3);
}
static void cloud(HDC dc, int x, int y) {
    static const int rows[5][2] = {{3, 8}, {1, 12}, {0, 15}, {0, 16}, {1, 15}};
    for (int i = 0; i < 5; i++) px(dc, rows[i][0], i, rows[i][1] - rows[i][0], 1, C_WHITE, x, y);
    px(dc, 1, 5, 14, 1, RGB(214, 230, 250), x, y);
}
static void castle(HDC dc, int ox, int oy) {
    const COLORREF stone = RGB(156, 108, 66), dark = RGB(104, 66, 36), lite = RGB(196, 148, 100), roof = RGB(196, 48, 48), roofd = RGB(130, 24, 24), door = RGB(48, 26, 14);
    auto blk = [&](int x, int y, int w, int h, COLORREF c) { px(dc, x, y, w, h, c, ox, oy); };
    blk(10, -22, 28, 22, stone); blk(10, -22, 28, 1, lite);
    for (int i = 0; i < 28; i += 4) blk(10 + i, -25, 2, 3, stone);
    for (int tx : {0, 38}) {
        blk(tx, -34, 12, 34, stone); blk(tx, -34, 12, 1, lite); blk(tx + 11, -34, 1, 34, dark);
        for (int i = 0; i < 12; i += 4) blk(tx + i, -37, 2, 3, stone);
        for (int r = 0; r < 7; r++) { int w = 2 + r * 2; blk(tx + 6 - w / 2, -44 + r, w, 1, (r % 3) ? roof : roofd); }
        blk(tx + 6, -52, 1, 8, RGB(90, 60, 30)); blk(tx + 7, -52, 5, 3, C_YEL);
        blk(tx + 4, -26, 4, 7, door); blk(tx + 5, -25, 2, 5, RGB(250, 220, 120));
    }
    for (int y = -20; y < 0; y += 4) {
        for (int x = 10; x < 38; x += 6) blk(x + ((((y + 40) / 4) % 2) ? 3 : 0), y, 1, 4, dark);
        blk(10, y, 28, 1, dark);
    }
    blk(20, -14, 8, 14, door); blk(21, -16, 6, 2, door); blk(22, -17, 4, 1, door);
    for (int y = -14; y < 0; y += 3) { blk(23, y, 1, 2, RGB(150, 100, 60)); blk(25, y, 1, 2, RGB(150, 100, 60)); }
    blk(14, -18, 3, 5, door); blk(31, -18, 3, 5, door); blk(15, -17, 1, 3, RGB(250, 220, 120)); blk(32, -17, 1, 3, RGB(250, 220, 120));
}
static void road(HDC dc) {
    fillRc(dc, 0, GROUND, CW, CH - GROUND, C_BRICK); fillRc(dc, 0, GROUND, CW, 6, RGB(232, 120, 48));
    fillRc(dc, 0, GROUND - 6, CW, 6, C_GRASS); fillRc(dc, 0, GROUND - 6, CW, 3, RGB(110, 210, 90));
    int row = 0;
    for (int y = GROUND + 6; y < CH; y += 24, row++) {
        fillRc(dc, 0, y, CW, 3, C_MORTAR);
        for (int x = -((row % 2) ? 48 : 0); x < CW; x += 96) fillRc(dc, x + 48, y, 2, 24, C_MORTAR);
    }
    fillRc(dc, 0, GROUND - 1, CW, 3, RGB(120, 40, 8));
}
static void runner(HDC dc, int ox, int oy, int frame, int pose) {      // pose 0 = jumping, 1 and 2 = running; an original explorer: teal cap, orange jacket, yellow scarf
    const COLORREF T = RGB(0, 150, 150), TD = RGB(0, 100, 110), S = RGB(240, 190, 150), O = RGB(232, 124, 30), OD = RGB(170, 80, 20), P = RGB(110, 70, 40), K = RGB(50, 30, 20),
                   EYE = RGB(30, 20, 20), Sc = C_YEL, ScD = C_DKYEL, HAIR = RGB(90, 55, 30);
    auto r = [&](int x, int y, int w, int h, COLORREF c) { px(dc, x, y, w, h, c, ox, oy); };
    r(3, 0, 7, 2, T); r(3, 2, 7, 1, Sc); r(9, 2, 3, 1, TD);
    r(2, 3, 1, 4, HAIR); r(3, 3, 7, 4, S); r(8, 4, 1, 2, EYE); r(10, 5, 1, 1, S); r(3, 3, 2, 1, HAIR);
    r(2, 7, 9, 1, Sc); r(-2, 7, 4, 1, Sc); if (frame % 2 == 0) r(-3, 8, 3, 1, ScD); else r(-3, 6, 3, 1, ScD);
    r(3, 8, 7, 5, O); r(3, 12, 7, 1, OD); r(6, 8, 1, 4, OD);
    if (pose == 0) { r(11, 5, 2, 4, O); r(11, 2, 2, 3, S); r(11, 1, 2, 1, S); r(3, 9, 2, 3, OD); r(3, 13, 6, 2, P); r(8, 14, 3, 2, P); r(10, 15, 3, 2, K); r(2, 15, 3, 2, P); r(1, 17, 3, 1, K); r(5, 15, 2, 1, P); }
    else {
        r(10, 9, 3, 2, O); r(12, 10, 2, 2, S); r(2, 9, 2, 3, OD); r(3, 13, 6, 2, P);
        if (pose == 1) { r(8, 15, 3, 1, P); r(10, 16, 3, 2, K); r(3, 15, 2, 1, P); r(1, 16, 3, 2, K); } else { r(5, 15, 3, 2, P); r(4, 17, 5, 1, K); }
    }
}
static void box(HDC dc, int x, int y, int bump) {
    y -= bump; fillRc(dc, x, y, 40, 40, C_DKYEL); fillRc(dc, x + 4, y + 4, 32, 32, C_YEL); fillRc(dc, x + 4, y + 4, 32, 3, RGB(255, 232, 120));
    for (int cx : {x + 8, x + 28}) for (int cy : {y + 8, y + 28}) fillRc(dc, cx, cy, 4, 4, C_DKYEL);
    int cx = x + 20, cy = y + 20; POINT pt[8] = {{cx, cy - 11}, {cx + 4, cy - 4}, {cx + 11, cy}, {cx + 4, cy + 4}, {cx, cy + 11}, {cx - 4, cy + 4}, {cx - 11, cy}, {cx - 4, cy - 4}};
    HBRUSH b = CreateSolidBrush(C_DKYEL); HPEN p = CreatePen(PS_NULL, 0, 0); HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p); Polygon(dc, pt, 8); SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b); DeleteObject(p);
}
static void coin(HDC dc, int cx, int cy, int r, double phase) {
    int hw = (int)(r * fabs(cos(phase))); if (hw < 3) hw = 3;
    ellipseC(dc, cx - hw, cy - r, cx + hw, cy + r, C_YEL, C_DKYEL, 3);
    if (hw > 9) fillRc(dc, cx - 1, cy - r / 2, 3, r, C_DKYEL); else if (hw > 5) fillRc(dc, cx, cy - r + 5, 2, 2 * r - 10, RGB(255, 240, 160));
}
static void sparkle(HDC dc, int x, int y, COLORREF c = C_WHITE) { fillRc(dc, x - 1, y - 6, 3, 13, c); fillRc(dc, x - 6, y - 1, 13, 3, c); }
static void drawScene(HDC dc) {
    const int f = g_frame % 100, BOXY = 424; const double pi = 3.14159265358979;
    const int shift = (int)(f * 3.6);                      // clouds drift right; the pattern repeats every 360 px so the loop is seamless
    for (int j = -1; j < 3; j++) { cloud(dc, 40 + shift + j * 360, 345); cloud(dc, 230 + shift + j * 360, 262); }
    castle(dc, 384, GROUND - 6);
    road(dc);
    const int ox = -90 + 7 * f; const double yoff = (ox > 100 && ox < 180) ? 34 * sin(pi * (ox - 100) / 80.0) : 0;
    const int pose = yoff > 0.5 ? 0 : ((f / 2) % 2 == 0 ? 1 : 2);
    const double hit = (128 + 90) / 7.0, t = f - hit; const int bump = (t >= 0 && t < 5) ? (int)(6 * sin(pi * t / 5.0)) : 0;
    box(dc, 168, BOXY, bump);
    int dxs[3] = {0, -12, 14};
    for (int i = 0; i < 3; i++) {
        double tt = t - i * 4;
        if (tt >= 0 && tt < 26) { int cy = BOXY - 12 - (int)(80 * sin(pi * tt / 26.0)); coin(dc, 188 + dxs[i], cy, 15, f * 0.9 + i); if (tt > 20) sparkle(dc, 188 + dxs[i] + 16, cy - 10); }
    }
    const int coinX = 330; const double take = (coinX - 52 + 90) / 7.0;
    if (f < take) coin(dc, coinX, GROUND - 34, 13, f * 0.9);
    else if (f < take + 7) {
        double k = f - take;
        for (int ang = 0; ang < 360; ang += 60) { double rr = 8 + 5 * k, a = (ang + k * 12) * pi / 180.0; sparkle(dc, coinX + (int)(rr * cos(a)), GROUND - 34 + (int)(rr * sin(a)), C_YEL); }
        RECT tr = {coinX - 14, GROUND - 74 - (int)(4 * k), coinX + 40, GROUND - 40}; SelectObject(dc, g_f20b); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, C_WHITE); DrawTextW(dc, L"+1", -1, &tr, DT_LEFT | DT_TOP | DT_SINGLELINE);
    }
    if (pose != 0) for (auto d : {std::array<int, 3>{ox + 10, GROUND - 8, 5 + (f % 3)}, std::array<int, 3>{ox - 6, GROUND - 5, 3}}) ellipseC(dc, d[0] - d[2], d[1] - d[2], d[0] + d[2], d[1] + d[2], RGB(235, 220, 190), RGB(235, 220, 190), 1);
    runner(dc, ox, GROUND - 72 - (int)yoff, f, pose);
}
static void drawProgress(HDC dc) {      // a brick-coloured track that fills with gold
    RECT r = PROG_RC; roundBox(dc, r, C_MORTAR, C_INK, 10, 2);
    int w = (r.right - r.left - 8) * (g_progress < 0 ? 0 : g_progress > 100 ? 100 : g_progress) / 100;
    if (w > 6) { RECT f = {r.left + 4, r.top + 4, r.left + 4 + w, r.bottom - 4}; roundBox(dc, f, C_YEL, C_DKYEL, 6, 1);
        HPEN p = CreatePen(PS_SOLID, 1, C_DKYEL); HGDIOBJ op = SelectObject(dc, p); for (int x = f.left + 18; x < f.right - 4; x += 18) { MoveToEx(dc, x, f.top + 2, nullptr); LineTo(dc, x, f.bottom - 2); } SelectObject(dc, op); DeleteObject(p); }
    ws t = std::to_wstring(g_progress < 0 ? 0 : g_progress > 100 ? 100 : g_progress) + L"%"; RECT tr = r; SelectObject(dc, g_small); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, C_WHITE);
    DrawTextW(dc, t.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}
static int cmpVer(const ws& a, const ws& b);
static ws g_instVer;      // patch 343: the version the last update installed (launcher.ini, InstalledVersion): the launcher's own number can lag behind it, and then the screen kept offering UPDATE
static ws myVer() { ws a = ws(LAUNCHER_VERSION).substr(9); return (!g_instVer.empty() && cmpVer(g_instVer, a) > 0) ? g_instVer : a; }      // "Version: 0.7.7" -> "0.7.7"
static ws verOf(const ws& tag) { size_t i = 0; while (i < tag.size() && !iswdigit(tag[i])) i++; return tag.substr(i); }
static void paintAll(HDC dc) {
    sky(dc); hills(dc); drawScene(dc);
    // header band
    fillRc(dc, 0, 0, CW, 104, C_RED); fillRc(dc, 0, 98, CW, 6, C_DKRED); fillRc(dc, 0, 92, CW, 6, C_YEL);
    RECT t1 = {22, 8, 420, 66}; textShadow(dc, L"NSMBUD", t1, DT_LEFT | DT_VCENTER | DT_SINGLELINE, C_WHITE, g_title);
    RECT t2 = {24, 64, 300, 90}; textShadow(dc, L"RECOMP  \u2022  PC", t2, DT_LEFT | DT_VCENTER | DT_SINGLELINE, C_YEL, g_f20b);
    RECT t3 = {CW - 190, 14, CW - 16, 38}; textShadow(dc, L"Version " + myVer(), t3, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, C_WHITE, g_f16b);
    // status panel
    ws title; COLORREF tc = RGB(30, 70, 160);
    if (!g_titleText.empty()) { title = g_titleText; tc = g_titleCol; }
    else if (g_busy) { title = g_updating ? L"Updating..." : L"Installing..."; }
    else if (g_mode == 1) { if (g_updAvail) { title = L"A new version is ready: " + verOf(g_updTag); tc = RGB(150, 70, 0); } else { title = L"NSMBUD is installed and ready."; tc = RGB(20, 110, 30); } }
    else title = L"Welcome! Let's set up the game.";
    roundBox(dc, g_statusRc, C_WHITE, C_INK, 14, 3);
    { RECT tr = {g_statusRc.left + 16, g_statusRc.top + 6, g_statusRc.right - 12, g_statusRc.top + 32}; SelectObject(dc, g_f20b); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, tc); DrawTextW(dc, title.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
      RECT br = {g_statusRc.left + 16, g_statusRc.top + 34, g_statusRc.right - 12, g_statusRc.bottom - 6}; SelectObject(dc, g_font); SetTextColor(dc, C_INK); DrawTextW(dc, g_statusText.c_str(), -1, &br, DT_LEFT | DT_TOP | DT_WORDBREAK); }
    if (g_busy || g_progress > 0) drawProgress(dc);
    if (g_mode == 0 && !g_busy) {      // the file boxes sit on the bricks
        RECT a = {15, 580, 148, 604}, b = {15, 622, 148, 646};
        textShadow(dc, L"Game file", a, DT_LEFT | DT_VCENTER | DT_SINGLELINE, C_WHITE, g_f16b); textShadow(dc, L"Keys file", b, DT_LEFT | DT_VCENTER | DT_SINGLELINE, C_WHITE, g_f16b);
    }
    { RECT vr = {14, CH - 26, 300, CH - 6}; textShadow(dc, ws(LAUNCHER_VERSION), vr, DT_LEFT | DT_VCENTER | DT_SINGLELINE, C_WHITE, g_small);
      if (g_mode == 1 && !g_latest.empty()) { RECT lr = {CW - 300, CH - 26, CW - 14, CH - 6}; textShadow(dc, L"Latest: " + g_latest + (g_updAvail ? L"" : L"  \u2713"), lr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, C_WHITE, g_small); } }
}

static void drawButton(const DRAWITEMSTRUCT* d) {
    HDC dc = d->hDC; RECT full = d->rcItem; const int id = (int)d->CtlID;
    const bool dis = (d->itemState & ODS_DISABLED) != 0, down = (d->itemState & ODS_SELECTED) != 0;
    ws t = getText(d->hwndItem);
    COLORREF face = RGB(80, 120, 210), edge = RGB(30, 60, 130), hi = RGB(140, 175, 245), ink = C_WHITE; HFONT f = g_f17;
    if (id == ID_PLAY) { face = RGB(50, 175, 60); edge = RGB(20, 100, 30); hi = RGB(120, 225, 120); f = g_f40; }
    else if (id == ID_UPDATE) { face = RGB(240, 150, 20); edge = RGB(150, 80, 0); hi = RGB(255, 200, 90); f = g_f40; }
    else if (id == ID_INSTALL) { face = RGB(50, 120, 220); edge = RGB(20, 60, 130); hi = RGB(130, 180, 245); f = g_f40; }
    else if (id == ID_BR_GAME || id == ID_BR_KEYS) f = g_f14;
    else if (id >= ID_S1 && id <= ID_S4 && g_slot[id - ID_S1] == A_CLOSE) { face = RGB(170, 60, 60); edge = RGB(100, 20, 20); hi = RGB(225, 120, 120); }
    if (dis) { face = RGB(170, 170, 170); edge = RGB(110, 110, 110); hi = RGB(200, 200, 200); ink = RGB(90, 90, 90); }
    const int w = full.right - full.left, h = full.bottom - full.top;
    fillRc(dc, full.left, full.top, w, h, RGB(30, 20, 10));            // the control is only the button and its drop shadow (see mkBtn): the shadow is the dark corner
    const int ox = down ? 3 : 0, oy = down ? 4 : 0;
    RECT fr = {full.left + ox, full.top + oy, full.left + ox + w - 4, full.top + oy + h - 6};
    if (down) { fillRc(dc, full.left, full.top, w, h, RGB(30, 20, 10)); }
    fillRc(dc, fr.left, fr.top, fr.right - fr.left, fr.bottom - fr.top, edge);
    fillRc(dc, fr.left + 4, fr.top + 4, fr.right - fr.left - 8, fr.bottom - fr.top - 8, face);
    fillRc(dc, fr.left + 4, fr.top + 4, fr.right - fr.left - 8, 6, hi);
    SelectObject(dc, f); SetBkMode(dc, TRANSPARENT);
    RECT tr = fr; OffsetRect(&tr, 2, 3); SetTextColor(dc, dis ? RGB(130, 130, 130) : RGB(20, 40, 20)); DrawTextW(dc, t.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    tr = fr; SetTextColor(dc, ink); DrawTextW(dc, t.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

static HWND mk(const wchar_t* cls, const wchar_t* txt, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, g_wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE); return c;
}
static HWND mkBtn(const wchar_t* txt, int x, int y, int w, int h, int id) {      // a flat button whose window is shaped like the button plus its drop shadow
    HWND c = mk(L"BUTTON", txt, BS_OWNERDRAW | WS_TABSTOP, x, y, w, h, id);
    HRGN a = CreateRectRgn(0, 0, w - 4, h - 6), b = CreateRectRgn(4, 6, w, h); CombineRgn(a, a, b, RGN_OR); DeleteObject(b); SetWindowRgn(c, a, TRUE);
    return c;
}
static HFONT mkFont(const wchar_t* face, int px, bool bold) { return CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, face); }

// ---------------------------------------------------------------- updates (patch 324)
// The launcher asks GitHub's release page which version is the newest (one small request, nothing about you is sent). It never downloads anything by itself: the UPDATE
// button asks first, then fetches NSMBUD-Update.zip from the project's own release, puts the new files in the tools folder and rebuilds the game, like an install but without
// the game file and keys (the unpacked game is kept in bin\game). A zip that was downloaded some other way can be used with "Update file...".
static bool parseVer(const ws& s, int v[3]) {
    v[0] = v[1] = v[2] = 0; size_t i = 0; while (i < s.size() && !iswdigit(s[i])) i++; if (i >= s.size()) return false;
    for (int k = 0; k < 3; k++) { int n = 0; bool any = false; while (i < s.size() && iswdigit(s[i])) { n = n * 10 + (s[i] - L'0'); i++; any = true; } if (!any) break; v[k] = n; if (i < s.size() && s[i] == L'.') i++; else break; }
    return true;
}
static int cmpVer(const ws& a, const ws& b) { int x[3], y[3]; if (!parseVer(a, x) || !parseVer(b, y)) return 0; for (int k = 0; k < 3; k++) if (x[k] != y[k]) return x[k] < y[k] ? -1 : 1; return 0; }
static bool httpFetch(const ws& url, std::string* body, const ws& saveTo, ws& err) {
    URL_COMPONENTSW uc = {}; uc.dwStructSize = sizeof uc; wchar_t host[256] = {}, path[2048] = {}, extra[2048] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048; uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { err = L"the address is not valid"; return false; }
    HINTERNET s = WinHttpOpen(L"NSMBUD-Launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { err = L"Windows could not start a web request"; return false; }
    WinHttpSetTimeouts(s, 10000, 10000, 20000, 60000);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0), r = nullptr; bool ok = false; FILE* out = nullptr;
    if (c) { ws full = ws(path) + ws(extra); r = WinHttpOpenRequest(c, L"GET", full.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0); }
    if (!r) err = L"could not reach the server";
    else {
        if (lower(host) == L"api.github.com") WinHttpAddRequestHeaders(r, L"Accept: application/vnd.github+json", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(r, nullptr)) err = L"no answer (are you online?)";
        else {
            DWORD code = 0, sz = sizeof code; WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
            if (code != 200) err = L"GitHub answered " + std::to_wstring(code) + (code == 404 ? L" (no release is published yet)" : L"");
            else {
                if (!saveTo.empty()) { out = _wfopen(saveTo.c_str(), L"wb"); if (!out) err = L"the file could not be written"; }
                if (saveTo.empty() || out) {
                    ok = true; std::vector<char> buf(65536);
                    for (;;) {
                        DWORD got = 0; if (!WinHttpReadData(r, buf.data(), (DWORD)buf.size(), &got)) { ok = false; err = L"the download stopped"; break; }
                        if (got == 0) break;
                        if (out) { if (fwrite(buf.data(), 1, got, out) != got) { ok = false; err = L"the disk is full or the file cannot be written"; break; } } else body->append(buf.data(), got);
                        if (!out && body->size() > 4 * 1024 * 1024) break;
                    }
                }
            }
        }
    }
    if (out) fclose(out);
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); WinHttpCloseHandle(s);
    return ok;
}
static ws jsonStr(const std::string& j, const char* key, size_t from = 0, size_t* endAt = nullptr) {      // the first "key": "value" at or after from
    std::string k = std::string("\"") + key + "\""; size_t p = j.find(k, from); if (p == std::string::npos) return ws();
    p = j.find(':', p + k.size()); if (p == std::string::npos) return ws(); p++;
    while (p < j.size() && (j[p] == ' ' || j[p] == '\n' || j[p] == '\r' || j[p] == '\t')) p++;
    if (p >= j.size() || j[p] != '"') return ws(); p++;
    std::string v; while (p < j.size() && j[p] != '"') { if (j[p] == '\\' && p + 1 < j.size()) p++; v += j[p]; p++; }
    if (endAt) *endAt = p; return fromUtf8(v);
}
static DWORD WINAPI updCheckThread(LPVOID manual) {
    std::string body; ws err; int result = 0;
    if (httpFetch(GH_API, &body, ws(), err)) {
        ws tag = jsonStr(body, "tag_name"), page = jsonStr(body, "html_url"), asset;
        for (size_t at = 0; at != std::string::npos;) {      // the download link of NSMBUD-Update.zip among the release's files
            size_t e = 0; ws u = jsonStr(body, "browser_download_url", at, &e); if (u.empty()) break; if (endsWith(u, L"NSMBUD-Update.zip")) { asset = u; break; } at = e;
        }
        if (tag.empty()) err = L"GitHub's answer could not be read";
        else { g_updTag = tag; g_updPage = page.empty() ? ws(GH_PAGE) : page; g_updAsset = asset; g_latest = verOf(tag); result = cmpVer(g_latest, myVer()) > 0 ? 2 : 1; }
    }
    if (result == 0) { g_latest.clear(); g_updTag = err; }      // the error text travels in g_updTag
    PostMessageW(g_wnd, WM_UPDCHECK, (WPARAM)result, (LPARAM)manual);
    return 0;
}
static void startUpdateCheck(bool manual) {
    if (manual) setStatus(L"Checking GitHub for a newer version...");
    HANDLE t = CreateThread(nullptr, 0, updCheckThread, (LPVOID)(INT_PTR)(manual ? 1 : 0), 0, nullptr); if (t) CloseHandle(t);
}
static DWORD WINAPI downloadThread(LPVOID) {
    ws err; std::error_code ec; std::filesystem::create_directories(std::filesystem::path(parentOf(g_dlPath)), ec);
    bool ok = httpFetch(g_updAsset, nullptr, g_dlPath, err);
    if (!ok) { DeleteFileW(g_dlPath.c_str()); g_updTag = err; }
    PostMessageW(g_wnd, WM_UPDDL, ok ? 1 : 0, 0);
    return 0;
}
static ws readAllText(const ws& p) {
    FILE* f = _wfopen(p.c_str(), L"rb"); if (!f) return ws(); std::string s; char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0 && s.size() < 65536) s.append(b, n); fclose(f); return fromUtf8(s);
}
static ws kv(const ws& text, const ws& key) {      // "key=value" on a line of update.txt
    size_t p = 0; while (p < text.size()) {
        size_t e = text.find(L'\n', p); if (e == ws::npos) e = text.size(); ws line = text.substr(p, e - p); while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        if (line.size() > key.size() && line.compare(0, key.size(), key) == 0 && line[key.size()] == L'=') return line.substr(key.size() + 1);
        p = e + 1;
    } return ws();
}
static bool runHidden(const ws& cmd, DWORD ms, DWORD* code) {
    STARTUPINFOW si = {}; si.cb = sizeof si; PROCESS_INFORMATION pi = {}; std::vector<wchar_t> c(cmd.begin(), cmd.end()); c.push_back(0);
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    DWORD w = WaitForSingleObject(pi.hProcess, ms); DWORD ec = 1; if (w == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &ec); else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); if (code) *code = ec; return w == WAIT_OBJECT_0;
}
static bool gameIsRunning() {      // the game program cannot be replaced while it runs
    ws exe = join(binDir(), L"nsmbud.exe"); if (!exists(exe)) return false;
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION || GetLastError() == ERROR_ACCESS_DENIED; CloseHandle(h); return false;
}
static ws pendingVersion() {      // patch 325: update.txt in the game folder means "new files are in place, the rebuild has not finished yet"
    ws t = readAllText(join(gameRoot(), L"update.txt"));
    return kv(t, L"product") == L"NSMBUD-Update" ? kv(t, L"version") : ws();
}
static void trimStaleSource() {      // update-files.txt lists the source files of the update: any other .cpp/.h/.inc left over from an older version could break the build
    ws list = readAllText(join(gameRoot(), L"update-files.txt")); if (list.empty()) return;
    ws norm = L"\n"; for (wchar_t c : lower(list)) if (c != L'\r') norm += c; norm += L"\n";
    ws rt = join(join(toolsDir(), L"source"), L"runtime"); std::error_code ec; std::vector<std::filesystem::path> gone;
    for (auto& e : std::filesystem::directory_iterator(std::filesystem::path(rt), ec)) {
        ws x = lower(e.path().extension().wstring()); if (x != L".cpp" && x != L".h" && x != L".inc") continue;
        if (norm.find(L"\n" + lower(e.path().filename().wstring()) + L"\n") == ws::npos) gone.push_back(e.path());
    }
    for (auto& g : gone) std::filesystem::remove(g, ec);
}
// Puts the files of an NSMBUD-Update.zip in place (new runtime source, new launcher). The rebuild is started by the caller. Nothing is removed from the install except the old source files.
static bool applyUpdateZip(const ws& zip, bool fromOurDownload, ws& err) {
    if (!isFile(zip)) { err = L"That file was not found."; return false; }
    if (!exists(join(toolsDir(), L"toolchain")) || !exists(join(binDir(), L"nsmbud.exe"))) { err = L"This launcher is not inside an installed game folder, so there is nothing to update. Use the new full download (NSMBUD-Setup.zip) instead."; return false; }
    if (gameIsRunning()) { err = L"The game is running. Close it first, then try again."; return false; }
    ws tmp = join(gameRoot(), L"update-temp"); std::error_code ec; std::filesystem::remove_all(std::filesystem::path(tmp), ec); std::filesystem::create_directories(std::filesystem::path(tmp), ec);
    ws sys = envVar(L"SystemRoot"); if (sys.empty()) sys = L"C:\\Windows";
    ws tar = join(join(sys, L"System32"), L"tar.exe"); DWORD code = 1; bool ran = false;
    if (exists(tar)) ran = runHidden(qs(tar) + L" -xf " + qs(zip) + L" -C " + qs(tmp), 300000, &code);
    if (!ran || code != 0) {
        ws ps = join(join(join(sys, L"System32"), L"WindowsPowerShell\\v1.0"), L"powershell.exe");
        ran = runHidden(qs(ps) + L" -NoProfile -Command \"Expand-Archive -LiteralPath '" + zip + L"' -DestinationPath '" + tmp + L"' -Force\"", 300000, &code);
    }
    if (!ran || code != 0) { err = L"The update file could not be unpacked."; std::filesystem::remove_all(std::filesystem::path(tmp), ec); return false; }
    ws root;      // the zip holds NSMBUD-Update\NSMBUD\... (a copy of the game folder); older zips held the files directly
    for (const ws& c : std::initializer_list<ws>{tmp, join(tmp, L"NSMBUD-Update"), join(join(tmp, L"NSMBUD-Update"), L"NSMBUD"), join(tmp, L"NSMBUD")}) if (exists(join(c, L"update.txt"))) { root = c; break; }
    if (root.empty()) root = tmp;
    ws info = readAllText(join(root, L"update.txt")), ver = kv(info, L"version");
    if (kv(info, L"product") != L"NSMBUD-Update" || ver.empty()) { err = L"That is not an NSMBUD update file (update.txt is missing or wrong)."; std::filesystem::remove_all(std::filesystem::path(tmp), ec); return false; }
    if (!exists(join(join(join(root, L"tools"), L"source"), L"runtime"))) { err = L"The update file holds no game source files."; std::filesystem::remove_all(std::filesystem::path(tmp), ec); return false; }
    if (cmpVer(ver, myVer()) <= 0 && MessageBoxW(g_wnd, (L"This update file is version " + ver + L"; you already have " + myVer() + L". Apply it anyway?").c_str(), L"Update", MB_YESNO | MB_ICONQUESTION) != IDYES) { err = L"Cancelled."; std::filesystem::remove_all(std::filesystem::path(tmp), ec); return false; }
    // the old source files go first, so a file that a newer version no longer has cannot stay behind and break the build
    ws rt = join(join(toolsDir(), L"source"), L"runtime");
    for (auto& e : std::filesystem::directory_iterator(std::filesystem::path(rt), ec)) { ws n = lower(e.path().extension().wstring()); if (n == L".cpp" || n == L".h" || n == L".inc") std::filesystem::remove(e.path(), ec); }
    std::filesystem::copy(std::filesystem::path(join(root, L"tools")), std::filesystem::path(toolsDir()), std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) { err = L"The new files could not be copied: " + fromUtf8(ec.message()); return false; }
    for (const wchar_t* f : {L"update.txt", L"update-files.txt", L"README.txt"}) if (isFile(join(root, f))) CopyFileW(join(root, f).c_str(), join(gameRoot(), f).c_str(), FALSE);      // update.txt stays until the rebuild has finished, so a failed rebuild can be retried
    ws nl = join(root, L"Play NSMBUD.exe"), me = join(gameRoot(), L"Play NSMBUD.exe");
    if (!isFile(nl)) nl = join(root, L"NSMBUD Launcher.exe");
    if (isFile(nl)) {
        ws old = me + L".old"; DeleteFileW(old.c_str());
        wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
        if (lower(ws(self)) == lower(me)) { if (MoveFileExW(me.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) { if (CopyFileW(nl.c_str(), me.c_str(), FALSE)) g_relaunch = me; else MoveFileExW(old.c_str(), me.c_str(), MOVEFILE_REPLACE_EXISTING); } }
        else if (CopyFileW(nl.c_str(), me.c_str(), FALSE)) g_relaunch = me;
    }
    std::filesystem::remove_all(std::filesystem::path(tmp), ec);
    {   // patch 337: the downloaded update file (or one that sits in the game's update folder) is not needed any more: remove it, and the folder when it is empty
        ws upd = join(gameRoot(), L"update"), zl = lower(zip), ul = lower(upd) + L"\\";
        if (fromOurDownload || zl.compare(0, ul.size(), ul) == 0) DeleteFileW(zip.c_str());
        RemoveDirectoryW(upd.c_str());
    }
    return true;
}
static void healShortcut() {      // the desktop shortcut of an older install pointed straight at the game: make it open this launcher instead (only when the shortcut is there)
    PWSTR desk = nullptr; if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desk))) return; ws lnk = join(desk, L"NSMBUD.lnk"); CoTaskMemFree(desk);
    if (!exists(lnk)) return;
    wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH); bool same = false;
    IShellLinkW* sl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) {
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) { if (SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ))) { wchar_t tg[MAX_PATH] = {}; sl->GetPath(tg, MAX_PATH, nullptr, 0); same = lower(ws(tg)) == lower(ws(self)); } pf->Release(); }
        sl->Release();
    }
    if (!same) { ws made, err; makeShortcut(made, err); }
}
static void onUpdateClicked() {
    if (g_busy) return;
    if (g_pending) {      // the new files were copied in by hand: only the rebuild is left
        if (gameIsRunning()) { setStatus(L"The game is running. Close it first, then press UPDATE."); return; }
        ws m = L"The new files for version " + g_pendVer + L" are in place.\n\nUPDATE now rebuilds the game on your PC with them (about ten minutes to half an hour; about 8 GB of free space is needed while it works). Your save and settings are kept. Keep this window open until it says Updated.";
        if (MessageBoxW(g_wnd, m.c_str(), L"Update", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return;
        trimStaleSource(); setTitle(L""); startInstall(true, true); return;
    }
    if (g_updAsset.empty()) { ShellExecuteW(nullptr, L"open", g_updPage.empty() ? GH_PAGE : g_updPage.c_str(), nullptr, nullptr, SW_SHOWNORMAL); setStatus(L"This release has no NSMBUD-Update.zip. The download page was opened: get the full NSMBUD-Setup.zip there."); return; }
    ws msg = L"Version " + verOf(g_updTag) + L" is ready.\n\nUPDATE downloads NSMBUD-Update.zip (a small file) from the project's GitHub release page:\n" + g_updAsset +
             L"\n\nThen it puts the new files in place and rebuilds the game on your PC (about ten minutes to half an hour; about 8 GB of free space is needed while it works). Your save and settings are kept. Close the game first.\n\nPress OK to download and update, or Cancel.";
    if (MessageBoxW(g_wnd, msg.c_str(), L"Update", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return;
    g_dlPath = join(join(gameRoot(), L"update"), L"NSMBUD-Update.zip"); g_updating = true; g_progress = 0;
    setTitle(L"Downloading...", RGB(30, 70, 160)); setStatus(L"Fetching NSMBUD-Update.zip from GitHub. Please keep this window open."); setBusy(true);
    HANDLE t = CreateThread(nullptr, 0, downloadThread, nullptr, 0, nullptr); if (t) CloseHandle(t); else { setBusy(false); g_updating = false; setTitle(L""); setStatus(L"The download could not be started."); }
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        g_wnd = h;
        g_font = mkFont(L"Segoe UI", 15, false); g_bold = mkFont(L"Segoe UI", 15, true); g_big = mkFont(L"Segoe UI", 20, true);
        g_title = mkFont(L"Arial Black", 48, true); g_small = mkFont(L"Segoe UI", 13, true);
        g_f17 = mkFont(L"Segoe UI", 17, true); g_f14 = mkFont(L"Segoe UI", 14, true); g_f40 = mkFont(L"Segoe UI", 40, true); g_f20b = mkFont(L"Segoe UI", 20, true); g_f16b = mkFont(L"Segoe UI", 16, true);
        g_game = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 150, 576, 320, 28, ID_GAME, WS_EX_CLIENTEDGE);
        mkBtn(L"Browse...", 482, 574, 108, 34, ID_BR_GAME);
        g_keys = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 150, 618, 320, 28, ID_KEYS, WS_EX_CLIENTEDGE);
        mkBtn(L"Browse...", 482, 616, 108, 34, ID_BR_KEYS);
        g_where = mk(L"EDIT", g_root.c_str(), WS_BORDER | ES_AUTOHSCROLL, 0, 0, 10, 10, ID_WHERE); ShowWindow(g_where, SW_HIDE);      // the install folder is automatic now; the box only carries it to startInstall
        g_install = mkBtn(L"INSTALL", 150, 214, 304, 82, ID_INSTALL);
        mkBtn(L"PLAY", 150, 214, 304, 82, ID_PLAY); mkBtn(L"UPDATE", 150, 214, 304, 82, ID_UPDATE);
        const int sx[4] = {36, 176, 316, 436}, sw[4] = {134, 134, 114, 114};
        for (int i = 0; i < 4; i++) mkBtn(L"", sx[i], 308, sw[i] + 4, 46, ID_S1 + i);
        g_log = mk(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 24, 392, CW - 48, 128, ID_LOG, WS_EX_CLIENTEDGE);
        SetTimer(h, 1, 45, nullptr);
        g_keepOn = iniGet(L"KeepWorkingFiles") == L"1";
        SetWindowTextW(g_game, iniGet(L"GameFile").c_str());
        ws k = iniGet(L"KeysFile"); if (k.empty() || !exists(k)) k = findKeys(); SetWindowTextW(g_keys, k.c_str());
        ws e = iniGet(L"GameDir");
        if (!gameFolderOk(e)) { e = installDir(); if (!gameFolderOk(e)) { ws old = L"D:\\Work\\NSMBUD\\GAME\\RAW"; e = gameFolderOk(old) ? old : ws(); } if (!e.empty()) iniSet(L"GameDir", e); }
        if (g_mode == 1 && g_pending) { setTitle(L"Update ready", RGB(20, 110, 30)); setStatus(L"The new files for version " + g_pendVer + L" are in place. Press UPDATE to rebuild the game with them (10 to 30 minutes). Your saved games are kept. \"Play anyway\" starts the version you have."); }
        else if (g_mode == 1) setStatus(L"Press PLAY to start the game. Checking GitHub for a newer version...");
        else if (g_canUpdExisting) setStatus(L"The game is already installed here. \"Update install\" rebuilds it with this download and needs no game file or keys. Or choose your game file and prod.keys and press INSTALL to reinstall it.");
        else setStatus(k.empty() ? L"Choose your game file and your prod.keys, then press INSTALL." : L"Choose your game file, then press INSTALL. Your prod.keys was found automatically.");
        applyMode();
        if (g_mode == 1) startUpdateCheck(false);
        return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc); HBITMAP bm = CreateCompatibleBitmap(dc, rc.right, rc.bottom); HGDIOBJ old = SelectObject(mem, bm);
        SelectObject(mem, GetStockObject(DC_BRUSH)); paintAll(mem);
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem); EndPaint(h, &ps); return 0; }
    case WM_DRAWITEM: drawButton((const DRAWITEMSTRUCT*)l); return TRUE;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: {
        if ((HWND)l == g_log) { static HBRUSH nb = CreateSolidBrush(RGB(14, 22, 52)); SetTextColor((HDC)w, RGB(190, 255, 190)); SetBkColor((HDC)w, RGB(14, 22, 52)); return (LRESULT)nb; }
        break; }
    case WM_TIMER:
        if (w == 1) { g_frame++; RECT r = {0, 104, CW, CH}; InvalidateRect(h, &r, FALSE); }
        else if (w == 2) {
            if (--g_closeCount <= 0) { KillTimer(h, 2); PostQuitMessage(0); }
            else setStatus(g_doneMsg + L"This window closes in " + std::to_wstring(g_closeCount) + L" seconds.");
        }
        return 0;
    case WM_COMMAND: {
        ws t; const int id = LOWORD(w); Act a = A_NONE;
        if (id >= ID_S1 && id <= ID_S4) a = g_slot[id - ID_S1];
        switch (id) {
        case ID_BR_GAME: t = getText(g_game); if (browseFile(h, L"Switch game (*.xci)\0*.xci\0All files\0*.*\0", L"Choose your game file", t)) SetWindowTextW(g_game, t.c_str()); break;
        case ID_BR_KEYS: t = getText(g_keys); if (browseFile(h, L"prod.keys\0prod.keys;*.keys\0All files\0*.*\0", L"Choose your prod.keys", t)) SetWindowTextW(g_keys, t.c_str()); break;
        case ID_INSTALL: if (!g_busy) { KillTimer(h, 2); startInstall(false); } break;
        case ID_PLAY: { ws err; if (play(true, err)) PostQuitMessage(0); else setStatus(err); break; }
        case ID_UPDATE: onUpdateClicked(); break;
        }
        switch (a) {
        case A_CLOSE: if (!g_busy) PostQuitMessage(0); break;
        case A_CHECK: if (!g_busy) startUpdateCheck(true); break;
        case A_PLAYANY: { ws err; if (play(true, err)) PostQuitMessage(0); else setStatus(err); break; }
        case A_WHATSNEW: ShellExecuteW(nullptr, L"open", g_updPage.empty() ? GH_PAGE : g_updPage.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case A_REPAIR: if (!g_busy) { g_mode = 0; g_updAvail = false; g_canUpdExisting = false; setTitle(L""); setStatus(L"Repair: choose your game file and your prod.keys again, then press INSTALL. Your saved games are kept."); applyMode(); } break;
        case A_UPDFILE: if (!g_busy) {
            if (g_mode != 1) { setStatus(L"Open the launcher from the game folder (the desktop shortcut) to use an update file."); break; }
            ws zip; if (browseFile(h, L"NSMBUD update (NSMBUD-Update*.zip)\0NSMBUD-Update*.zip;*.zip\0All files\0*.*\0", L"Choose the update file you downloaded", zip)) {
                ws err; g_updating = true; setStatus(L"Unpacking the update file..."); UpdateWindow(h);
                if (!applyUpdateZip(zip, false, err)) { g_updating = false; setStatus(err); } else { setTitle(L""); startInstall(true, true); }
            } } break;
        case A_UPDEXIST: if (!g_busy) { KillTimer(h, 2); startInstall(true); } break;
        default: break;
        }
        return 0; }
    case WM_UPDCHECK: {
        const int res = (int)w; const bool manual = l != 0;
        if (g_pending) { applyMode(); return 0; }      // the files for the update are already in place: that comes first
        if (res == 2) { g_updAvail = true; setTitle(L""); setStatus(g_updAsset.empty() ? L"Version " + g_latest + L" is on the release page, but without an update file: use \"What's new\" to open it and download the full NSMBUD-Setup.zip."
                                                                               : L"Press UPDATE to download the small update file and rebuild the game with it. Your saved games are kept. You can still play the version you have with \"Play anyway\"."); }
        else if (res == 1) { g_updAvail = false; if (manual) setStatus(L"You are up to date (version " + myVer() + L")."); else setStatus(L"Press PLAY to start the game. You are up to date (version " + myVer() + L")."); }
        else { if (manual) setStatus(L"Could not check for updates: " + g_updTag); else setStatus(L"Press PLAY to start the game. (The update check could not reach GitHub, which is fine.)"); }
        applyMode(); return 0; }
    case WM_UPDDL: {
        if (w == 1) {
            ws err; setStatus(L"Unpacking the update..."); UpdateWindow(h); setBusy(false);
            if (!applyUpdateZip(g_dlPath, true, err)) { g_updating = false; setTitle(L""); setStatus(err); }
            else { setTitle(L""); startInstall(true, true); }
        } else {
            g_updating = false; setBusy(false); setTitle(L"");
            ShellExecuteW(nullptr, L"open", g_updPage.empty() ? GH_PAGE : g_updPage.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            setStatus(L"The download did not work (" + g_updTag + L"). The release page was opened: download NSMBUD-Update.zip there, then press \"Update file...\" and choose it.");
        }
        return 0; }
    case WM_LOGTEXT: { ws* t = (ws*)l; int n = GetWindowTextLengthW(g_log); SendMessageW(g_log, EM_SETSEL, n, n); SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)t->c_str()); delete t; return 0; }
    case WM_STAGE: { ws* t = (ws*)l; setStatus(L"Step " + std::to_wstring((int)w + 1) + L" of " + std::to_wstring(g_steps.size()) + L": " + *t + L".  Please keep this window open."); delete t; return 0; }
    case WM_PROGRESS: g_progress = (int)w; InvalidateRect(h, (RECT*)&PROG_RC, FALSE); return 0;
    case WM_INSTALLDONE: {
        setBusy(false); DWORD code = (DWORD)w; const bool upd = g_updating; g_updating = false;
        if (code == 0) {
            if (upd) { { ws pv = pendingVersion(); if (!pv.empty()) { g_instVer = pv; iniSet(L"InstalledVersion", pv); } } DeleteFileW(join(gameRoot(), L"update.txt").c_str()); DeleteFileW(join(gameRoot(), L"update-files.txt").c_str()); g_pending = false; }
            iniSet(L"GameDir", installDir());
            ws made, err;
            const bool inPlace = upd && lower(g_exeDir) == lower(gameRoot());      // an update run from the installed launcher: its new copy is already in place (and "self" may now be the renamed old file)
            if (inPlace) { g_updAvail = false; g_pending = false; g_canUpdExisting = false; g_mode = 1; applyMode(); }      // patch 332: the screen turns into PLAY by itself, whatever happens to the shortcut
            bool copy = inPlace ? true : installLauncherCopy();      // the launcher goes into the game folder first: the desktop shortcut opens that copy
            if (makeShortcut(made, err)) {
                ws gone; bool del = copy && scheduleSetupDelete(gone);
                const ws note = L"The \"NSMBUD\" shortcut on your desktop opens the launcher: press PLAY there. ";
                if (upd) g_doneMsg = ws(g_relaunch.empty() ? L"Updated! " : L"Updated! The launcher restarts with the new version. ") + note + L"Your saved games were kept. " + (del ? L"The setup folder is being removed. " : L"");
                else g_doneMsg = L"Installed! " + note + (del ? L"The setup folder is being removed. " : L"");
                setTitle(upd ? L"All done: updated!" : L"All done!", RGB(20, 110, 30));
                if (inPlace && g_relaunch.empty()) setStatus(L"Updated! Your saved games were kept. Press PLAY to start the game.");      // an update run from the installed launcher stays open (when the launcher itself was replaced it restarts instead)
                else { g_closeCount = 6; SetTimer(h, 2, 1000, nullptr); setStatus(g_doneMsg + L"This window closes in 5 seconds."); } }
            else setStatus((inPlace ? L"Updated, but the desktop shortcut could not be made: " : L"Installed, but the desktop shortcut could not be made: ") + err + (inPlace ? ws(L" Press PLAY to start the game.") : ws()));   // left open so the problem can be read
        }
        else if (code == 3) setStatus(L"This game file is not the version this recompilation was made for. Use the original game (version 1.0.0), without updates.");
        else { ws which = (l >= 1 && (size_t)l <= g_steps.size()) ? L" (step " + std::to_wstring((int)l) + L": " + g_steps[l - 1].title + L")" : ws(); setTitle(L"That did not finish", RGB(170, 30, 30)); setStatus(L"The " + ws(upd ? L"update" : L"install") + L" did not finish" + which + L". The messages in the black box say why, and are saved in logs\\install.log. This window stays open so you can read them; send that file if you ask for help."); }
        return 0; }
    case WM_CLOSE: if (g_busy) { MessageBoxW(h, L"This is still running. Please wait until it finishes.", L"NSMBUD", MB_OK | MB_ICONINFORMATION); return 0; } break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int show) {
    wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
    g_exeDir = parentOf(self); g_dir = g_exeDir;
    if (endsWith(g_exeDir, L"\\build")) g_dir = parentOf(g_exeDir);
    g_ini = join(g_dir, L"launcher.ini"); g_instVer = iniGet(L"InstalledVersion");
    g_root = iniGet(L"InstallDir");
    const bool installedCopy = exists(join(join(g_exeDir, L"bin"), L"nsmbud.exe")) && !iniGet(L"GameDir").empty();   // "Play NSMBUD.exe" inside the game folder
    if (installedCopy && (g_root.empty() || !isDir(g_root))) g_root = parentOf(g_exeDir);
    if (g_root.empty() || !isDir(g_root)) {
        // The download holds a tools folder with the compiler in it: then the default is the folder the download was unzipped INTO, so the game folder (with save and tools inside it)
        // sit beside the unzipped folder and deleting that folder to start over does not touch them. A developer copy keeps everything in its own folder.
        ws par = parentOf(g_exeDir);
        g_root = (exists(join(join(g_exeDir, L"tools"), L"toolchain")) && par.size() > 3 && isDir(par)) ? par : g_dir;
        if (g_root == par) { ws up = setupOuter(); if (!up.empty()) g_root = parentOf(up); }      // patch 288: the outer folder goes too, so the game is made beside it
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_STANDARD_CLASSES}; InitCommonControlsEx(&ic);
    std::wstring cl = GetCommandLineW();
    if (lower(cl).find(L"--play") != ws::npos) {      // patch 324: only when asked for; the shortcut now opens the launcher window (press PLAY)
        ws err; if (!play(true, err)) MessageBoxW(nullptr, err.c_str(), L"NSMBUD", MB_OK | MB_ICONINFORMATION);
        else return 0;
        // fall through to the window so the problem can be fixed
    }
    g_mode = (installedCopy && lower(cl).find(L"--setup") == ws::npos) ? 1 : 0;
    if (installedCopy) DeleteFileW((ws(self) + L".old").c_str());      // the program an update replaced
    if (g_mode == 1) { healShortcut(); g_pendVer = pendingVersion(); g_pending = !g_pendVer.empty(); }
    else g_canUpdExisting = exists(join(join(g_exeDir, L"tools"), L"toolchain")) && exists(join(binDir(), L"nsmbud.exe")) && gameFolderOk(installDir());
    WNDCLASSW wc = {}; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"NsmbudLauncher"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    ws ico = findIcon();
    if (!ico.empty()) { wc.hIcon = (HICON)LoadImageW(nullptr, ico.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE); }
    RegisterClassW(&wc);
    RECT r = {0, 0, CW, CH}; AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, FALSE);
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"NSMBUD", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!ico.empty()) { HICON i = (HICON)LoadImageW(nullptr, ico.c_str(), IMAGE_ICON, 32, 32, LR_LOADFROMFILE); if (i) SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)i); }
    ShowWindow(h, show); UpdateWindow(h);
    MSG msg; while (GetMessageW(&msg, nullptr, 0, 0) > 0) { if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); } }
    if (!g_relaunch.empty()) ShellExecuteW(nullptr, L"open", g_relaunch.c_str(), nullptr, gameRoot().c_str(), SW_SHOWNORMAL);      // the new launcher after an update
    return 0;
}
