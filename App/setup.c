/* Limbus Private Server - the Windows installer (LimbusPrivateServer-Setup.exe).
 *
 * One window: Project Sun's emblem turning on the left (a ring round it fills as the install goes),
 * and on the right what this is and does, where to install (your own user folder, no administrator),
 * whether to turn every skin on and to put a shortcut on the desktop, Install. Install downloads the
 * newest release from GitHub - the app (github.com/paladiga484/myosotis-server: the server, the
 * client patch and the menu, with limbus-skins on its own Python) and limbus-skins itself
 * (github.com/paladiga484/limbus-skins) when that is newer than the one the app carries - each
 * checked against its release's SHA256SUMS before anything is written. A folder that already holds
 * the app is updated in place: the player's save, keys and friend settings stay. Then the skins are
 * built from the player's own game, and there is a Start-menu entry, a desktop shortcut and an entry
 * in Windows' "Installed apps", whose Uninstall runs Uninstall.exe (a copy of this program) from the
 * install folder.
 *
 *   (no arguments)       the window; over an earlier install it offers Update instead of Install
 *   --update <folder> [--parent <pid>]   the menu's Update: the window, updating the install there by
 *                        itself once that process has closed, then opening the app again
 *   --silent <folder>    install or update there without a window, a fresh install with every skin
 *                        on (the package tests)
 *   --uninstall          (Uninstall.exe) ask, then remove the app; the save stays unless you say
 *
 * Nothing but https://github.com is asked; LIMBUS_GITHUB=http://127.0.0.1:<port> points the
 * downloads at a stand-in (the tests).
 *
 * Build (any OS):  zig build-lib unzip.zig -target x86_64-windows-gnu -O ReleaseSafe -fcompiler-rt
 *                  zig rc /fo setup.res setup.rc
 *                  zig cc -target x86_64-windows-gnu -O2 -municode -Wl,--subsystem,windows setup.c
 *                      setup.res unzip.lib -lshell32 -ladvapi32 -luser32 -lgdi32 -lcomctl32 -lole32
 *                      -luuid -lbcrypt -lwinhttp -o LimbusPrivateServer-Setup.exe
 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define COBJMACROS
#include <windows.h>
#include <math.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <commctrl.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "version.h"

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

int lps_unzip(const char *zip_path, const char *dest_path, void (*progress)(uint64_t, uint64_t));
const char *lps_unzip_error(void);

#define WIDEN2(s) L##s
#define WIDEN(s) WIDEN2(s)
static const wchar_t *TITLE = L"Limbus Private Server Setup";
static const wchar_t *APP = L"Limbus Private Server";
static const wchar_t *APP_EXE = L"Limbus Private Server.exe";
static const wchar_t *RELEASE = WIDEN(RELEASE_STR);
static const wchar_t *UNINSTALL_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LimbusPrivateServer";
static const wchar_t *APP_MUTEX = L"Local\\LimbusPrivateServerApp";
static const wchar_t *OWNER = L"paladiga484";
#define MAX_DOWNLOAD (1ULL << 30)

enum { ID_DIR = 100, ID_BROWSE, ID_SKINS, ID_DESKTOP, ID_INSTALL, ID_CLOSE, ID_BAR, ID_STATUS };
enum { WM_PROGRESS = WM_APP + 1, WM_DONE };

static HWND win, bar, status_label, dir_edit, install_btn, close_btn, browse_btn, skins_box, desktop_box;
static HFONT ui_font, title_font;

/* The look: the sun panel's warm near-black, cream text, one amber accent. */
#define C_SIDE RGB(24, 21, 19)
#define C_FIELD RGB(35, 31, 28)
#define C_LINE RGB(70, 61, 52)
#define C_TEXT RGB(232, 218, 190)
#define C_DIM RGB(150, 139, 118)
#define C_ACCENT RGB(222, 170, 86)
#define C_ACCENT_DOWN RGB(184, 138, 66)
static HBRUSH side_brush, field_brush;
static HWND title_label, skins_text, desktop_text;
enum { ID_SKINS_TEXT = 300, ID_DESKTOP_TEXT };
static wchar_t self_path[MAX_PATH];
static int silent, finished, updating, auto_update, busy;
static DWORD parent_pid;                /* --parent: the app, which closes before the update starts */
static wchar_t target[MAX_PATH];        /* the install folder, no trailing backslash */
static int want_skins, want_desktop;
static wchar_t done_text[1024];
static wchar_t github[128] = L"https://github.com";
static wchar_t installed[64];           /* the release just installed, from its server\Config.json */
static HINTERNET net;
static volatile LONG stoppable, stop_asked;   /* Cancel works while downloading, not after */

/* ---------------------------------------------------------------- small helpers */

static int file_exists(const wchar_t *p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int dir_exists(const wchar_t *p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void message(const wchar_t *text, UINT icon)
{
    if (!silent)
        MessageBoxW(win, text, TITLE, MB_OK | icon | MB_SETFOREGROUND);
}

/* UTF-8 of a wide string, in a static buffer (one at a time). */
static const char *utf8(const wchar_t *w)
{
    static char buf[MAX_PATH * 4];
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf, NULL, NULL) <= 0)
        buf[0] = 0;
    return buf;
}

/* Every folder on the way to path. */
static int make_dirs(const wchar_t *path)
{
    wchar_t p[MAX_PATH];
    if (wcslen(path) >= MAX_PATH)
        return 0;
    wcscpy(p, path);
    for (wchar_t *s = p + 3; *s; s++)
        if (*s == L'\\') {
            *s = 0;
            CreateDirectoryW(p, NULL);
            *s = L'\\';
        }
    return CreateDirectoryW(p, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

static void remove_tree(const wchar_t *dir)
{
    wchar_t from[MAX_PATH + 2];
    ZeroMemory(from, sizeof from);
    if (wcslen(dir) >= MAX_PATH)
        return;
    wcscpy(from, dir);                                     /* double-NUL ended */
    SHFILEOPSTRUCTW op;
    ZeroMemory(&op, sizeof op);
    op.wFunc = FO_DELETE;
    op.pFrom = from;
    op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}

/* The app is open (its menu), or its server runs: either holds its files open. */
static int app_running(void)
{
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, APP_MUTEX);
    if (m) {
        CloseHandle(m);
        return 1;
    }
    if (FindWindowW(L"LimbusPrivateServerWindow", NULL))   /* an app from before 1.121 */
        return 1;
    wchar_t exe[MAX_PATH];
    if (_snwprintf(exe, MAX_PATH, L"%ls\\server\\Server.exe", target) < 0)
        return 0;
    if (!file_exists(exe))
        return 0;
    /* the server's own executable can't be opened for writing while it runs */
    HANDLE h = CreateFileW(exe, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(h);
    return 0;
}

/* Run a program out of sight and wait (ms) for it. Its exit code, or -1. */
static int run_hidden(const wchar_t *exe, const wchar_t *args, const wchar_t *cwd, DWORD ms)
{
    wchar_t cmd[4096];
    if (_snwprintf(cmd, 4096, L"\"%ls\" %ls", exe, args) < 0)
        return -1;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, cwd, &si, &pi))
        return -1;
    CloseHandle(pi.hThread);
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, ms) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    return (int)code;
}

/* limbus-skins, on the package's own Python: python\python.exe -m limbus_skins <args>. */
static int skins(const wchar_t *dir, const wchar_t *args, DWORD ms)
{
    wchar_t py[MAX_PATH], full[1024];
    if (_snwprintf(py, MAX_PATH, L"%ls\\python\\python.exe", dir) < 0 || !file_exists(py)
        || _snwprintf(full, 1024, L"-I -X utf8 -m limbus_skins %ls", args) < 0)
        return -1;
    return run_hidden(py, full, dir, ms);
}

static void progress(int pct, const wchar_t *what)
{
    if (!silent)
        PostMessageW(win, WM_PROGRESS, (WPARAM)pct, (LPARAM)_wcsdup(what));
}

/* limbus-skins build on the package's own Python, its lines shown as the status while it works (it
 * reads the game's own files: several minutes, once). Its exit code, or -1. */
static int skins_build(const wchar_t *dir, DWORD ms)
{
    wchar_t py[MAX_PATH], cmd[1024];
    if (_snwprintf(py, MAX_PATH, L"%ls\\python\\python.exe", dir) < 0 || !file_exists(py)
        || _snwprintf(cmd, 1024, L"\"%ls\" -I -X utf8 -m limbus_skins build", py) < 0)
        return -1;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0))
        return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    BOOL ok = CreateProcessW(py, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, dir, &si, &pi);
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        return -1;
    }
    CloseHandle(pi.hThread);
    DWORD start = GetTickCount(), got;
    char buf[4096], line[512];
    int len = 0, lines = 0;
    while (ReadFile(rd, buf, sizeof buf, &got, NULL) && got > 0) {
        for (DWORD i = 0; i < got; i++) {
            char c = buf[i];
            if (c != '\n' && c != '\r') {
                if (len < (int)sizeof line - 1)
                    line[len++] = c;
                continue;
            }
            line[len] = 0;
            char *t = line;
            while (*t == ' ')
                t++;
            if (*t) {
                wchar_t w[200], say[260];
                int n = MultiByteToWideChar(CP_UTF8, 0, t, -1, w, 200);
                if (n <= 0)
                    w[0] = 0;
                w[199] = 0;
                if (wcslen(w) > 90)
                    wcscpy(w + 87, L"...");
                lines++;
                _snwprintf(say, 260, L"Building the custom IDs (once, a few minutes): %ls", w);
                progress(92 + (lines / 25 < 7 ? lines / 25 : 7), say);
            }
            len = 0;
        }
        if (GetTickCount() - start > ms)
            break;
    }
    CloseHandle(rd);
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, GetTickCount() - start > ms ? 0 : ms - (GetTickCount() - start)) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    return (int)code;
}

/* ---------------------------------------------------------------- downloads */

static int net_open(void)
{
    if (net)
        return 1;
    net = WinHttpOpen(L"LimbusPrivateServerSetup", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                      WINHTTP_NO_PROXY_BYPASS, 0);
    if (!net)                                            /* before Windows 8.1 */
        net = WinHttpOpen(L"LimbusPrivateServerSetup", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                          WINHTTP_NO_PROXY_BYPASS, 0);
    if (!net)
        return 0;
    DWORD tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(net, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof tls)) {
        tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(net, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof tls);
    }
    WinHttpSetTimeouts(net, 20000, 20000, 30000, 60000);
    return 1;
}

/* One GET, redirects followed: the body into the file out, or into mem (cap bytes at most, NUL
 * ended), its SHA-256 into sum; the percent from lo to hi meanwhile, under what. 1 when it all came;
 * 0 with the reason in why. */
static int fetch(const wchar_t *url, const wchar_t *out, char *mem, DWORD cap, unsigned char *sum,
                 int lo, int hi, const wchar_t *what, wchar_t *why)
{
    URL_COMPONENTS uc;
    wchar_t host[256], path[2048];
    ZeroMemory(&uc, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    HINTERNET con = NULL, req = NULL;
    HANDLE file = INVALID_HANDLE_VALUE;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    static unsigned char buf[1 << 16];
    uint64_t size = 0, got = 0;
    DWORD status = 0, len = sizeof status;
    int ok = 0, last = -1;
    why[0] = 0;
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) {
        wcscpy(why, L"a bad address");
        return 0;
    }
    con = WinHttpConnect(net, host, uc.nPort, 0);
    req = con ? WinHttpOpenRequest(con, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                   uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
              : NULL;
    if (!req || !WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(req, NULL)
        || !WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &len, WINHTTP_NO_HEADER_INDEX)) {
        _snwprintf(why, 200, L"GitHub couldn't be reached (error %lu) - is this computer online?", GetLastError());
        goto done;
    }
    if (status != 200) {
        _snwprintf(why, 200, L"GitHub answered %lu", status);
        goto done;
    }
    wchar_t lenbuf[32];
    DWORD lb = sizeof lenbuf;
    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenbuf, &lb,
                            WINHTTP_NO_HEADER_INDEX))
        size = _wcstoui64(lenbuf, NULL, 10);
    if (out) {
        file = CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            wcscpy(why, L"the temporary folder can't be written");
            goto done;
        }
    }
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0
        || BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) != 0) {
        wcscpy(why, L"Windows' SHA-256 didn't start");
        goto done;
    }
    for (;;) {
        DWORD n = 0, put = 0;
        if (stop_asked) {
            wcscpy(why, L"stopped");
            goto done;
        }
        if (!WinHttpReadData(req, buf, sizeof buf, &n)) {
            _snwprintf(why, 200, L"the download broke off (error %lu)", GetLastError());
            goto done;
        }
        if (n == 0)
            break;
        got += n;
        if (got > (out ? MAX_DOWNLOAD : (uint64_t)cap - 1)) {
            wcscpy(why, L"it was far bigger than it should be");
            goto done;
        }
        if (out ? !WriteFile(file, buf, n, &put, NULL) || put != n : 0) {
            wcscpy(why, L"the disk is full");
            goto done;
        }
        if (!out)
            memcpy(mem + got - n, buf, n);
        BCryptHashData(hash, buf, n, 0);
        if (size && what) {
            int pct = lo + (int)((hi - lo) * got / size);
            if (pct != last) {
                wchar_t say[160];
                last = pct;
                _snwprintf(say, 160, L"%ls (%u of %u MB)...", what, (unsigned)(got >> 20), (unsigned)(size >> 20));
                progress(pct, say);
            }
        }
    }
    if (size && got != size) {
        wcscpy(why, L"the download came short");
        goto done;
    }
    if (!out)
        mem[got] = 0;
    ok = BCryptFinishHash(hash, sum, 32, 0) == 0;
done:
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (!ok && out)
        DeleteFileW(out);
    return ok;
}

/* <github>/paladiga484/<repo>/releases/latest/download/<name> */
static void release_url(wchar_t *out, const wchar_t *repo, const char *name)
{
    wchar_t w[200];
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 200) <= 0)
        w[0] = 0;
    _snwprintf(out, 512, L"%ls/%ls/%ls/releases/latest/download/%ls", github, OWNER, repo, w);
    out[511] = 0;
}

/* The first file in a SHA256SUMS text named prefix...suffix (letters, digits, . _ - only): its
 * name and hash. 1 when there is one. */
static int sums_find(const char *sums, const char *prefix, const char *suffix, char *name, int cap, unsigned char *hash)
{
    size_t lp = strlen(prefix), ls = strlen(suffix);
    for (const char *line = sums; *line;) {
        const char *end = strchr(line, '\n'), *p = line;
        if (!end)
            end = line + strlen(line);
        while (p < end && isxdigit((unsigned char)*p))
            p++;
        if (p - line == 64 && p < end && (*p == ' ' || *p == '\t')) {
            while (p < end && (*p == ' ' || *p == '\t'))
                p++;
            if (p < end && *p == '*')
                p++;
            const char *q = end;
            while (q > p && (q[-1] == '\r' || q[-1] == ' '))
                q--;
            int n = (int)(q - p), good = n > 0 && n < cap;
            for (const char *c = p; good && c < q; c++)
                good = isalnum((unsigned char)*c) || *c == '.' || *c == '_' || *c == '-';
            if (good && (size_t)n > lp + ls && !strncmp(p, prefix, lp) && !strncmp(q - ls, suffix, ls)) {
                memcpy(name, p, n);
                name[n] = 0;
                for (int i = 0; i < 32; i++) {
                    unsigned v = 0;
                    sscanf(line + 2 * i, "%2x", &v);
                    hash[i] = (unsigned char)v;
                }
                return 1;
            }
        }
        line = *end ? end + 1 : end;
    }
    return 0;
}

/* -1, 0 or 1 as version a ("1.10.1") is older than, the same as or newer than b. */
static int vercmp(const char *a, const char *b)
{
    long x[4] = {0}, y[4] = {0};
    sscanf(a, "%ld.%ld.%ld.%ld", &x[0], &x[1], &x[2], &x[3]);
    sscanf(b, "%ld.%ld.%ld.%ld", &y[0], &y[1], &y[2], &y[3]);
    for (int i = 0; i < 4; i++)
        if (x[i] != y[i])
            return x[i] < y[i] ? -1 : 1;
    return 0;
}

/* The limbus-skins in a site-packages folder: its version (from limbus_skins-<v>.dist-info) into v
 * and that folder's name into dist. 1 when there is one. */
static int skins_version(const wchar_t *site, char *v, int cap, wchar_t *dist)
{
    wchar_t pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    if (_snwprintf(pat, MAX_PATH, L"%ls\\limbus_skins-*.dist-info", site) < 0)
        return 0;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    FindClose(h);
    wcsncpy(dist, fd.cFileName, MAX_PATH - 1);
    dist[MAX_PATH - 1] = 0;
    char n[MAX_PATH * 4];
    snprintf(n, sizeof n, "%s", utf8(fd.cFileName));
    char *e = strstr(n, ".dist-info");
    if (!e || strlen(n) <= 13)
        return 0;
    *e = 0;
    snprintf(v, cap, "%s", n + 13);                     /* after "limbus_skins-" */
    return 1;
}

/* The newer limbus-skins (the wheel unpacked in whl) in place of the one in site, under py's
 * Python; the one it replaces (moved to aside) comes back if the newer one doesn't start there.
 * 1 when the newer one is in. */
static int skins_swap(const wchar_t *whl, const wchar_t *site, const wchar_t *old_dist, const wchar_t *aside,
                      const wchar_t *py_dir)
{
    wchar_t pat[MAX_PATH], s[MAX_PATH], d[MAX_PATH], py[MAX_PATH], moved[16][MAX_PATH];
    int nmoved = 0, ok = 1;
    WIN32_FIND_DATAW fd;
    if (_snwprintf(pat, MAX_PATH, L"%ls\\*", whl) < 0)
        return 0;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {                                                 /* only a package and its .dist-info: nothing to run */
        size_t n = wcslen(fd.cFileName);
        if (n > 5 && !_wcsicmp(fd.cFileName + n - 5, L".data"))
            ok = 0;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (!ok || !make_dirs(aside))
        return 0;
    const wchar_t *olds[2] = {L"limbus_skins", old_dist};
    for (int i = 0; i < 2; i++) {
        if (_snwprintf(s, MAX_PATH, L"%ls\\%ls", site, olds[i]) < 0 || _snwprintf(d, MAX_PATH, L"%ls\\%ls", aside, olds[i]) < 0)
            return 0;
        if (dir_exists(s) && !MoveFileExW(s, d, 0))
            ok = 0;
    }
    h = ok ? FindFirstFileW(pat, &fd) : INVALID_HANDLE_VALUE;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
                continue;
            if (nmoved == 16 || _snwprintf(s, MAX_PATH, L"%ls\\%ls", whl, fd.cFileName) < 0
                || _snwprintf(moved[nmoved], MAX_PATH, L"%ls\\%ls", site, fd.cFileName) < 0
                || !MoveFileExW(s, moved[nmoved], 0)) {
                ok = 0;
                break;
            }
            nmoved++;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    } else {
        ok = 0;
    }
    if (ok && (_snwprintf(py, MAX_PATH, L"%ls\\python.exe", py_dir) < 0
               || run_hidden(py, L"-I -X utf8 -m limbus_skins --version", py_dir, 120000) != 0))
        ok = 0;
    if (ok)
        return 1;
    for (int i = 0; i < nmoved; i++)                     /* the app's own limbus-skins back */
        remove_tree(moved[i]);
    for (int i = 0; i < 2; i++)
        if (_snwprintf(s, MAX_PATH, L"%ls\\%ls", aside, olds[i]) > 0 && _snwprintf(d, MAX_PATH, L"%ls\\%ls", site, olds[i]) > 0
            && dir_exists(s))
            MoveFileExW(s, d, 0);
    return 0;
}

/* The release a package is (its server\Config.json's "release"), into installed. */
static void read_release(const wchar_t *pkg)
{
    wchar_t p[MAX_PATH];
    char text[8192], *at;
    DWORD n = 0;
    installed[0] = 0;
    if (_snwprintf(p, MAX_PATH, L"%ls\\server\\Config.json", pkg) < 0)
        return;
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    ReadFile(f, text, sizeof text - 1, &n, NULL);
    CloseHandle(f);
    text[n] = 0;
    if (!(at = strstr(text, "\"release\"")) || !(at = strchr(at + 9, '"')))
        return;
    int i = 0;
    for (at++; *at && *at != '"' && i < 63; at++)
        if (isalnum((unsigned char)*at) || *at == '.' || *at == '-')
            installed[i++] = (wchar_t)*at;
    installed[i] = 0;
}

/* ---------------------------------------------------------------- putting it in place */

static void unzip_progress(uint64_t done, uint64_t total)
{
    static int last = -1;
    int pct = 48 + (int)(32 * done / (total ? total : 1));
    if (pct != last) {
        last = pct;
        progress(pct, L"Unpacking...");
    }
}

/* The player's own files stay: their save, keys and client settings (as the app's updates do). */
static int keep_theirs(const wchar_t *rel)
{
    size_t n = wcslen(rel);
    return !_wcsicmp(rel, L"client\\myosotis.ini") || !_wcsicmp(rel, L"join\\myosotis.ini")
           || (n > 4 && !_wcsicmp(rel + n - 4, L".key")) || !_wcsnicmp(rel, L"server\\myosotis.db", 18);
}

/* Move src\* over dst\*, keeping the player's own files. 0 when something couldn't be written. */
static int move_tree(const wchar_t *src, const wchar_t *dst, const wchar_t *rel, wchar_t *failed)
{
    wchar_t pat[MAX_PATH];
    if (_snwprintf(pat, MAX_PATH, L"%ls\\*", src) < 0)
        return 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    if (!make_dirs(dst)) {
        FindClose(h);
        wcsncpy(failed, dst, MAX_PATH - 1);
        return 0;
    }
    int ok = 1;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        wchar_t s[MAX_PATH], d[MAX_PATH], r[MAX_PATH], old[MAX_PATH];
        if (_snwprintf(s, MAX_PATH, L"%ls\\%ls", src, fd.cFileName) < 0
            || _snwprintf(d, MAX_PATH, L"%ls\\%ls", dst, fd.cFileName) < 0
            || _snwprintf(r, MAX_PATH, rel[0] ? L"%ls\\%ls" : L"%ls%ls", rel, fd.cFileName) < 0) {
            ok = 0;
            break;
        }
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!move_tree(s, d, r, failed)) { ok = 0; break; }
            continue;
        }
        if (keep_theirs(r) && file_exists(d))
            continue;
        if (!MoveFileExW(s, d, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            /* in use (a running uninstaller, a stray python): aside to .old, which Windows allows */
            if (_snwprintf(old, MAX_PATH, L"%ls.old", d) < 0) { ok = 0; break; }
            DeleteFileW(old);
            if (!MoveFileExW(d, old, MOVEFILE_REPLACE_EXISTING)
                || !MoveFileExW(s, d, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
                wcsncpy(failed, r, MAX_PATH - 1);
                ok = 0;
                break;
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

/* A .lnk at link pointing at target (in dir). */
static int shortcut(const wchar_t *link, const wchar_t *exe, const wchar_t *args, const wchar_t *dir, const wchar_t *about)
{
    IShellLinkW *sl = NULL;
    IPersistFile *pf = NULL;
    int ok = 0;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl))) {
        IShellLinkW_SetPath(sl, exe);
        if (args) IShellLinkW_SetArguments(sl, args);
        IShellLinkW_SetWorkingDirectory(sl, dir);
        IShellLinkW_SetDescription(sl, about);
        IShellLinkW_SetIconLocation(sl, exe, 0);
        if (SUCCEEDED(IShellLinkW_QueryInterface(sl, &IID_IPersistFile, (void **)&pf))) {
            ok = SUCCEEDED(IPersistFile_Save(pf, link, TRUE));
            IPersistFile_Release(pf);
        }
        IShellLinkW_Release(sl);
    }
    return ok;
}

static int special(int csidl, wchar_t *out)
{
    return SUCCEEDED(SHGetFolderPathW(NULL, csidl, NULL, SHGFP_TYPE_CURRENT, out));
}

static void link_paths(wchar_t *start, wchar_t *desk)
{
    wchar_t p[MAX_PATH];
    start[0] = desk[0] = 0;
    if (special(CSIDL_PROGRAMS, p))
        _snwprintf(start, MAX_PATH, L"%ls\\%ls.lnk", p, APP);
    if (special(CSIDL_DESKTOPDIRECTORY, p))
        _snwprintf(desk, MAX_PATH, L"%ls\\%ls.lnk", p, APP);
}

static void reg_str(HKEY k, const wchar_t *name, const wchar_t *v)
{
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)v, (DWORD)((wcslen(v) + 1) * sizeof(wchar_t)));
}

static void reg_dword(HKEY k, const wchar_t *name, DWORD v)
{
    RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof v);
}

/* The install's size in KB, for "Installed apps". */
static uint64_t tree_size(const wchar_t *dir)
{
    wchar_t pat[MAX_PATH];
    uint64_t total = 0;
    if (_snwprintf(pat, MAX_PATH, L"%ls\\*", dir) < 0)
        return 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            wchar_t sub[MAX_PATH];
            if (_snwprintf(sub, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName) > 0)
                total += tree_size(sub);
        } else {
            total += ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return total;
}

/* ---------------------------------------------------------------- installing */

static int fail(const wchar_t *fmt, const wchar_t *arg)
{
    _snwprintf(done_text, 1024, fmt, arg);
    done_text[1023] = 0;
    return 0;
}

/* The newest limbus-skins into the unpacked package (stage\LimbusPrivateServer) when GitHub has one
 * newer than the package carries. A note in note when it couldn't be, else nothing. */
static void newer_skins(const wchar_t *stage, const wchar_t *tmp, wchar_t *note)
{
    static char sums[65536];
    char name[160], newest[64], have[64];
    unsigned char want[32], sum[32];
    wchar_t url[512], why[200], site[MAX_PATH], py_dir[MAX_PATH], dist[MAX_PATH], whl[MAX_PATH], dir[MAX_PATH], aside[MAX_PATH];
    _snwprintf(url, 512, L"%ls/%ls/limbus-skins/releases/latest/download/SHA256SUMS", github, OWNER);
    if (_snwprintf(py_dir, MAX_PATH, L"%ls\\LimbusPrivateServer\\python", stage) < 0
        || _snwprintf(site, MAX_PATH, L"%ls\\Lib\\site-packages", py_dir) < 0
        || !skins_version(site, have, sizeof have, dist)
        || !fetch(url, NULL, sums, sizeof sums, sum, 0, 0, NULL, why)
        || !sums_find(sums, "limbus_skins-", "-py3-none-any.whl", name, sizeof name, want))
        return;                                          /* the package's own is the newest there is to have */
    snprintf(newest, sizeof newest, "%s", name + 13);
    char *dash = strchr(newest, '-');
    if (dash)
        *dash = 0;
    if (vercmp(newest, have) <= 0)
        return;
    wchar_t wnew[64], whave[64];
    MultiByteToWideChar(CP_UTF8, 0, newest, -1, wnew, 64);
    MultiByteToWideChar(CP_UTF8, 0, have, -1, whave, 64);
    wchar_t what[120];
    _snwprintf(what, 120, L"Downloading the custom IDs (limbus-skins %ls)", wnew);
    release_url(url, L"limbus-skins", name);
    if (_snwprintf(whl, MAX_PATH, L"%lslps-skins-%lu.whl", tmp, (unsigned long)GetCurrentProcessId()) < 0
        || _snwprintf(dir, MAX_PATH, L"%ls\\wheel", stage) < 0 || _snwprintf(aside, MAX_PATH, L"%ls\\aside", stage) < 0)
        return;
    InterlockedExchange(&stoppable, 1);
    int got = fetch(url, whl, NULL, 0, sum, 40, 47, what, why);
    InterlockedExchange(&stoppable, 0);
    if (!got || memcmp(sum, want, 32)) {
        if (!got && stop_asked)
            InterlockedExchange(&stop_asked, 0);
        _snwprintf(note, 400, L"\n\nlimbus-skins %ls couldn't be downloaded (%ls); the app's own %ls is installed.",
                   wnew, got ? L"it didn't match its checksum" : why, whave);
        DeleteFileW(whl);
        return;
    }
    progress(47, L"Unpacking the custom IDs...");
    remove_tree(dir);
    CreateDirectoryW(dir, NULL);
    char whl8[MAX_PATH * 4];
    snprintf(whl8, sizeof whl8, "%s", utf8(whl));
    int bad = lps_unzip(whl8, utf8(dir), NULL);
    DeleteFileW(whl);
    if (bad || !skins_swap(dir, site, dist, aside, py_dir))
        _snwprintf(note, 400, L"\n\nlimbus-skins %ls didn't start with this app; the app's own %ls is installed.", wnew, whave);
    remove_tree(dir);
    remove_tree(aside);
}

static int install(void)
{
    static char sums[65536];
    char zip_name[160];
    unsigned char want[32], sum[32];
    wchar_t tmp[MAX_PATH], zip[MAX_PATH], stage[MAX_PATH], src[MAX_PATH], failed[MAX_PATH] = L"", url[512], why[200];
    wchar_t exe[MAX_PATH], unin[MAX_PATH], start[MAX_PATH], desk[MAX_PATH], cmd[MAX_PATH + 32];
    wchar_t py_new[MAX_PATH], py_old[MAX_PATH], py_here[MAX_PATH], note[400] = L"";
    DWORD pid = GetCurrentProcessId();

    if (parent_pid) {                                    /* the app that asked for this update: closed first */
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, parent_pid);
        if (p) {
            WaitForSingleObject(p, 60000);
            CloseHandle(p);
        }
    }
    for (int i = 0; i < (updating ? 30 : 0) && app_running(); i++)   /* its server stops a moment later */
        Sleep(1000);
    if (app_running())
        return fail(L"Limbus Private Server is open. Quit its menu (Q) and close Limbus, then %ls again.",
                    updating ? L"Update" : L"Install");
    if (!make_dirs(target))
        return fail(L"Can't create the folder\n%ls\n\nPick another one.", target);
    if (!GetTempPathW(MAX_PATH, tmp) || _snwprintf(zip, MAX_PATH, L"%lslps-setup-%lu.zip", tmp, (unsigned long)pid) < 0
        || _snwprintf(stage, MAX_PATH, L"%ls.setup-%lu", target, (unsigned long)pid) < 0)
        return fail(L"No temporary folder.%ls", L"");
    if (!net_open())
        return fail(L"Windows' web functions (WinHTTP) didn't start.%ls", L"");

    /* 1. the newest app: its name and SHA-256 from its release's SHA256SUMS, then the package */
    progress(1, L"Asking GitHub for the newest release...");
    _snwprintf(url, 512, L"%ls/%ls/myosotis-server/releases/latest/download/SHA256SUMS", github, OWNER);
    if (!fetch(url, NULL, sums, sizeof sums, sum, 0, 0, NULL, why))
        return fail(L"Couldn't ask GitHub for the newest release: %ls.", why);
    if (!sums_find(sums, "LimbusPrivateServer-Windows-", ".zip", zip_name, sizeof zip_name, want))
        return fail(L"GitHub's newest release has no Windows package. Try again in a few minutes.%ls", L"");
    release_url(url, L"myosotis-server", zip_name);
    InterlockedExchange(&stoppable, 1);
    int got = fetch(url, zip, NULL, 0, sum, 2, 40, L"Downloading the app", why);
    InterlockedExchange(&stoppable, 0);
    if (!got)
        return fail(stop_asked ? L"Stopped. Nothing was changed.%ls" : L"The download didn't finish: %ls. Nothing was changed.",
                    stop_asked ? L"" : why);
    if (memcmp(sum, want, 32)) {
        DeleteFileW(zip);
        return fail(L"The download doesn't match its checksum, so nothing was installed. Try again.%ls", L"");
    }

    /* 2. unpacked beside the install folder (the same drive: the move is a rename) */
    remove_tree(stage);
    CreateDirectoryW(stage, NULL);
    progress(48, L"Unpacking...");
    char zip8[MAX_PATH * 4];
    snprintf(zip8, sizeof zip8, "%s", utf8(zip));
    int bad = lps_unzip(zip8, utf8(stage), unzip_progress);
    DeleteFileW(zip);
    if (bad) {
        wchar_t err[200];
        MultiByteToWideChar(CP_UTF8, 0, lps_unzip_error(), -1, err, 200);
        remove_tree(stage);
        return fail(L"Couldn't unpack the package (%ls). Is the disk full?", err);
    }
    if (_snwprintf(src, MAX_PATH, L"%ls\\LimbusPrivateServer", stage) < 0)
        return fail(L"The install folder's name is too long.%ls", L"");
    read_release(src);

    /* 3. the newest limbus-skins, if it's newer than the one the package carries */
    newer_skins(stage, tmp, note);
    if (stop_asked) {
        remove_tree(stage);
        return fail(L"Stopped. Nothing was changed.%ls", L"");
    }

    /* 4. into place: python\ whole (nothing of the player's is in it), the rest file by file with
     * the player's save and settings kept */
    progress(82, L"Copying into place...");
    _snwprintf(py_new, MAX_PATH, L"%ls\\python", src);
    _snwprintf(py_here, MAX_PATH, L"%ls\\python", target);
    _snwprintf(py_old, MAX_PATH, L"%ls\\python.old-%lu", target, (unsigned long)pid);
    int had_python = dir_exists(py_here);
    if (had_python && !MoveFileExW(py_here, py_old, 0)) {
        remove_tree(stage);
        return fail(L"Couldn't replace %ls\\python: something is using it. Close Limbus Private Server and Limbus, "
                    L"then Install again.", target);
    }
    if (!MoveFileExW(py_new, py_here, 0) || !move_tree(src, target, L"", failed)) {
        if (had_python && !dir_exists(py_here))
            MoveFileExW(py_old, py_here, 0);
        remove_tree(stage);
        return fail(L"Couldn't write %ls into the install folder. Close Limbus Private Server and anything "
                    L"using that folder, then Install again.", failed[0] ? failed : L"python");
    }
    if (had_python)
        remove_tree(py_old);
    remove_tree(stage);

    /* 5. the uninstaller: a copy of this program */
    progress(88, L"Shortcuts...");
    if (_snwprintf(exe, MAX_PATH, L"%ls\\%ls", target, APP_EXE) < 0
        || _snwprintf(unin, MAX_PATH, L"%ls\\Uninstall.exe", target) < 0
        || (_wcsicmp(self_path, unin) && !CopyFileW(self_path, unin, FALSE)))
        return fail(L"Couldn't write Uninstall.exe into the install folder.%ls", L"");

    /* 6. shortcuts and the "Installed apps" entry */
    link_paths(start, desk);
    if (start[0])
        shortcut(start, exe, NULL, target, L"Play Limbus Company on your own private server");
    if (desk[0] && !updating) {
        if (want_desktop)
            shortcut(desk, exe, NULL, target, L"Play Limbus Company on your own private server");
        else
            DeleteFileW(desk);
    }
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, UNINSTALL_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        _snwprintf(cmd, MAX_PATH + 32, L"\"%ls\" --uninstall", unin);
        reg_str(k, L"DisplayName", APP);
        reg_str(k, L"DisplayVersion", installed[0] ? installed : RELEASE);
        reg_str(k, L"DisplayIcon", exe);
        reg_str(k, L"InstallLocation", target);
        reg_str(k, L"UninstallString", cmd);
        wcscat(cmd, L" --quiet");
        reg_str(k, L"QuietUninstallString", cmd);
        reg_dword(k, L"NoModify", 1);
        reg_dword(k, L"NoRepair", 1);
        reg_dword(k, L"EstimatedSize", (DWORD)(tree_size(target) / 1024));
        RegCloseKey(k);
    }

    /* 7. the skins: every one on, when asked, then built now (the window only; the package tests use
     * --silent) so the first Play just plays. A build that can't finish here is done on the first Play. */
    int built = 0;
    if (want_skins && !updating) {
        progress(92, L"Turning the custom IDs on...");
        int rc = skins(target, L"on all", 120000);
        if (rc != 0 && !note[0])
            _snwprintf(note, 400, L"\n\nThe custom IDs couldn't be turned on (code %d): pick them in the menu's Custom IDs & allies.", rc);
    }
    if (!silent) {
        progress(92, L"Building the custom IDs (once, a few minutes)...");
        built = skins_build(target, 45 * 60 * 1000) == 0;
        if (!built && !note[0])
            _snwprintf(note, 400, L"\n\nThe custom IDs weren't built here (is Limbus installed and started once?): "
                       L"the first Play builds them.");
    }
    progress(100, L"Done.");
    if (updating) {
        _snwprintf(done_text, 1024, L"Updated to %ls in\r\n%ls\r\n\r\nYour save, keys and friend settings stayed.%ls",
                   installed[0] ? installed : L"the newest release", target, note);
        return 1;
    }
    _snwprintf(done_text, 1024,
               L"Installed %ls in\r\n%ls\r\n\r\nOpen Limbus Private Server from the Start menu%ls: its menu has Play, "
               L"the custom IDs, accounts and everything else.%ls%ls",
               installed[0] ? installed : L"", target, want_desktop ? L" or your desktop" : L"",
               built ? L" Your custom IDs are built and ready." : L"", note);
    return 1;
}

static DWORD WINAPI install_thread(LPVOID unused)
{
    (void)unused;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int ok = install();
    CoUninitialize();
    if (!silent)
        PostMessageW(win, WM_DONE, ok, 0);
    return ok ? 0 : 1;
}

/* ---------------------------------------------------------------- uninstalling */

/* Delete dir's files but the player's save and keys (server\\myosotis.db*, *.key), then the
 * folders left empty. 1 when only those stayed. */
static int saved_file(const wchar_t *rel)
{
    size_t n = wcslen(rel);
    return (n > 4 && !_wcsicmp(rel + n - 4, L".key")) || !_wcsnicmp(rel, L"server\\myosotis.db", 18);
}

static int clear_tree(const wchar_t *dir, const wchar_t *rel)
{
    wchar_t pat[MAX_PATH];
    if (_snwprintf(pat, MAX_PATH, L"%ls\\*", dir) < 0)
        return 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 1;
    int clean = 1;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        wchar_t p[MAX_PATH], r[MAX_PATH];
        if (_snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName) < 0
            || _snwprintf(r, MAX_PATH, rel[0] ? L"%ls\\%ls" : L"%ls%ls", rel, fd.cFileName) < 0) {
            clean = 0;
            continue;
        }
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (clear_tree(p, r))
                RemoveDirectoryW(p);
            else
                clean = 0;
        } else if (saved_file(r)) {
            clean = 0;
        } else {
            SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(p))
                clean = 0;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return clean;
}

static int uninstall(const wchar_t *dir, int quiet)
{
    wchar_t p[MAX_PATH], start[MAX_PATH], desk[MAX_PATH], local[MAX_PATH];
    wcsncpy(target, dir, MAX_PATH - 1);
    if (app_running()) {
        if (!quiet)
            MessageBoxW(NULL, L"Limbus Private Server is open. Quit its menu (Q) and close Limbus, then uninstall "
                        L"again.", TITLE, MB_OK | MB_ICONWARNING);
        return 1;
    }
    int keep = 1;
    if (!quiet) {
        if (MessageBoxW(NULL, L"Remove Limbus Private Server?", TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES)
            return 1;
        keep = MessageBoxW(NULL, L"Keep your save, your keys and your custom ID choices, for a later install?\n\n"
                           L"Yes: keep them.   No: delete everything.", TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES;
    }
    /* the game's own files as they ship (limbus-skins checks them), before its Python goes */
    skins(dir, L"restore", 120000);

    link_paths(start, desk);
    if (start[0]) DeleteFileW(start);
    if (desk[0]) DeleteFileW(desk);
    RegDeleteKeyW(HKEY_CURRENT_USER, UNINSTALL_KEY);
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)
        && _snwprintf(p, MAX_PATH, L"%ls\\LimbusPrivateServer", local) > 0)
        remove_tree(p);                                  /* an older mod menu's window profile */

    if (keep) {
        clear_tree(dir, L"");                             /* everything but the save and keys */
    } else {
        remove_tree(dir);
        if (GetEnvironmentVariableW(L"APPDATA", local, MAX_PATH) && _snwprintf(p, MAX_PATH, L"%ls\\limbus-skins", local) > 0)
            remove_tree(p);
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) && _snwprintf(p, MAX_PATH, L"%ls\\limbus-skins", local) > 0)
            remove_tree(p);
    }
    if (!quiet)
        MessageBoxW(NULL, keep ? L"Limbus Private Server is removed. Your save stayed in its folder; installing "
                                 L"there again picks it up."
                               : L"Limbus Private Server is removed.", TITLE, MB_OK | MB_ICONINFORMATION);
    return 0;
}

/* Uninstall.exe lives in the folder it removes: it runs again from a copy in %TEMP%. */
static int uninstall_from_copy(int quiet)
{
    wchar_t dir[MAX_PATH], tmp[MAX_PATH], copy[MAX_PATH], cmd[MAX_PATH * 3];
    wcsncpy(dir, self_path, MAX_PATH - 1);
    dir[MAX_PATH - 1] = 0;
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (!slash)
        return 1;
    *slash = 0;
    if (!GetTempPathW(MAX_PATH, tmp)
        || _snwprintf(copy, MAX_PATH, L"%lslps-uninstall-%lu.exe", tmp, (unsigned long)GetCurrentProcessId()) < 0
        || !CopyFileW(self_path, copy, FALSE)
        || _snwprintf(cmd, MAX_PATH * 3, L"\"%ls\" --parent %lu --uninstall-from \"%ls\"%ls", copy,
                      (unsigned long)GetCurrentProcessId(), dir, quiet ? L" --quiet" : L"") < 0)
        return uninstall(dir, quiet);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(copy, cmd, NULL, NULL, FALSE, 0, NULL, tmp, &si, &pi))
        return uninstall(dir, quiet);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

/* ---------------------------------------------------------------- the sun panel */

/* The left of the window: Project Sun's emblem on a dark panel, its rays always turning, its glow
 * breathing, a ring round it that fills as the install goes, the words under it. Drawn into a DIB
 * about 30 times a second and copied onto the window. */

static uint32_t *sun_px;                                  /* the panel's BGRA pixels */
static HDC sun_dc;
static HBITMAP sun_bmp;
static int sun_w, sun_h, sun_pct;
static DWORD sun_t0;
static HFONT sun_big, sun_small;
static wchar_t sun_status[96] = L"";
static const uint8_t BG_R = 14, BG_G = 12, BG_B = 11;     /* the panel: nearly black, warm */

static float ease_out(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return 1 - (1 - x) * (1 - x) * (1 - x); }

static void sun_frame(void)
{
    if (!sun_px)
        return;
    float t = (GetTickCount() - sun_t0) / 1000.f;
    float in = ease_out(t / 1.4f);                        /* the bloom, once */
    float c = sun_w / 2.f, cy = sun_h * 0.40f, R = sun_w * 0.17f * (0.82f + 0.18f * in);
    float spin = t * 0.6f, breath = 0.75f + 0.25f * sinf(t * 1.6f);
    const float cr = 247, cg = 228, cb = 190;               /* the emblem's cream */
    float ring = R * 2.18f, full = sun_pct / 100.f * 2 * 3.14159265f;
    for (int y = 0; y < sun_h; y++)
        for (int x = 0; x < sun_w; x++) {
            float dx = x + 0.5f - c, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy);
            float a = 0;
            if (d < ring + 4) {
                float g = expf(-(d - R) * (d - R) / (2 * (R * 0.9f) * (R * 0.9f))) * 0.45f * breath;
                if (d < R) g = 0.45f * breath;
                a = g;
                if (d > R * 1.22f && d < R * 1.95f) {     /* the rays: eight tapered blades, turning */
                    float ang = atan2f(dy, dx) - spin, k = 3.14159265f / 4;
                    float off = fmodf(ang, k);
                    if (off < 0) off += k;
                    if (off > k / 2) off = k - off;
                    float along = (d - R * 1.22f) / (R * 0.73f);
                    float half = R * 0.13f * (1 - 0.7f * along);
                    float edge = (half - off * d) / 1.5f;
                    if (edge > 0) a = fmaxf(a, fminf(1, edge));
                }
                float de = (R - d) / 1.2f;                  /* the disc, a keyhole cut in it */
                if (de > 0) {
                    float hx = dx - R * 0.22f, hy = dy + R * 0.02f;
                    int hole = (hx * hx + hy * hy < (R * 0.16f) * (R * 0.16f))
                               || (hy > 0 && hy < R * 0.42f && fabsf(hx) < R * (0.07f + 0.12f * hy / (R * 0.42f)));
                    if (!hole) a = fmaxf(a, fminf(1, de));
                }
                if (fabsf(d - ring) < 1.6f) {               /* the progress ring, from the top, clockwise */
                    float ang = atan2f(dx, -dy);
                    if (ang < 0) ang += 2 * 3.14159265f;
                    a = fmaxf(a, (sun_pct > 0 && ang <= full) ? 0.95f : 0.14f);
                }
            }
            a *= in;
            sun_px[y * sun_w + x] = ((uint32_t)(BG_R + (cr - BG_R) * a) << 16) | ((uint32_t)(BG_G + (cg - BG_G) * a) << 8)
                                    | (uint32_t)(BG_B + (cb - BG_B) * a);
        }
    GdiFlush();
    SetBkMode(sun_dc, TRANSPARENT);
    int text_a = (int)(255 * ease_out((t - 0.7f) / 0.9f));
    RECT r1 = {0, (int)(cy + ring + sun_h * 0.06f), sun_w, (int)(cy + ring + sun_h * 0.06f) + sun_h / 10};
    RECT r2 = {sun_w / 14, r1.bottom, sun_w - sun_w / 14, r1.bottom + sun_h / 7};
    SetTextColor(sun_dc, RGB(BG_R + (247 - BG_R) * text_a / 255, BG_G + (228 - BG_G) * text_a / 255, BG_B + (190 - BG_B) * text_a / 255));
    SelectObject(sun_dc, sun_big);
    DrawTextW(sun_dc, L"PROJECT SUN", -1, &r1, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    SetTextColor(sun_dc, RGB(BG_R + (200 - BG_R) * text_a / 255, BG_G + (186 - BG_G) * text_a / 255, BG_B + (156 - BG_B) * text_a / 255));
    SelectObject(sun_dc, sun_small);
    DrawTextW(sun_dc, sun_status, -1, &r2, DT_CENTER | DT_WORDBREAK);
}

static int sun_init(int w, int h)
{
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    sun_dc = CreateCompatibleDC(NULL);
    sun_bmp = CreateDIBSection(sun_dc, &bi, DIB_RGB_COLORS, (void **)&sun_px, NULL, 0);
    if (!sun_bmp) {
        DeleteDC(sun_dc);
        sun_dc = NULL;
        sun_px = NULL;
        return 0;
    }
    SelectObject(sun_dc, sun_bmp);
    sun_w = w;
    sun_h = h;
    sun_big = CreateFontW(-h / 16, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    sun_small = CreateFontW(-h / 34, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    sun_t0 = GetTickCount();
    return 1;
}

static void sun_free(void)
{
    if (sun_bmp) DeleteObject(sun_bmp);
    if (sun_dc) DeleteDC(sun_dc);
    if (sun_big) DeleteObject(sun_big);
    if (sun_small) DeleteObject(sun_small);
}

static void sun_say(const wchar_t *what)
{
    wcsncpy(sun_status, what, 95);
    sun_status[95] = 0;
}

/* ---------------------------------------------------------------- the window */

static HWND control(const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(0, cls, text,
                             WS_CHILD | WS_VISIBLE | style, x, y, w, h, win, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)ui_font, TRUE);
    return c;
}

static void default_dir(wchar_t *out)
{
    wchar_t home[MAX_PATH], p[MAX_PATH];
    DWORD n = MAX_PATH;
    HKEY k;
    out[0] = 0;
    /* an earlier install: update it where it is */
    if (RegOpenKeyExW(HKEY_CURRENT_USER, UNINSTALL_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD type, size = sizeof p;
        if (RegQueryValueExW(k, L"InstallLocation", NULL, &type, (BYTE *)p, &size) == ERROR_SUCCESS && type == REG_SZ
            && dir_exists(p))
            wcsncpy(out, p, MAX_PATH - 1);
        RegCloseKey(k);
        if (out[0]) {
            wchar_t exe[MAX_PATH];
            _snwprintf(exe, MAX_PATH, L"%ls\\%ls", out, APP_EXE);
            updating = file_exists(exe);
            return;
        }
    }
    if (!GetEnvironmentVariableW(L"USERPROFILE", home, n))
        wcscpy(home, L"C:\\");
    _snwprintf(out, MAX_PATH, L"%ls\\Games\\LimbusPrivateServer", home);
}

static void browse(void)
{
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof bi);
    bi.hwndOwner = win;
    bi.lpszTitle = L"Install Limbus Private Server in:";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi);
    if (!id)
        return;
    wchar_t p[MAX_PATH], full[MAX_PATH];
    if (SHGetPathFromIDListW(id, p)) {
        size_t n = wcslen(p);
        if (n && p[n - 1] == L'\\')
            p[n - 1] = 0;
        /* a folder of its own inside the one picked, unless it is one already */
        wchar_t probe[MAX_PATH];
        _snwprintf(probe, MAX_PATH, L"%ls\\%ls", p, APP_EXE);
        if (file_exists(probe) || _snwprintf(full, MAX_PATH, L"%ls\\LimbusPrivateServer", p) < 0)
            wcscpy(full, p);
        SetWindowTextW(dir_edit, full);
    }
    CoTaskMemFree(id);
}

/* While it installs only Cancel answers, and it stops a download, nothing after one. */
static void set_busy(int on)
{
    busy = on;
    EnableWindow(install_btn, !on);
    EnableWindow(browse_btn, !on);
    EnableWindow(dir_edit, !on);
    EnableWindow(skins_box, !on);
    EnableWindow(desktop_box, !on);
    EnableWindow(skins_text, !on);
    EnableWindow(desktop_text, !on);
}

/* What was typed: a full path, no trailing backslash; 0 if it isn't one. */
static int read_target(void)
{
    wchar_t typed[MAX_PATH];
    GetWindowTextW(dir_edit, typed, MAX_PATH);
    wchar_t *s = typed;
    while (*s == L' ' || *s == L'"') s++;
    size_t n = wcslen(s);
    while (n && (s[n - 1] == L' ' || s[n - 1] == L'"' || s[n - 1] == L'\\')) s[--n] = 0;
    if (n < 3 || !GetFullPathNameW(s, MAX_PATH, target, NULL))
        return 0;
    if (wcslen(target) > 150)                               /* room for the package's deepest file */
        return 0;
    return target[1] == L':' && target[2] == L'\\';
}

static int dpi = 96;
static int S(int v) { return MulDiv(v, dpi, 96); }
enum { WIN_W = 880, WIN_H = 540, PANEL_W = 320, ID_ABOUT = 200 };

static const wchar_t *ABOUT =
    L"WHAT THIS IS\r\n"
    L"Your own Limbus Company server, on this computer: your own save, every identity, gacha, teams, "
    L"cosmetics and Mirror Dungeon. With it come the client patch, which points the game at your server "
    L"instead of the official one, and limbus-skins, the custom IDs and boss fights.\r\n\r\n"
    L"WHAT INSTALL DOES\r\n"
    L"Downloads the newest app and custom IDs from GitHub (github.com/paladiga484), checks both against their "
    L"checksums, puts them in the folder below for your Windows user only (no administrator) and builds "
    L"the custom IDs from your game. Then a Start-menu entry, a desktop shortcut if you want one, and an entry "
    L"in \"Installed apps\" to remove it again.\r\n\r\n"
    L"WHAT IT NEVER TOUCHES\r\n"
    L"Your Steam copy of Limbus is never changed. Custom IDs go into the game's download cache only while you "
    L"play, and the stock files are put back when you stop. Nothing is uploaded; the app only asks GitHub "
    L"for updates, and that can be turned off on its Update page.\r\n\r\n"
    L"BEFORE YOU INSTALL\r\n"
    L"Install Limbus through Steam and start it once, to the title screen, so its files are there.\r\n\r\n"
    L"AFTER\r\n"
    L"Open \"Limbus Private Server\": its menu has Play, the custom IDs, buffs, accounts, items and IDs, "
    L"hosting, logs and updates (U). Your save always stays.\r\n\r\n"
    L"PLAYING WITH FRIENDS\r\n"
    L"Install Tailscale on both computers; never open a router port. The host picks \"Host for "
    L"friends\" in the menu and gives out the address.\r\n\r\n"
    L"GOOD TO KNOW\r\n"
    L"\"Windows protected your PC\" shows because this isn't signed: More info, then Run anyway. An "
    L"antivirus may flag the patch, because it loads into the running game the way trainers do. Use it "
    L"only here: the official servers can ban a changed game. A fan project, not affiliated with "
    L"Project Moon. Source: github.com/paladiga484/myosotis-server";

static void status(const wchar_t *what)
{
    SetWindowTextW(status_label, what);
    sun_say(what);
}

static void open_app(void)
{
    wchar_t exe[MAX_PATH];
    if (_snwprintf(exe, MAX_PATH, L"%ls\\%ls", target, APP_EXE) > 0 && file_exists(exe))
        ShellExecuteW(NULL, L"open", exe, NULL, target, SW_SHOWNORMAL);
}

/* A control's rectangle in the window, grown by `by` on every side. */
static RECT around(HWND c, int by)
{
    RECT r;
    GetWindowRect(c, &r);
    MapWindowPoints(NULL, win, (POINT *)&r, 2);
    InflateRect(&r, by, by);
    return r;
}

/* Install (amber), the others (dark, a thin line round them); greyed while they can't be pressed. */
static void draw_button(const DRAWITEMSTRUCT *d)
{
    int primary = d->hwndItem == install_btn, off = d->itemState & ODS_DISABLED, down = d->itemState & ODS_SELECTED;
    COLORREF fill = primary ? (off ? C_LINE : down ? C_ACCENT_DOWN : C_ACCENT) : (down ? C_SIDE : C_FIELD);
    HBRUSH b = CreateSolidBrush(fill);
    FillRect(d->hDC, &d->rcItem, b);
    DeleteObject(b);
    if (!primary || (d->itemState & ODS_FOCUS)) {
        HBRUSH line = CreateSolidBrush(d->itemState & ODS_FOCUS ? C_ACCENT : C_LINE);
        FrameRect(d->hDC, &d->rcItem, line);
        DeleteObject(line);
    }
    wchar_t text[64];
    GetWindowTextW(d->hwndItem, text, 64);
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, primary ? (off ? C_DIM : C_SIDE) : (off ? C_DIM : C_TEXT));
    HGDIOBJ was = SelectObject(d->hDC, primary ? title_font : ui_font);
    RECT r = d->rcItem;
    DrawTextW(d->hDC, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | (d->itemState & ODS_NOACCEL ? DT_HIDEPREFIX : 0));
    SelectObject(d->hDC, was);
}

static LRESULT CALLBACK window_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (HIWORD(wp) != BN_CLICKED)
            break;
        switch (LOWORD(wp)) {
        case ID_SKINS_TEXT:                                 /* a box's words tick it too */
        case ID_DESKTOP_TEXT: {
            HWND box = LOWORD(wp) == ID_SKINS_TEXT ? skins_box : desktop_box;
            if (IsWindowEnabled(box))
                SendMessageW(box, BM_SETCHECK, SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED ? BST_UNCHECKED
                                                                                                  : BST_CHECKED, 0);
            return 0;
        }
        case ID_BROWSE:
            browse();
            return 0;
        case IDOK:                                          /* Enter */
            if (!IsWindowEnabled(install_btn))
                return 0;
            /* fall through */
        case ID_INSTALL:
            if (finished) {
                open_app();
                DestroyWindow(w);
                return 0;
            }
            if (!auto_update && !read_target()) {
                message(L"Pick a folder on a drive (like C:\\Users\\you\\Games\\LimbusPrivateServer), "
                        L"with a path shorter than 150 characters.", MB_ICONWARNING);
                return 0;
            }
            want_skins = IsDlgButtonChecked(w, ID_SKINS) == BST_CHECKED;
            want_desktop = IsDlgButtonChecked(w, ID_DESKTOP) == BST_CHECKED;
            InterlockedExchange(&stop_asked, 0);
            set_busy(1);
            status(updating ? L"Updating..." : L"Installing...");
            HANDLE t = CreateThread(NULL, 0, install_thread, NULL, 0, NULL);
            if (t)
                CloseHandle(t);
            else
                set_busy(0);
            return 0;
        case ID_CLOSE:
            SendMessageW(w, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    case WM_TIMER:
        sun_frame();
        {
            RECT br = around(bar, 1);
            InvalidateRect(w, &br, FALSE);
        }
        {
            RECT pr = {0, 0, sun_w, sun_h};
            InvalidateRect(w, &pr, FALSE);
        }
        return 0;
    case WM_ERASEBKGND: {                                   /* the right side only: the panel paints itself */
        RECT r;
        GetClientRect(w, &r);
        r.left = sun_w;
        FillRect((HDC)wp, &r, side_brush);
        return 1;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        if (sun_dc)
            BitBlt(dc, 0, 0, sun_w, sun_h, sun_dc, 0, 0, SRCCOPY);
        HBRUSH line = CreateSolidBrush(C_LINE);
        HWND framed[] = {GetDlgItem(w, ID_ABOUT), dir_edit, bar};
        for (int i = 0; i < 3; i++) {                      /* the fields: dark, a thin line round them */
            RECT r = around(framed[i], framed[i] == dir_edit ? S(5) : 1);
            FillRect(dc, &r, framed[i] == bar ? side_brush : field_brush);
            FrameRect(dc, &r, line);
        }
        DeleteObject(line);
        RECT done = around(bar, 0);                         /* the bar itself, drawn here: amber as far as it got */
        done.right = done.left + (done.right - done.left) * sun_pct / 100;
        if (sun_pct > 0) {
            HBRUSH amber = CreateSolidBrush(C_ACCENT);
            FillRect(dc, &done, amber);
            DeleteObject(amber);
        }
        EndPaint(w, &ps);
        return 0;
    }
    case WM_PROGRESS: {
        sun_pct = (int)wp;
        SendMessageW(bar, PBM_SETPOS, wp, 0);
        wchar_t *what = (wchar_t *)lp;
        if (what) {
            status(what);
            free(what);
        }
        return 0;
    }
    case WM_DONE:
        set_busy(0);
        if (wp) {
            finished = 1;
            sun_pct = 100;
            if (auto_update) {                              /* the menu asked: straight back to it */
                DestroyWindow(w);
                return 0;
            }
            SetDlgItemTextW(w, ID_ABOUT, done_text);
            SetWindowTextW(install_btn, L"&Open the app");
            SetWindowTextW(close_btn, L"&Close");
            EnableWindow(browse_btn, FALSE);
            EnableWindow(dir_edit, FALSE);
            EnableWindow(skins_box, FALSE);
            EnableWindow(desktop_box, FALSE);
            EnableWindow(skins_text, FALSE);
            EnableWindow(desktop_text, FALSE);
            status(updating ? L"Updated." : L"Installed.");
            SetFocus(install_btn);
        } else {
            sun_pct = 0;
            SendMessageW(bar, PBM_SETPOS, 0, 0);
            status(updating ? L"Not updated - the install you have still works." : L"Not installed - see the message.");
            MessageBoxW(w, done_text, TITLE, MB_OK | MB_ICONWARNING);
        }
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
        if ((HWND)lp == GetDlgItem(w, ID_ABOUT) || (HWND)lp == dir_edit) {
            SetBkColor((HDC)wp, C_FIELD);
            SetTextColor((HDC)wp, IsWindowEnabled((HWND)lp) || (HWND)lp != dir_edit ? C_TEXT : C_DIM);
            return (LRESULT)field_brush;
        }
        SetBkMode((HDC)wp, TRANSPARENT);
        SetBkColor((HDC)wp, C_SIDE);
        SetTextColor((HDC)wp, (HWND)lp == title_label ? C_ACCENT
                              : (HWND)lp == status_label || !IsWindowEnabled((HWND)lp) ? C_DIM : C_TEXT);
        return (LRESULT)side_brush;
    case WM_DRAWITEM:
        draw_button((const DRAWITEMSTRUCT *)lp);
        return TRUE;
    case WM_CLOSE:
        if (busy) {                                         /* a download stops; copying in doesn't */
            if (stoppable) {
                InterlockedExchange(&stop_asked, 1);
                status(L"Stopping...");
            }
            return 0;
        }
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        KillTimer(w, 1);
        if (auto_update)                                    /* the new app, or the one there was */
            open_app();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static int window(HINSTANCE inst)
{
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    HDC screen = GetDC(NULL);
    if (screen) {
        dpi = GetDeviceCaps(screen, LOGPIXELSX);
        ReleaseDC(NULL, screen);
    }
    if (dpi < 96) dpi = 96;
    NONCLIENTMETRICSW ncm;
    ncm.cbSize = sizeof ncm;
    LOGFONTW big;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0)) {
        ui_font = CreateFontIndirectW(&ncm.lfMessageFont);
        big = ncm.lfMessageFont;
        big.lfHeight = big.lfHeight * 3 / 2;
        big.lfWeight = FW_BOLD;
        title_font = CreateFontIndirectW(&big);
    } else {
        ui_font = title_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    }
    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = window_proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    side_brush = CreateSolidBrush(C_SIDE);
    field_brush = CreateSolidBrush(C_FIELD);                                /* WM_ERASEBKGND paints the right side */
    wc.lpszClassName = L"LimbusPrivateServerSetup";
    RegisterClassW(&wc);
    RECT r = {0, 0, S(WIN_W), S(WIN_H)};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&r, style, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    int sx = GetSystemMetrics(SM_CXSCREEN), sy = GetSystemMetrics(SM_CYSCREEN);
    win = CreateWindowExW(0, wc.lpszClassName, TITLE, style, (sx - ww) / 2, (sy - wh) / 2, ww, wh, NULL, NULL, inst, NULL);
    if (!win)
        return 1;
    sun_init(S(PANEL_W), S(WIN_H));
    wchar_t dir[MAX_PATH];
    if (auto_update)
        wcscpy(dir, target);
    else
        default_dir(dir);
    sun_say(updating ? L"Ready to update." : L"Ready to install.");
    sun_frame();
    int x = S(PANEL_W) + S(20), cw = S(WIN_W) - x - S(20);
    HMODULE ux = LoadLibraryW(L"uxtheme.dll"), dwm = LoadLibraryW(L"dwmapi.dll");
    typedef HRESULT (WINAPI *theme_fn)(HWND, LPCWSTR, LPCWSTR);
    typedef HRESULT (WINAPI *dwm_fn)(HWND, DWORD, LPCVOID, DWORD);
    theme_fn theme = ux ? (theme_fn)(void *)GetProcAddress(ux, "SetWindowTheme") : NULL;
    dwm_fn dwm_set = dwm ? (dwm_fn)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute") : NULL;
    BOOL dark = TRUE;
    if (dwm_set)                                          /* a dark title bar (Windows 10 2004 and later) */
        dwm_set(win, 20, &dark, sizeof dark);
    title_label = control(L"STATIC", updating ? L"Update Limbus Private Server" : L"Limbus Private Server", SS_LEFT, x,
                          S(16), cw, S(32), 0);
    SendMessageW(title_label, WM_SETFONT, (WPARAM)title_font, TRUE);
    HWND about = control(L"EDIT", ABOUT, ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_TABSTOP, x + 1, S(56) + 1, cw - 2,
                         S(262) - 2, ID_ABOUT);
    SendMessageW(about, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(10), S(8)));
    if (theme)
        theme(about, L"DarkMode_Explorer", NULL);          /* its scroll bar dark too (Windows 10 and later) */
    control(L"STATIC", updating ? L"Installed in (your save, keys and friend settings stay):" : L"Install to:",
            SS_LEFT, x, S(330), cw, S(18), 0);
    dir_edit = control(L"EDIT", dir, WS_TABSTOP | ES_AUTOHSCROLL, x + S(5), S(355), cw - S(106), S(18), ID_DIR);
    browse_btn = control(L"BUTTON", L"&Browse...", WS_TABSTOP | BS_OWNERDRAW, x + cw - S(88), S(350), S(88), S(28), ID_BROWSE);
    skins_box = control(L"BUTTON", L"", WS_TABSTOP | BS_AUTOCHECKBOX, x, S(388), S(18), S(20), ID_SKINS);
    skins_text = control(L"STATIC", L"Turn every custom ID on (pick them later in Custom IDs && allies)", SS_LEFT | SS_NOTIFY,
                         x + S(22), S(390), cw - S(22), S(18), ID_SKINS_TEXT);
    desktop_box = control(L"BUTTON", L"", WS_TABSTOP | BS_AUTOCHECKBOX, x, S(412), S(18), S(20), ID_DESKTOP);
    desktop_text = control(L"STATIC", L"A shortcut on the desktop", SS_LEFT | SS_NOTIFY, x + S(22), S(414), cw - S(22), S(18),
                           ID_DESKTOP_TEXT);
    CheckDlgButton(win, ID_SKINS, BST_CHECKED);
    CheckDlgButton(win, ID_DESKTOP, BST_CHECKED);
    bar = CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD, x + 1, S(446) + 1, cw - 2, S(8) - 2,  /* kept hidden: */
                          win, (HMENU)ID_BAR, inst, NULL);                       /* WM_PAINT draws it */
    SendMessageW(bar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    status_label = control(L"STATIC", auto_update ? L"Waiting for the app to close..."
                                                  : L"Ready. Limbus should have been started once through Steam.",
                           SS_LEFT, x, S(464), cw, S(18), ID_STATUS);
    install_btn = control(L"BUTTON", updating ? L"&Update" : L"&Install", WS_TABSTOP | BS_OWNERDRAW,
                          x + cw - S(232), S(492), S(124), S(34), ID_INSTALL);
    if (updating) {                                       /* the choices made at install time stand */
        ShowWindow(skins_box, SW_HIDE);
        ShowWindow(desktop_box, SW_HIDE);
        ShowWindow(skins_text, SW_HIDE);
        ShowWindow(desktop_text, SW_HIDE);
    }
    if (auto_update) {
        EnableWindow(dir_edit, FALSE);
        EnableWindow(browse_btn, FALSE);
    }
    close_btn = control(L"BUTTON", L"Cancel", WS_TABSTOP | BS_OWNERDRAW, x + cw - S(100), S(492), S(100), S(34), ID_CLOSE);
    ShowWindow(win, SW_SHOWNORMAL);
    SetForegroundWindow(win);
    SetFocus(install_btn);
    SetTimer(win, 1, 33, NULL);                             /* the sun: about 30 frames a second */
    if (auto_update)
        PostMessageW(win, WM_COMMAND, MAKEWPARAM(ID_INSTALL, BN_CLICKED), 0);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0)
        if (!IsDialogMessageW(win, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    sun_free();
    return finished ? 0 : 1;
}

/* The argument after flag in cmdline (quoted or not), into out. */
static int arg_after(const wchar_t *cmdline, const wchar_t *flag, wchar_t *out)
{
    const wchar_t *p = wcsstr(cmdline, flag);
    if (!p)
        return 0;
    p += wcslen(flag);
    while (*p == L' ') p++;
    wchar_t end = L' ';
    if (*p == L'"') { end = L'"'; p++; }
    int i = 0;
    while (*p && *p != end && i < MAX_PATH - 1) out[i++] = *p++;
    out[i] = 0;
    return i > 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev; (void)show;
    DWORD n = GetModuleFileNameW(NULL, self_path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return 1;
    wchar_t dir[MAX_PATH], pid[32], stand_in[128];
    if (GetEnvironmentVariableW(L"LIMBUS_GITHUB", stand_in, 128) && !wcsncmp(stand_in, L"http://127.0.0.1:", 17)
            && stand_in[17] && wcsspn(stand_in + 17, L"0123456789") == wcslen(stand_in + 17))
        wcscpy(github, stand_in);
    int quiet = wcsstr(cmdline, L"--quiet") != NULL;
    if (arg_after(cmdline, L"--uninstall-from", dir)) {
        if (arg_after(cmdline, L"--parent", pid)) {         /* Uninstall.exe itself: gone once it exits */
            HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)wcstoul(pid, NULL, 10));
            if (parent) {
                WaitForSingleObject(parent, 15000);
                CloseHandle(parent);
            }
        }
        return uninstall(dir, quiet);
    }
    if (wcsstr(cmdline, L"--uninstall"))
        return uninstall_from_copy(quiet);
    if (arg_after(cmdline, L"--update", dir)) {
        if (arg_after(cmdline, L"--parent", pid))
            parent_pid = (DWORD)wcstoul(pid, NULL, 10);
        if (!GetFullPathNameW(dir, MAX_PATH, target, NULL))
            return 1;
        updating = auto_update = 1;
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        int rc = window(inst);
        CoUninitialize();
        return rc;
    }
    if (arg_after(cmdline, L"--silent", dir)) {
        silent = 1;
        wchar_t exe[MAX_PATH];
        if (!GetFullPathNameW(dir, MAX_PATH, target, NULL) || _snwprintf(exe, MAX_PATH, L"%ls\\%ls", target, APP_EXE) < 0)
            return 1;
        updating = file_exists(exe);                     /* over an install: the skins chosen stay */
        want_skins = 1;
        want_desktop = 0;
        int rc = install_thread(NULL);
        if (rc) {
            HANDLE e = GetStdHandle(STD_ERROR_HANDLE);
            DWORD put;
            const char *t = utf8(done_text);
            if (e && e != INVALID_HANDLE_VALUE)
                WriteFile(e, t, (DWORD)strlen(t), &put, NULL);
        }
        return rc;
    }
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int rc = window(inst);
    CoUninitialize();
    return rc;
}
