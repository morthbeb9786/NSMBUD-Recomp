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

enum { ID_GAME = 100, ID_KEYS, ID_WHERE, ID_BR_GAME, ID_BR_KEYS, ID_INSTALL, ID_BR_WHERE, ID_SAVE, ID_PLAY, ID_CLOSE, ID_STATUS, ID_LOG, ID_KEEP };
enum { WM_LOGTEXT = WM_APP + 1, WM_INSTALLDONE };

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
    if (!gexe.empty() && !dir.empty()) {   // straight to the game: the launcher is not needed any more
        ws args = L"--game-dir \"" + dir + L"\" --save-dir \"" + saveDir() + L"\" --log \"" + join(join(gameRoot(), L"logs"), L"run-latest.log") + L"\"";
        sl->SetPath(gexe.c_str()); sl->SetArguments(args.c_str());
    } else { sl->SetPath(self); sl->SetArguments(L"--play"); }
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
static void setBusy(bool b) { g_busy = b; for (HWND x : {g_install, g_where}) EnableWindow(x, !b); InvalidateRect(g_wnd, nullptr, FALSE); }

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
static void startInstall() {
    ws game = getText(g_game), keys = getText(g_keys);
    if (game.empty() || !exists(game)) { setStatus(L"Choose your game file (the .xci) first."); return; }
    if (!endsWith(game, L".xci")) { setStatus(L"The game file should end in .xci."); return; }
    if (keys.empty() || !exists(keys)) { setStatus(L"Choose your prod.keys file first."); return; }
    ws root = getText(g_where); while (!root.empty() && (root.back() == L'\\' || root.back() == L'/' || root.back() == L' ')) root.pop_back();
    if (root.size() < 3 || root[1] != L':') { setStatus(L"Choose the folder to install into (for example D:\\Games\\NSMBUD)."); return; }
    g_root = root;      // from here on every folder (game, save, tools) is worked out from the chosen root
    ws prep = findPrepare(), an = findTool(L"analyze.exe"), lf = findTool(L"lift.exe"), mk = findTool(L"mkbuild.exe"), nj = findTool(L"ninja.exe"), cxx = findCxx(), src = findSource();
    bool full = !prep.empty() && !an.empty() && !lf.empty() && !mk.empty() && !nj.empty() && !cxx.empty() && !src.empty();
    bool legacy = !full && !prep.empty() && !findGameExe().empty();   // a developer copy with the game already built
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
    if (MessageBoxW(g_wnd, msg.c_str(), L"Install", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) { setStatus(L"Install cancelled."); return; }
    iniSet(L"GameFile", game); iniSet(L"KeysFile", keys); iniSet(L"InstallDir", g_root);
    bool keep = g_keepOn; iniSet(L"KeepWorkingFiles", keep ? L"1" : L"0"); g_cleanWork = !keep;
    g_steps.clear(); g_safeMkCmd.clear(); g_cxxPath.clear(); g_env.clear(); g_expectExe.clear(); g_workDir = join(gameRoot(), L"work");
    SHCreateDirectoryExW(nullptr, saveDir().c_str(), nullptr); SHCreateDirectoryExW(nullptr, gameRoot().c_str(), nullptr);
    ws hact = rt(findHactool());
    ws pcmd = qs(prep) + L" --xci " + qs(game) + L" --keys " + qs(keys) + L" --out " + qs(installDir()); if (keep) pcmd += L" --keep-nca"; if (!hact.empty()) pcmd += L" --hactool " + qs(hact);
    if (full) {
        ws analysis = join(g_workDir, L"analysis"), out = join(g_workDir, L"out"), bld = join(g_workDir, L"build"), nso = join(join(installDir(), L"exefs"), L"main");
        g_cxxPath = cxx; g_expectExe = join(binDir(), L"nsmbud.exe"); makeEnv(cxx); SHCreateDirectoryExW(nullptr, binDir().c_str(), nullptr);
        g_steps.push_back({L"Unpacking your game file", pcmd, 0, 18, false});
        g_steps.push_back({L"Analysing the game", qs(an) + L" --nso " + qs(nso) + L" --out " + qs(analysis), 18, 22, false});
        g_steps.push_back({L"Translating the game for your PC", qs(lf) + L" --dir " + qs(analysis) + L" --out " + qs(out), 22, 28, false});
        g_safeMkCmd = qs(mk) + L" --root " + qs(g_workDir) + L" --gen " + qs(out) + L" --runtime " + qs(join(src, L"runtime")) + L" --include " + qs(join(join(src, L"third_party"), L"vulkan")) +
                      L" --build " + qs(bld) + L" --cxx " + qs(cxx) + L" --exe " + qs(join(binDir(), L"nsmbud.exe")) + L" --safe-gpu";
        g_steps.push_back({L"Getting ready to build", qs(mk) + L" --root " + qs(g_workDir) + L" --gen " + qs(out) + L" --runtime " + qs(join(src, L"runtime")) + L" --include " + qs(join(join(src, L"third_party"), L"vulkan")) +
                           L" --build " + qs(bld) + L" --cxx " + qs(cxx) + L" --exe " + qs(join(binDir(), L"nsmbud.exe")), 28, 29, false});
        g_steps.push_back({L"Building the game (the longest step)", qs(nj) + L" -C " + qs(bld) + L" -j " + std::to_wstring(buildJobs()), 29, 98, true});
    } else {
        ws err; if (!copyRuntime(err)) { setStatus(err); return; }
        g_steps.push_back({L"Unpacking your game file", pcmd, 0, 100, false});
    }
    g_progress = 0; InvalidateRect(g_wnd, nullptr, FALSE);
    SetWindowTextW(g_log, L""); setStatus(L"Installing... please keep this window open."); setBusy(true);
    HANDLE t = CreateThread(nullptr, 0, installThread, nullptr, 0, nullptr); if (t) CloseHandle(t); else { setBusy(false); setStatus(L"The install could not be started."); }
}

// ---------------------------------------------------------------- look and feel (all drawn here, no outside art)
static const COLORREF C_RED = RGB(208, 43, 43), C_DKRED = RGB(120, 20, 20), C_YEL = RGB(255, 201, 28), C_DKYEL = RGB(176, 120, 0),
                      C_BLUE = RGB(47, 111, 208), C_GRASS = RGB(59, 167, 53), C_GRASS2 = RGB(30, 110, 30),
                      C_BRICK = RGB(200, 76, 12), C_MORTAR = RGB(110, 40, 6), C_INK = RGB(40, 24, 8);
static const int CW = 600, CH = 680, HEAD_H = 140, GROUND_Y = 608;
static const wchar_t* const LAUNCHER_VERSION = L"Version: 0.6.2";   // shown bottom-left; bump when a release changes
static HFONT g_bold, g_big, g_title, g_small;
static const int KEEP_TEXT_X = 50;
static const RECT KEEP_RC = {20, 318, 560, 342};   // the "Keep ..." label and the "Not required" note start at the same x
static int g_frame = 0;
static int g_closeCount = 0;
static ws g_statusText;
static RECT g_statusRc = {16, 536, CW - 16, 590};
static const RECT PROG_RC = {20, 430, CW - 20, 450};

static void setStatus(const ws& s) { g_statusText = s; if (g_wnd) InvalidateRect(g_wnd, &g_statusRc, FALSE); }

static void textShadow(HDC dc, const ws& t, RECT r, UINT fl, COLORREF col, HFONT f) {
    SelectObject(dc, f); SetBkMode(dc, TRANSPARENT);
    RECT s = r; OffsetRect(&s, 1, 1); SetTextColor(dc, RGB(20, 30, 70)); DrawTextW(dc, t.c_str(), -1, &s, fl);
    SetTextColor(dc, col); DrawTextW(dc, t.c_str(), -1, &r, fl);
}
static void roundBox(HDC dc, RECT r, COLORREF fill, COLORREF border, int rad, int bw = 2) {
    HBRUSH b = CreateSolidBrush(fill); HPEN p = CreatePen(PS_SOLID, bw, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p); RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b); DeleteObject(p);
}
static void coin(HDC dc, int cx, int cy, int r, double phase) {
    int hw = (int)(r * fabs(cos(phase))); if (hw < 3) hw = 3;
    HBRUSH b = CreateSolidBrush(C_YEL); HPEN p = CreatePen(PS_SOLID, 2, C_DKYEL);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p); Ellipse(dc, cx - hw, cy - r, cx + hw, cy + r);
    if (hw > 8) { HPEN p2 = CreatePen(PS_SOLID, 2, C_DKYEL); SelectObject(dc, p2); MoveToEx(dc, cx, cy - r / 2, nullptr); LineTo(dc, cx, cy + r / 2); SelectObject(dc, p); DeleteObject(p2); }
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b); DeleteObject(p);
}
static void cloud(HDC dc, int x, int y) {
    HBRUSH b = CreateSolidBrush(RGB(255, 255, 255)); HPEN p = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    Ellipse(dc, x, y + 10, x + 40, y + 36); Ellipse(dc, x + 22, y, x + 66, y + 34); Ellipse(dc, x + 48, y + 12, x + 90, y + 36);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b); DeleteObject(p);
}

// A little original runner (not a Nintendo character) runs along the floor, bumps a block, a coin pops out, he runs off the screen and it loops.
static void blob(HDC dc, COLORREF fill, COLORREF edge, int l, int t, int r, int b) {
    HBRUSH br = CreateSolidBrush(fill); HPEN pn = CreatePen(PS_SOLID, 2, edge); HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pn);
    Ellipse(dc, l, t, r, b); SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(br); DeleteObject(pn);
}
static void drawScene(HDC dc) {
    const int floorY = HEAD_H - 10, bx = 520, bw = 30, bh = 28, blockBottom = floorY - 52, period = CW + 100;
    int cx = (g_frame * 4) % period - 50;                 // runner position, loops
    int jumpStart = bx - 16, jumpLen = 60;
    double yoff = 0; if (cx > jumpStart && cx < jumpStart + jumpLen) yoff = 24.0 * sin(3.14159265 * (cx - jumpStart) / jumpLen);
    // the block, bumped up a little when he hits it
    double p = (cx - (bx + 14)) / 90.0;                    // 0..1 while the coin is out
    int bump = (p > 0 && p < 0.2) ? (int)(5 * sin(3.14159265 * p / 0.2)) : 0;
    RECT blk = {bx, blockBottom - bh - bump, bx + bw, blockBottom - bump};
    roundBox(dc, blk, C_YEL, C_DKYEL, 8, 3);
    for (int dx : {6, 22}) for (int dy : {6, 20}) { HBRUSH b = CreateSolidBrush(C_DKYEL); RECT d = {blk.left + dx - 2, blk.top + dy - 2, blk.left + dx + 2, blk.top + dy + 2}; FillRect(dc, &d, b); DeleteObject(b); }
    // the coin
    if (p > 0 && p < 1) coin(dc, bx + bw / 2, blockBottom - bh - 12 - (int)(27 * sin(3.14159265 * p)), 9, g_frame * 0.7);
    // the runner
    int fy = floorY - (int)yoff; bool air = yoff > 0.5; int step = air ? 0 : ((g_frame / 2) % 2 ? 5 : -5);
    // scarf tail flaps behind
    { POINT t[3] = {{cx - 9, fy - 14}, {cx - 24, fy - 15 + (g_frame % 4 < 2 ? 4 : -2)}, {cx - 9, fy - 9}}; HBRUSH b = CreateSolidBrush(C_YEL); HPEN pn = CreatePen(PS_SOLID, 1, C_DKYEL); HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pn); Polygon(dc, t, 3); SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b); DeleteObject(pn); }
    blob(dc, RGB(70, 50, 40), RGB(30, 20, 15), cx - 10 + step, fy - 7, cx + 1 + step, fy);     // feet
    blob(dc, RGB(70, 50, 40), RGB(30, 20, 15), cx - 1 - step, fy - 7, cx + 11 - step, fy);
    blob(dc, RGB(120, 80, 200), RGB(50, 30, 100), cx - 12, fy - 32, cx + 12, fy - 5);           // body
    { HBRUSH b = CreateSolidBrush(C_YEL); RECT sc = {cx - 10, fy - 15, cx + 10, fy - 10}; FillRect(dc, &sc, b); DeleteObject(b); }
    blob(dc, RGB(255, 255, 255), RGB(30, 30, 60), cx - 6, fy - 27, cx + 3, fy - 16);            // eyes
    blob(dc, RGB(255, 255, 255), RGB(30, 30, 60), cx + 2, fy - 27, cx + 11, fy - 16);
    blob(dc, RGB(20, 20, 40), RGB(20, 20, 40), cx + 0, fy - 24, cx + 4, fy - 19);
    blob(dc, RGB(20, 20, 40), RGB(20, 20, 40), cx + 7, fy - 24, cx + 11, fy - 19);
}

static void drawKeep(HDC dc);
static void drawProgress(HDC dc) {      // a brick-coloured track that fills with gold
    RECT r = PROG_RC; roundBox(dc, r, C_MORTAR, C_INK, 10, 2);
    int w = (r.right - r.left - 8) * (g_progress < 0 ? 0 : g_progress > 100 ? 100 : g_progress) / 100;
    if (w > 6) { RECT f = {r.left + 4, r.top + 4, r.left + 4 + w, r.bottom - 4}; roundBox(dc, f, C_YEL, C_DKYEL, 6, 1);
        HPEN p = CreatePen(PS_SOLID, 1, C_DKYEL); HGDIOBJ op = SelectObject(dc, p); for (int x = f.left + 18; x < f.right - 4; x += 18) { MoveToEx(dc, x, f.top + 2, nullptr); LineTo(dc, x, f.bottom - 2); } SelectObject(dc, op); DeleteObject(p); }
    ws t = std::to_wstring(g_progress < 0 ? 0 : g_progress > 100 ? 100 : g_progress) + L"%"; RECT tr = r; SelectObject(dc, g_small); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
    DrawTextW(dc, t.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}
static void paintAll(HDC dc) {
    // sky
    for (int y = HEAD_H; y < GROUND_Y; y++) {
        double t = double(y - HEAD_H) / (GROUND_Y - HEAD_H);
        HBRUSH b = CreateSolidBrush(RGB(int(92 + 110 * t), int(148 + 80 * t), int(252 - 0 * t)));
        RECT r = {0, y, CW, y + 1}; FillRect(dc, &r, b); DeleteObject(b);
    }
    cloud(dc, 410, 300); cloud(dc, 30, 440); cloud(dc, 470, 470);
    // hills behind the ground
    { HBRUSH b = CreateSolidBrush(RGB(70, 190, 70)); HPEN p = CreatePen(PS_SOLID, 2, C_GRASS2); HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
      Ellipse(dc, -60, GROUND_Y - 60, 200, GROUND_Y + 80); Ellipse(dc, 380, GROUND_Y - 40, 680, GROUND_Y + 80);
      SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b); DeleteObject(p); }
    // ground: grass strip + bricks
    { RECT g = {0, GROUND_Y, CW, GROUND_Y + 10}; HBRUSH b = CreateSolidBrush(C_GRASS); FillRect(dc, &g, b); DeleteObject(b);
      RECT g2 = {0, GROUND_Y + 10, CW, GROUND_Y + 13}; b = CreateSolidBrush(C_GRASS2); FillRect(dc, &g2, b); DeleteObject(b);
      RECT bk = {0, GROUND_Y + 13, CW, CH}; b = CreateSolidBrush(C_BRICK); FillRect(dc, &bk, b); DeleteObject(b);
      HPEN p = CreatePen(PS_SOLID, 2, C_MORTAR); HGDIOBJ op = SelectObject(dc, p);
      int row = 0; for (int y = GROUND_Y + 13; y < CH; y += 20, row++) {
          MoveToEx(dc, 0, y, nullptr); LineTo(dc, CW, y);
          for (int x = (row % 2) ? 22 : 0; x < CW; x += 44) { MoveToEx(dc, x, y, nullptr); LineTo(dc, x, y + 20); } }
      SelectObject(dc, op); DeleteObject(p); }
    // header band
    { RECT h = {0, 0, CW, HEAD_H}; HBRUSH b = CreateSolidBrush(C_RED); FillRect(dc, &h, b); DeleteObject(b);
      RECT l = {0, HEAD_H - 6, CW, HEAD_H}; b = CreateSolidBrush(C_DKRED); FillRect(dc, &l, b); DeleteObject(b);
      RECT l2 = {0, HEAD_H - 10, CW, HEAD_H - 6}; b = CreateSolidBrush(C_YEL); FillRect(dc, &l2, b); DeleteObject(b); }
    RECT t1 = {20, 12, 475, 56}; textShadow(dc, L"NSMBUD", t1, DT_LEFT | DT_VCENTER | DT_SINGLELINE, RGB(255, 255, 255), g_title);
    RECT t2 = {20, 52, 470, 84}; textShadow(dc, L"RECOMP  \u2022  PC install", t2, DT_LEFT | DT_VCENTER | DT_SINGLELINE, C_YEL, g_big);
    drawScene(dc);
    // labels
    auto label = [&](int y, const wchar_t* s) { RECT r = {20, y, CW - 20, y + 20}; SelectObject(dc, g_small); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(0, 0, 0)); DrawTextW(dc, s, -1, &r, DT_LEFT | DT_SINGLELINE); };
    label(150, L"Game file (.xci)"); label(208, L"Keys file (prod.keys)");
    label(266, L"Install into this folder (default: where you unzipped the launcher)");
    RECT note = {KEEP_TEXT_X, 344, CW - 20, 362}; SelectObject(dc, g_small); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(0, 0, 0));
    DrawTextW(dc, L"Not required. Only useful if you ever need to rebuild the game later (it keeps about 2.7 GB).", -1, &note, DT_LEFT | DT_SINGLELINE);
    drawKeep(dc); drawProgress(dc);
    { RECT vr = {14, CH - 34, 300, CH - 10}; textShadow(dc, LAUNCHER_VERSION, vr, DT_LEFT | DT_VCENTER | DT_SINGLELINE, RGB(255, 255, 255), g_small); }   // bottom-left, on the bricks
    // status panel
    roundBox(dc, g_statusRc, RGB(255, 255, 255), C_INK, 14, 3);
    RECT sr = g_statusRc; InflateRect(&sr, -12, -6); SelectObject(dc, g_small); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, C_INK);
    DrawTextW(dc, g_statusText.c_str(), -1, &sr, DT_LEFT | DT_VCENTER | DT_WORDBREAK);
}

static void drawKeep(HDC dc) {   // a little white square; a green tick appears inside when it is ticked
    RECT bx = {KEEP_RC.left, KEEP_RC.top + 2, KEEP_RC.left + 20, KEEP_RC.top + 22};
    roundBox(dc, bx, g_busy ? RGB(200, 200, 200) : RGB(255, 255, 255), g_busy ? RGB(120, 120, 120) : C_INK, 6, 2);
    if (g_keepOn) { HPEN p = CreatePen(PS_SOLID, 3, g_busy ? RGB(120, 120, 120) : C_GRASS2); HGDIOBJ op = SelectObject(dc, p);
        MoveToEx(dc, bx.left + 4, bx.top + 10, nullptr); LineTo(dc, bx.left + 8, bx.top + 14); LineTo(dc, bx.left + 16, bx.top + 5); SelectObject(dc, op); DeleteObject(p); }
    RECT tr = {KEEP_TEXT_X, KEEP_RC.top, KEEP_RC.right, KEEP_RC.bottom};
    SelectObject(dc, g_small); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, g_busy ? RGB(90, 90, 90) : RGB(0, 0, 0));
    DrawTextW(dc, L"Keep the working files after installing", -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

static void drawButton(const DRAWITEMSTRUCT* d) {
    HDC dc = d->hDC; RECT r = d->rcItem; int id = (int)d->CtlID;
    bool dis = (d->itemState & ODS_DISABLED) != 0, down = (d->itemState & ODS_SELECTED) != 0;
    ws t = getText(d->hwndItem);
    COLORREF fill = C_YEL, edge = C_DKYEL, ink = C_INK; HFONT f = g_bold;
    if (id == ID_INSTALL) { fill = C_RED; edge = C_DKRED; ink = RGB(255, 255, 255); f = g_big; }
    else if (id == ID_CLOSE) { fill = C_BLUE; edge = RGB(20, 50, 120); ink = RGB(255, 255, 255); }
    if (dis) { fill = RGB(170, 170, 170); edge = RGB(110, 110, 110); ink = RGB(90, 90, 90); }
    if (down) OffsetRect(&r, 0, 2);
    RECT shadow = r; OffsetRect(&shadow, 0, 3); if (!down) roundBox(dc, shadow, RGB(70, 40, 10), RGB(70, 40, 10), 14, 1);
    roundBox(dc, r, fill, edge, 14, 3);
    if (!dis && id == ID_INSTALL) { HPEN p = CreatePen(PS_SOLID, 2, C_YEL); HGDIOBJ op = SelectObject(dc, p), ob = SelectObject(dc, GetStockObject(NULL_BRUSH)); RECT in = r; InflateRect(&in, -4, -4); RoundRect(dc, in.left, in.top, in.right, in.bottom, 10, 10); SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(p); }
    SelectObject(dc, f); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, ink); DrawTextW(dc, t.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

static HWND mk(const wchar_t* cls, const wchar_t* txt, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, g_wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE); return c;
}
static HFONT mkFont(const wchar_t* face, int px, bool bold) { return CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, face); }

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        g_wnd = h;
        g_font = mkFont(L"Segoe UI", 15, false); g_bold = mkFont(L"Segoe UI", 15, true); g_big = mkFont(L"Segoe UI", 20, true);
        g_title = mkFont(L"Arial Black", 27, true); g_small = mkFont(L"Segoe UI", 13, false);
        int x = 20, ew = 440, bw = 110;
        g_game = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, x, 172, ew, 26, ID_GAME, WS_EX_CLIENTEDGE);
        mk(L"BUTTON", L"Browse...", BS_OWNERDRAW | WS_TABSTOP, x + ew + 10, 170, bw, 30, ID_BR_GAME);
        g_keys = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, x, 230, ew, 26, ID_KEYS, WS_EX_CLIENTEDGE);
        mk(L"BUTTON", L"Browse...", BS_OWNERDRAW | WS_TABSTOP, x + ew + 10, 228, bw, 30, ID_BR_KEYS);
        g_where = mk(L"EDIT", g_root.c_str(), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, x, 288, ew, 26, ID_WHERE, WS_EX_CLIENTEDGE);
        mk(L"BUTTON", L"Browse...", BS_OWNERDRAW | WS_TABSTOP, x + ew + 10, 286, bw, 30, ID_BR_WHERE);
        g_install = mk(L"BUTTON", L"Install", BS_OWNERDRAW | WS_TABSTOP, x, 372, 200, 50, ID_INSTALL);
        mk(L"BUTTON", L"Close", BS_OWNERDRAW | WS_TABSTOP, CW - 20 - 130, 372, 130, 50, ID_CLOSE);
        g_log = mk(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, x, 456, CW - 40, 72, ID_LOG, WS_EX_CLIENTEDGE);
        SetTimer(h, 1, 40, nullptr);
        g_keepOn = iniGet(L"KeepWorkingFiles") == L"1";
        SetWindowTextW(g_game, iniGet(L"GameFile").c_str());
        ws k = iniGet(L"KeysFile"); if (k.empty() || !exists(k)) k = findKeys(); SetWindowTextW(g_keys, k.c_str());
        ws e = iniGet(L"GameDir");
        if (!gameFolderOk(e)) { e = installDir(); if (!gameFolderOk(e)) { ws old = L"D:\\Work\\NSMBUD\\GAME\\RAW"; e = gameFolderOk(old) ? old : ws(); } if (!e.empty()) iniSet(L"GameDir", e); }
        if (gameFolderOk(e)) setStatus(L"The game is already installed. Use the desktop shortcut to play. Press Install again to reinstall or repair it.");
        else setStatus(k.empty() ? L"Choose your game file and your prod.keys, then press Install." : L"Choose your game file, then press Install. Your prod.keys was found automatically.");
        return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc); HBITMAP bm = CreateCompatibleBitmap(dc, rc.right, rc.bottom); HGDIOBJ old = SelectObject(mem, bm);
        paintAll(mem);
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem); EndPaint(h, &ps); return 0; }
    case WM_LBUTTONDOWN: { POINT pt = {(short)LOWORD(l), (short)HIWORD(l)}; if (!g_busy && PtInRect(&KEEP_RC, pt)) { g_keepOn = !g_keepOn; InvalidateRect(h, &KEEP_RC, FALSE); } return 0; }
    case WM_SETCURSOR: { POINT pt; GetCursorPos(&pt); ScreenToClient(h, &pt); if (LOWORD(l) == HTCLIENT && !g_busy && PtInRect(&KEEP_RC, pt)) { SetCursor(LoadCursor(nullptr, IDC_HAND)); return TRUE; } break; }
    case WM_DRAWITEM: drawButton((const DRAWITEMSTRUCT*)l); return TRUE;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: {
        if ((HWND)l == g_log) { static HBRUSH nb = CreateSolidBrush(RGB(14, 22, 52)); SetTextColor((HDC)w, RGB(190, 255, 190)); SetBkColor((HDC)w, RGB(14, 22, 52)); return (LRESULT)nb; }
        break; }
    case WM_TIMER:
        if (w == 1) { g_frame++; RECT r = {0, 0, CW, HEAD_H}; InvalidateRect(h, &r, FALSE); }
        else if (w == 2) {
            if (--g_closeCount <= 0) { KillTimer(h, 2); PostQuitMessage(0); }
            else setStatus(L"Installed! A shortcut called \"NSMBUD\" is on your desktop. Use it to play. This window closes in " + std::to_wstring(g_closeCount) + L" seconds.");
        }
        return 0;
    case WM_COMMAND: {
        ws t;
        switch (LOWORD(w)) {
        case ID_BR_GAME: t = getText(g_game); if (browseFile(h, L"Switch game (*.xci)\0*.xci\0All files\0*.*\0", L"Choose your game file", t)) SetWindowTextW(g_game, t.c_str()); break;
        case ID_BR_KEYS: t = getText(g_keys); if (browseFile(h, L"prod.keys\0prod.keys;*.keys\0All files\0*.*\0", L"Choose your prod.keys", t)) SetWindowTextW(g_keys, t.c_str()); break;
        case ID_BR_WHERE: if (!g_busy) { t = getText(g_where); if (browseFolder(h, L"Choose the folder to install the game into", t)) SetWindowTextW(g_where, t.c_str()); } break;
        case ID_INSTALL: if (!g_busy) { KillTimer(h, 2); startInstall(); } break;
        case ID_CLOSE: if (!g_busy) PostQuitMessage(0); break;
        }
        return 0; }
    case WM_LOGTEXT: { ws* t = (ws*)l; int n = GetWindowTextLengthW(g_log); SendMessageW(g_log, EM_SETSEL, n, n); SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)t->c_str()); delete t; return 0; }
    case WM_STAGE: { ws* t = (ws*)l; setStatus(L"Step " + std::to_wstring((int)w + 1) + L" of " + std::to_wstring(g_steps.size()) + L": " + *t + L".  Please keep this window open."); delete t; return 0; }
    case WM_PROGRESS: g_progress = (int)w; InvalidateRect(h, (RECT*)&PROG_RC, FALSE); return 0;
    case WM_INSTALLDONE: {
        setBusy(false); DWORD code = (DWORD)w;
        if (code == 0) {
            iniSet(L"GameDir", installDir());
            ws made, err;
            if (makeShortcut(made, err)) {
                bool copy = installLauncherCopy(); ws gone; bool del = copy && scheduleSetupDelete(gone);
                g_closeCount = 6; SetTimer(h, 2, 1000, nullptr);
                setStatus(L"Installed! A shortcut called \"NSMBUD\" is on your desktop. Use it to play. " + (del ? L"The setup folder is being removed. " : ws()) + L"This window closes in 5 seconds."); }
            else setStatus(L"Installed, but the desktop shortcut could not be made: " + err);   // left open so the problem can be read
        }
        else if (code == 3) setStatus(L"This game file is not the version this recompilation was made for. Use the original game (version 1.0.0), without updates.");
        else { ws which = (l >= 1 && (size_t)l <= g_steps.size()) ? L" (step " + std::to_wstring((int)l) + L": " + g_steps[l - 1].title + L")" : ws(); setStatus(L"The install did not finish" + which + L". The messages in the black box say why, and are saved in logs\\install.log. This window stays open so you can read them."); }
        return 0; }
    case WM_CLOSE: if (g_busy) { MessageBoxW(h, L"The install is still running. Please wait until it finishes.", L"Install", MB_OK | MB_ICONINFORMATION); return 0; } break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int show) {
    wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
    g_exeDir = parentOf(self); g_dir = g_exeDir;
    if (endsWith(g_exeDir, L"\\build")) g_dir = parentOf(g_exeDir);
    g_ini = join(g_dir, L"launcher.ini");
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
    if (lower(cl).find(L"--play") != ws::npos || (installedCopy && lower(cl).find(L"--setup") == ws::npos && !(GetAsyncKeyState(VK_SHIFT) & 0x8000))) {
        ws err; if (!play(true, err)) MessageBoxW(nullptr, err.c_str(), L"NSMBUD", MB_OK | MB_ICONINFORMATION);
        else return 0;
        // fall through to the setup window so the problem can be fixed
    }
    WNDCLASSW wc = {}; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"NsmbudLauncher"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    ws ico = findIcon();
    if (!ico.empty()) { wc.hIcon = (HICON)LoadImageW(nullptr, ico.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE); }
    RegisterClassW(&wc);
    RECT r = {0, 0, CW, CH}; AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, FALSE);
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"NSMBUD - install", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!ico.empty()) { HICON i = (HICON)LoadImageW(nullptr, ico.c_str(), IMAGE_ICON, 32, 32, LR_LOADFROMFILE); if (i) SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)i); }
    ShowWindow(h, show); UpdateWindow(h);
    MSG msg; while (GetMessageW(&msg, nullptr, 0, 0) > 0) { if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); } }
    return 0;
}
