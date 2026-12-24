// The system's web view (WebView2) inside the window: the preview's player and HTML pages; and in a window of its own: the
// server's System Console and Integrations. Everything here runs on the UI
// thread, which WebView2 calls back through the window's message loop; only the player's file is read on the pool.
#include <windows.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <stdio.h>
#include "ebwin.h"
#include "webview2.h"

extern "C" void *ui_win_hwnd_for_host(uint64_t host);

namespace {

enum { SAID_FAILED = 1, SAID_MESSAGE, SAID_LINK, SAID_DOWNLOAD, SAID_CLOSED };

// A callback object around a lambda, for any of WebView2's one-method handlers.
template <class I, class F, class M = decltype(&I::Invoke)> struct On;
template <class I, class F, class... A> struct On<I, F, HRESULT (STDMETHODCALLTYPE I::*)(A...)> final : I {
    LONG refs = 0;
    F f;
    On(F f) : f(f) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        *out = iid == __uuidof(I) || iid == __uuidof(IUnknown) ? this : NULL;
        if (*out) AddRef();
        return *out ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { LONG n = InterlockedDecrement(&refs); if (!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE Invoke(A... a) override { f(a...); return S_OK; }
};
template <class T> struct Com {
    T *p = NULL;
    Com() {}
    Com(T *q) : p(q) { if (p) p->AddRef(); }
    Com(const Com &o) : p(o.p) { if (p) p->AddRef(); }
    Com &operator=(const Com &) = delete;
    ~Com() { if (p) p->Release(); }
    T *operator->() { return p; }
};
template <class I, class F> struct Handler : Com<I> { Handler(F f) : Com<I>(new On<I, F>(f)) {} operator I *() { return this->p; } };
template <class I, class F> Handler<I, F> on(F f) { return Handler<I, F>(f); }

// The browser's switches are wry's own, which the original ran with; the rest is as the browser has it.
struct Options final : ICoreWebView2EnvironmentOptions {
    LONG refs = 0;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        *out = iid == __uuidof(ICoreWebView2EnvironmentOptions) || iid == __uuidof(IUnknown) ? this : NULL;
        if (*out) AddRef();
        return *out ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { LONG n = InterlockedDecrement(&refs); if (!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE AdditionalBrowserArguments(LPWSTR *v) override { return SHStrDupW(L"--disable-features=msWebOOUI,msPdfOOUI,msSmartScreenProtection --autoplay-policy=no-user-gesture-required", v); }
    HRESULT STDMETHODCALLTYPE SetAdditionalBrowserArguments(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Language(LPWSTR *v) override {
        wchar_t name[LOCALE_NAME_MAX_LENGTH] = L"";
        LCIDToLocaleName(GetUserDefaultUILanguage(), name, LOCALE_NAME_MAX_LENGTH, LOCALE_ALLOW_NEUTRAL_NAMES);
        return SHStrDupW(name, v);
    }
    HRESULT STDMETHODCALLTYPE SetLanguage(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE TargetCompatibleBrowserVersion(LPWSTR *v) override { return SHStrDupW(L"145.0.3800.47", v); }
    HRESULT STDMETHODCALLTYPE SetTargetCompatibleBrowserVersion(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AllowSingleSignOnUsingOSPrimaryAccount(BOOL *v) override { *v = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetAllowSingleSignOnUsingOSPrimaryAccount(BOOL) override { return E_NOTIMPL; }
};

struct Web {
    int64_t id;
    HWND parent, box;
    wchar_t *page;              // the player's own page, or the HTML shown as it is
    size_t page_len;
    wchar_t *url, *headers;     // the player's file and how to ask for it; the page never sees either
    wchar_t *mime;
    wchar_t *at;                // the address of the HTML page, once it is known; the server's as the browser writes it
    wchar_t *cookies;           // a server's page in its own window (box): its session's cookies, `headers` a script, `page` the server
    wchar_t *data;
    COLORREF bg;
    RECT where;
    ICoreWebView2Environment10 *env;
    ICoreWebView2Controller *ctl;
    ICoreWebView2 *view;
    Web *next;
};
Web *g_webs;
HWND g_post;                    // where the pool's answers come back to the UI thread
const UINT WM_PART = WM_APP + 1;
const wchar_t HOME[] = L"http://ebac.localhost/";
const uint64_t CHUNK = 2u << 20; // the most one answer carries; the page asks again from where it ended

Web *find(int64_t id) { for (Web *w = g_webs; w; w = w->next) if (w->id == id) return w; return NULL; }

void say(int64_t id, int what, const wchar_t *text) {
    size_t n = 0;
    char *t = text ? eb_utf8(text, (int)wcslen(text), &n) : NULL;
    eb_push(EB_WEB, id, what, 0, 0, (uint8_t *)t, t ? n : 0);
}

// ---- The player's file, a part at a time ----

// The part a Range header asks for: its first byte and its last (UINT64_MAX: to the end). False for what isn't served: a
// suffix, several ranges, nonsense.
constexpr bool number(const wchar_t *&s, uint64_t &v) {
    if (*s < L'0' || *s > L'9') return false;
    for (v = 0; *s >= L'0' && *s <= L'9'; s++) { if (v > (UINT64_MAX - 9) / 10) return false; v = v * 10 + (uint64_t)(*s - L'0'); }
    return true;
}
struct Asked { bool ok; uint64_t from, to; };
constexpr Asked asked_range(const wchar_t *h) {
    if (!h) return { true, 0, UINT64_MAX };
    while (*h == L' ') h++;
    for (const wchar_t *p = L"bytes="; *p; p++) if (*h++ != *p) return { false, 0, 0 };
    uint64_t from = 0, to = UINT64_MAX;
    if (!number(h, from) || *h++ != L'-') return { false, 0, 0 };
    if (*h && *h != L' ' && !number(h, to)) return { false, 0, 0 };
    while (*h == L' ') h++;
    return { !*h && to >= from, from, to };
}
constexpr bool is(Asked a, bool ok, uint64_t from, uint64_t to) { return a.ok == ok && (!ok || (a.from == from && a.to == to)); }
static_assert(is(asked_range(NULL), true, 0, UINT64_MAX) && is(asked_range(L"bytes=0-"), true, 0, UINT64_MAX) && is(asked_range(L" bytes=5-9 "), true, 5, 9), "");
static_assert(!asked_range(L"bytes=-500").ok && !asked_range(L"bytes=0-1,5-6").ok && !asked_range(L"bytes=9-5").ok && !asked_range(L"items=0-").ok, "");
static_assert(!asked_range(L"").ok && !asked_range(L"bytes=99999999999999999999999-").ok && !asked_range(L"bytes=1-x").ok, "");

struct Part {
    int64_t web;
    wchar_t *url, *headers, *mime;
    uint64_t from, n;
    ICoreWebView2WebResourceRequestedEventArgs *args;
    ICoreWebView2Deferral *wait;
    int status;
    uint8_t *data; size_t len;
    uint64_t total;
};
void part_free(Part *p) {
    if (p->args) p->args->Release();
    if (p->wait) p->wait->Release();
    free(p->url); free(p->headers); free(p->mime); free(p->data); free(p);
}
void part_job(void *a) {
    Part *p = (Part *)a;
    p->status = eb_part(p->web, p->url, p->headers, p->from, p->n, 60000, &p->data, &p->len, &p->total);
    // The window outlives the pool's work unless the app is closing; then so is everything else.
    PostMessageW(g_post, WM_PART, 0, (LPARAM)p);
}
void answer(Web *w, ICoreWebView2WebResourceRequestedEventArgs *args, int status, const wchar_t *headers, const uint8_t *data, size_t n) {
    IStream *body = n ? SHCreateMemStream(data, (UINT)n) : NULL;
    IUnknown *r = NULL;
    if (SUCCEEDED(w->env->CreateWebResourceResponse(body, status, status == 206 ? L"Partial Content" : status == 200 ? L"OK" : L"Error", headers, &r)) && r) { args->SetResponse(r); r->Release(); }
    if (body) body->Release();
}
void part_came(Part *p) {
    Web *w = find(p->web);
    if (w && w->env) {
        if (p->status == 206 && p->len) {
            wchar_t total[32] = L"*", h[512];
            if (p->total) swprintf_s(total, L"%llu", (unsigned long long)p->total);
            // The server's type when it is a plain video or audio one.
            bool media = (!wcsncmp(p->mime, L"video/", 6) || !wcsncmp(p->mime, L"audio/", 6)) && wcslen(p->mime) <= 100;
            for (wchar_t *c = p->mime; *c; c++) media = media && *c > L' ' && *c < 127;
            swprintf_s(h, L"Content-Type: %s\r\nAccept-Ranges: bytes\r\nContent-Range: bytes %llu-%llu/%s\r\nContent-Length: %llu\r\nCache-Control: no-store",
                media ? p->mime : L"application/octet-stream", (unsigned long long)p->from, (unsigned long long)(p->from + p->len - 1), total, (unsigned long long)p->len);
            answer(w, p->args, 206, h, p->data, p->len);
        } else answer(w, p->args, p->from > 0 || p->status == 206 ? 416 : 502, L"", NULL, 0); // past the end, or the server is gone
        p->wait->Complete();
    }
    part_free(p);
}
LRESULT CALLBACK post_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_PART) { part_came((Part *)lp); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

void resource(Web *w, ICoreWebView2WebResourceRequestedEventArgs *args) {
    Com<ICoreWebView2WebResourceRequest> req; Com<ICoreWebView2HttpRequestHeaders> hs;
    LPWSTR uri = NULL, range = NULL;
    if (FAILED(args->Request(&req.p)) || !req.p || FAILED(req->Uri(&uri)) || !uri) return;
    size_t home = wcslen(HOME);
    const wchar_t *path = wcsncmp(uri, HOME, home) ? L"?" : uri + home;
    size_t n = wcscspn(path, L"?#");
    if (n == 0 && *path != L'?') {
        size_t k = 0; char *t = eb_utf8(w->page, (int)w->page_len, &k);
        answer(w, args, 200, L"Content-Type: text/html; charset=utf-8", (uint8_t *)t, t ? k : 0);
        free(t);
    } else if (n == 5 && !wcsncmp(path, L"media", 5)) {
        if (SUCCEEDED(req->Headers(&hs.p)) && hs.p) hs->GetHeader(L"Range", &range);
        Asked r = asked_range(range);
        Part *p = r.ok ? (Part *)calloc(1, sizeof(Part)) : NULL;
        if (!p) answer(w, args, 416, L"", NULL, 0);
        else {
            p->web = w->id; p->url = _wcsdup(w->url); p->headers = _wcsdup(w->headers); p->mime = _wcsdup(w->mime);
            p->from = r.from; p->n = r.to - r.from < CHUNK - 1 ? r.to - r.from + 1 : CHUNK;
            p->args = args; args->AddRef();
            if (FAILED(args->GetDeferral(&p->wait)) || !p->wait || !p->url || !p->headers || !p->mime || !eb_run(0, part_job, p)) {
                if (p->wait) p->wait->Complete();
                part_free(p);
            }
        }
    } else answer(w, args, 404, L"", NULL, 0);
    CoTaskMemFree(uri); CoTaskMemFree(range);
}

// ---- The view ----

LRESULT CALLBACK box_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_SETFOCUS) { HWND c = GetWindow(h, GW_CHILD); if (c) { SetFocus(c); return 0; } }
    return DefWindowProcW(h, m, wp, lp);
}

void destroy(Web *w) {
    if (w->ctl) { w->ctl->Close(); w->ctl->Release(); }
    if (w->view) w->view->Release();
    if (w->env) w->env->Release();
    if (w->box) DestroyWindow(w->box);
    free(w->page); free(w->url); free(w->headers); free(w->mime); free(w->data); free(w->cookies); CoTaskMemFree(w->at); free(w);
}
// A web view let go: out of sight at once, gone a moment later, as the original did.
void CALLBACK gone(HWND h, UINT, UINT_PTR p, DWORD) { KillTimer(h, p); destroy((Web *)p); }

void place(Web *w) {
    if (w->cookies) { RECT c; GetClientRect(w->box, &c); if (w->ctl) w->ctl->SetBounds(c); return; }
    RECT r = w->where, in = { 0, 0, r.right - r.left, r.bottom - r.top };
    if (w->ctl) w->ctl->SetBounds(in);
    SetWindowPos(w->box, NULL, r.left, r.top, in.right, in.bottom, SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE | SWP_NOZORDER);
}

// Past its first navigation (ours) an HTML page may only move within itself.
bool stays(const wchar_t *to, const wchar_t *page) {
    size_t a = wcscspn(to, L"#"), b = wcscspn(page, L"#");
    return a == b && !wcsncmp(to, page, a);
}

// Is this address the server's, or under its folder? Both as the browser writes them: lower case, no usual port.
constexpr bool on_server(const wchar_t *to, const wchar_t *base) {
    const wchar_t *a = to, *b = L"about:blank";
    while (*b && *a == *b) { a++; b++; }
    if (!*a && !*b) return true;
    while (*base && *to == *base) { to++; base++; }
    return !*base && (!*to || *to == L'/' || *to == L'?' || *to == L'#');
}
static_assert(on_server(L"https://c.example.com/admin_console/x", L"https://c.example.com") && on_server(L"https://c.example.com/mm?x", L"https://c.example.com/mm") && on_server(L"about:blank", L"https://c"), "");
static_assert(!on_server(L"https://c.example.com.evil.com/", L"https://c.example.com") && !on_server(L"https://c.example.com@evil.com/", L"https://c.example.com") && !on_server(L"https://c.example.com:8443/", L"https://c.example.com"), "");
static_assert(!on_server(L"http://c.example.com/", L"https://c.example.com") && !on_server(L"https://c.example.com/mmx", L"https://c.example.com/mm") && !on_server(L"javascript:1", L"https://c") && !on_server(L"about:blankx", L"https://c"), "");

// Signs the page in: `cookies` is the host, the folder, 1 for https, then name=value, a line each. The first one is the token,
// which no script may read.
bool sign_in(ICoreWebView2 *v, wchar_t *cookies) {
    Com<ICoreWebView2_2> v2; Com<ICoreWebView2CookieManager> all;
    if (FAILED(v->QueryInterface(__uuidof(ICoreWebView2_2), (void **)&v2.p)) || FAILED(v2->CookieManager(&all.p)) || !all.p) return false;
    wchar_t *rest = NULL, *host = wcstok_s(cookies, L"\n", &rest), *path = wcstok_s(NULL, L"\n", &rest), *secure = wcstok_s(NULL, L"\n", &rest);
    if (!secure) return false;
    int n = 0;
    for (wchar_t *line; (line = wcstok_s(NULL, L"\n", &rest)); n++) {
        wchar_t *value = wcschr(line, L'=');
        Com<ICoreWebView2Cookie> c;
        if (!value) return false;
        *value++ = 0;
        if (FAILED(all->CreateCookie(line, value, host, path, &c.p)) || !c.p || FAILED(c->SetIsHttpOnly(n == 0)) || FAILED(c->SetIsSecure(*secure == L'1')) || FAILED(all->AddOrUpdateCookie(c.p))) return false;
    }
    return n > 0;
}

void made(Web *w, ICoreWebView2Controller *ctl) {
    ctl->AddRef(); w->ctl = ctl;
    if (FAILED(ctl->CoreWebView2(&w->view)) || !w->view) { say(w->id, SAID_FAILED, NULL); return; }
    int64_t id = w->id;
    ICoreWebView2 *v = w->view;
    Com<ICoreWebView2Settings> set; Com<ICoreWebView2Settings6> set6; Com<ICoreWebView2_4> v4;
    v->Settings(&set.p);
    if (set.p) {
        set->SetIsStatusBarEnabled(FALSE); set->SetAreDefaultContextMenusEnabled(TRUE); set->SetIsZoomControlEnabled(FALSE);
        set->SetAreDevToolsEnabled(FALSE); set->SetIsScriptEnabled(TRUE); set->SetAreHostObjectsAllowed(FALSE);
        if (SUCCEEDED(set->QueryInterface(__uuidof(ICoreWebView2Settings6), (void **)&set6.p))) { set6->SetIsPinchZoomEnabled(FALSE); set6->SetIsSwipeNavigationEnabled(FALSE); }
    }
    INT64 t;
    bool console = w->cookies != NULL, player = w->url && !console;
    bool ok = SUCCEEDED(v->add_NavigationStarting(on<ICoreWebView2NavigationStartingEventHandler>([id, player, console](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *e) {
        Web *w = find(id); LPWSTR to = NULL;
        e->Uri(&to);
        bool go = false;
        if (w && to) {
            if (player) go = !wcsncmp(to, HOME, wcslen(HOME));
            else if (!w->at) {
                // The console's ends with the page asked for: what stands before it is the server.
                size_t all = wcslen(to), page = console ? wcslen(w->url) - wcslen(w->page) : 0;
                if (page < all) to[all - page] = 0;
                w->at = to; to = NULL; go = true;
            } else if (console) go = on_server(to, w->at);
            else go = stays(to, w->at);
            if (!go && !player) say(id, SAID_LINK, to);
        }
        if (!go) e->SetCancel(TRUE);
        CoTaskMemFree(to);
    }), &t));
    ok = ok && SUCCEEDED(v->add_NewWindowRequested(on<ICoreWebView2NewWindowRequestedEventHandler>([id, player](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *e) {
        LPWSTR to = NULL;
        e->SetHandled(TRUE);
        e->Uri(&to);
        if (to && !player && find(id)) say(id, SAID_LINK, to);
        CoTaskMemFree(to);
    }), &t));
    // The console's downloads (a log, an export) are the browser's own.
    if (!console) ok = ok && SUCCEEDED(v->QueryInterface(__uuidof(ICoreWebView2_4), (void **)&v4.p)) && SUCCEEDED(v4->add_DownloadStarting(on<ICoreWebView2DownloadStartingEventHandler>([id, player](ICoreWebView2 *, ICoreWebView2DownloadStartingEventArgs *e) {
        e->SetCancel(TRUE);
        if (player && find(id)) say(id, SAID_DOWNLOAD, NULL);
    }), &t));
    ok = ok && SUCCEEDED(v->add_WebMessageReceived(on<ICoreWebView2WebMessageReceivedEventHandler>([id](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *e) {
        LPWSTR s = NULL;
        if (SUCCEEDED(e->TryGetWebMessageAsString(&s)) && s && find(id) && wcslen(s) < 100) say(id, SAID_MESSAGE, s);
        CoTaskMemFree(s);
    }), &t));
    if (player) ok = ok && SUCCEEDED(v->AddWebResourceRequestedFilter(L"http://ebac.localhost/*", 0)) && SUCCEEDED(v->add_WebResourceRequested(on<ICoreWebView2WebResourceRequestedEventHandler>([id](ICoreWebView2 *, ICoreWebView2WebResourceRequestedEventArgs *e) {
        if (Web *w = find(id)) resource(w, e);
    }), &t));
    // Without every guard in place nothing is shown.
    if (!ok) { say(id, SAID_FAILED, NULL); return; }
    ctl->SetIsVisible(TRUE);
    place(w);
    if (console) {
        if (!sign_in(v, w->cookies)) { say(id, SAID_FAILED, NULL); return; }
        v->AddScriptToExecuteOnDocumentCreated(w->headers, NULL);
        if (FAILED(v->Navigate(w->url))) say(id, SAID_FAILED, NULL);
    } else if (player) v->Navigate(HOME);
    else { v->AddScriptToExecuteOnDocumentCreated(w->headers, NULL); if (FAILED(v->NavigateToString(w->page))) say(id, SAID_FAILED, NULL); }
    ctl->MoveFocus(0);
}

void start(Web *w);

LRESULT CALLBACK window_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    Web *w = find((int64_t)GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
        case WM_SIZE: if (w) { place(w); if (w->ctl) w->ctl->SetIsVisible(wp != SIZE_MINIMIZED); } return 0;
        case WM_MOVE: if (w && w->ctl) w->ctl->NotifyParentWindowPositionChanged(); return 0;
        case WM_SETFOCUS: if (w && w->ctl) w->ctl->MoveFocus(0); return 0;
        case WM_DPICHANGED: { RECT *r = (RECT *)lp; SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0; }
        case WM_CLOSE: if (w) { say(w->id, SAID_CLOSED, NULL); return 0; } break;
    }
    return DefWindowProcW(h, m, wp, lp);
}
// To the front; a test copy takes nobody's keyboard.
void show(HWND h) {
    if (!eb_is_main_copy()) { ShowWindow(h, SW_SHOWNOACTIVATE); return; }
    ShowWindow(h, IsIconic(h) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(h);
}
void classes(HINSTANCE me) {
    if (g_post) return;
    WNDCLASSW c = { 0, post_proc, 0, 0, me, NULL, NULL, NULL, NULL, L"ebac-web-post" }, b = { CS_HREDRAW | CS_VREDRAW, box_proc, 0, 0, me, NULL, NULL, NULL, NULL, L"ebac-web" };
    WNDCLASSW d = { 0, window_proc, 0, 0, me, LoadIconW(me, MAKEINTRESOURCEW(1)), LoadCursorW(NULL, IDC_ARROW), (HBRUSH)GetStockObject(WHITE_BRUSH), NULL, L"ebac-web-window" };
    RegisterClassW(&c); RegisterClassW(&b); RegisterClassW(&d);
    g_post = CreateWindowExW(0, L"ebac-web-post", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, me, NULL);
}

} // namespace

// Opens a web view over the window, a pixel in its corner until it is placed. With a url: the player's page, which plays that file
// as http://ebac.localhost/media. Without: page is HTML to show, and headers a script to run in it.
extern "C" void eb_web_open(int64_t id, uint64_t host, const uint8_t *page, size_t pn, const uint8_t *url, size_t un, const uint8_t *headers, size_t hn, const uint8_t *mime, size_t mn,
    const uint8_t *data, size_t dn, uint32_t bg) {
    Web *w = (Web *)calloc(1, sizeof(Web));
    if (!w) return;
    HINSTANCE me = GetModuleHandleW(NULL);
    classes(me);
    w->id = id; w->parent = (HWND)ui_win_hwnd_for_host(host); w->bg = bg;
    w->page = eb_wide(page, pn); w->page_len = w->page ? wcslen(w->page) : 0;
    if (un) w->url = eb_wide(url, un);
    w->headers = eb_wide(headers, hn); w->mime = eb_wide(mime, mn); w->data = eb_wide(data, dn);
    w->where = { 0, 0, 1, 1 };
    w->box = CreateWindowExW(0, L"ebac-web", L"", WS_CHILD | WS_CLIPCHILDREN | WS_VISIBLE, 0, 0, 1, 1, w->parent, NULL, me, NULL);
    w->next = g_webs; g_webs = w;
    if (!w->box || !w->page || !w->headers || !w->mime || (un && !w->url)) { say(id, SAID_FAILED, NULL); return; }
    SetWindowPos(w->box, HWND_TOP, 0, 0, 0, 0, SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
    start(w);
}

// A page of the server in a window of its own, 1280 by 860 in the middle of the app's screen. `base` is where the server is,
// `cookies` as `sign_in` reads them, `script` runs in every page. With an id that is open: that window goes to the page.
extern "C" void eb_web_window(int64_t id, uint64_t host, const uint8_t *url, size_t un, const uint8_t *base, size_t bn, const uint8_t *title, size_t tn, const uint8_t *cookies, size_t cn,
    const uint8_t *script, size_t sn, const uint8_t *data, size_t dn) {
    wchar_t *name = eb_wide(title, tn);
    if (Web *w = find(id)) {
        wchar_t *to = eb_wide(url, un);
        if (to && w->view && w->at) w->view->Navigate(to);
        else if (to) { free(w->url); w->url = to; to = NULL; } // still opening: it starts there
        SetWindowTextW(w->box, name ? name : L"");
        show(w->box);
        free(to); free(name);
        return;
    }
    Web *w = (Web *)calloc(1, sizeof(Web));
    if (!w) { free(name); return; }
    HINSTANCE me = GetModuleHandleW(NULL);
    classes(me);
    w->id = id; w->bg = RGB(255, 255, 255);
    w->url = eb_wide(url, un); w->page = eb_wide(base, bn); w->cookies = eb_wide(cookies, cn); w->headers = eb_wide(script, sn); w->data = eb_wide(data, dn);
    MONITORINFO mi = { sizeof mi };
    HMONITOR on = MonitorFromWindow((HWND)ui_win_hwnd_for_host(host), MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(on, &mi);
    UINT dpi = GetDpiForWindow((HWND)ui_win_hwnd_for_host(host));
    if (!dpi) dpi = 96;
    RECT r = { 0, 0, MulDiv(1280, dpi, 96), MulDiv(860, dpi, 96) }, a = mi.rcWork;
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    LONG ww = min(r.right - r.left, a.right - a.left), wh = min(r.bottom - r.top, a.bottom - a.top);
    w->box = CreateWindowExW(0, L"ebac-web-window", name ? name : L"", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, (a.left + a.right - ww) / 2, (a.top + a.bottom - wh) / 2, ww, wh, NULL, NULL, me, NULL);
    free(name);
    w->next = g_webs; g_webs = w;
    if (!w->box || !w->url || !w->page || !w->cookies || !w->headers || wcslen(w->url) < wcslen(w->page)) { say(id, SAID_FAILED, NULL); return; }
    SetWindowLongPtrW(w->box, GWLP_USERDATA, (LONG_PTR)id);
    BOOL dark = eb_dark_system();
    DwmSetWindowAttribute(w->box, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    show(w->box);
    start(w);
}

namespace {
void start(Web *w) {
    int64_t id = w->id;
    Com<ICoreWebView2EnvironmentOptions> opt(new Options);
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(NULL, w->data, opt.p, on<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([id](HRESULT hr, ICoreWebView2Environment *env) {
        Web *w = find(id);
        if (!w) return;
        Com<ICoreWebView2ControllerOptions> o; Com<ICoreWebView2ControllerOptions3> o3;
        // No private mode, no web view.
        if (FAILED(hr) || !env || FAILED(env->QueryInterface(__uuidof(ICoreWebView2Environment10), (void **)&w->env))
            || FAILED(w->env->CreateCoreWebView2ControllerOptions(&o.p)) || FAILED(o->SetIsInPrivateModeEnabled(TRUE))) { say(id, SAID_FAILED, NULL); return; }
        if (SUCCEEDED(o->QueryInterface(__uuidof(ICoreWebView2ControllerOptions3), (void **)&o3.p)))
            o3->SetDefaultBackgroundColor({ 255, GetRValue(w->bg), GetGValue(w->bg), GetBValue(w->bg) });
        hr = w->env->CreateCoreWebView2ControllerWithOptions(w->box, o.p, on<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([id](HRESULT hr, ICoreWebView2Controller *ctl) {
            Web *w = find(id);
            if (!w) { if (ctl) ctl->Close(); return; } // let go meanwhile
            if (FAILED(hr) || !ctl) say(id, SAID_FAILED, NULL); else made(w, ctl);
        }));
        if (FAILED(hr)) say(id, SAID_FAILED, NULL);
    }));
    if (FAILED(hr)) say(id, SAID_FAILED, NULL); // no WebView2 on this Windows
}
} // namespace

// Puts it over a part of the window, in its pixels.
extern "C" void eb_web_place(int64_t id, int32_t x, int32_t y, int32_t w, int32_t h) {
    Web *v = find(id);
    RECT r = { x, y, x + (w > 1 ? w : 1), y + (h > 1 ? h : 1) };
    if (!v || !memcmp(&r, &v->where, sizeof r)) return;
    v->where = r;
    place(v);
}

extern "C" void eb_web_script(int64_t id, const uint8_t *js, size_t n) {
    Web *w = find(id); wchar_t *s = eb_wide(js, n);
    if (w && w->view && s) w->view->ExecuteScript(s, NULL);
    free(s);
}

extern "C" void eb_web_close(int64_t id) {
    for (Web **p = &g_webs; *p; p = &(*p)->next) if ((*p)->id == id) {
        Web *w = *p; *p = w->next;
        eb_cancel(id);
        HWND f = GetFocus();
        if (w->parent && w->box && (f == w->box || IsChild(w->box, f))) SetFocus(w->parent);
        if (w->ctl) w->ctl->SetIsVisible(FALSE);
        if (w->box) ShowWindow(w->box, SW_HIDE);
        if (!w->ctl || !SetTimer(g_post, (UINT_PTR)w, 500, gone)) destroy(w);
        return;
    }
}
