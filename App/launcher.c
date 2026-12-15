/* Limbus Private Server - the Windows app.
 *
 * Starts the server out of sight (no console window), shows a small splash while it comes up, then
 * opens the menu - menu.py on the package's own Python, the same terminal menu Linux has - in a
 * console window of its own. The menu is the app: Play, a friend's server, skins and allies, buffs
 * and the Mirror Dungeon, accounts, items and IDs, hosting, logs and updates. While it is open this
 * program tells the server so every few seconds; once it is closed the server stops by itself,
 * unless Limbus is running or hosting is on. Opening the app again brings the open menu to the front.
 *
 *   --restart     wait for the running server to stop, start it again, open nothing (the server
 *                 asks for this when hosting is turned on or off)
 *   --no-window   start the server only (tests)
 *
 * Build (any OS):  zig rc /fo app.res app.rc
 *                  zig cc -target x86_64-windows-gnu -O2 -municode -Wl,--subsystem,windows launcher.c \
 *                      app.res -lws2_32 -liphlpapi -lshell32 -ladvapi32 -luser32 -lgdi32 -o "Limbus Private Server.exe"
 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <shellapi.h>
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PORT 3000
static const wchar_t *TITLE = L"Limbus Private Server";

static wchar_t here[MAX_PATH];                 /* this exe's folder, with a trailing backslash */
static HANDLE server_proc;                     /* the server we started, to notice it quitting */

static int exists(const wchar_t *path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void say(const wchar_t *text)
{
    MessageBoxW(NULL, text, TITLE, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

/* Something listens on 127.0.0.1:3000. A closed local port refuses at once, so no timeout. */
static int server_up(void)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return 0;
    struct sockaddr_in a;
    ZeroMemory(&a, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int up = connect(s, (struct sockaddr *)&a, sizeof a) == 0;
    closesocket(s);
    return up;
}

static int server_quit(void)
{
    return server_proc && WaitForSingleObject(server_proc, 0) == WAIT_OBJECT_0;
}

/* The program listening on 127.0.0.1:PORT, by file name, into out; 0 if it can't be told. */
static int port_owner(wchar_t *out, DWORD cap)
{
    ULONG size = 0;
    out[0] = 0;
    if (GetExtendedTcpTable(NULL, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER)
        return 0;
    MIB_TCPTABLE_OWNER_PID *t = malloc(size);
    if (!t)
        return 0;
    DWORD pid = 0;
    if (GetExtendedTcpTable(t, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) == NO_ERROR)
        for (DWORD i = 0; i < t->dwNumEntries && !pid; i++)
            if (ntohs((u_short)t->table[i].dwLocalPort) == PORT
                && (t->table[i].dwLocalAddr == htonl(INADDR_LOOPBACK) || t->table[i].dwLocalAddr == INADDR_ANY))
                pid = t->table[i].dwOwningPid;
    free(t);
    if (!pid)
        return 0;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    wchar_t path[MAX_PATH];
    DWORD n = MAX_PATH;
    int ok = p && QueryFullProcessImageNameW(p, 0, path, &n);
    if (p)
        CloseHandle(p);
    const wchar_t *name = ok ? wcsrchr(path, L'\\') : NULL;
    if (ok)
        _snwprintf(out, cap, L"%ls (process %lu)", name ? name + 1 : path, pid);
    else
        _snwprintf(out, cap, L"process %lu", pid);
    out[cap - 1] = 0;
    return 1;
}

static int wait_for(int up, int seconds)
{
    for (int i = 0; i < seconds * 4; i++) {
        if (server_up() == up)
            return 1;
        if (up && server_quit())
            return 0;
        Sleep(250);
    }
    return 0;
}

/* 1 started, 0 Windows refused, -1 not there */
static int start_server(void)
{
    wchar_t exe[MAX_PATH], dir[MAX_PATH], cmd[MAX_PATH + 2];
    if (_snwprintf(dir, MAX_PATH, L"%lsserver", here) < 0
        || _snwprintf(exe, MAX_PATH, L"%lsserver\\Server.exe", here) < 0
        || _snwprintf(cmd, MAX_PATH + 2, L"\"%ls\"", exe) < 0)
        return -1;
    if (!exists(exe))
        return -1;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, dir, &si, &pi))
        return 0;
    CloseHandle(pi.hThread);
    server_proc = pi.hProcess;
    return 1;
}

/* The server couldn't read Limbus's own data (never started on this PC, say): it leaves the
 * reason in server\game-data-error.txt. Shows it and returns 1, or 0 if there is none. */
static int game_data_error(void)
{
    wchar_t path[MAX_PATH];
    if (_snwprintf(path, MAX_PATH, L"%lsserver\\game-data-error.txt", here) < 0)
        return 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    char buf[2048];
    DWORD n = 0;
    ReadFile(f, buf, sizeof buf - 1, &n, NULL);
    CloseHandle(f);
    wchar_t text[2048];
    int len = MultiByteToWideChar(CP_UTF8, 0, buf, (int)n, text, 2047);
    if (len <= 0)
        return 0;
    text[len] = 0;
    MessageBoxW(NULL, text, TITLE, MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    return 1;
}

/* ---- the splash: icon, name and a thin line while the server starts, in the theme's colours ---- */

static HWND splash;
static HFONT font_title, font_sub;
static HICON splash_icon;
static int splash_tick, dpi = 96;
static COLORREF col_bg = RGB(0, 0, 0), col_fg = RGB(0xf2, 0xf2, 0xf2), col_accent = RGB(0x7f, 0xa7, 0xd4);
#define S(x) MulDiv((x), dpi, 96)

static void fill(HDC dc, int l, int t, int r, int b, COLORREF c)
{
    RECT rc = {l, t, r, b};
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

static COLORREF mix(COLORREF a, COLORREF b, int pct_a)
{
    return RGB((GetRValue(a) * pct_a + GetRValue(b) * (100 - pct_a)) / 100,
               (GetGValue(a) * pct_a + GetGValue(b) * (100 - pct_a)) / 100,
               (GetBValue(a) * pct_a + GetBValue(b) * (100 - pct_a)) / 100);
}

/* "#rrggbb" after "key":" in the theme file, or `fallback`. */
static COLORREF theme_hex(const char *text, const char *key, COLORREF fallback)
{
    char pat[32];
    _snprintf(pat, sizeof pat, "\"%s\":\"#", key);
    const char *at = strstr(text, pat);
    unsigned v;
    if (!at || sscanf(at + strlen(pat), "%6x", &v) != 1)
        return fallback;
    return RGB((v >> 16) & 255, (v >> 8) & 255, v & 255);
}

/* An older mod menu's Appearance setting (server\theme.json), if one was saved: background and accent.
 * Black if unset. */
static void splash_theme(void)
{
    wchar_t path[MAX_PATH];
    if (_snwprintf(path, MAX_PATH, L"%lsserver\\theme.json", here) < 0)
        return;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    char text[1024];
    DWORD n = 0;
    ReadFile(f, text, sizeof text - 1, &n, NULL);
    CloseHandle(f);
    text[n] = 0;
    if (strstr(text, "\"bg\":\"white\"") || (strstr(text, "\"bg\":\"picture\"") && strstr(text, "\"tone\":\"light\"")))
        col_bg = RGB(255, 255, 255);
    else if (strstr(text, "\"bg\":\"colour\""))
        col_bg = theme_hex(text, "colour", col_bg);
    int light = GetRValue(col_bg) * 299 + GetGValue(col_bg) * 587 + GetBValue(col_bg) * 114 > 150000;
    col_fg = light ? RGB(0x11, 0x11, 0x11) : RGB(0xf2, 0xf2, 0xf2);
    col_accent = theme_hex(text, "accent", col_accent);
}

static void splash_draw(HDC dc, RECT rc)
{
    fill(dc, 0, 0, rc.right, rc.bottom, mix(col_fg, col_bg, 18));                    /* hairline */
    fill(dc, 1, 1, rc.right - 1, rc.bottom - 1, col_bg);
    if (splash_icon)
        DrawIconEx(dc, S(24), S(28), splash_icon, S(32), S(32), 0, NULL, DI_NORMAL);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, font_title);
    SetTextColor(dc, col_fg);
    TextOutW(dc, S(70), S(26), TITLE, (int)wcslen(TITLE));
    SelectObject(dc, font_sub);
    SetTextColor(dc, mix(col_fg, col_bg, 60));
    TextOutW(dc, S(70), S(48), L"Starting the server", 19);
    /* a thin line along the bottom, a short stretch of accent moving slowly along it */
    int l = 1, r = rc.right - 1, t = rc.bottom - S(3), b = rc.bottom - 1;
    fill(dc, l, t, r, b, mix(col_fg, col_bg, 10));
    int seg = (r - l) / 4, pos = (splash_tick * S(2)) % (r - l + seg) - seg;
    int bl = l + pos < l ? l : l + pos, br = l + pos + seg > r ? r : l + pos + seg;
    if (br > bl)
        fill(dc, bl, t, br, b, col_accent);
}

static LRESULT CALLBACK splash_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        splash_tick++;
        InvalidateRect(w, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTCAPTION;                      /* drag it anywhere */
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT rc;
        GetClientRect(w, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        splash_draw(mem, rc);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(w, &ps);
        return 0;
    }
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void splash_open(HINSTANCE inst)
{
    HDC screen = GetDC(NULL);
    if (screen) {
        dpi = GetDeviceCaps(screen, LOGPIXELSY);
        ReleaseDC(NULL, screen);
    }
    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = splash_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_APPSTARTING);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"LimbusPrivateServerSplash";
    if (!RegisterClassW(&wc))
        return;
    splash_theme();
    int w = S(380), h = S(92);
    splash = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, TITLE, WS_POPUP,
                             (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2,
                             w, h, NULL, NULL, inst, NULL);
    if (!splash)
        return;                                /* no display to show it on: carry on without */
    font_title = CreateFontW(-S(15), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    font_sub = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    splash_icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, S(32), S(32), LR_DEFAULTCOLOR);
    ShowWindow(splash, SW_SHOWNORMAL);
    UpdateWindow(splash);
    SetForegroundWindow(splash);
    SetTimer(splash, 1, 16, NULL);
}

/* Keep the splash drawn and answering for `ms`, or until the server is up (with up != 0). */
static int pump(DWORD ms, int up)
{
    DWORD start = GetTickCount();
    while (GetTickCount() - start < ms) {
        if (up && server_up())
            return 1;
        if (up && server_quit())
            return 0;
        DWORD left = ms - (GetTickCount() - start);
        MsgWaitForMultipleObjects(0, NULL, FALSE, left < 250 ? left : 250, QS_ALLINPUT);
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    return up ? server_up() : 1;
}

static void splash_close(void)
{
    if (!splash)
        return;
    KillTimer(splash, 1);
    DestroyWindow(splash);
    splash = NULL;
    if (font_title) DeleteObject(font_title);
    if (font_sub) DeleteObject(font_sub);
    if (splash_icon) DestroyIcon(splash_icon);
}

/* ---------------------------------------------------------------- the server's API */

/* One request to the server: method, path, JSON body (or NULL). The response body (UTF-8, NUL
 * ended) goes to out; returns the HTTP status, or 0 when the server didn't answer. */
static int http_wait(const char *method, const char *path, const char *body, char *out, int cap, DWORD ms)
{
    out[0] = 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms);
    struct sockaddr_in a;
    ZeroMemory(&a, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) {
        closesocket(s);
        return 0;
    }
    char req[4096];
    int n = snprintf(req, sizeof req,
                     "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-Mirror: 1\r\nConnection: close\r\n"
                     "Content-Type: application/json\r\nContent-Length: %d\r\n\r\n%s",
                     method, path, PORT, body ? (int)strlen(body) : 0, body ? body : "");
    if (n <= 0 || n >= (int)sizeof req || send(s, req, n, 0) != n) {
        closesocket(s);
        return 0;
    }
    static char resp[16384];
    int got = 0, r;
    while (got < (int)sizeof resp - 1 && (r = recv(s, resp + got, sizeof resp - 1 - got, 0)) > 0)
        got += r;
    closesocket(s);
    resp[got] = 0;
    int code = 0;
    if (sscanf(resp, "HTTP/1.%*d %d", &code) != 1)
        return 0;
    char *b = strstr(resp, "\r\n\r\n");
    if (b) {
        b += 4;
        if (strstr(resp, "chunked")) {                     /* one chunk is all these answers need */
            char *nl = strstr(b, "\r\n");
            if (nl) b = nl + 2;
        }
        snprintf(out, cap, "%s", b);
    }
    return code;
}

static int http(const char *method, const char *path, const char *body, char *out, int cap)
{
    return http_wait(method, path, body, out, cap, 3000);
}

/* What answers on the port is this app's own server (its /launcher API), not some other program. */
static int ours(void)
{
    static char body[16384];
    for (int i = 0; i < 3; i++) {               /* a server still starting may not answer yet */
        if (http_wait("GET", "/launcher/api/state", NULL, body, sizeof body, 5000) == 200 && strstr(body, "\"play\""))
            return 1;
        Sleep(1000);
    }
    return 0;
}

/* ---------------------------------------------------------------- the menu */

static const wchar_t *APP_MUTEX = L"Local\\LimbusPrivateServerApp";

/* The open menu's window to the front: the app was opened again. */
static void show_menu(void)
{
    HWND w = FindWindowW(NULL, TITLE);
    if (!w)
        return;
    if (IsIconic(w))
        ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
}

/* The menu (menu.py on python\python.exe) in a console window of its own, until it closes; every
 * few seconds the server hears the app is still open. 0 once it has closed; -1 without python.exe,
 * -2 when Windows wouldn't start it. */
static int run_menu(void)
{
    wchar_t py[MAX_PATH], cmd[MAX_PATH * 3], pid[32];
    if (_snwprintf(py, MAX_PATH, L"%lspython\\python.exe", here) < 0 || !exists(py)
        || _snwprintf(cmd, MAX_PATH * 3, L"\"%ls\" -I -X utf8 \"%lsmenu.py\"", py, here) < 0)
        return -1;
    _snwprintf(pid, 32, L"%lu", (unsigned long)GetCurrentProcessId());
    SetEnvironmentVariableW(L"LIMBUS_APP_PID", pid);       /* the menu's Update waits for this app to close */
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    si.lpTitle = (LPWSTR)TITLE;
    if (!CreateProcessW(py, cmd, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, here, &si, &pi))
        return -2;
    CloseHandle(pi.hThread);
    splash_close();
    static char body[16384];
    while (WaitForSingleObject(pi.hProcess, 5000) == WAIT_TIMEOUT)
        http("GET", "/launcher/api/state", NULL, body, sizeof body);
    CloseHandle(pi.hProcess);
    return 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev; (void)show;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return 1;
    DWORD n = GetModuleFileNameW(NULL, here, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return 1;
    wchar_t *slash = wcsrchr(here, L'\\');
    if (!slash)
        return 1;
    slash[1] = 0;
    wchar_t old_exe[MAX_PATH];                  /* this program as it was before an older app's update */
    if (_snwprintf(old_exe, MAX_PATH, L"%lsLimbus Private Server.exe.old", here) > 0)
        DeleteFileW(old_exe);

    int restart = wcsstr(cmdline, L"--restart") != NULL;
    int headless = wcsstr(cmdline, L"--no-window") != NULL;
    int menu = !restart && !headless;
    if (menu) {
        HANDLE mutex = CreateMutexW(NULL, FALSE, APP_MUTEX);
        if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            show_menu();
            return 0;
        }
    }

    if (restart && !wait_for(0, 30))
        return 1;                              /* the old server never stopped: leave it be */
    if (server_up() && !ours()) {
        wchar_t who[MAX_PATH + 32], text[1024];
        if (port_owner(who, MAX_PATH + 32))
            _snwprintf(text, 1024, L"Another program is using port %d, which the server needs:\n\n    %ls\n\n"
                       L"Close it (or end it in Task Manager), then open the app again.", PORT, who);
        else
            _snwprintf(text, 1024, L"Another program is using port %d, which the server needs.\n\nClose it, then open "
                       L"the app again. To see which one, run in a command prompt:\n    netstat -ano | findstr :%d", PORT, PORT);
        text[1023] = 0;
        say(text);
        return 1;
    }
    if (!server_up()) {
        switch (start_server()) {
        case -1:
            say(L"server\\Server.exe is missing.\n\nInstall again with LimbusPrivateServer-Setup.exe (your save stays).");
            return 1;
        case 0:
            say(L"Windows wouldn't start the server (server\\Server.exe).\n\nYour antivirus may have "
                L"blocked it - README.txt explains why it can look suspicious.");
            return 1;
        }
        if (menu)
            splash_open(inst);
        if (!(splash ? pump(90000, 1) : wait_for(1, 90))) {
            splash_close();
            if (game_data_error())
                return 1;
            say(L"The server didn't start.\n\nAnother program may be using port 3000, or the install is "
                L"incomplete. The server's log is in server\\logs.");
            return 1;
        }
    }
    int ran = menu ? run_menu() : 0;
    if (ran < 0) {
        splash_close();
        say(ran == -1 ? L"The menu needs the app's own Python (the python folder), which isn't here.\n\nInstall again "
                        L"with LimbusPrivateServer-Setup.exe (your save stays)."
                      : L"Windows wouldn't start the menu (python\\python.exe).\n\nYour antivirus may have blocked "
                        L"it - README.txt explains why it can look suspicious.");
    }
    splash_close();
    WSACleanup();
    return 0;
}
