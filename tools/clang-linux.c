// clang with the Linux sysroot beside this program and the folders pkg-config would name: a package's
// own flags may not point outside it, and Blood takes no sysroot. BLOOD_CC of tools/build-linux.sh.
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <wchar.h>
#define SYS L" -iwithsysroot/usr/include/"
int wmain(void) {
    static wchar_t line[40000], own[4096], cc[4096];
    GetModuleFileNameW(NULL, own, 4096);
    *wcsrchr(own, L'\\') = 0;
    for (wchar_t *p = own; *p; p++) if (*p == L'\\') *p = L'/';
    if (!SearchPathW(NULL, L"clang.exe", NULL, 4096, cc, NULL)) { fputs("no clang.exe on PATH\n", stderr); return 1; }
    const wchar_t *rest = GetCommandLineW(); // past our own name, the rest as it is
    if (*rest == L'"') { rest = wcschr(rest + 1, L'"') + 1; } else rest += wcscspn(rest, L" ");
    _snwprintf(line, 39999, L"\"%ls\" -Wno-unused-command-line-argument --sysroot=\"%ls/linux-sysroot\"" SYS "glib-2.0 -iwithsysroot/usr/lib/x86_64-linux-gnu/glib-2.0/include"
        SYS "gio-unix-2.0" SYS "gdk-pixbuf-2.0" SYS "librsvg-2.0" SYS "cairo" SYS "freetype2" SYS "harfbuzz%ls", cc, own, rest);
    STARTUPINFOW si = { .cb = sizeof si }; PROCESS_INFORMATION pi; DWORD code = 1;
    GetStartupInfoW(&si);
    if (!CreateProcessW(cc, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) { fputs("clang did not start\n", stderr); return 1; }
    WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code);
    return (int)code;
}
