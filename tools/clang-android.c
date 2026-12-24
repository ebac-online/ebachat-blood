// Blood's C compiler for a phone (BLOOD_CC of tools/build-android.sh): the NDK's clang, for the oldest Android the app runs on.
// What Blood links as a program becomes the library an Android app is made of: $EB_ANDROID_WITH names the rest of the link (our C
// layer's objects, the system's libraries).
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char line[1 << 20]; static size_t at;
static void add(const char *a) {
    at += (size_t)snprintf(line + at, sizeof line - at, strpbrk(a, " \t") ? "\"%s\" " : "%s ", a);
    if (at >= sizeof line) { fputs("too long\n", stderr); exit(1); }
}
int main(int argc, char **argv) {
    const char *cc = getenv("EB_NDK_CLANG"), *with = getenv("EB_ANDROID_WITH"); bool compile = false, link = false;
    if (!cc || !with) { fputs("EB_NDK_CLANG or EB_ANDROID_WITH is not set: run tools/build-android.sh\n", stderr); return 1; }
    add(cc);
    for (int i = 1; i < argc; i++) { compile = compile || !strcmp(argv[i], "-c") || !strcmp(argv[i], "-E"); link = link || argv[i][0] == '@'; }
    for (int i = 1; i < argc; i++) add(strncmp(argv[i], "--target=", 9) ? argv[i] : "--target=aarch64-linux-android26"); // Blood itself says 28
    if (link && !compile) add(with);
    STARTUPINFOA si = { .cb = sizeof si }; PROCESS_INFORMATION pi; DWORD code = 1;
    GetStartupInfoA(&si);
    if (!CreateProcessA(cc, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) { fprintf(stderr, "%s did not start\n", cc); return 1; }
    WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code);
    return (int)code;
}
