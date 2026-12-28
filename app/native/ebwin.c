// EBAChat's Windows layer: what Blood has no package for, over the system's own libraries.
// Work runs on a small thread pool; results come back through one queue that the UI thread
// empties (eb_next, eb_data). Nothing here calls back into Blood.
#define COBJMACROS
#define NOMINMAX
#define INITGUID
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>
#include <winhttp.h>
#include <wincodec.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <knownfolders.h>
#include <wincred.h>
#include <spellcheck.h>
#include <dwmapi.h>
#include <process.h>
#include <shellscalingapi.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ebwin.h"
#include "pack.h"
#pragma comment(linker, "/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup") // no console window next to the app's
#pragma comment(lib, "app/native/icons.lib") // icons.rc, compiled: llvm-rc /FO icons.res icons.rc, renamed so the linker takes it
void eb_mark_window(HWND h);

#pragma comment(lib, "winhttp")

// From the UI toolkit's shell (vendor/ui/win/shell_win.c).
extern LRESULT (*ebac_win_hook)(HWND, UINT, WPARAM, LPARAM, bool *);
extern uint64_t ui_win_post_wake(uint64_t host);
extern void *ui_win_hwnd_for_host(uint64_t host);

// ---------------------------------------------------------------- text and memory

wchar_t *eb_wide(const uint8_t *s, size_t n) {
    if (n > INT_MAX) return NULL;
    int w = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, NULL, 0) : 0;
    wchar_t *out = calloc((size_t)w + 1, sizeof(wchar_t));
    if (out && w) MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, out, w);
    return out;
}

char *eb_utf8(const wchar_t *s, int n, size_t *len) {
    int need = n ? WideCharToMultiByte(CP_UTF8, 0, s, n, NULL, 0, NULL, NULL) : 0;
    char *out = calloc((size_t)(need > 0 ? need : 0) + 1, 1);
    if (out && need > 0) WideCharToMultiByte(CP_UTF8, 0, s, n, out, need, NULL, NULL);
    size_t got = need > 0 ? (size_t)need : 0;
    while (n < 0 && got && out && out[got - 1] == 0) got--;
    if (len) *len = got;
    return out;
}

static char *dup8(const uint8_t *s, size_t n) {
    char *p = malloc(n + 1);
    if (p) { memcpy(p, s, n); p[n] = 0; }
    return p;
}

// ---------------------------------------------------------------- the queue

typedef struct Ev { struct Ev *next; int64_t f[6]; uint8_t *data; size_t len; } Ev;
static SRWLOCK g_ev_mu = SRWLOCK_INIT;
static Ev *g_head, *g_tail, *g_cur;
static volatile LONG64 g_host;

// Takes ownership of data (malloc).
void eb_push(int64_t kind, int64_t id, int64_t a, int64_t b, int64_t c, uint8_t *data, size_t len) {
    Ev *e = calloc(1, sizeof(Ev));
    if (!e) { free(data); return; }
    e->f[0] = kind; e->f[1] = id; e->f[2] = a; e->f[3] = b; e->f[4] = c; e->f[5] = (int64_t)len;
    e->data = data; e->len = len;
    AcquireSRWLockExclusive(&g_ev_mu);
    if (g_tail) g_tail->next = e; else g_head = e;
    g_tail = e;
    ReleaseSRWLockExclusive(&g_ev_mu);
    uint64_t host = (uint64_t)InterlockedCompareExchange64(&g_host, 0, 0);
    if (host) (void)ui_win_post_wake(host);
}

void eb_push_text(int64_t kind, int64_t id, int64_t a, const char *text) {
    size_t n = text ? strlen(text) : 0;
    eb_push(kind, id, a, 0, 0, n ? (uint8_t *)dup8((const uint8_t *)text, n) : NULL, n);
}

// The next result: kind, id, a, b, c, payload length. 0 when there is none.
int32_t eb_next(int64_t *out, size_t n) {
    if (g_cur) { free(g_cur->data); free(g_cur); g_cur = NULL; }
    AcquireSRWLockExclusive(&g_ev_mu);
    Ev *e = g_head;
    if (e) { g_head = e->next; if (!g_head) g_tail = NULL; }
    ReleaseSRWLockExclusive(&g_ev_mu);
    if (!e) return 0;
    g_cur = e;
    for (size_t i = 0; i < n && i < 6; i++) out[i] = e->f[i];
    return (int32_t)e->f[0];
}

uint64_t eb_data(uint64_t from, uint8_t *out, size_t n) {
    if (!g_cur || !g_cur->data || from >= g_cur->len) return 0;
    size_t left = g_cur->len - (size_t)from, k = n < left ? n : left;
    memcpy(out, g_cur->data + from, k);
    return k;
}

// ---------------------------------------------------------------- threads

typedef struct { void (*run)(void *); void *arg; } Job;
static VOID CALLBACK job_cb(PTP_CALLBACK_INSTANCE inst, PVOID p) {
    (void)CallbackMayRunLong(inst);
    Job j = *(Job *)p; free(p);
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    j.run(j.arg);
    if (SUCCEEDED(hr)) CoUninitialize();
}
static TP_CALLBACK_ENVIRON g_env[2];
static INIT_ONCE g_pool_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK pool_init(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o; (void)p; (void)c;
    for (int i = 0; i < 2; i++) {
        InitializeThreadpoolEnvironment(&g_env[i]);
        PTP_POOL pool = CreateThreadpool(NULL);
        if (pool) {
            SetThreadpoolThreadMaximum(pool, i ? 6 : 12); // 0 the API and files, 1 pictures
            SetThreadpoolCallbackPool(&g_env[i], pool);
        }
    }
    return TRUE;
}
bool eb_run(int pool, void (*run)(void *), void *arg) {
    InitOnceExecuteOnce(&g_pool_once, pool_init, NULL, NULL);
    Job *j = malloc(sizeof(Job));
    if (!j) return false;
    *j = (Job){ run, arg };
    if (TrySubmitThreadpoolCallback(job_cb, j, &g_env[pool ? 1 : 0])) return true;
    free(j);
    return false;
}

// ---------------------------------------------------------------- HTTP

#define MAX_BODY (128u * 1024u * 1024u)

static HINTERNET g_session;
static INIT_ONCE g_http_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK http_init(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o; (void)p; (void)c;
    g_session = WinHttpOpen(L"EBAChat", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (!g_session) return TRUE;
    DWORD v = WINHTTP_PROTOCOL_FLAG_HTTP2;
    WinHttpSetOption(g_session, WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL, &v, sizeof v);
    v = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(g_session, WINHTTP_OPTION_DECOMPRESSION, &v, sizeof v);
    v = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(g_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &v, sizeof v)) {
        v = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(g_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &v, sizeof v);
    }
    v = 16;
    WinHttpSetOption(g_session, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &v, sizeof v);
    return TRUE;
}

typedef struct Req {
    int64_t id;
    wchar_t *method, *url, *headers;
    uint8_t *body; size_t body_len;     // the body, or a multipart's part before the file
    uint8_t *tail; size_t tail_len;     // a multipart's part after the file
    wchar_t *file;                      // uploaded between the two
    wchar_t *save;                      // where the answer is written, instead of memory
    int32_t timeout_ms;
    bool outside;                       // an address a message names: never one inside this network
    bool plain;                         // as it lies on the server, not packed for the way: a part of a file
    volatile LONG cancelled;
    HINTERNET h;
    struct Req *next;
} Req;

static SRWLOCK g_req_mu = SRWLOCK_INIT;
static Req *g_reqs;

static void req_link(Req *r) { AcquireSRWLockExclusive(&g_req_mu); r->next = g_reqs; g_reqs = r; ReleaseSRWLockExclusive(&g_req_mu); }
static void req_free(Req *r) {
    AcquireSRWLockExclusive(&g_req_mu);
    for (Req **p = &g_reqs; *p; p = &(*p)->next) if (*p == r) { *p = r->next; break; }
    ReleaseSRWLockExclusive(&g_req_mu);
    free(r->method); free(r->url); free(r->headers); free(r->body); free(r->tail); free(r->file); free(r->save); free(r);
}
// The folder a file is to be in.
static void make_parent(const wchar_t *path) {
    wchar_t dir[MAX_PATH * 2];
    wcsncpy(dir, path, MAX_PATH * 2); dir[MAX_PATH * 2 - 1] = 0;
    PathRemoveFileSpecW(dir);
    if (!PathIsDirectoryW(dir)) SHCreateDirectoryExW(NULL, dir, NULL);
}
// Closing the handle from another thread ends whatever call the worker is in.
void eb_cancel(int64_t id) {
    AcquireSRWLockExclusive(&g_req_mu);
    for (Req *r = g_reqs; r; r = r->next) if (r->id == id) {
        InterlockedExchange(&r->cancelled, 1);
        if (r->h) { WinHttpCloseHandle(r->h); r->h = NULL; }
    }
    ReleaseSRWLockExclusive(&g_req_mu);
}
static bool req_attach(Req *r, HINTERNET h) {
    AcquireSRWLockExclusive(&g_req_mu);
    bool ok = !r->cancelled;
    if (ok) r->h = h;
    ReleaseSRWLockExclusive(&g_req_mu);
    return ok;
}
static void req_detach(Req *r) {
    AcquireSRWLockExclusive(&g_req_mu);
    HINTERNET h = r->h; r->h = NULL;
    ReleaseSRWLockExclusive(&g_req_mu);
    if (h) WinHttpCloseHandle(h);
}

typedef struct { uint8_t *p; size_t len, cap; } Buf;
static bool buf_add(Buf *b, const void *p, size_t n) {
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 16384;
        while (cap < b->len + n) cap *= 2;
        uint8_t *q = realloc(b->p, cap);
        if (!q) return false;
        b->p = q; b->cap = cap;
    }
    memcpy(b->p + b->len, p, n); b->len += n;
    return true;
}

typedef struct { int status; DWORD err; Buf headers, body; } Resp;

static wchar_t *query_header(HINTERNET h, DWORD what, const wchar_t *name) {
    DWORD n = 0;
    WinHttpQueryHeaders(h, what, name, WINHTTP_NO_OUTPUT_BUFFER, &n, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || n > (1u << 20)) return NULL;
    wchar_t *w = calloc(1, n + 2);
    if (w && !WinHttpQueryHeaders(h, what, name, w, &n, WINHTTP_NO_HEADER_INDEX)) { free(w); return NULL; }
    return w;
}

static bool same_origin(const URL_COMPONENTS *a, const URL_COMPONENTS *b) {
    return a->nScheme == b->nScheme && a->nPort == b->nPort && a->dwHostNameLength == b->dwHostNameLength
        && _wcsnicmp(a->lpszHostName, b->lpszHostName, a->dwHostNameLength) == 0;
}

static bool crack(const wchar_t *url, URL_COMPONENTS *u) {
    *u = (URL_COMPONENTS){ .dwStructSize = sizeof *u, .dwSchemeLength = (DWORD)-1, .dwHostNameLength = (DWORD)-1, .dwUrlPathLength = (DWORD)-1, .dwExtraInfoLength = (DWORD)-1 };
    return WinHttpCrackUrl(url, 0, 0, u) && u->dwHostNameLength > 0 && u->dwHostNameLength < 1024;
}

static bool write_all(HINTERNET h, const uint8_t *p, size_t n) {
    while (n) {
        DWORD k = n > 65536 ? 65536 : (DWORD)n, w = 0;
        if (!WinHttpWriteData(h, p, k, &w) || !w) return false;
        p += w; n -= w;
    }
    return true;
}

static bool send_file(Req *r, HINTERNET h, HANDLE f, uint64_t size) {
    uint8_t *buf = malloc(1u << 18);
    if (!buf) return false;
    uint64_t done = 0; ULONGLONG said = 0;
    bool ok = true;
    while (ok && done < size && !r->cancelled) {
        DWORD k = 0;
        if (!ReadFile(f, buf, 1u << 18, &k, NULL) || !k) { ok = false; break; }
        if (k > size - done) k = (DWORD)(size - done);
        ok = write_all(h, buf, k); done += k;
        ULONGLONG now = GetTickCount64();
        if (ok && (now - said > 80 || done == size)) { said = now; eb_push(EB_PROGRESS, r->id, (int64_t)done, (int64_t)size, 1, NULL, 0); }
    }
    free(buf);
    return ok && done == size;
}

static bool internal_ip(const struct sockaddr *a) {
    if (a->sa_family == AF_INET) {
        const uint8_t *b = (const uint8_t *)&((const struct sockaddr_in *)a)->sin_addr;
        return b[0] == 127 || b[0] == 10 || b[0] == 0 || (b[0] == 172 && (b[1] & 0xf0) == 16) || (b[0] == 192 && b[1] == 168) || (b[0] == 169 && b[1] == 254)
            || (b[0] == 100 && (b[1] & 0xc0) == 64) || b[0] >= 224;
    }
    if (a->sa_family == AF_INET6) {
        const uint8_t *b = (const uint8_t *)&((const struct sockaddr_in6 *)a)->sin6_addr;
        static const uint8_t zero[15], mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
        if (!memcmp(b, mapped, 12)) {
            struct sockaddr_in v4 = { .sin_family = AF_INET };
            memcpy(&v4.sin_addr, b + 12, 4);
            return internal_ip((const struct sockaddr *)&v4);
        }
        return (!memcmp(b, zero, 15) && b[15] <= 1) || (b[0] & 0xfe) == 0xfc || (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) || b[0] == 0xff;
    }
    return true;
}
static bool internal_host(const wchar_t *host) {
    wchar_t name[1024];
    wcsncpy_s(name, 1024, host[0] == L'[' ? host + 1 : host, _TRUNCATE);
    wchar_t *end = wcschr(name, L']');
    if (end) *end = 0;
    ADDRINFOW *list = NULL, hint = { .ai_socktype = SOCK_STREAM };
    if (GetAddrInfoW(name, NULL, &hint, &list)) return false; // no such host: the request fails by itself
    bool in = false;
    for (ADDRINFOW *a = list; a; a = a->ai_next) in = in || internal_ip(a->ai_addr);
    FreeAddrInfoW(list);
    return in;
}
// The server's host; when it is inside this network itself, messages may name its neighbours.
static wchar_t g_home[1024]; static SRWLOCK g_home_mu = SRWLOCK_INIT; static int g_home_in = -1;
void eb_home(const uint8_t *host, size_t n) {
    wchar_t *w = eb_wide(host, n);
    AcquireSRWLockExclusive(&g_home_mu);
    wcsncpy_s(g_home, 1024, w ? w : L"", _TRUNCATE); g_home_in = -1;
    ReleaseSRWLockExclusive(&g_home_mu);
    free(w);
}
static bool home_internal(void) {
    AcquireSRWLockExclusive(&g_home_mu);
    if (g_home_in < 0) g_home_in = g_home[0] && internal_host(g_home);
    bool in = g_home_in;
    ReleaseSRWLockExclusive(&g_home_mu);
    return in;
}

// How long the server's name may take, and its taking the connection: a read is tried three times, so a network that swallows
// everything must not hold each try for long.
enum { NAME_MS = 5000, CONNECT_MS = 10000 };

// One request, redirects followed by hand: the token goes only to the server it is for.
static void http_run(Req *r, Resp *out) {
    InitOnceExecuteOnce(&g_http_once, http_init, NULL, NULL);
    wchar_t *url = _wcsdup(r->url), *method = _wcsdup(r->method);
    bool with_headers = true, with_body = true;
    HANDLE file = INVALID_HANDLE_VALUE, save = INVALID_HANDLE_VALUE;
    for (int hop = 0; url && method && hop < (r->outside ? 4 : 8); hop++) {
        URL_COMPONENTS u;
        if (!crack(url, &u) || (u.nScheme != INTERNET_SCHEME_HTTPS && u.nScheme != INTERNET_SCHEME_HTTP)) { out->err = ERROR_WINHTTP_INVALID_URL; break; }
        wchar_t host[1024]; wcsncpy_s(host, 1024, u.lpszHostName, u.dwHostNameLength);
        if (r->outside && !home_internal() && internal_host(host)) { out->err = ERROR_ACCESS_DENIED; break; }
        HINTERNET con = g_session ? WinHttpConnect(g_session, host, u.nPort, 0) : NULL;
        HINTERNET h = con ? WinHttpOpenRequest(con, method, u.lpszUrlPath, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            (u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_ESCAPE_DISABLE_QUERY) : NULL;
        if (!h) { out->err = GetLastError(); if (con) WinHttpCloseHandle(con); break; }
        DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
        WinHttpSetOption(h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
        if (r->plain) { off = 0; WinHttpSetOption(h, WINHTTP_OPTION_DECOMPRESSION, &off, sizeof off); }
        WinHttpSetTimeouts(h, NAME_MS, CONNECT_MS, r->timeout_ms, r->timeout_ms);
        if (!req_attach(r, h)) { WinHttpCloseHandle(h); WinHttpCloseHandle(con); out->err = ERROR_WINHTTP_OPERATION_CANCELLED; break; }
        if (with_headers && r->headers && r->headers[0])
            WinHttpAddRequestHeaders(h, r->headers, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        uint64_t fsize = 0;
        if (with_body && r->file) {
            file = CreateFileW(r->file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
            LARGE_INTEGER sz = { 0 };
            if (file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &sz)) { out->err = GetLastError(); req_detach(r); WinHttpCloseHandle(con); break; }
            fsize = (uint64_t)sz.QuadPart;
        }
        uint64_t total = with_body ? r->body_len + fsize + r->tail_len : 0;
        bool ok;
        if (total > 0xFFFFFFF0ull) {
            wchar_t cl[64]; swprintf_s(cl, 64, L"Content-Length: %llu", total);
            WinHttpAddRequestHeaders(h, cl, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
            ok = WinHttpSendRequest(h, NULL, 0, NULL, 0, WINHTTP_IGNORE_REQUEST_TOTAL_LENGTH, 0);
        } else ok = WinHttpSendRequest(h, NULL, 0, NULL, 0, (DWORD)total, 0);
        if (ok && total) {
            ok = write_all(h, r->body, r->body_len);
            if (ok && file != INVALID_HANDLE_VALUE) ok = send_file(r, h, file, fsize);
            if (ok) ok = write_all(h, r->tail, r->tail_len);
        }
        if (ok) ok = WinHttpReceiveResponse(h, NULL);
        if (!ok) { out->err = GetLastError(); req_detach(r); WinHttpCloseHandle(con); break; }
        DWORD st = 0, n = sizeof st;
        WinHttpQueryHeaders(h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &st, &n, NULL);
        out->status = (int)st;
        if (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) {
            wchar_t *loc = query_header(h, WINHTTP_QUERY_LOCATION, NULL);
            wchar_t next[4096]; DWORD nn = 4096;
            URL_COMPONENTS v;
            bool have = loc && SUCCEEDED(UrlCombineW(url, loc, next, &nn, 0)) && crack(next, &v)
                && !(u.nScheme == INTERNET_SCHEME_HTTPS && v.nScheme != INTERNET_SCHEME_HTTPS);
            free(loc);
            if (have) {
                if (!same_origin(&u, &v)) with_headers = false;
                if (st == 303 || ((st == 301 || st == 302) && _wcsicmp(method, L"POST") == 0)) { free(method); method = _wcsdup(L"GET"); with_body = false; }
                free(url); url = _wcsdup(next);
                if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); file = INVALID_HANDLE_VALUE; }
                req_detach(r); WinHttpCloseHandle(con);
                continue;
            }
        }
        wchar_t *raw = query_header(h, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX);
        if (raw) { size_t k = 0; char *t = eb_utf8(raw, (int)wcslen(raw), &k); if (t) buf_add(&out->headers, t, k); free(t); free(raw); }
        // Mattermost sends its files packed and in chunks: their size comes in a header of its own.
        wchar_t *cl = query_header(h, WINHTTP_QUERY_CUSTOM, L"X-Uncompressed-Content-Length");
        if (!cl) cl = query_header(h, WINHTTP_QUERY_CONTENT_LENGTH, NULL);
        uint64_t want = cl ? _wcstoui64(cl, NULL, 10) : 0; free(cl);
        wchar_t *part = NULL;
        if (r->save && st >= 200 && st < 300) {
            make_parent(r->save);
            // A part of its own per download: the same file may be fetched twice at once.
            size_t k = wcslen(r->save) + 32; part = calloc(k, sizeof(wchar_t));
            if (part) { swprintf_s(part, k, L"%s.%llx.part", r->save, (unsigned long long)r->id); save = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); }
            if (save == INVALID_HANDLE_VALUE) { out->err = GetLastError(); free(part); req_detach(r); WinHttpCloseHandle(con); break; }
        }
        uint8_t *chunk = malloc(65536);
        uint64_t got = 0; ULONGLONG said = GetTickCount64();
        for (;;) {
            DWORD k = 0;
            if (!chunk || !WinHttpReadData(h, chunk, 65536, &k)) { out->err = GetLastError() ? GetLastError() : ERROR_WINHTTP_CONNECTION_ERROR; break; }
            if (!k) break;
            got += k;
            if (save != INVALID_HANDLE_VALUE) {
                DWORD w = 0;
                if (!WriteFile(save, chunk, k, &w, NULL) || w != k) { out->err = GetLastError(); break; }
                ULONGLONG now = GetTickCount64();
                if (now - said > 80) { said = now; eb_push(EB_PROGRESS, r->id, (int64_t)got, (int64_t)want, 0, NULL, 0); }
            } else if (got > (r->outside ? 32u << 20 : MAX_BODY) || !buf_add(&out->body, chunk, k)) { out->err = ERROR_NOT_ENOUGH_MEMORY; break; }
        }
        free(chunk);
        if (save != INVALID_HANDLE_VALUE) {
            CloseHandle(save); save = INVALID_HANDLE_VALUE;
            if (out->err || r->cancelled) DeleteFileW(part);
            else if (!MoveFileExW(part, r->save, MOVEFILE_REPLACE_EXISTING)) out->err = GetLastError();
        }
        free(part);
        req_detach(r); WinHttpCloseHandle(con);
        break;
    }
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (r->cancelled) out->err = ERROR_WINHTTP_OPERATION_CANCELLED;
    free(url); free(method);
}

static void http_job(void *p) {
    Req *r = p; Resp out = { 0 };
    http_run(r, &out);
    size_t hl = out.headers.len;
    if (out.body.len) buf_add(&out.headers, out.body.p, out.body.len);
    eb_push(EB_HTTP, r->id, out.status, out.err, (int64_t)hl, out.headers.p, out.headers.len);
    free(out.body.p);
    req_free(r);
}

static Req *req_new(int64_t id, const uint8_t *m, size_t mn, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, int32_t timeout_ms) {
    Req *r = calloc(1, sizeof(Req));
    if (!r) return NULL;
    r->id = id; r->method = eb_wide(m, mn); r->url = eb_wide(u, un); r->headers = eb_wide(hd, hn);
    r->timeout_ms = timeout_ms > 0 ? timeout_ms : 60000;
    req_link(r);
    return r;
}

// headers: "Name: value\r\n" lines.
void eb_http(int64_t id, const uint8_t *m, size_t mn, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *body, size_t bn, int32_t timeout_ms) {
    Req *r = req_new(id, m, mn, u, un, hd, hn, timeout_ms);
    if (!r) return;
    r->body = (uint8_t *)dup8(body, bn); r->body_len = bn;
    if (!eb_run(0, http_job, r)) { eb_push(EB_HTTP, id, 0, ERROR_NOT_ENOUGH_MEMORY, 0, NULL, 0); req_free(r); }
}

// POST prefix + the file at path + suffix.
void eb_upload(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *pre, size_t pn, const uint8_t *path, size_t fn, const uint8_t *suf, size_t sn) {
    Req *r = req_new(id, (const uint8_t *)"POST", 4, u, un, hd, hn, 600000);
    if (!r) return;
    r->body = (uint8_t *)dup8(pre, pn); r->body_len = pn;
    r->tail = (uint8_t *)dup8(suf, sn); r->tail_len = sn;
    if (fn) r->file = eb_wide(path, fn);
    if (!eb_run(0, http_job, r)) { eb_push(EB_HTTP, id, 0, ERROR_NOT_ENOUGH_MEMORY, 0, NULL, 0); req_free(r); }
}

void eb_download(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *path, size_t fn) {
    Req *r = req_new(id, (const uint8_t *)"GET", 3, u, un, hd, hn, 120000);
    if (!r) return;
    r->save = eb_wide(path, fn);
    if (!eb_run(0, http_job, r)) { eb_push(EB_HTTP, id, 0, ERROR_NOT_ENOUGH_MEMORY, 0, NULL, 0); req_free(r); }
}

// Up to n bytes of the file at url from `from` on, for readers that jump about in it. Answers the status (206, or 0 when the
// server is gone or sent something else); *total is the whole file's size, 0 when unknown.
int eb_part(int64_t id, const wchar_t *url, const wchar_t *headers, uint64_t from, uint64_t n, int32_t timeout_ms, uint8_t **out, size_t *len, uint64_t *total) {
    *out = NULL; *len = 0; *total = 0;
    Req *r = calloc(1, sizeof(Req)); Resp a = { 0 };
    if (!r) return 0;
    size_t k = wcslen(headers) + 80;
    r->id = id; r->method = _wcsdup(L"GET"); r->url = _wcsdup(url); r->headers = calloc(k, sizeof(wchar_t)); r->timeout_ms = timeout_ms; r->plain = true;
    if (r->headers) swprintf_s(r->headers, k, L"%sRange: bytes=%llu-%llu\r\n", headers, (unsigned long long)from, (unsigned long long)(from + n - 1));
    req_link(r);
    http_run(r, &a);
    req_free(r);
    buf_add(&a.headers, "", 1);
    int st = a.err ? 0 : a.status;
    if (st == 206 && a.headers.p) {
        const char *h = StrStrIA((const char *)a.headers.p, "\r\nContent-Range:"), *e = h ? strchr(h + 2, '\r') : NULL, *s = h ? strchr(h, '/') : NULL;
        if (s && e && s < e) *total = strtoull(s + 1, NULL, 10);
    } else if (st == 200 && !from && a.body.len <= n) { st = 206; *total = a.body.len; } // no parts from this server, but it is all here
    if (st == 206) { *out = a.body.p; *len = a.body.len; a.body.p = NULL; } else if (st == 200) st = 0;
    free(a.headers.p); free(a.body.p);
    return st;
}

// ---------------------------------------------------------------- websocket

typedef struct Ws { int64_t id; wchar_t *url, *headers; HINTERNET ses, con, req, ws; SRWLOCK mu; volatile LONG closed; } Ws;
static Ws *g_ws;
static SRWLOCK g_ws_mu = SRWLOCK_INIT;

static void ws_shut(Ws *w) {
    AcquireSRWLockExclusive(&w->mu);
    if (w->ws) { WinHttpCloseHandle(w->ws); w->ws = NULL; }
    if (w->req) { WinHttpCloseHandle(w->req); w->req = NULL; }
    if (w->con) { WinHttpCloseHandle(w->con); w->con = NULL; }
    if (w->ses) { WinHttpCloseHandle(w->ses); w->ses = NULL; }
    ReleaseSRWLockExclusive(&w->mu);
}

static unsigned __stdcall ws_thread(void *p) {
    Ws *w = p;
    DWORD err = 0;
    URL_COMPONENTS u;
    int64_t id = w->id;
    // Its own session: a blocking read must not hold back the API's connections.
    HINTERNET ses = WinHttpOpen(L"EBAChat", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (!ses || !crack(w->url, &u)) { err = GetLastError(); if (ses) WinHttpCloseHandle(ses); goto done; }
    wchar_t host[1024]; wcsncpy_s(host, 1024, u.lpszHostName, u.dwHostNameLength);
    HINTERNET con = WinHttpConnect(ses, host, u.nPort, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", u.lpszUrlPath, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : NULL;
    AcquireSRWLockExclusive(&w->mu);
    w->ses = ses; w->con = con; w->req = req;
    ReleaseSRWLockExclusive(&w->mu);
    if (w->closed || !req) { err = GetLastError(); goto done; }
    WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
    DWORD off = WINHTTP_DISABLE_REDIRECTS; // the token goes out right after the handshake: only to our server
    WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
    WinHttpSetTimeouts(req, NAME_MS, CONNECT_MS, CONNECT_MS, CONNECT_MS);
    if (w->headers && w->headers[0]) WinHttpAddRequestHeaders(req, w->headers, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    if (!WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0) || !WinHttpReceiveResponse(req, NULL)) { err = GetLastError(); goto done; }
    HINTERNET ws = WinHttpWebSocketCompleteUpgrade(req, 0);
    if (!ws) {
        DWORD st = 0, n = sizeof st;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &st, &n, NULL);
        err = st ? st : GetLastError(); goto done;
    }
    DWORD never = 0;
    WinHttpSetOption(ws, WINHTTP_OPTION_RECEIVE_TIMEOUT, &never, sizeof never);
    DWORD ka = 30000;
    WinHttpSetOption(ws, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &ka, sizeof ka);
    AcquireSRWLockExclusive(&w->mu);
    bool live = !w->closed;
    if (live) w->ws = ws;
    ReleaseSRWLockExclusive(&w->mu);
    if (!live) { WinHttpCloseHandle(ws); goto done; }
    eb_push(EB_WS_OPEN, id, 0, 0, 0, NULL, 0);
    Buf msg = { 0 };
    uint8_t *chunk = malloc(65536);
    while (chunk && !w->closed) {
        DWORD n = 0; WINHTTP_WEB_SOCKET_BUFFER_TYPE t = 0;
        err = WinHttpWebSocketReceive(ws, chunk, 65536, &n, &t);
        if (err || t == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) break;
        if (msg.len + n > MAX_BODY || !buf_add(&msg, chunk, n)) break;
        if (t == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || t == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
            eb_push(EB_WS_TEXT, id, 0, 0, 0, msg.p, msg.len);
            msg = (Buf){ 0 };
        }
    }
    free(chunk); free(msg.p);
done:
    AcquireSRWLockExclusive(&g_ws_mu);
    if (g_ws == w) g_ws = NULL;
    ReleaseSRWLockExclusive(&g_ws_mu);
    ws_shut(w);
    eb_push(EB_WS_CLOSED, id, err, 0, 0, NULL, 0);
    free(w->url); free(w->headers); free(w);
    return 0;
}

void eb_ws_close(void) {
    AcquireSRWLockExclusive(&g_ws_mu);
    Ws *w = g_ws; g_ws = NULL;
    if (w) { InterlockedExchange(&w->closed, 1); ws_shut(w); }
    ReleaseSRWLockExclusive(&g_ws_mu);
}

// One connection at a time: opening a new one ends the last.
void eb_ws_open(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn) {
    eb_ws_close();
    Ws *w = calloc(1, sizeof(Ws));
    if (!w) return;
    w->id = id; w->url = eb_wide(u, un); w->headers = eb_wide(hd, hn); InitializeSRWLock(&w->mu);
    AcquireSRWLockExclusive(&g_ws_mu); g_ws = w; ReleaseSRWLockExclusive(&g_ws_mu);
    HANDLE t = (HANDLE)_beginthreadex(NULL, 256 * 1024, ws_thread, w, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (t) { CloseHandle(t); return; }
    AcquireSRWLockExclusive(&g_ws_mu); g_ws = NULL; ReleaseSRWLockExclusive(&g_ws_mu);
    free(w->url); free(w->headers); free(w);
    eb_push(EB_WS_CLOSED, id, ERROR_NOT_ENOUGH_MEMORY, 0, 0, NULL, 0);
}

int32_t eb_ws_send(const uint8_t *s, size_t n) {
    int32_t ok = 0;
    AcquireSRWLockShared(&g_ws_mu);
    Ws *w = g_ws;
    if (w) {
        AcquireSRWLockShared(&w->mu);
        if (w->ws) ok = WinHttpWebSocketSend(w->ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (PVOID)s, (DWORD)n) == NO_ERROR;
        ReleaseSRWLockShared(&w->mu);
    }
    ReleaseSRWLockShared(&g_ws_mu);
    return ok;
}

// ---------------------------------------------------------------- pictures

#define MAX_SIDE 16384u
#define MAX_CANVAS (64u * 1024u * 1024u) // of an animation, bytes
#define MAX_FRAMES 10000u

typedef struct Pic { Req *req; wchar_t *cache; uint8_t *mem; size_t mem_len; uint32_t box_w, box_h; int32_t flags; } Pic;

static bool read_file(const wchar_t *path, Buf *b) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz = { 0 };
    bool ok = GetFileSizeEx(f, &sz) && sz.QuadPart > 0 && sz.QuadPart <= MAX_BODY && (b->p = malloc((size_t)sz.QuadPart));
    DWORD k = 0;
    if (ok) ok = ReadFile(f, b->p, (DWORD)sz.QuadPart, &k, NULL) && k == (DWORD)sz.QuadPart;
    if (ok) { b->len = b->cap = k; } else { free(b->p); *b = (Buf){ 0 }; }
    CloseHandle(f);
    return ok;
}

static bool put_now(const wchar_t *path, const uint8_t *p, size_t n);

static uint32_t meta_u32(IWICMetadataQueryReader *m, const wchar_t *q, uint32_t fallback) {
    PROPVARIANT v; PropVariantInit(&v);
    uint32_t out = fallback;
    if (m && SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(m, q, &v))) {
        if (v.vt == VT_UI1) out = v.bVal; else if (v.vt == VT_UI2) out = v.uiVal; else if (v.vt == VT_UI4) out = v.ulVal; else if (v.vt == VT_BOOL) out = v.boolVal != 0;
        PropVariantClear(&v);
    }
    return out;
}

// A picture being read frame after frame. An animation keeps its file and one canvas instead of all its frames, as browsers do.
typedef struct Film {
    struct Film *next; int64_t id; uint8_t *src; size_t len;
    IWICImagingFactory *wic; IWICStream *st; IWICBitmapDecoder *dec;
    bool gif, webp; UINT frames, at; UINT W, H, w, h; uint8_t *canvas;
} Film;

static void film_shut(Film *f) {
    if (f->dec) IWICBitmapDecoder_Release(f->dec);
    if (f->st) IWICStream_Release(f->st);
    if (f->wic) IWICImagingFactory_Release(f->wic);
    free(f->canvas); f->dec = NULL; f->st = NULL; f->wic = NULL; f->canvas = NULL; f->at = 0;
}
static bool film_open(Film *f) {
    GUID fmt = { 0 }; IWICBitmapFrameDecode *f0 = NULL; IWICMetadataQueryReader *m = NULL;
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f->wic))
        || FAILED(IWICImagingFactory_CreateStream(f->wic, &f->st)) || FAILED(IWICStream_InitializeFromMemory(f->st, f->src, (DWORD)f->len))
        || FAILED(IWICImagingFactory_CreateDecoderFromStream(f->wic, (IStream *)f->st, NULL, WICDecodeMetadataCacheOnDemand, &f->dec))) return false;
    IWICBitmapDecoder_GetFrameCount(f->dec, &f->frames); IWICBitmapDecoder_GetContainerFormat(f->dec, &fmt);
    f->gif = IsEqualGUID(&fmt, &GUID_ContainerFormatGif); f->webp = IsEqualGUID(&fmt, &GUID_ContainerFormatWebp);
    if (!f->frames || FAILED(IWICBitmapDecoder_GetFrame(f->dec, 0, &f0))) return false;
    IWICBitmapFrameDecode_GetSize(f0, &f->W, &f->H); IWICBitmapFrameDecode_Release(f0);
    if (f->gif && SUCCEEDED(IWICBitmapDecoder_GetMetadataQueryReader(f->dec, &m))) {
        f->W = meta_u32(m, L"/logscrdesc/Width", f->W); f->H = meta_u32(m, L"/logscrdesc/Height", f->H); IWICMetadataQueryReader_Release(m); }
    return f->W && f->H && f->W <= MAX_SIDE && f->H <= MAX_SIDE;
}
// How long frame i shows, ms; one that asks for almost no pause gets 100, as in browsers.
static uint32_t film_delay(Film *f, UINT i) {
    IWICBitmapFrameDecode *fr = NULL; IWICMetadataQueryReader *m = NULL; uint32_t d = 100;
    if (FAILED(IWICBitmapDecoder_GetFrame(f->dec, i, &fr))) return d;
    if (SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(fr, &m))) { d = f->gif ? meta_u32(m, L"/grctlext/Delay", 10) * 10 : meta_u32(m, L"/ANMF/FrameDuration", 100); IWICMetadataQueryReader_Release(m); }
    IWICBitmapFrameDecode_Release(fr);
    return d < 11 ? 100 : d;
}
// The next frame, w×h of straight RGBA at dst; without one it is only drawn onto the canvas.
static bool film_step(Film *f, uint8_t *dst) {
    IWICBitmapFrameDecode *fr = NULL; IWICFormatConverter *cv = NULL; IWICBitmapScaler *sc = NULL; IWICBitmap *bm = NULL; IWICMetadataQueryReader *m = NULL;
    uint8_t *part = NULL, *keep = NULL; UINT W = f->W, H = f->H, w = f->w, h = f->h, fw = 0, fh = 0; size_t all = (size_t)W * H * 4;
    if (FAILED(IWICBitmapDecoder_GetFrame(f->dec, f->at, &fr))) return false;
    bool ok = SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f->wic, &cv))
        && SUCCEEDED(IWICFormatConverter_Initialize(cv, (IWICBitmapSource *)fr, &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))
        && SUCCEEDED(IWICFormatConverter_GetSize(cv, &fw, &fh));
    IWICBitmapSource *src = (IWICBitmapSource *)cv;
    if (ok && f->canvas) {
        uint32_t disposal = 0, fx = 0, fy = 0;
        if (f->gif && SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(fr, &m))) {
            disposal = meta_u32(m, L"/grctlext/Disposal", 0); fx = meta_u32(m, L"/imgdesc/Left", 0); fy = meta_u32(m, L"/imgdesc/Top", 0);
            IWICMetadataQueryReader_Release(m);
        }
        if (f->gif && disposal == 3 && (keep = malloc(all))) memcpy(keep, f->canvas, all);
        ok = (uint64_t)fw * fh * 4 < UINT_MAX && (part = malloc((size_t)fw * fh * 4 + 4)) && SUCCEEDED(IWICFormatConverter_CopyPixels(cv, NULL, fw * 4, fw * fh * 4, part));
        if (ok && f->webp && fw == W && fh == H) memcpy(f->canvas, part, all);
        else if (ok) for (UINT y = 0; y < fh && y + fy < H; y++) for (UINT x = 0; x < fw && x + fx < W; x++) {
            const uint8_t *s = part + ((size_t)y * fw + x) * 4;
            if (s[3] >= 128) memcpy(f->canvas + ((size_t)(y + fy) * W + x + fx) * 4, s, 4);
        }
        ok = ok && (!dst || SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(f->wic, W, H, &GUID_WICPixelFormat32bppBGRA, W * 4, W * H * 4, f->canvas, &bm)));
        src = (IWICBitmapSource *)bm;
        if (f->gif && disposal == 2) for (UINT y = fy; y < fy + fh && y < H; y++) if (fx < W) memset(f->canvas + ((size_t)y * W + fx) * 4, 0, (size_t)(fw < W - fx ? fw : W - fx) * 4);
        if (keep) memcpy(f->canvas, keep, all);
    }
    if (ok && dst) {
        if (w != W || h != H) { ok = SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(f->wic, &sc)) && SUCCEEDED(IWICBitmapScaler_Initialize(sc, src, w, h, WICBitmapInterpolationModeFant)); src = (IWICBitmapSource *)sc; }
        ok = ok && SUCCEEDED(IWICBitmapSource_CopyPixels(src, NULL, w * 4, w * h * 4, dst));
        // WIC's scaler answers in BGRA whatever it is given.
        if (ok) for (uint8_t *q = dst, *e = dst + (size_t)w * h * 4; q < e; q += 4) { uint8_t b = q[0]; q[0] = q[2]; q[2] = b; }
    }
    free(part); free(keep);
    if (sc) IWICBitmapScaler_Release(sc);
    if (bm) IWICBitmap_Release(bm);
    if (cv) IWICFormatConverter_Release(cv);
    IWICBitmapFrameDecode_Release(fr);
    if (ok) f->at++;
    return ok;
}

// A picture, straight RGBA, no bigger than the box. data: a u32 delay (ms) and the first frame's pixels;
// after them, for an animation, the other frames' delays and the file itself (eb_film).
static uint8_t *decode(const uint8_t *p, size_t n, uint32_t box_w, uint32_t box_h, int32_t flags, uint32_t *ow, uint32_t *oh, uint32_t *of, uint32_t *full_w, uint32_t *full_h, size_t *olen) {
    Film f = { .src = (uint8_t *)p, .len = n }; uint8_t *out = NULL; IWICBitmapFrameDecode *f0 = NULL;
    if (!film_open(&f) || FAILED(IWICBitmapDecoder_GetFrame(f.dec, 0, &f0))) goto end;
    if ((flags & 1) || !(f.gif || f.webp)) f.frames = 1; // an ICO's or TIFF's other pages are not frames
    if (f.frames > MAX_FRAMES) f.frames = MAX_FRAMES;
    UINT W = f.W, H = f.H; uint32_t orient = 1;
    { IWICMetadataQueryReader *m = NULL;
      if (SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(f0, &m))) {
          orient = meta_u32(m, L"/app1/ifd/{ushort=274}", meta_u32(m, L"/ifd/{ushort=274}", 1)); IWICMetadataQueryReader_Release(m); } }
    IWICBitmapFrameDecode_Release(f0);
    // Quarter turns the reader asked for, on top of the picture's own.
    static const uint8_t turned[] = { 0, 6, 7, 8, 5, 2, 3, 4, 1 };
    if (orient > 8) orient = 1;
    for (int i = flags >> 4 & 3; i; i--) orient = turned[orient];
    bool swap = orient >= 5 && orient <= 8;
    *full_w = swap ? H : W; *full_h = swap ? W : H;
    // The box is for the picture as shown, so it is turned for a sideways one.
    double bw = swap ? box_h : box_w, bh = swap ? box_w : box_h, k = 1.0;
    if (flags & 4) { // cover the box instead of fitting into it
        double c = bw / W > bh / H ? bw / W : bh / H;
        if (c > 0 && c < 1) k = c;
    } else {
        if (bw > 0 && W * k > bw) k = bw / W;
        if (bh > 0 && H * k > bh) k = bh / H;
    }
    UINT w = (UINT)(W * k + 0.5), h = (UINT)(H * k + 0.5); if (!w) w = 1; if (!h) h = 1;
    f.w = w; f.h = h;
    size_t px = (size_t)w * h * 4, all = (size_t)W * H * 4;
    if (px > MAX_CANVAS * 2ull) goto end;
    // A canvas made to take the memory is refused.
    if ((f.frames > 1 || f.gif) && (all > MAX_CANVAS || !(f.canvas = calloc(all, 1)))) goto end;
    size_t more = f.frames > 1 ? (size_t)(f.frames - 1) * 4 + n : 0;
    out = malloc(4 + px + more);
    if (!out || !film_step(&f, out + 4)) { free(out); out = NULL; goto end; }
    uint32_t d = f.frames > 1 ? film_delay(&f, 0) : 0;
    memcpy(out, &d, 4);
    for (UINT i = 1; i < f.frames; i++) { d = film_delay(&f, i); memcpy(out + 4 + px + (size_t)(i - 1) * 4, &d, 4); }
    if (more) memcpy(out + 4 + px + more - n, p, n);
    if (orient > 1 && orient <= 8 && f.frames == 1) {
        uint32_t *s = (uint32_t *)(out + 4), *t = malloc((size_t)w * h * 4);
        if (t) {
            UINT nw = swap ? h : w, nh = swap ? w : h;
            for (UINT y = 0; y < h; y++) for (UINT x = 0; x < w; x++) {
                UINT X, Y;
                switch (orient) {
                    case 2: X = w - 1 - x; Y = y; break;          case 3: X = w - 1 - x; Y = h - 1 - y; break;
                    case 4: X = x; Y = h - 1 - y; break;          case 5: X = y; Y = x; break;
                    case 6: X = h - 1 - y; Y = x; break;          case 7: X = h - 1 - y; Y = w - 1 - x; break;
                    default: X = y; Y = w - 1 - x; break;
                }
                t[(size_t)Y * nw + X] = s[(size_t)y * w + x];
            }
            memcpy(s, t, (size_t)w * h * 4); free(t); w = nw; h = nh;
        }
    }
    *ow = w; *oh = h; *of = f.frames; *olen = 4 + px + more;
end:
    film_shut(&f);
    return out;
}

// The animations on the UI thread, by their pictures' ids.
static Film *g_films;
static void film_drop(int64_t id) {
    for (Film **q = &g_films; *q; q = &(*q)->next) if ((*q)->id == id) { Film *f = *q; *q = f->next; film_shut(f); free(f->src); free(f); return; }
}
// Plays this file as picture id, drawn w×h; no bytes: the picture is let go.
void eb_film(int64_t id, const uint8_t *p, size_t n, uint32_t w, uint32_t h) {
    film_drop(id);
    Film *f = n ? calloc(1, sizeof(Film)) : NULL;
    if (!f) return;
    f->id = id; f->len = n; f->w = w; f->h = h; f->src = malloc(n);
    if (!f->src) { free(f); return; }
    memcpy(f->src, p, n); f->next = g_films; g_films = f;
}
// Frame k of it, from the start again when it lies behind. 0: it can't be read, the one before stays.
int32_t eb_film_frame(int64_t id, uint32_t k, uint8_t *out, size_t n) {
    Film *f = g_films; while (f && f->id != id) f = f->next;
    if (!f || n != (size_t)f->w * f->h * 4) return 0;
    if (k < f->at) { f->at = 0; if (f->canvas) memset(f->canvas, 0, (size_t)f->W * f->H * 4); }
    if (!f->dec) {
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        if (!film_open(f) || (size_t)f->W * f->H * 4 > MAX_CANVAS || !(f->canvas = calloc((size_t)f->W * f->H, 4))) { film_shut(f); return 0; }
    }
    while (f->at <= k) if (!film_step(f, f->at == k ? out : NULL)) return 0;
    return 1;
}

// SVG text, by its first bytes: after a byte-order mark and white space a declaration, a comment, a doctype or <svg> itself.
// An error page with a drawing in it is none, nor is a packed .svgz; one over 2 MB is not drawn.
static bool is_svg(const uint8_t *p, size_t n) {
    if (n > (2u << 20)) return false;
    size_t i = n > 3 && !memcmp(p, "\xEF\xBB\xBF", 3) ? 3 : 0;
    while (i < n && (p[i] == ' ' || (p[i] >= 9 && p[i] <= 13))) i++;
    static const char *const heads[] = { "<?xml", "<svg", "<!--", "<!doctype svg" };
    for (int k = 0; k < 4; k++) { size_t m = strlen(heads[k]); if (n - i >= m && !_strnicmp((const char *)p + i, heads[k], m)) return true; }
    return false;
}
// The pictures drawn off the network; Windows would take more, with whatever codecs it has.
static bool known_pic(const uint8_t *p, size_t n) {
    return n > 4 && (!memcmp(p, "\x89PNG", 4) || !memcmp(p, "\xFF\xD8", 2) || !memcmp(p, "GIF", 3) || !memcmp(p, "RIFF", 4) || !memcmp(p, "BM", 2));
}

static uint8_t *draw_svg(const uint8_t *p, size_t n, uint32_t box_w, uint32_t box_h, uint32_t *ow, uint32_t *oh, uint32_t *W, uint32_t *H, size_t *len) {
    float w, h;
    if (!eb_svg_size(p, n, &w, &h)) return NULL;
    *W = (uint32_t)(w + 0.5f); *H = (uint32_t)(h + 0.5f);
    float k = 2; // twice its size, so that it stays sharp on dense screens
    if (box_w && w * k > (float)box_w) k = (float)box_w / w;
    if (box_h && h * k > (float)box_h) k = (float)box_h / h;
    if (w * k > 2048) k = 2048 / w;
    if (h * k > 2048) k = 2048 / h;
    *ow = (uint32_t)(w * k + 0.5f); *oh = (uint32_t)(h * k + 0.5f);
    if (!*ow || !*oh || !*W || !*H) return NULL;
    *len = (size_t)*ow * *oh * 4;
    uint8_t *px = malloc(*len);
    if (px && !eb_svg_draw(p, n, *ow, *oh, px)) { free(px); px = NULL; }
    return px;
}

int32_t eb_svg(const uint8_t *p, size_t n, uint32_t w, uint32_t h, uint8_t *out, size_t cap) {
    return cap >= (size_t)w * h * 4 && eb_svg_draw(p, n, w, h, out);
}

// A video's length rides in its poster as the JPEG's first comment (media.cpp). Milliseconds, 0 without one.
static int64_t poster_ms(const Buf *b) {
    static const char tag[] = "ebachat-duration=";
    char t[64] = { 0 };
    if (b->len < 6 || memcmp(b->p, "\xff\xd8\xff\xfe", 4)) return 0;
    size_t n = (size_t)(b->p[4] << 8 | b->p[5]);
    if (n < 2 + sizeof tag || n - 2 >= sizeof t || b->len < 4 + n) return 0;
    memcpy(t, b->p + 6, n - 2);
    double s = strncmp(t, tag, sizeof tag - 1) ? 0 : atof(t + sizeof tag - 1);
    return s > 0 && s < 1e9 ? (int64_t)(s * 1000) : 0;
}

static void pic_show(int64_t id, const Pic *j, const Buf *b, int64_t status, int64_t err) {
    uint32_t w = 0, h = 0, n = 1, W = 0, H = 0; size_t len = 0; uint8_t *px = NULL;
    int64_t ms = err ? 0 : poster_ms(b);
    if (ms) eb_push(EB_FRAME, id, ms, 0, 0, NULL, 0);
    if (!err && b->len) {
        if (is_svg(b->p, b->len)) px = draw_svg(b->p, b->len, j->box_w, j->box_h, &w, &h, &W, &H, &len);
        else if (!j->req || !j->req->url || !j->req->url[0] || known_pic(b->p, b->len)) px = decode(b->p, b->len, j->box_w, j->box_h, j->flags, &w, &h, &n, &W, &H, &len);
    }
    if (px) eb_push(EB_PIC, id, ((int64_t)h << 32) | w, n, ((int64_t)H << 32) | W, px, len);
    else eb_push(EB_PIC_FAILED, id, status, err, 0, NULL, 0);
}

// How old the file is, in hours; also marks it as used now when `touch`.
int64_t eb_file_age(const wchar_t *path, bool touch) {
    HANDLE f = CreateFileW(path, FILE_READ_ATTRIBUTES | (touch ? FILE_WRITE_ATTRIBUTES : 0), FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    FILETIME t, now; GetSystemTimeAsFileTime(&now);
    int64_t age = 0;
    if (GetFileTime(f, NULL, NULL, &t))
        age = ((int64_t)((uint64_t)now.dwHighDateTime << 32 | now.dwLowDateTime) - (int64_t)((uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime)) / 36000000000LL;
    if (touch) SetFileTime(f, NULL, NULL, &now);
    CloseHandle(f);
    return age;
}

// A picture off the network. Mattermost's emoji files drop U+FE0F for some sequences.
static int64_t get_pic(Req *r, Resp *out) {
    for (int go = 0;; go++) {
        http_run(r, out);
        int64_t err = out->err ? out->err : out->status == 200 ? 0 : ERROR_WINHTTP_INVALID_SERVER_RESPONSE;
        if (!err || go || !wcsstr(r->url, L"/static/emoji/") || !wcsstr(r->url, L"-fe0f")) return err;
        for (wchar_t *p; (p = wcsstr(r->url, L"-fe0f"));) memmove(p, p + 5, (wcslen(p + 5) + 1) * sizeof(wchar_t));
        free(out->headers.p); free(out->body.p); *out = (Resp){ 0 };
    }
}

static void pic_job(void *a) {
    Pic *j = a; Req *r = j->req; int64_t id = r->id, ttl = j->flags >> 8;
    Buf b = { 0 }; bool shown = false;
    if (j->mem) { b = (Buf){ j->mem, j->mem_len, j->mem_len }; j->mem = NULL; pic_show(id, j, &b, 0, 0); shown = true; }
    else if (j->cache && read_file(j->cache, &b)) {
        bool old = eb_file_age(j->cache, !ttl) > ttl && ttl > 0;
        pic_show(id, j, &b, 304, 0);
        shown = !old || !r->url || !r->url[0];
    }
    if (!shown) {
        Resp out = { 0 };
        int64_t err = ERROR_FILE_NOT_FOUND;
        if (r->url && r->url[0]) {
            err = get_pic(r, &out);
        }
        bool same = !err && b.len && b.len == out.body.len && !memcmp(b.p, out.body.p, b.len);
        if (!err && out.body.len && j->cache) { if (same) eb_file_age(j->cache, true); else put_now(j->cache, out.body.p, out.body.len); }
        if (!same && (!err || !b.len)) pic_show(id, j, &out.body, out.status, err);
        free(out.headers.p); free(out.body.p);
    }
    free(b.p); free(j->cache); free(j); req_free(r);
}

// A picture made here instead of fetched: kept at cache, then shown as any other. Takes p; NULL: there is none.
void eb_pic_made(int64_t id, const wchar_t *cache, uint8_t *p, size_t n) {
    Pic j = { 0 }; Buf b = { p, n, n };
    if (p && cache[0]) put_now(cache, p, n);
    pic_show(id, &j, &b, 0, p ? 0 : ERROR_FILE_NOT_FOUND);
    free(p);
}

// The picture at url (kept at cache), or the one already at cache, no bigger than the box. flags 1: only its first frame; 2: an address outside;
// bits 4-5: quarter turns to the right; from bit 8, the hours after which the kept file is shown and then asked for again.
void eb_pic(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *cache, size_t cn, uint32_t box_w, uint32_t box_h, int32_t flags) {
    Pic *j = calloc(1, sizeof(Pic));
    if (!j) return;
    j->req = req_new(id, (const uint8_t *)"GET", 3, u, un, hd, hn, 60000);
    if (!j->req) { free(j); return; }
    j->req->outside = (flags & 2) != 0;
    if (cn) j->cache = eb_wide(cache, cn);
    j->box_w = box_w; j->box_h = box_h; j->flags = flags;
    if (!eb_run(1, pic_job, j)) { req_free(j->req); free(j->cache); free(j); eb_push(EB_PIC_FAILED, id, 0, 0, 0, NULL, 0); }
}

void eb_pic_mem(int64_t id, const uint8_t *p, size_t n, uint32_t box_w, uint32_t box_h, int32_t flags) {
    Pic *j = calloc(1, sizeof(Pic));
    if (!j) return;
    j->req = req_new(id, (const uint8_t *)"GET", 3, NULL, 0, NULL, 0, 0);
    j->mem = (uint8_t *)dup8(p, n); j->mem_len = n; j->box_w = box_w; j->box_h = box_h; j->flags = flags;
    if (!j->req || !eb_run(1, pic_job, j)) { if (j->req) req_free(j->req); free(j->mem); free(j); eb_push(EB_PIC_FAILED, id, 0, 0, 0, NULL, 0); }
}

static void fetch_job(void *a) {
    char *list = a; int failed = 0;
    for (char *p = list; p && *p && failed < 20;) { // 20 in a row: the server is out of reach, the next run tries again
        char *tab = strchr(p, '\t'), *end = strchr(p, '\n');
        if (!tab || !end || tab > end) break;
        wchar_t *path = eb_wide((uint8_t *)tab + 1, (size_t)(end - tab - 1));
        // Used now, as far as the clean-up is concerned, but not written anew at every start.
        if (path && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) { if (eb_file_age(path, false) > 20 * 24) eb_file_age(path, true); }
        else if (path) {
            Req *r = req_new(0, (const uint8_t *)"GET", 3, (uint8_t *)p, (size_t)(tab - p), NULL, 0, 30000); Resp out = { 0 };
            if (r && !get_pic(r, &out) && out.body.len) { put_now(path, out.body.p, out.body.len); failed = 0; } else failed++;
            free(out.headers.p); free(out.body.p); if (r) req_free(r);
            Sleep(20);
        }
        free(path); p = end + 1;
    }
    free(list);
}
// Pictures for later, one at a time: lines of an address, a tab and the file it goes to, which is left alone when it is there.
void eb_fetch_files(const uint8_t *list, size_t n) { char *l = dup8(list, n); if (l && !eb_run(1, fetch_job, l)) free(l); }

// Straight RGBA as a PNG file. 1 when written.
int32_t eb_png_write(const uint8_t *path, size_t pn, const uint8_t *rgba, size_t n, uint32_t w, uint32_t h) {
    if (!w || !h || n < (size_t)w * h * 4) return 0;
    wchar_t *wp = eb_wide(path, pn);
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IWICImagingFactory *wic = NULL; IWICStream *st = NULL; IWICBitmapEncoder *enc = NULL; IWICBitmapFrameEncode *f = NULL; IPropertyBag2 *bag = NULL;
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    uint8_t *bgra = malloc((size_t)w * h * 4);
    bool ok = wp && bgra && SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&wic));
    if (ok) for (size_t i = 0; i < (size_t)w * h * 4; i += 4) { bgra[i] = rgba[i + 2]; bgra[i + 1] = rgba[i + 1]; bgra[i + 2] = rgba[i]; bgra[i + 3] = rgba[i + 3]; }
    ok = ok && SUCCEEDED(IWICImagingFactory_CreateStream(wic, &st)) && SUCCEEDED(IWICStream_InitializeFromFilename(st, wp, GENERIC_WRITE))
        && SUCCEEDED(IWICImagingFactory_CreateEncoder(wic, &GUID_ContainerFormatPng, NULL, &enc)) && SUCCEEDED(IWICBitmapEncoder_Initialize(enc, (IStream *)st, WICBitmapEncoderNoCache))
        && SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &f, &bag)) && SUCCEEDED(IWICBitmapFrameEncode_Initialize(f, bag))
        && SUCCEEDED(IWICBitmapFrameEncode_SetSize(f, w, h)) && SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(f, &pf))
        && SUCCEEDED(IWICBitmapFrameEncode_WritePixels(f, h, w * 4, w * h * 4, bgra)) && SUCCEEDED(IWICBitmapFrameEncode_Commit(f)) && SUCCEEDED(IWICBitmapEncoder_Commit(enc));
    if (bag) IPropertyBag2_Release(bag);
    if (f) IWICBitmapFrameEncode_Release(f);
    if (enc) IWICBitmapEncoder_Release(enc);
    if (st) IWICStream_Release(st);
    if (wic) IWICImagingFactory_Release(wic);
    if (SUCCEEDED(ci)) CoUninitialize();
    free(bgra); free(wp);
    return ok;
}

// ---------------------------------------------------------------- the window: title bar, dropped files

static HWND g_main;
static RECT g_max_btn; // client pixels of the maximize button, for Windows 11's snap menu
static bool g_max_hot;

static int frame_px(UINT dpi) { return GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi); }

typedef struct { IDropTargetVtbl *lpVtbl; LONG refs; HWND hwnd; bool files; } Drop;
static HRESULT STDMETHODCALLTYPE drop_qi(IDropTarget *t, REFIID iid, void **out) {
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDropTarget)) { *out = t; InterlockedIncrement(&((Drop *)t)->refs); return S_OK; }
    *out = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE drop_add(IDropTarget *t) { return (ULONG)InterlockedIncrement(&((Drop *)t)->refs); }
static ULONG STDMETHODCALLTYPE drop_rel(IDropTarget *t) { LONG n = InterlockedDecrement(&((Drop *)t)->refs); if (!n) free(t); return (ULONG)n; }
static void drop_tell(Drop *d, int64_t what, POINTL pt, uint8_t *data, size_t n) {
    POINT p = { pt.x, pt.y }; ScreenToClient(d->hwnd, &p);
    double k = GetDpiForWindow(d->hwnd) / 96.0;
    eb_push(EB_DROP, (int64_t)(intptr_t)d->hwnd, what, (int64_t)(p.x / k), (int64_t)(p.y / k), data, n);
}
static HRESULT STDMETHODCALLTYPE drop_enter(IDropTarget *t, IDataObject *o, DWORD keys, POINTL pt, DWORD *eff) {
    (void)keys;
    FORMATETC f = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    Drop *d = (Drop *)t; d->files = IDataObject_QueryGetData(o, &f) == S_OK;
    *eff = d->files ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (d->files) drop_tell(d, 1, pt, NULL, 0);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE drop_over(IDropTarget *t, DWORD keys, POINTL pt, DWORD *eff) {
    (void)keys; Drop *d = (Drop *)t; *eff = d->files ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (d->files) drop_tell(d, 1, pt, NULL, 0);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE drop_leave(IDropTarget *t) { drop_tell((Drop *)t, 0, (POINTL){ 0, 0 }, NULL, 0); return S_OK; }

static uint8_t *hdrop_paths(HDROP h, size_t *len) {
    Buf b = { 0 }; UINT n = DragQueryFileW(h, 0xFFFFFFFF, NULL, 0);
    for (UINT i = 0; i < n; i++) {
        UINT k = DragQueryFileW(h, i, NULL, 0); wchar_t *w = calloc(k + 1, sizeof(wchar_t));
        if (w && DragQueryFileW(h, i, w, k + 1)) { size_t u = 0; char *s = eb_utf8(w, (int)k, &u); if (s) { buf_add(&b, s, u); buf_add(&b, "\n", 1); } free(s); }
        free(w);
    }
    *len = b.len; return b.p;
}
static HRESULT STDMETHODCALLTYPE drop_drop(IDropTarget *t, IDataObject *o, DWORD keys, POINTL pt, DWORD *eff) {
    (void)keys;
    FORMATETC f = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL }; STGMEDIUM m = { 0 };
    *eff = DROPEFFECT_NONE;
    if (SUCCEEDED(IDataObject_GetData(o, &f, &m))) {
        size_t n = 0; uint8_t *p = hdrop_paths((HDROP)m.hGlobal, &n);
        drop_tell((Drop *)t, 2, pt, p, n); *eff = DROPEFFECT_COPY; ReleaseStgMedium(&m);
    }
    return S_OK;
}
static IDropTargetVtbl g_drop_vt = { drop_qi, drop_add, drop_rel, drop_enter, drop_over, drop_leave, drop_drop };

HWND eb_main_hwnd(void) { return g_main; }
// Gives back the memory that only the start needed: a Direct3D 12 device alone leaves 40 MB it never
// touches again. Asked once the window is up, and when it goes to the tray.
static void CALLBACK trim_now(PTP_CALLBACK_INSTANCE i, PVOID x, PTP_TIMER t) { (void)i; (void)x; (void)t; SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }
static void trim_later(DWORD ms) {
    static PTP_TIMER t; if (!t) t = CreateThreadpoolTimer(trim_now, NULL, NULL);
    ULARGE_INTEGER due; due.QuadPart = (ULONGLONG)-((LONGLONG)ms * 10000); FILETIME f = { due.LowPart, due.HighPart };
    if (t) SetThreadpoolTimer(t, &f, 0, 500);
}
// A pop-out closes when the main window's process is gone, however it went.
static void CALLBACK main_gone(PVOID x, BOOLEAN late) { (void)x; (void)late; if (g_main) PostMessageW(g_main, WM_CLOSE, 0, 0); }
int32_t eb_close_after(int64_t pid) {
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid), w;
    return p && RegisterWaitForSingleObject(&w, p, main_gone, NULL, INFINITE, WT_EXECUTEONLYONCE);
}
static bool g_pressed; // the left button, in any of our windows
static bool g_max_later; // to be maximized once it is shown
static bool own_caption(HWND h) { return (GetWindowLongPtrW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION; }
static bool is_full(HWND h) { return !own_caption(h); }

static LRESULT hook(HWND h, UINT msg, WPARAM wp, LPARAM lp, bool *handled) {
    static UINT button_made;
    if (!button_made) button_made = RegisterWindowMessageW(L"TaskbarButtonCreated");
    if (msg == button_made && h == g_main) eb_badge_again();
    switch (msg) {
        case WM_COPYDATA: { // a word from another window of the app, in its own process
            COPYDATASTRUCT *c = (COPYDATASTRUCT *)lp;
            if (h != g_main || !c || c->dwData != EB_TELL || c->cbData > 4096) break;
            eb_push(EB_TRAY, 0, 3, 0, 0, (uint8_t *)dup8(c->lpData, c->cbData), c->cbData);
            *handled = true; return 1; }
        case WM_NCCALCSIZE:
            if (wp && own_caption(h)) {
                NCCALCSIZE_PARAMS *p = (NCCALCSIZE_PARAMS *)lp;
                LONG top = p->rgrc[0].top;
                LRESULT r = DefWindowProcW(h, msg, wp, lp);
                p->rgrc[0].top = top + (IsZoomed(h) ? frame_px(GetDpiForWindow(h)) : 0);
                *handled = true; return r;
            }
            break;
        case WM_NCHITTEST: {
            if (is_full(h)) break;
            POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }; ScreenToClient(h, &p);
            int f = frame_px(GetDpiForWindow(h));
            if (!IsZoomed(h) && p.y >= 0 && p.y <= f) {
                RECT rc; GetWindowRect(h, &rc); int right = rc.right - rc.left - 1;
                *handled = true; return p.x <= 0 ? HTTOPLEFT : right - 2 * f <= p.x ? HTTOPRIGHT : HTTOP;
            }
            if (h == g_main && PtInRect(&g_max_btn, p)) { *handled = true; return HTMAXBUTTON; }
            break;
        }
        case WM_LBUTTONDOWN: g_pressed = true; break;
        case WM_LBUTTONUP: g_pressed = false; break;
        // Another window took the mouse in the middle of a drag: the release never comes, so the drag ends here, on nothing.
        case WM_CAPTURECHANGED: if (g_pressed && (HWND)lp != h) SendMessageW(h, WM_LBUTTONUP, 0, MAKELPARAM(-160, -160)); break;
        // The maximize button is non-client for the snap menu; the page still gets its hover and click.
        case WM_NCMOUSEMOVE: case WM_NCLBUTTONDOWN: case WM_NCLBUTTONUP: case WM_NCLBUTTONDBLCLK:
            if (wp == HTMAXBUTTON) {
                POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }; ScreenToClient(h, &p);
                g_max_hot = true;
                TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE | TME_NONCLIENT, h, 0 }; TrackMouseEvent(&t);
                if (msg == WM_NCMOUSEMOVE) SendMessageW(h, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
                else if (msg == WM_NCLBUTTONUP) ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
                *handled = true; return 0;
            }
            if (msg == WM_NCMOUSEMOVE) SendMessageW(h, WM_MOUSELEAVE, 0, 0);
            break;
        case WM_NCMOUSELEAVE:
            if (g_max_hot) { g_max_hot = false; SendMessageW(h, WM_MOUSELEAVE, 0, 0); }
            break;
        // Driven by the test scripts the real pointer is elsewhere, and Windows would end every hover at once.
        case WM_MOUSELEAVE: if (GetEnvironmentVariableW(L"EB_HIDDEN", NULL, 0)) { *handled = true; return 0; } break;
        case WM_ACTIVATE: eb_push(EB_ACTIVE, (int64_t)(intptr_t)h, LOWORD(wp) != WA_INACTIVE, 0, 0, NULL, 0); break;
        case WM_SHOWWINDOW:
            trim_later(wp ? 8000 : 1000);
            if (wp && h == g_main && g_max_later) { g_max_later = false; ShowWindow(h, SW_MAXIMIZE); }
            break;
        case WM_EXITSIZEMOVE: case WM_SIZE:
            if (msg == WM_EXITSIZEMOVE || wp == SIZE_MAXIMIZED || wp == SIZE_RESTORED || wp == SIZE_MINIMIZED)
                eb_push(EB_PLACED, (int64_t)(intptr_t)h, IsZoomed(h), IsIconic(h), 0, NULL, 0);
            break;
        case WM_DPICHANGED: eb_push(EB_PLACED, (int64_t)(intptr_t)h, IsZoomed(h), 0, 1, NULL, 0); break;
        case WM_DESTROY: RevokeDragDrop(h); if (h == g_main) g_main = NULL; break;
        case WM_TIMECHANGE: eb_push(EB_CLOCK, 0, 0, 0, 0, NULL, 0); break;
        case WM_POWERBROADCAST: if (wp == PBT_APMRESUMEAUTOMATIC) eb_push(EB_CLOCK, 0, 1, 0, 0, NULL, 0); break;
        case WM_SETTINGCHANGE: if (wp == SPI_SETCLIENTAREAANIMATION || (lp && !wcscmp((const wchar_t *)lp, L"ImmersiveColorSet"))) eb_push(EB_CLOCK, 0, 2, 0, 0, NULL, 0); break;
    }
    return 0;
}

// Before the first window: the app's title bar replaces the system's.
void eb_init(void) { ebac_win_hook = hook; ebac_ui_file = pack_font; }

// A window opened: main 1 for the app's first one, whose thread the results wake.
void eb_window(uint64_t host, int32_t main) {
    HWND h = ui_win_hwnd_for_host(host);
    if (!h) return;
    if (main) { g_main = h; InterlockedExchange64(&g_host, (LONG64)host); eb_mark_window(h); }
    for (int big = 0; big < 2; big++) {
        HANDLE i = LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(big ? SM_CXICON : SM_CXSMICON), GetSystemMetrics(big ? SM_CYICON : SM_CYSMICON), LR_SHARED);
        if (i) SendMessageW(h, WM_SETICON, big ? ICON_BIG : ICON_SMALL, (LPARAM)i);
    }
    OleInitialize(NULL);
    Drop *d = calloc(1, sizeof(Drop));
    if (d) { d->lpVtbl = &g_drop_vt; d->refs = 1; d->hwnd = h; RegisterDragDrop(h, (IDropTarget *)d); drop_rel((IDropTarget *)d); }
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void eb_max_button(int32_t x, int32_t y, int32_t w, int32_t hgt) {
    double k = g_main ? GetDpiForWindow(g_main) / 96.0 : 1.0;
    g_max_btn = (RECT){ (LONG)(x * k), (LONG)(y * k), (LONG)((x + w) * k), (LONG)((y + hgt) * k) };
}

int64_t eb_phone(int32_t what, int64_t a, int64_t b, const uint8_t *x, size_t xn, const uint8_t *y, size_t yn, const uint8_t *z, size_t zn) { (void)what; (void)a; (void)b; (void)x; (void)xn; (void)y; (void)yn; (void)z; (void)zn; return 0; } // native/android
int64_t eb_win(uint64_t host, int32_t cmd, int64_t a) {
    HWND h = ui_win_hwnd_for_host(host);
    if (!h) return 0;
    switch (cmd) {
        case EB_W_MINIMIZE: ShowWindow(h, SW_MINIMIZE); return 1;
        case EB_W_TOGGLE_MAX: ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE); return 1;
        case EB_W_CLOSE: PostMessageW(h, WM_CLOSE, 0, 0); return 1;
        case EB_W_DRAG: { // the system's own move loop, from the next message on
            POINT p; GetCursorPos(&p); ReleaseCapture(); PostMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(p.x, p.y)); return 1; }
        case EB_W_SHOW:
            if (!a) { ShowWindow(h, SW_HIDE); return 1; }
            // A test copy takes nobody's keyboard.
            if (!eb_is_main_copy()) { ShowWindow(h, IsIconic(h) ? SW_SHOWNOACTIVATE : SW_SHOWNA); return 1; }
            ShowWindow(h, IsIconic(h) ? SW_RESTORE : SW_SHOW);
            // Windows lets a program come to the front only after a key press of its own.
            if (!SetForegroundWindow(h) || GetForegroundWindow() != h) { keybd_event(VK_MENU, 0, 0, 0); keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0); SetForegroundWindow(h); }
            return 1;
        case EB_W_IS_MAX: return IsZoomed(h);
        case EB_W_IS_FRONT: return GetForegroundWindow() == h;
        case EB_W_IS_VISIBLE: return IsWindowVisible(h) && !IsIconic(h);
        case EB_W_FLASH: { FLASHWINFO f = { sizeof f, h, a ? FLASHW_TRAY | FLASHW_TIMERNOFG : FLASHW_STOP, 0, 0 }; FlashWindowEx(&f); return 1; }
        case EB_W_MENU: { // the system's menu of the window, at the pointer
            HMENU m = GetSystemMenu(h, FALSE); POINT p; bool z = IsZoomed(h);
            if (!m || !GetCursorPos(&p)) return 0;
            EnableMenuItem(m, SC_RESTORE, z ? MF_ENABLED : MF_GRAYED);
            EnableMenuItem(m, SC_MAXIMIZE, z ? MF_GRAYED : MF_ENABLED);
            EnableMenuItem(m, SC_MOVE, z ? MF_GRAYED : MF_ENABLED);
            EnableMenuItem(m, SC_SIZE, z ? MF_GRAYED : MF_ENABLED);
            int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
            if (c) PostMessageW(h, WM_SYSCOMMAND, (WPARAM)c, 0);
            return 1; }
        case EB_W_DPI: return GetDpiForWindow(h);
        case EB_W_HWND: return (int64_t)(intptr_t)h;
        case EB_W_IS_FULL: return is_full(h);
        case EB_W_HOVERED: { POINT p; return GetCursorPos(&p) && WindowFromPoint(p) == h; }
    }
    return 0;
}

// The window's restored place in logical pixels: x, y, w, h, maximized.
int32_t eb_win_place(uint64_t host, float *out, size_t n) {
    HWND h = ui_win_hwnd_for_host(host); WINDOWPLACEMENT p = { sizeof p };
    if (!h || n < 5 || !GetWindowPlacement(h, &p)) return 0;
    float k = GetDpiForWindow(h) / 96.0f; RECT r = p.rcNormalPosition;
    int f = frame_px(GetDpiForWindow(h));
    out[0] = r.left / k; out[1] = r.top / k; out[2] = (r.right - r.left - 2 * f) / k; out[3] = (r.bottom - r.top - f) / k; out[4] = g_max_later || p.showCmd == SW_SHOWMAXIMIZED || IsZoomed(h) || (IsIconic(h) && (p.flags & WPF_RESTORETOMAXIMIZED));
    return 1;
}

void eb_win_move(uint64_t host, int32_t x, int32_t y) { HWND h = ui_win_hwnd_for_host(host); if (h) SetWindowPos(h, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE); }
typedef struct { float x, y, w, h; RECT at; bool on; } Place;
// The place in the pixels of the screen it lies on: each has a scale of its own.
static BOOL CALLBACK place_on(HMONITOR m, HDC dc, LPRECT r, LPARAM a) {
    (void)dc; (void)r;
    Place *p = (Place *)a; UINT dx = 96, dy; if (FAILED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    float k = dx / 96.0f; int f = frame_px(dx);
    RECT want = { (LONG)(p->x * k), (LONG)(p->y * k), (LONG)((p->x + p->w) * k) + 2 * f, (LONG)((p->y + p->h) * k) + f };
    if (MonitorFromRect(&want, MONITOR_DEFAULTTONULL) != m) return TRUE;
    p->at = want; p->on = true;
    return FALSE;
}
// In the middle of the first screen, no bigger than it.
void eb_win_center(uint64_t host, float w, float hgt) {
    HWND h = ui_win_hwnd_for_host(host); MONITORINFO mi = { sizeof mi }; UINT dx = 96, dy; POINT o = { 0, 0 };
    HMONITOR m = MonitorFromPoint(o, MONITOR_DEFAULTTOPRIMARY);
    if (!h || !GetMonitorInfoW(m, &mi)) return;
    if (FAILED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    int f = frame_px(dx), W = (int)(w * dx / 96) + 2 * f, H = (int)(hgt * dx / 96) + f, sw = mi.rcWork.right - mi.rcWork.left, sh = mi.rcWork.bottom - mi.rcWork.top;
    if (W > sw) W = sw;
    if (H > sh) H = sh;
    for (int i = 0; i < 2; i++) SetWindowPos(h, NULL, (mi.rcWork.left + mi.rcWork.right - W) / 2, (mi.rcWork.top + mi.rcWork.bottom - H) / 2, W, H, SWP_NOZORDER | SWP_NOACTIVATE);
}

void eb_win_put(uint64_t host, float x, float y, float w, float hgt, int32_t maximized) {
    HWND h = ui_win_hwnd_for_host(host);
    if (!h) return;
    Place p = { x, y, w < 640 ? 640 : w, hgt < 400 ? 400 : hgt };
    if (w > 0) EnumDisplayMonitors(NULL, NULL, place_on, (LPARAM)&p);
    if (p.on) {
        // Twice: a screen of another scale resizes the window once it gets there.
        for (int i = 0; i < 2; i++) SetWindowPos(h, NULL, p.at.left, p.at.top, p.at.right - p.at.left, p.at.bottom - p.at.top, SWP_NOZORDER | SWP_NOACTIVATE);
        // Maximizing shows a window. One started into the tray stood there empty: the engine still held it for hidden and drew nothing.
        if (maximized && IsWindowVisible(h)) ShowWindow(h, SW_MAXIMIZE); else g_max_later = maximized;
    } else eb_win_center(host, 1280, 820);
}

// ---------------------------------------------------------------- clipboard

int64_t eb_clip_html(uint8_t *out, size_t n) {
    UINT fmt = RegisterClipboardFormatW(L"HTML Format"); int64_t got = 0;
    if (!fmt || !IsClipboardFormatAvailable(fmt) || !OpenClipboard(NULL)) return 0;
    HGLOBAL g = GetClipboardData(fmt);
    if (g) { size_t k = GlobalSize(g); const void *p = GlobalLock(g); if (p) { if (k <= n) { memcpy(out, p, k); got = (int64_t)k; } GlobalUnlock(g); } }
    CloseClipboard();
    return got;
}

// The copied files' paths, one a line; how long they are, written when they fit.
int64_t eb_clip_files(uint8_t *out, size_t n) {
    int64_t got = 0;
    if (!IsClipboardFormatAvailable(CF_HDROP) || !OpenClipboard(NULL)) return 0;
    HDROP d = (HDROP)GetClipboardData(CF_HDROP);
    if (d) { size_t k = 0; uint8_t *p = hdrop_paths(d, &k); if (p) { if (k <= n) memcpy(out, p, k); got = (int64_t)k; } free(p); }
    CloseClipboard();
    return got;
}

void eb_no_window(void) { MessageBoxW(NULL, L"EBAChat can't open its window: it needs a video driver with Direct3D 12.", L"EBAChat", MB_ICONERROR); }
void eb_tray_menu(const uint8_t *labels, size_t n) { (void)labels; (void)n; } // the app draws that menu itself here
// A copied picture, written at path: 1 a PNG (a screenshot too), 2 a GIF, 3 a JPEG, 4 an SVG, 0 when there is none.
int32_t eb_clip_picture(const uint8_t *path, size_t pn) {
    int32_t ok = 0; UINT kinds[] = { RegisterClipboardFormatW(L"PNG"), RegisterClipboardFormatW(L"GIF"), RegisterClipboardFormatW(L"JFIF"), RegisterClipboardFormatW(L"image/svg+xml") };
    if (!OpenClipboard(NULL)) return 0;
    // The first of them is what the program that copied it holds best.
    int32_t kind = 0;
    for (UINT f = 0; !kind && (f = EnumClipboardFormats(f)) != 0;) for (int32_t i = 0; i < 4; i++) if (f == kinds[i]) kind = i + 1;
    HGLOBAL g = kind ? GetClipboardData(kinds[kind - 1]) : NULL; wchar_t *w = eb_wide(path, pn);
    if (w && (g || IsClipboardFormatAvailable(CF_DIB))) make_parent(w);
    if (g && w) { size_t k = GlobalSize(g); const uint8_t *p = GlobalLock(g); if (p) { put_now(w, p, k); GlobalUnlock(g); ok = GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES ? kind : 0; } }
    if (!ok && (g = GetClipboardData(CF_DIB))) {
        size_t k = GlobalSize(g); const BITMAPINFO *bi = GlobalLock(g);
        if (bi && k > sizeof(BITMAPINFOHEADER)) {
            int W = bi->bmiHeader.biWidth, H = abs(bi->bmiHeader.biHeight);
            size_t colors = bi->bmiHeader.biBitCount <= 8 ? (bi->bmiHeader.biClrUsed ? bi->bmiHeader.biClrUsed : (1u << bi->bmiHeader.biBitCount)) * 4u : bi->bmiHeader.biCompression == BI_BITFIELDS ? 12u : 0u;
            const uint8_t *bits = (const uint8_t *)bi + bi->bmiHeader.biSize + colors;
            if (W > 0 && H > 0 && W <= 16384 && H <= 16384 && (size_t)(bits - (const uint8_t *)bi) < k) {
                uint8_t *px = malloc((size_t)W * H * 4); HDC dc = GetDC(NULL);
                BITMAPINFO to = { .bmiHeader = { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } };
                HBITMAP bm = CreateDIBitmap(dc, &bi->bmiHeader, CBM_INIT, bits, bi, DIB_RGB_COLORS);
                if (px && bm && GetDIBits(dc, bm, 0, (UINT)H, px, &to, DIB_RGB_COLORS)) {
                    for (size_t i = 0; i < (size_t)W * H * 4; i += 4) { uint8_t b = px[i]; px[i] = px[i + 2]; px[i + 2] = b; px[i + 3] = 255; }
                    ok = eb_png_write(path, pn, px, (size_t)W * H * 4, (uint32_t)W, (uint32_t)H);
                }
                if (bm) DeleteObject(bm);
                ReleaseDC(NULL, dc); free(px);
            }
        }
        if (bi) GlobalUnlock(g);
    }
    CloseClipboard(); free(w);
    return ok;
}

// The picture file at path onto the clipboard: as PNG for apps that take it, and as a bitmap.
int32_t eb_clip_put_picture(const uint8_t *rgba, size_t n, uint32_t w, uint32_t h, const uint8_t *png, size_t png_n) {
    if (!w || !h || n < (size_t)w * h * 4 || !OpenClipboard(g_main)) return 0;
    EmptyClipboard();
    size_t bytes = sizeof(BITMAPINFOHEADER) + (size_t)w * h * 4;
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (g) {
        uint8_t *p = GlobalLock(g);
        *(BITMAPINFOHEADER *)p = (BITMAPINFOHEADER){ sizeof(BITMAPINFOHEADER), (LONG)w, (LONG)h, 1, 32, BI_RGB };
        p += sizeof(BITMAPINFOHEADER);
        for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
            const uint8_t *s = rgba + ((size_t)(h - 1 - y) * w + x) * 4; uint8_t *d = p + ((size_t)y * w + x) * 4; uint32_t a = s[3];
            d[0] = (uint8_t)((s[2] * a + 255u * (255u - a)) / 255u); d[1] = (uint8_t)((s[1] * a + 255u * (255u - a)) / 255u); d[2] = (uint8_t)((s[0] * a + 255u * (255u - a)) / 255u); d[3] = 255;
        }
        GlobalUnlock(g); if (!SetClipboardData(CF_DIB, g)) GlobalFree(g);
    }
    if (png_n && (g = GlobalAlloc(GMEM_MOVEABLE, png_n))) {
        memcpy(GlobalLock(g), png, png_n); GlobalUnlock(g);
        if (!SetClipboardData(RegisterClipboardFormatW(L"PNG"), g)) GlobalFree(g);
    }
    CloseClipboard();
    return 1;
}

// The picture file at path onto the clipboard, drawn at its own size, as a bitmap and as PNG. On a pool thread: big ones take a while.
static void clip_file_job(void *a) {
    char *path = a; size_t pn = strlen(path); wchar_t *w = eb_wide((uint8_t *)path, pn); Buf b = { 0 }, png = { 0 };
    if (w && read_file(w, &b)) {
        uint32_t pw = 0, ph = 0, n = 1, W = 0, H = 0; size_t len = 0; bool co = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED));
        bool svg = is_svg(b.p, b.len);
        // Straight RGBA after a frame's delay, except from an SVG.
        uint8_t *px = svg ? draw_svg(b.p, b.len, 0, 0, &pw, &ph, &W, &H, &len) : decode(b.p, b.len, 0, 0, 1, &pw, &ph, &n, &W, &H, &len);
        size_t head = svg ? 0 : 4;
        if (px && len >= head + (size_t)pw * ph * 4) {
            char *out = malloc(pn + 5);
            if (out) { memcpy(out, path, pn); memcpy(out + pn, ".png", 5); wchar_t *ow = eb_wide((uint8_t *)out, pn + 4);
                if (ow && eb_png_write((uint8_t *)out, pn + 4, px + head, len - head, pw, ph)) read_file(ow, &png);
                if (ow) DeleteFileW(ow);
                free(ow); free(out); }
            eb_clip_put_picture(px + head, len - head, pw, ph, png.p, png.len);
        }
        free(px);
        if (co) CoUninitialize();
        DeleteFileW(w);
    }
    free(w); free(b.p); free(png.p); free(path);
}
void eb_clip_put_file(const uint8_t *path, size_t pn) { char *p = dup8(path, pn); if (p && !eb_run(0, clip_file_job, p)) free(p); }

// ---------------------------------------------------------------- the system: time, idle, secrets, spelling, sounds, files

// Seconds east of UTC here at that moment (milliseconds since 1970).
int32_t eb_utc_offset(int64_t ms) {
    ULARGE_INTEGER t; t.QuadPart = (ULONGLONG)(ms + 11644473600000LL) * 10000ULL;
    FILETIME ft = { t.LowPart, t.HighPart }; SYSTEMTIME u, l;
    if (!FileTimeToSystemTime(&ft, &u) || !SystemTimeToTzSpecificLocalTimeEx(NULL, &u, &l)) return 0;
    FILETIME lf; if (!SystemTimeToFileTime(&l, &lf)) return 0;
    ULARGE_INTEGER v = { .LowPart = lf.dwLowDateTime, .HighPart = lf.dwHighDateTime };
    return (int32_t)(((int64_t)v.QuadPart - (int64_t)(t.QuadPart / 10000000ULL * 10000000ULL)) / 10000000LL);
}

// Windows' own ICU knows the IANA zones.
typedef int32_t UErr;
typedef void *(*UcalOpen)(const wchar_t *, int32_t, const char *, int32_t, UErr *);
typedef void (*UcalClose)(void *);
typedef void (*UcalSet)(void *, double, UErr *);
typedef int32_t (*UcalGet)(const void *, int32_t, UErr *);
typedef int32_t (*UcalDef)(wchar_t *, int32_t, UErr *);
typedef int32_t (*UcalCanon)(const wchar_t *, int32_t, wchar_t *, int32_t, int8_t *, UErr *);
static void *icu(const char *name) { static HMODULE m; if (!m) m = LoadLibraryExW(L"icu.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32); return m ? (void *)GetProcAddress(m, name) : NULL; }
// Its zones are of 2022: what changed since then, from which second, and a zone that keeps the same time.
// ponytail: no Egypt and Morocco, whose summers follow rules of their own; ship the tz database if they matter.
static const struct { const wchar_t *zone; int64_t since; const wchar_t *now; int32_t add; } ZONES[] = {
    { L"Asia/Almaty", 1709229600, L"Etc/GMT-5", 0 }, { L"Asia/Qostanay", 1709229600, L"Etc/GMT-5", 0 },
    { L"Asia/Urumqi", 0, L"Etc/GMT-6", 0 }, { L"Asia/Kashgar", 0, L"Etc/GMT-6", 0 },
    { L"America/Asuncion", 1742698800, L"Etc/GMT+3", 0 }, { L"America/Coyhaique", 1742439600, L"Etc/GMT+3", 0 }, { L"America/Coyhaique", 0, L"America/Santiago", 0 },
    { L"America/Nuuk", 1711846800, L"Europe/Paris", -10800 }, { L"America/Godthab", 1711846800, L"Europe/Paris", -10800 }, { L"America/Scoresbysund", 1711846800, L"Europe/Paris", -10800 },
    { L"America/Vancouver", 1793523600, L"Etc/GMT+7", 0 }, { L"Canada/Pacific", 1793523600, L"Etc/GMT+7", 0 },
    { L"America/Edmonton", 1793520000, L"Etc/GMT+6", 0 }, { L"America/Inuvik", 1793520000, L"Etc/GMT+6", 0 }, { L"America/Yellowknife", 1793520000, L"Etc/GMT+6", 0 }, { L"Canada/Mountain", 1793520000, L"Etc/GMT+6", 0 },
    { L"America/Winnipeg", 1793516400, L"Etc/GMT+5", 0 }, { L"America/Rainy_River", 1793516400, L"Etc/GMT+5", 0 }, { L"Canada/Central", 1793516400, L"Etc/GMT+5", 0 },
};
// INT32_MIN: there is no such zone (ICU would take it for Greenwich).
int32_t eb_zone_offset(const uint8_t *zone, size_t n, int64_t ms) {
    UcalOpen open = (UcalOpen)icu("ucal_open"); UcalClose close = (UcalClose)icu("ucal_close"); UcalSet set = (UcalSet)icu("ucal_setMillis"); UcalGet get = (UcalGet)icu("ucal_get");
    if (!n || !open || !close || !set || !get) return eb_utc_offset(ms);
    wchar_t *z = eb_wide(zone, n); const wchar_t *id = z; UErr e = 0; int32_t off = 0, add = 0;
    for (size_t i = 0; i < sizeof ZONES / sizeof *ZONES; i++) if (ms / 1000 >= ZONES[i].since && !wcscmp(z, ZONES[i].zone)) { id = ZONES[i].now; add = ZONES[i].add; break; }
    UcalCanon canon = (UcalCanon)icu("ucal_getCanonicalTimeZoneID"); wchar_t known[128]; int8_t sys = 1;
    if (canon) { canon(id, -1, known, 128, &sys, &e); if (e > 0 || !sys) { free(z); return INT32_MIN; } }
    void *c = open(id, -1, NULL, 0, &e); free(z);
    if (e > 0 || !c) return eb_utc_offset(ms);
    set(c, (double)ms, &e); off = (get(c, 15, &e) + get(c, 16, &e)) / 1000 + add; close(c);
    return off;
}
int64_t eb_zone_name(uint8_t *out, size_t n) {
    UcalDef def = (UcalDef)icu("ucal_getDefaultTimeZone"); wchar_t w[128]; UErr e = 0;
    int32_t k = def ? def(w, 128, &e) : 0;
    if (k <= 0 || e > 0) return 0;
    size_t u = 0; char *s = eb_utf8(w, k, &u); if (u > n) u = n;
    if (s) memcpy(out, s, u);
    free(s); return (int64_t)u;
}

int64_t eb_now_ms(void) { FILETIME f; GetSystemTimePreciseAsFileTime(&f); ULARGE_INTEGER u = { .LowPart = f.dwLowDateTime, .HighPart = f.dwHighDateTime }; return (int64_t)(u.QuadPart / 10000ULL) - 11644473600000LL; }
int64_t eb_idle_ms(void) { LASTINPUTINFO i = { sizeof i, 0 }; return GetLastInputInfo(&i) ? (int64_t)(GetTickCount() - i.dwTime) : 0; }
/* The key that types `ch` on the layout in use, letters as their small Latin ones; bit 16: Shift is down. */
int64_t eb_key_of(int64_t ch) {
    SHORT k = ch > 0 && ch < 0x10000 ? VkKeyScanW((WCHAR)ch) : -1;
    int vk = k & 0xFF;
    return (k != -1 && vk >= 'A' && vk <= 'Z' ? vk + 32 : ch & 0xFFFF) | (GetKeyState(VK_SHIFT) < 0 ? 0x10000 : 0);
}
int32_t eb_click_ms(void) { return (int32_t)GetDoubleClickTime(); }
int32_t eb_animations(void) { BOOL on = TRUE; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0); return on; }
int32_t eb_dark_system(void) { DWORD v = 1, n = sizeof v; RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &n); return !v; }

int64_t eb_env(const uint8_t *name, size_t nn, uint8_t *out, size_t n) {
    wchar_t *k = eb_wide(name, nn), buf[4096]; DWORD got = k ? GetEnvironmentVariableW(k, buf, 4096) : 0; free(k);
    if (!got || got >= 4096) return 0;
    size_t u = 0; char *s = eb_utf8(buf, (int)got, &u); if (u > n) u = 0; if (s) memcpy(out, s, u); free(s); return (int64_t)u;
}

// The token's entry in the credential store: EBAChat/<the session file>.
static wchar_t *cred_name(const uint8_t *acc, size_t an) {
    wchar_t *a = eb_wide(acc, an); size_t k = a ? wcslen(a) + 9 : 0; wchar_t *t = a ? malloc(k * sizeof(wchar_t)) : NULL;
    if (t) swprintf_s(t, k, L"EBAChat/%s", a);
    free(a); return t;
}
int64_t eb_cred_get(const uint8_t *acc, size_t an, uint8_t *out, size_t n) {
    wchar_t *a = cred_name(acc, an), *old = eb_wide(acc, an); CREDENTIALW *c = NULL; int64_t got = 0;
    // Earlier builds kept it under the bare path: moved over once.
    if (a && old && CredReadW(old, CRED_TYPE_GENERIC, 0, &c)) { c->TargetName = a; if (CredWriteW(c, 0)) CredDeleteW(old, CRED_TYPE_GENERIC, 0); CredFree(c); c = NULL; }
    if (a && CredReadW(a, CRED_TYPE_GENERIC, 0, &c)) { if (c->CredentialBlobSize <= n) { memcpy(out, c->CredentialBlob, c->CredentialBlobSize); got = c->CredentialBlobSize; } CredFree(c); }
    free(a); free(old); return got;
}
int32_t eb_cred_put(const uint8_t *acc, size_t an, const uint8_t *s, size_t n) {
    // The session is saved often, its token rarely changes.
    uint8_t was[1024]; if (n && eb_cred_get(acc, an, was, sizeof was) == (int64_t)n && !memcmp(was, s, n)) return 1;
    wchar_t *a = cred_name(acc, an); int32_t ok = 0;
    if (a && !n) { CredDeleteW(a, CRED_TYPE_GENERIC, 0); ok = 1; }
    else if (a) { CREDENTIALW c = { .Type = CRED_TYPE_GENERIC, .TargetName = a, .CredentialBlobSize = (DWORD)n, .CredentialBlob = (LPBYTE)s, .Persist = CRED_PERSIST_LOCAL_MACHINE, .UserName = L"EBAChat" }; ok = CredWriteW(&c, 0); }
    free(a); return ok;
}

// The user's languages' dictionaries: a word is right when any of them knows it.
#define MAX_LANGS 6
static const GUID SPELL_CLSID = { 0x7AB36653, 0x1796, 0x484B, { 0xBD, 0xFA, 0xE7, 0x4F, 0x1D, 0xB7, 0xC1, 0xDC } };
static const GUID SPELL_IID = { 0x8E018A9D, 0x2415, 0x4677, { 0xBF, 0x08, 0x79, 0x4E, 0xA6, 0x1F, 0x94, 0xBB } };
static ISpellChecker *g_spell[MAX_LANGS]; static int g_spell_n = -1;
// The dictionary of this language, or of its other region (typing en-GB, the dictionary en-US); each once.
static void spell_lang(ISpellCheckerFactory *f, const wchar_t *tag) {
    static wchar_t had[MAX_LANGS][LOCALE_NAME_MAX_LENGTH];
    IEnumString *e = NULL; LPOLESTR s = NULL; wchar_t near_[LOCALE_NAME_MAX_LENGTH] = L"", hit[LOCALE_NAME_MAX_LENGTH] = L"";
    size_t k = wcscspn(tag, L"-_");
    if (g_spell_n >= MAX_LANGS || !*tag || FAILED(ISpellCheckerFactory_get_SupportedLanguages(f, &e))) return;
    for (int i = 0; i < 256 && !*hit && IEnumString_Next(e, 1, &s, NULL) == S_OK; i++) {
        if (!_wcsicmp(s, tag)) wcsncpy_s(hit, LOCALE_NAME_MAX_LENGTH, s, _TRUNCATE);
        else if (!*near_ && wcscspn(s, L"-_") == k && !_wcsnicmp(s, tag, k)) wcsncpy_s(near_, LOCALE_NAME_MAX_LENGTH, s, _TRUNCATE);
        CoTaskMemFree(s);
    }
    IEnumString_Release(e);
    if (!*hit) wcscpy_s(hit, LOCALE_NAME_MAX_LENGTH, near_);
    for (int i = 0; i < g_spell_n; i++) if (!wcscmp(had[i], hit)) return;
    if (*hit && SUCCEEDED(ISpellCheckerFactory_CreateSpellChecker(f, hit, &g_spell[g_spell_n]))) wcscpy_s(had[g_spell_n++], LOCALE_NAME_MAX_LENGTH, hit);
}
static void spell_init(void) {
    if (g_spell_n >= 0) return;
    g_spell_n = 0; CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ISpellCheckerFactory *f = NULL;
    if (FAILED(CoCreateInstance(&SPELL_CLSID, NULL, CLSCTX_INPROC_SERVER, &SPELL_IID, (void **)&f))) return;
    // What the user types in first, then what Windows shows them.
    HKL kl[64]; int k = GetKeyboardLayoutList(64, kl); wchar_t tag[LOCALE_NAME_MAX_LENGTH], ui[1024];
    for (int i = 0; i < k; i++) if (LCIDToLocaleName(MAKELCID(LOWORD((uintptr_t)kl[i]), SORT_DEFAULT), tag, LOCALE_NAME_MAX_LENGTH, 0)) spell_lang(f, tag);
    ULONG n = 0, len = 1024;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &n, ui, &len)) for (wchar_t *p = ui; *p; p += wcslen(p) + 1) spell_lang(f, p);
    ISpellCheckerFactory_Release(f);
}
int32_t eb_spell_ok(const uint8_t *word, size_t n) {
    spell_init(); if (!g_spell_n) return 1;
    wchar_t *w = eb_wide(word, n); int32_t ok = !w;
    for (int i = 0; w && i < g_spell_n && !ok; i++) {
        IEnumSpellingError *e = NULL; ISpellingError *x = NULL;
        if (FAILED(ISpellChecker_Check(g_spell[i], w, &e))) { ok = 1; break; }
        if (IEnumSpellingError_Next(e, &x) != S_OK) ok = 1; else ISpellingError_Release(x);
        IEnumSpellingError_Release(e);
    }
    free(w); return ok;
}
int64_t eb_spell_suggest(const uint8_t *word, size_t n, uint8_t *out, size_t cap) {
    spell_init(); wchar_t *w = eb_wide(word, n); size_t at = 0;
    for (int i = 0; w && i < g_spell_n; i++) {
        IEnumString *e = NULL; LPOLESTR s = NULL;
        if (FAILED(ISpellChecker_Suggest(g_spell[i], w, &e))) continue;
        int count = 0;
        while (count < 5 && IEnumString_Next(e, 1, &s, NULL) == S_OK) { size_t u = 0; char *t = eb_utf8(s, (int)wcslen(s), &u); if (t && at + u + 1 <= cap) { memcpy(out + at, t, u); at += u; out[at++] = '\n'; count++; } free(t); CoTaskMemFree(s); }
        IEnumString_Release(e);
    }
    free(w); return (int64_t)at;
}
int64_t eb_tools_list(uint8_t *out, size_t cap) { (void)out; (void)cap; return 0; } // the Mac's Writing Tools
void eb_tools_open(int64_t tag, int64_t box, const uint8_t *s, size_t n, int64_t a, int64_t b) { (void)tag; (void)box; (void)s; (void)n; (void)a; (void)b; }
void eb_spell_add(const uint8_t *word, size_t n) { spell_init(); wchar_t *w = eb_wide(word, n); if (w && g_spell_n) ISpellChecker_Add(g_spell[0], w); free(w); }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h" // github.com/lieff/minimp3, CC0, untouched
#pragma clang diagnostic pop
int64_t eb_asset(const uint8_t *name, size_t n, uint8_t *out, size_t cap);
#define SOUND_MAX (48000 * 10) // ten seconds: these are short
// A notification's sound, an MP3 of ours, as the WAV Windows plays from memory. A second one ends the first.
static void sound_job(void *a) {
    char *name = a; int64_t len = eb_asset((uint8_t *)name, strlen(name), NULL, 0);
    uint8_t *f = len > 0 ? malloc((size_t)len) : NULL; int16_t *wav = f ? malloc(44 + (SOUND_MAX + MINIMP3_MAX_SAMPLES_PER_FRAME) * 4) : NULL, *pcm = wav ? wav + 22 : NULL;
    mp3dec_t *d = malloc(sizeof *d); mp3dec_frame_info_t i; int hz = 0, ch = 0; uint32_t got = 0; // moments
    if (wav && d && eb_asset((uint8_t *)name, strlen(name), f, (size_t)len) == len) {
        mp3dec_init(d);
        for (int64_t at = 0; at < len && got < SOUND_MAX; at += i.frame_bytes) {
            int n = mp3dec_decode_frame(d, f + at, (int)(len - at), pcm + (size_t)got * (ch ? ch : 1), &i);
            if (!i.frame_bytes || (n && hz && (i.hz != hz || i.channels != ch))) break;
            if (n) { hz = i.hz; ch = i.channels; got += (uint32_t)n; }
        }
        if (got) {
            uint32_t body = got * (uint32_t)ch * 2; struct { char riff[4]; uint32_t all; char wave[8]; uint32_t head; uint16_t pcm, channels; uint32_t hz, second; uint16_t moment, bits; char data[4]; uint32_t body; } h =
                { "RIFF", 36 + body, "WAVEfmt ", 16, 1, (uint16_t)ch, (uint32_t)hz, (uint32_t)(hz * ch * 2), (uint16_t)(ch * 2), 16, "data", body };
            _Static_assert(sizeof h == 44, "a WAV's head"); memcpy(wav, &h, 44);
            PlaySoundW((const wchar_t *)wav, NULL, SND_MEMORY | SND_SYNC | SND_NODEFAULT);
        }
    }
    free(d); free(wav); free(f); free(name);
}
void eb_sound(const uint8_t *name, size_t n) {
    char *s = eb_speaks() && n < 200 ? calloc(1, n + 1) : NULL;
    if (s) { memcpy(s, name, n); if (!eb_run(0, sound_job, s)) free(s); }
}

// Linux's player in the window; here the browser's own does it.
void eb_film_open(int64_t id, const uint8_t *u, size_t un, const uint8_t *h, size_t hn, int32_t w, int32_t hh) { (void)id; (void)u; (void)un; (void)h; (void)hn; (void)w; (void)hh; }
void eb_film_do(int64_t id, int32_t what, double a) { (void)id; (void)what; (void)a; }
void eb_film_box(int64_t id, int32_t w, int32_t h) { (void)id; (void)w; (void)h; }
void eb_film_close(int64_t id) { (void)id; }

// Opens an address or a file the system's way (verb "open"), or shows the file in its folder.
int32_t eb_open(const uint8_t *what, size_t n, int32_t reveal) {
    // A hidden test run opens nothing on the user's screen: it says what it would open.
    if (GetEnvironmentVariableW(L"EB_HIDDEN", NULL, 0)) { fprintf(stderr, "open: %.*s\n", (int)n, (const char *)what); return 1; }
    wchar_t *w = eb_wide(what, n); int32_t ok = 0;
    if (w && reveal) { PIDLIST_ABSOLUTE id = ILCreateFromPathW(w); if (id) { CoInitializeEx(NULL, COINIT_APARTMENTTHREADED); ok = SUCCEEDED(SHOpenFolderAndSelectItems(id, 0, NULL, 0)); ILFree(id); } }
    else if (w) ok = (INT_PTR)ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32;
    free(w); return ok;
}

// The mark a browser puts on what it downloads: Windows asks before running it.
void eb_mark_downloaded(const uint8_t *path, size_t n) {
    wchar_t *w = eb_wide(path, n); if (!w) return;
    size_t k = wcslen(w) + 32; wchar_t *s = calloc(k, sizeof(wchar_t));
    if (s) { swprintf_s(s, k, L"%s:Zone.Identifier", w); static const char z[] = "[ZoneTransfer]\r\nZoneId=3\r\n"; HANDLE f = CreateFileW(s, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); if (f != INVALID_HANDLE_VALUE) { DWORD d; WriteFile(f, z, sizeof z - 1, &d, NULL); CloseHandle(f); } free(s); }
    free(w);
}

int64_t eb_folder(int32_t which, uint8_t *out, size_t n) {
    PWSTR p = NULL; const KNOWNFOLDERID *id = which == 0 ? &FOLDERID_Profile : which == 1 ? &FOLDERID_LocalAppData : &FOLDERID_Downloads;
    if (which == 3) { wchar_t exe[MAX_PATH]; DWORD k = GetModuleFileNameW(NULL, exe, MAX_PATH); size_t u = 0; char *s = eb_utf8(exe, (int)k, &u); if (s && u <= n) memcpy(out, s, u); else u = 0; free(s); return (int64_t)u; }
    // Test copies are given a cache of their own this way; the known folder doesn't look at it.
    wchar_t own[MAX_PATH]; DWORD on = which == 1 ? GetEnvironmentVariableW(L"LOCALAPPDATA", own, MAX_PATH) : 0;
    if (on > 0 && on < MAX_PATH) { p = CoTaskMemAlloc((on + 1) * sizeof(wchar_t)); if (p) memcpy(p, own, (on + 1) * sizeof(wchar_t)); }
    if (!p && FAILED(SHGetKnownFolderPath(id, 0, NULL, &p))) return 0;
    size_t u = 0; char *s = eb_utf8(p, (int)wcslen(p), &u); CoTaskMemFree(p);
    if (s && u <= n) memcpy(out, s, u); else u = 0;
    free(s); return (int64_t)u;
}

// ---------------------------------------------------------------- the file dialog

typedef struct { int64_t id; HWND owner; bool many; wchar_t *dir, *name; } Pick;
static bool path_line(Buf *b, IShellItem *it) {
    PWSTR w = NULL;
    if (FAILED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &w))) return false;
    size_t u = 0; char *s = eb_utf8(w, (int)wcslen(w), &u);
    if (s) { buf_add(b, s, u); buf_add(b, "\n", 1); }
    free(s); CoTaskMemFree(w); return true;
}
// "Save as": where to put a file called p->name, asked in p->dir.
static void save_as(const Pick *p, Buf *b) {
    IFileDialog *d = NULL; IShellItem *it = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&d))) return;
    DWORD o = 0; IFileDialog_GetOptions(d, &o); IFileDialog_SetOptions(d, o | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
    if (p->dir && SUCCEEDED(SHCreateItemFromParsingName(p->dir, NULL, &IID_IShellItem, (void **)&it))) { IFileDialog_SetFolder(d, it); IShellItem_Release(it); it = NULL; }
    IFileDialog_SetFileName(d, p->name);
    if (SUCCEEDED(IFileDialog_Show(d, p->owner)) && SUCCEEDED(IFileDialog_GetResult(d, &it))) { path_line(b, it); IShellItem_Release(it); }
    IFileDialog_Release(d);
}
// On its own thread, which pumps the dialog's messages. The answer is a request's: its "headers" are the paths, one a line.
static unsigned __stdcall pick_thread(void *arg) {
    Pick p = *(Pick *)arg; free(arg);
    Buf b = { 0 };
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog *d = NULL; IShellItemArray *all = NULL; DWORD n = 0, o = 0;
    if (p.name) save_as(&p, &b);
    else if (SUCCEEDED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) {
        IFileOpenDialog_GetOptions(d, &o);
        IFileOpenDialog_SetOptions(d, o | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | (p.many ? FOS_ALLOWMULTISELECT : 0));
        if (SUCCEEDED(IFileOpenDialog_Show(d, p.owner)) && SUCCEEDED(IFileOpenDialog_GetResults(d, &all))) IShellItemArray_GetCount(all, &n);
        for (DWORD i = 0; i < n; i++) {
            IShellItem *it = NULL;
            if (SUCCEEDED(IShellItemArray_GetItemAt(all, i, &it))) { path_line(&b, it); IShellItem_Release(it); }
        }
        if (all) IShellItemArray_Release(all);
        IFileOpenDialog_Release(d);
    }
    if (SUCCEEDED(hr)) CoUninitialize();
    free(p.dir); free(p.name);
    eb_push(EB_HTTP, p.id, 200, 0, (int64_t)b.len, b.p, b.len);
    return 0;
}
static void pick_start(Pick v) {
    Pick *p = malloc(sizeof(Pick)); HANDLE t = NULL;
    if (p) { *p = v; t = (HANDLE)_beginthreadex(NULL, 0, pick_thread, p, 0, NULL); }
    if (t) CloseHandle(t); else { free(p); free(v.dir); free(v.name); }
}
void eb_pick_files(int64_t id, uint64_t host, int32_t many) { pick_start((Pick){ id, (HWND)ui_win_hwnd_for_host(host), many != 0 }); }
void eb_save_as(int64_t id, uint64_t host, const uint8_t *dir, size_t dn, const uint8_t *name, size_t nn) {
    pick_start((Pick){ id, (HWND)ui_win_hwnd_for_host(host), false, eb_wide(dir, dn), eb_wide(name, nn) });
}

// ---------------------------------------------------------------- files

static int64_t read_into(const wchar_t *path, uint8_t *out, size_t n) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz; DWORD got = 0;
    int64_t len = GetFileSizeEx(f, &sz) && sz.QuadPart < (256 << 20) ? sz.QuadPart : -1;
    if (len >= 0 && (size_t)len <= n && n) if (!ReadFile(f, out, (DWORD)len, &got, NULL) || got != (DWORD)len) len = -1;
    CloseHandle(f);
    return len;
}

// The size of a file of ours (its bytes too, when they fit in out); -1 when there is none.
int64_t eb_asset(const uint8_t *name, size_t n, uint8_t *out, size_t cap) {
    if (pack_there()) return pack_get((const char *)name, n, out, cap);
    wchar_t *w = eb_wide(name, n), path[MAX_PATH * 2]; // a development build, from the project's folder
    if (!w) return -1;
    _snwprintf(path, MAX_PATH * 2, L"assets\\%s", w); path[MAX_PATH * 2 - 1] = 0;
    free(w);
    return read_into(path, out, cap);
}

int64_t eb_file_read(const uint8_t *path, size_t n, uint8_t *out, size_t cap) {
    wchar_t *w = eb_wide(path, n);
    int64_t len = w ? read_into(w, out, cap) : -1;
    free(w);
    return len;
}

int64_t eb_file_size(const uint8_t *path, size_t n) {
    wchar_t *w = eb_wide(path, n); WIN32_FILE_ATTRIBUTE_DATA a;
    bool ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &a) && !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    free(w);
    return ok ? (int64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow : -1;
}

typedef struct { wchar_t *path; uint8_t *p; size_t n; } Put;
static bool put_now(const wchar_t *path, const uint8_t *p, size_t n) {
    wchar_t tmp[MAX_PATH * 2 + 16];
    make_parent(path);
    static volatile LONG serial;
    _snwprintf(tmp, MAX_PATH * 2 + 16, L"%s.%lx.tmp", path, InterlockedIncrement(&serial)); tmp[MAX_PATH * 2 + 15] = 0;
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    bool ok = WriteFile(f, p, (DWORD)n, &put, NULL) && put == n;
    CloseHandle(f);
    ok = ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
    if (!ok) DeleteFileW(tmp);
    return ok;
}
static void put_job(void *a) { Put *p = a; put_now(p->path, p->p, p->n); free(p->path); free(p->p); free(p); }

// Writes the whole file at once, making its folder. `later` does it on another thread and answers 1.
int32_t eb_file_write(const uint8_t *path, size_t pn, const uint8_t *bytes, size_t n, int32_t later) {
    wchar_t *w = eb_wide(path, pn);
    if (!w) return 0;
    if (later) {
        Put *p = calloc(1, sizeof(Put));
        if (p) { p->path = w; p->p = (uint8_t *)dup8(bytes, n); p->n = n; if (p->p && eb_run(0, put_job, p)) return 1; free(p->p); free(p); }
    }
    bool ok = put_now(w, bytes, n);
    free(w);
    return ok;
}
void eb_file_remove(const uint8_t *path, size_t n) { wchar_t *w = eb_wide(path, n); if (w) DeleteFileW(w); free(w); }

// ---------------------------------------------------------------- a newer version of the program, in place of this one

// The program's file with this after its name.
static bool beside(wchar_t out[MAX_PATH * 2], const wchar_t *end) {
    DWORD n = GetModuleFileNameW(NULL, out, MAX_PATH * 2);
    if (!n || n + wcslen(end) >= MAX_PATH * 2) return false;
    wcscpy_s(out + n, MAX_PATH * 2 - n, end);
    return true;
}
static const wchar_t *const OLD[] = { L".0.old", L".1.old", L".2.old", L".3.old" }; // several: one that still runs can't be thrown away
// Throws away what the last update left. 1: this file can be replaced, 0: its folder is closed to us, -1: a development build, never updated.
int32_t eb_update_ready(void) {
    wchar_t p[MAX_PATH * 2];
    if (!pack_there()) return -1;
    for (int i = 0; i < 4; i++) if (beside(p, OLD[i])) DeleteFileW(p);
    HANDLE f = beside(p, L".new") ? CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL) : INVALID_HANDLE_VALUE;
    if (f == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(f);
    return 1;
}
// A program that runs can't be written over, but it can be renamed.
static bool replace_own(const uint8_t *p, size_t n) {
    wchar_t own[MAX_PATH * 2], fresh[MAX_PATH * 2], old[MAX_PATH * 2]; DWORD put = 0;
    if (!beside(own, L"") || !beside(fresh, L".new")) return false;
    HANDLE f = CreateFileW(fresh, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool ok = WriteFile(f, p, (DWORD)n, &put, NULL) && put == n && FlushFileBuffers(f), away = false;
    CloseHandle(f);
    for (int i = 0; ok && !away && i < 4; i++) away = beside(old, OLD[i]) && MoveFileExW(own, old, MOVEFILE_REPLACE_EXISTING);
    ok = away && MoveFileExW(fresh, own, 0);
    if (ok) SetFileAttributesW(old, FILE_ATTRIBUTE_HIDDEN);
    else { if (away) MoveFileExW(old, own, 0); DeleteFileW(fresh); }
    return ok;
}
static void update_job(void *a) { Put *p = a; eb_push(EB_UPDATE, 0, replace_own(p->p, p->n), 0, 0, NULL, 0); free(p->p); free(p); }
// The new file's bytes, checked by now. UPDATE says how it went. `asked`: for a phone.
void eb_update(const uint8_t *bytes, size_t n, int32_t asked) {
    (void)asked;
    Put *p = calloc(1, sizeof(Put));
    if (p) { p->p = (uint8_t *)dup8(bytes, n); p->n = n; if (p->p && eb_run(0, update_job, p)) return; free(p->p); free(p); }
    eb_push(EB_UPDATE, 0, 0, 0, 0, NULL, 0);
}

typedef struct { wchar_t *path; uint64_t at, size; } Kept;
static void walk(const wchar_t *dir, int depth, Kept **list, size_t *n, size_t *cap) {
    wchar_t pat[MAX_PATH * 2]; WIN32_FIND_DATAW d;
    _snwprintf(pat, MAX_PATH * 2, L"%s\\*", dir); pat[MAX_PATH * 2 - 1] = 0;
    HANDLE h = FindFirstFileW(pat, &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..") || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        wchar_t p[MAX_PATH * 2]; _snwprintf(p, MAX_PATH * 2, L"%s\\%s", dir, d.cFileName); p[MAX_PATH * 2 - 1] = 0;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 4) walk(p, depth + 1, list, n, cap); continue; }
        if (!wcscmp(d.cFileName, L"pending-drafts.json") || !wcscmp(d.cFileName, L"icon.png") || !wcscmp(d.cFileName, L"last-panic.txt")) continue;
        if (*n == *cap) { size_t c = *cap ? *cap * 2 : 256; Kept *l = realloc(*list, c * sizeof(Kept)); if (!l) break; *list = l; *cap = c; }
        (*list)[(*n)++] = (Kept){ _wcsdup(p), (uint64_t)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime, (uint64_t)d.nFileSizeHigh << 32 | d.nFileSizeLow };
    } while (FindNextFileW(h, &d));
    FindClose(h);
}
static int by_age(const void *a, const void *b) { uint64_t x = ((const Kept *)a)->at, y = ((const Kept *)b)->at; return x < y ? -1 : x > y; }

// Files under dir: removes those older than `days` (0 all, <0 none), then the oldest until they fit in max_bytes; answers what is left.
int64_t eb_cache_tidy(const uint8_t *dir, size_t dn, int32_t days, int64_t max_bytes) {
    wchar_t *w = eb_wide(dir, dn); Kept *l = NULL; size_t n = 0, cap = 0; int64_t total = 0;
    if (!w) return 0;
    walk(w, 0, &l, &n, &cap);
    FILETIME t; GetSystemTimeAsFileTime(&t);
    uint64_t now = (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime, old = days < 0 ? 0 : now - (uint64_t)days * 864000000000ull;
    if (n) qsort(l, n, sizeof(Kept), by_age);
    for (size_t i = 0; i < n; i++) total += (int64_t)l[i].size;
    int64_t want = total > max_bytes ? max_bytes / 10 * 9 : max_bytes;
    for (size_t i = 0; i < n; i++) {
        if (l[i].path && (l[i].at < old || total > want) && DeleteFileW(l[i].path)) total -= (int64_t)l[i].size;
        free(l[i].path);
    }
    free(l); free(w);
    return total;
}
typedef struct { uint8_t *dir; size_t n; int32_t days; int64_t max; } Tidy;
static void tidy_job(void *a) { Tidy *t = a; eb_push(EB_CACHE, t->days, eb_cache_tidy(t->dir, t->n, t->days, t->max), 0, 0, NULL, 0); free(t->dir); free(t); }
void eb_cache_tidy_later(const uint8_t *dir, size_t dn, int32_t days, int64_t max_bytes) {
    Tidy *t = calloc(1, sizeof(Tidy));
    if (!t) return;
    *t = (Tidy){ (uint8_t *)dup8(dir, dn), dn, days, max_bytes };
    if (!t->dir || !eb_run(0, tidy_job, t)) { free(t->dir); free(t); }
}
