// The compiler of tools/build-mac.sh, as Blood's BLOOD_CC: Blood's own code becomes Mach-O objects here, on Windows; what needs
// Apple's headers (the .m and .c files of the packages) and the link wait for the Mac. So a source of theirs gives an empty
// object, and the link puts all objects into one archive, $EB_MAC_OUT. Blood then wants to sign its program and can't: no matter.
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define OLDEST "13.0" // macOS; Blood itself says 15.0

static char line[1 << 20];
static int run(const char *tool, const char *args) {
    static char exe[4096];
    if (!SearchPathA(NULL, tool, NULL, sizeof exe, exe, NULL)) { fprintf(stderr, "no %s on PATH\n", tool); return 1; }
    snprintf(line, sizeof line, "\"%s\" %s", exe, args);
    STARTUPINFOA si = { .cb = sizeof si }; PROCESS_INFORMATION pi; DWORD code = 1;
    GetStartupInfoA(&si);
    if (!CreateProcessA(exe, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) { fprintf(stderr, "%s did not start\n", tool); return 1; }
    WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code);
    return (int)code;
}
static char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f);
    char *s = malloc(*n + 1); *n = fread(s, 1, *n, f); s[*n] = 0; fclose(f);
    return s;
}
static size_t hex(const char *s) { size_t n = 0; while ((s[n] >= '0' && s[n] <= '9') || (s[n] >= 'a' && s[n] <= 'f')) n++; return n; }

// x86-64 Mach-O has no difference between a place here and a symbol of another object, and that is how Blood's tables name
// the functions (for a trap's message). Each piece gets its own copy of the name, read off the function's symbol.
typedef struct { char id[33]; const char *name; size_t n; } Fn;
static bool own_names(const char *in, const char *out) {
    static const char ext[] = " = external hidden constant i8";
    size_t len, n = 0, cap = 0; char *s = slurp(in, &len); Fn *fn = NULL;
    FILE *f = s ? fopen(out, "wb") : NULL;
    if (!f) return false;
    for (char *p = s; (p = strstr(p, "@\"blood$"));) { // @"blood$std.text.join_<50 or more hex>$<32 hex>"
        p += 8; char *q = p + strcspn(p, "\"\n"), *d = q;
        while (d > p && d[-1] != '$') d--;
        if (d == p || hex(d) != 32 || d + 32 != q) continue;
        char *e = d - 1; for (char *u = e; u-- > p;) if (*u == '_') { if (hex(u + 1) >= 50) e = u; break; }
        if (n == cap) fn = realloc(fn, (cap = cap ? cap * 2 : 1024) * sizeof *fn);
        memcpy(fn[n].id, d, 32); fn[n].id[32] = 0; fn[n].name = p; fn[n++].n = (size_t)(e - p);
        p = q;
    }
    for (char *p = s, *nl; *p; p = nl) {
        nl = p + strcspn(p, "\n"); nl += *nl == '\n';
        if (!strncmp(p, "@.fn_", 5) && hex(p + 5) == 32 && !strncmp(p + 37, ext, sizeof ext - 1)) {
            const Fn *g = NULL; for (size_t i = 0; i < n && !g; i++) if (!memcmp(fn[i].id, p + 5, 32)) g = fn + i;
            const char *name = g ? g->name : "?"; size_t k = g ? g->n : 1;
            fprintf(f, "%.37s = private unnamed_addr constant [%zu x i8] c\"%.*s\\00\", align 1\n", p, k + 1, (int)k, name);
        } else fwrite(p, 1, (size_t)(nl - p), f);
    }
    return !fclose(f);
}

static char args[1 << 20]; static size_t at;
static void arg(const char *a) { at += (size_t)snprintf(args + at, sizeof args - at, strpbrk(a, " \t") ? "\"%s\" " : "%s ", a); if (at >= sizeof args) { fputs("too long\n", stderr); exit(1); } }
static bool ends(const char *s, const char *e) { size_t n = strlen(s), k = strlen(e); return n >= k && !strcmp(s + n - k, e); }

int main(int argc, char **argv) {
    bool compile = false, intel = false, look = false; const char *out = NULL, *src = NULL, *deps = NULL; static char target[64], tmp[4096];
    const char *log = getenv("MACLOG");
    if (log) { FILE *f = fopen(log, "ab"); if (f) { fprintf(f, "%s\n", GetCommandLineA()); fclose(f); } }
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c")) compile = true;
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "-E")) look = true;
        else if (!strcmp(argv[i], "-MF") && i + 1 < argc) deps = argv[++i];
        else if (!strncmp(argv[i], "--target=", 9)) intel = !strncmp(argv[i] + 9, "x86_64", 6);
        else if (argv[i][0] != '-' && (ends(argv[i], ".ll") || ends(argv[i], ".m") || ends(argv[i], ".c") || ends(argv[i], ".S") || ends(argv[i], ".mm"))) src = argv[i];
    }
    snprintf(target, sizeof target, "--target=%s-apple-macosx" OLDEST, intel ? "x86_64" : "arm64");
    if (look && src) return 0; // which headers it reads: Apple's among them, so the Mac alone knows
    if (!compile || !out || !src) {
        // The link, or a question (--version): objects make it a link.
        bool objects = false;
        for (int i = 1; i < argc; i++) objects = objects || ends(argv[i], ".o") || argv[i][0] == '@';
        if (!objects || !out) { for (int i = 1; i < argc; i++) arg(argv[i]); return run("clang.exe", args); }
        snprintf(tmp, sizeof tmp, "%s.rsp", out);
        FILE *f = fopen(tmp, "wb"); if (!f) return 1;
        for (int i = 1; i < argc; i++) {
            if (argv[i][0] == '@') { size_t n; char *s = slurp(argv[i] + 1, &n); for (char *t = s ? strtok(s, " \r\n") : NULL; t; t = strtok(NULL, " \r\n")) if (ends(t, ".o") || ends(t, ".o\"") || ends(t, ".a")) fprintf(f, "%s\n", t); }
            else if (argv[i] != out && (ends(argv[i], ".o") || ends(argv[i], ".a"))) { for (char *c = argv[i]; *c; c++) if (*c == '\\') *c = '/'; fprintf(f, "\"%s\"\n", argv[i]); }
        }
        fclose(f);
        const char *to = getenv("EB_MAC_OUT"); if (!to) { fputs("EB_MAC_OUT is not set\n", stderr); return 1; }
        remove(to);
        arg("--format=darwin"); arg("rcs"); arg(to); args[at++] = '@'; arg(tmp);
        int r = run("llvm-ar.exe", args);
        return r;
    }
    if (!ends(src, ".ll")) { // Apple's side: the Mac compiles it
        snprintf(tmp, sizeof tmp, "%s.empty.c", out);
        FILE *f = fopen(tmp, "wb"); if (f) fclose(f);
        if (deps && (f = fopen(deps, "wb"))) { fprintf(f, "%s: %s\n", out, src); fclose(f); }
        arg(target); arg("-c"); arg("-o"); arg(out); arg(tmp);
        int r = run("clang.exe", args); remove(tmp);
        return r;
    }
    if (intel) { snprintf(tmp, sizeof tmp, "%s.own.ll", src); if (!own_names(src, tmp)) { fprintf(stderr, "%s: can't be read\n", src); return 1; } }
    for (int i = 1; i < argc; i++) arg(argv[i] == src && intel ? tmp : !strncmp(argv[i], "--target=", 9) ? target : argv[i]);
    int r = run("clang.exe", args);
    if (intel && !r) remove(tmp);
    return r;
}
