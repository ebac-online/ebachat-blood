// The network: requests and the websocket, over the system's libcurl; on Android over ../android/curl.c, which stands in for it.
#include "unix.h"
#include <ctype.h>
#include <curl/curl.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>

// Loaded by name: distributions put different version marks on the same functions, and a program linked against one
// distribution's library would complain on another's.
static struct {
    CURL *(*easy_init)(void); void (*easy_reset)(CURL *); void (*easy_cleanup)(CURL *);
    CURLcode (*easy_setopt)(CURL *, CURLoption, ...); CURLcode (*easy_perform)(CURL *); CURLcode (*easy_getinfo)(CURL *, CURLINFO, ...);
    CURLcode (*easy_send)(CURL *, const void *, size_t, size_t *); CURLcode (*easy_recv)(CURL *, void *, size_t, size_t *);
    struct curl_slist *(*slist_append)(struct curl_slist *, const char *); void (*slist_free_all)(struct curl_slist *);
    CURLcode (*global_init)(long); CURLU *(*url)(void); void (*url_cleanup)(CURLU *);
    CURLUcode (*url_set)(CURLU *, CURLUPart, const char *, unsigned); CURLUcode (*url_get)(CURLU *, CURLUPart, char **, unsigned); void (*free)(void *);
    bool ok;
} C;
#undef curl_easy_setopt
#undef curl_easy_getinfo
#define set(h, o, v) C.easy_setopt(h, o, v)
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static void curl_load(void) {
    static const char *const names[] = { "libcurl.so.4", "libcurl-gnutls.so.4", "/usr/lib/libcurl.4.dylib" };
    void *l = NULL;
#ifdef __ANDROID__
    l = dlopen("libebachat.so", RTLD_NOW); // this program
#endif
    for (int i = 0; i < 3 && !l; i++) l = dlopen(names[i], RTLD_NOW);
    if (!l) { fprintf(stderr, "EBAChat needs libcurl: %s\n", dlerror()); return; }
    const struct { const char *name; void *to; } f[] = {
        { "curl_easy_init", &C.easy_init }, { "curl_easy_reset", &C.easy_reset }, { "curl_easy_cleanup", &C.easy_cleanup }, { "curl_easy_setopt", &C.easy_setopt },
        { "curl_easy_perform", &C.easy_perform }, { "curl_easy_getinfo", &C.easy_getinfo }, { "curl_easy_send", &C.easy_send }, { "curl_easy_recv", &C.easy_recv },
        { "curl_slist_append", &C.slist_append }, { "curl_slist_free_all", &C.slist_free_all }, { "curl_global_init", &C.global_init }, { "curl_url", &C.url },
        { "curl_url_cleanup", &C.url_cleanup }, { "curl_url_set", &C.url_set }, { "curl_url_get", &C.url_get }, { "curl_free", &C.free },
    };
    C.ok = true;
    for (size_t i = 0; i < sizeof f / sizeof *f; i++) { void *p = dlsym(l, f[i].name); C.ok = C.ok && p; memcpy(f[i].to, &p, sizeof p); }
    C.ok = C.ok && !C.global_init(CURL_GLOBAL_DEFAULT);
}

struct Req {
    int64_t id;
    char *method, *url, *headers;
    uint8_t *body; size_t body_len;     // the body, or a multipart's part before the file
    uint8_t *tail; size_t tail_len;     // a multipart's part after the file
    char *file;                         // uploaded between the two
    char *save;                         // where the answer is written, instead of memory
    int32_t timeout_ms;
    bool outside;                       // an address a message names: never one inside this network
    bool plain;                         // as it lies on the server, not packed for the way: a part of a file
    atomic_bool cancelled;
    struct Req *next;
    // While it runs.
    Resp *out;
    int in, to; uint64_t in_size, at, got, want; int64_t said;
    bool guard;
};
static pthread_mutex_t g_req_mu = PTHREAD_MUTEX_INITIALIZER;
static Req *g_reqs;

Req *req_new(int64_t id, const char *method, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, int32_t timeout_ms) {
    Req *r = calloc(1, sizeof(Req));
    if (!r) return NULL;
    r->id = id; r->method = strdup(method); r->url = dup8(u, un); r->headers = dup8(hd, hn); r->timeout_ms = timeout_ms > 0 ? timeout_ms : 60000;
    r->in = r->to = -1;
    pthread_mutex_lock(&g_req_mu); r->next = g_reqs; g_reqs = r; pthread_mutex_unlock(&g_req_mu);
    return r;
}
void req_outside(Req *r) { r->outside = true; }
int64_t req_id(const Req *r) { return r->id; }
char *req_url(Req *r) { return r->url; }
void req_free(Req *r) {
    pthread_mutex_lock(&g_req_mu);
    for (Req **p = &g_reqs; *p; p = &(*p)->next) if (*p == r) { *p = r->next; break; }
    pthread_mutex_unlock(&g_req_mu);
    free(r->method); free(r->url); free(r->headers); free(r->body); free(r->tail); free(r->file); free(r->save); free(r);
}
// Seen by the transfer's progress call, a second from now at the latest.
void eb_cancel(int64_t id) {
    pthread_mutex_lock(&g_req_mu);
    for (Req *r = g_reqs; r; r = r->next) if (r->id == id) r->cancelled = true;
    pthread_mutex_unlock(&g_req_mu);
}
void resp_free(Resp *r) { free(r->headers.p); free(r->body.p); *r = (Resp){ 0 }; }

// ---------------------------------------------------------------- whose address it is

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
static bool internal_host(const char *host) {
    char name[1024];
    snprintf(name, sizeof name, "%s", host[0] == '[' ? host + 1 : host);
    char *end = strchr(name, ']');
    if (end) *end = 0;
    struct addrinfo *list = NULL, hint = { .ai_socktype = SOCK_STREAM };
    if (getaddrinfo(name, NULL, &hint, &list)) return false; // no such host: the request fails by itself
    bool in = false;
    for (struct addrinfo *a = list; a; a = a->ai_next) in = in || internal_ip(a->ai_addr);
    freeaddrinfo(list);
    return in;
}
// The server's host; when it is inside this network itself, messages may name its neighbours.
static char g_home[1024]; static pthread_mutex_t g_home_mu = PTHREAD_MUTEX_INITIALIZER; static int g_home_in = -1;
void eb_home(const uint8_t *host, size_t n) {
    pthread_mutex_lock(&g_home_mu);
    snprintf(g_home, sizeof g_home, "%.*s", (int)(n < 1000 ? n : 1000), (const char *)host); g_home_in = -1;
    pthread_mutex_unlock(&g_home_mu);
}
static bool home_internal(void) {
    pthread_mutex_lock(&g_home_mu);
    if (g_home_in < 0) g_home_in = g_home[0] && internal_host(g_home);
    bool in = g_home_in;
    pthread_mutex_unlock(&g_home_mu);
    return in;
}
// The last word is the address the connection really goes to; through a proxy that is the proxy's own.
static curl_socket_t open_socket(void *p, curlsocktype what, struct curl_sockaddr *a) {
    if (what == CURLSOCKTYPE_IPCXN && ((Req *)p)->guard && internal_ip(&a->addr)) { errno = EACCES; return CURL_SOCKET_BAD; }
    int f = socket(a->family, a->socktype, a->protocol);
    if (f >= 0) fcntl(f, F_SETFD, FD_CLOEXEC);
    return f;
}
static bool has_proxy(const char *url) {
    char own[512]; if (proxy_of(url, own, sizeof own)) return true;
    static const char *const v[] = { "http_proxy", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY" };
    for (size_t i = 0; i < sizeof v / sizeof *v; i++) { const char *s = getenv(v[i]); if (s && s[0]) return true; }
    return false;
}

// ---------------------------------------------------------------- one request

// Handles keep their connections: the one used last is the likeliest to have one open.
#define KEPT 18
static CURL *g_idle[KEPT]; static int g_idle_n; static pthread_mutex_t g_idle_mu = PTHREAD_MUTEX_INITIALIZER;
static CURL *handle_get(void) {
    pthread_once(&g_once, curl_load);
    if (!C.ok) return NULL;
    pthread_mutex_lock(&g_idle_mu);
    CURL *h = g_idle_n ? g_idle[--g_idle_n] : NULL;
    pthread_mutex_unlock(&g_idle_mu);
    return h ? h : C.easy_init();
}
static void handle_put(CURL *h) {
    C.easy_reset(h);
    pthread_mutex_lock(&g_idle_mu);
    if (g_idle_n < KEPT) { g_idle[g_idle_n++] = h; h = NULL; }
    pthread_mutex_unlock(&g_idle_mu);
    if (h) C.easy_cleanup(h);
}

static size_t body_out(char *p, size_t k, size_t n, void *a) {
    Req *r = a; size_t room = k * n;
    if (r->cancelled) return CURL_READFUNC_ABORT;
    if (r->at < r->body_len) {
        size_t m = r->body_len - r->at; if (m > room) m = room;
        memcpy(p, r->body + r->at, m); r->at += m; return m;
    }
    uint64_t at = r->at - r->body_len;
    if (at < r->in_size) {
        size_t m = r->in_size - at < room ? (size_t)(r->in_size - at) : room;
        ssize_t got = pread(r->in, p, m, (off_t)at);
        if (got <= 0) return CURL_READFUNC_ABORT; // the file grew shorter meanwhile
        r->at += (uint64_t)got;
        int64_t now = mono_ms(); uint64_t done = at + (uint64_t)got;
        if (now - r->said > 80 || done == r->in_size) { r->said = now; eb_push(EB_PROGRESS, r->id, (int64_t)done, (int64_t)r->in_size, 1, NULL, 0); }
        return (size_t)got;
    }
    at -= r->in_size;
    size_t m = r->tail_len - (size_t)at; if (m > room) m = room;
    if (m) memcpy(p, r->tail + at, m);
    r->at += m;
    return m;
}
static int body_seek(void *a, curl_off_t to, int from) { if (from != SEEK_SET) return CURL_SEEKFUNC_CANTSEEK; ((Req *)a)->at = (uint64_t)to; return CURL_SEEKFUNC_OK; }
static size_t head_in(char *p, size_t k, size_t n, void *a) {
    Req *r = a; Buf *h = &r->out->headers;
    if (k * n > 5 && !memcmp(p, "HTTP/", 5)) { h->len = 0; r->want = 0; } // an interim answer came before
    if (h->len + k * n > 1u << 20 || !buf_add(h, p, k * n)) return 0;
    // Mattermost sends its files packed and in chunks: their size comes in a header of its own.
    static const char own[] = "x-uncompressed-content-length:", len[] = "content-length:";
    char v[32] = "";
    if (k * n > sizeof own && !strncasecmp(p, own, sizeof own - 1)) { snprintf(v, sizeof v, "%.*s", (int)(k * n - sizeof own + 1), p + sizeof own - 1); r->want = strtoull(v, NULL, 10); }
    else if (!r->want && k * n > sizeof len && !strncasecmp(p, len, sizeof len - 1)) { snprintf(v, sizeof v, "%.*s", (int)(k * n - sizeof len + 1), p + sizeof len - 1); r->want = strtoull(v, NULL, 10); }
    return k * n;
}
static size_t body_in(char *p, size_t k, size_t n, void *a) {
    Req *r = a; size_t len = k * n;
    r->got += len;
    if (r->to < 0) return r->got > (r->outside ? (size_t)32 << 20 : MAX_BODY) || !buf_add(&r->out->body, p, len) ? 0 : len;
    for (size_t at = 0; at < len;) { ssize_t w = write(r->to, p + at, len - at); if (w <= 0) { if (w < 0 && errno == EINTR) continue; return 0; } at += (size_t)w; }
    int64_t now = mono_ms();
    if (now - r->said > 80) { r->said = now; eb_push(EB_PROGRESS, r->id, (int64_t)r->got, (int64_t)r->want, 0, NULL, 0); }
    return len;
}
static int given_up(void *a, curl_off_t dt, curl_off_t dn, curl_off_t ut, curl_off_t un) { (void)dt; (void)dn; (void)ut; (void)un; return ((Req *)a)->cancelled; }

static char *url_part(CURLU *u, CURLUPart w) { char *s = NULL; return C.url_get(u, w, &s, w == CURLUPART_PORT ? CURLU_DEFAULT_PORT : 0) ? NULL : s; }
static bool same_origin(const char *a, const char *b) {
    CURLU *x = C.url(), *y = C.url(); bool same = x && y && !C.url_set(x, CURLUPART_URL, a, 0) && !C.url_set(y, CURLUPART_URL, b, 0);
    static const CURLUPart part[] = { CURLUPART_SCHEME, CURLUPART_HOST, CURLUPART_PORT };
    for (int i = 0; same && i < 3; i++) { char *p = url_part(x, part[i]), *q = url_part(y, part[i]); same = p && q && !strcasecmp(p, q); C.free(p); C.free(q); }
    if (x) C.url_cleanup(x);
    if (y) C.url_cleanup(y);
    return same;
}
static char *host_of(const char *url) {
    CURLU *u = C.url(); char *h = u && !C.url_set(u, CURLUPART_URL, url, 0) ? url_part(u, CURLUPART_HOST) : NULL, *out = h ? strdup(h) : NULL;
    C.free(h);
    if (u) C.url_cleanup(u);
    return out;
}
static bool is_web(const char *url) { return !strncasecmp(url, "https://", 8) || !strncasecmp(url, "http://", 7); }

static struct curl_slist *lines(const char *headers, struct curl_slist *l) {
    for (const char *p = headers; p && *p;) {
        size_t n = strcspn(p, "\r\n");
        if (n) { char *s = dup8((const uint8_t *)p, n); if (s) l = C.slist_append(l, s); free(s); }
        p += n; p += strspn(p, "\r\n");
    }
    return l;
}
static void common(CURL *h, const char *url) {
    set(h, CURLOPT_URL, url); set(h, CURLOPT_NOSIGNAL, 1L); set(h, CURLOPT_USERAGENT, "EBAChat"); set(h, CURLOPT_CONNECTTIMEOUT_MS, 10000L); // the name, too: a read is tried three times
    set(h, CURLOPT_SSLVERSION, (long)CURL_SSLVERSION_TLSv1_2); set(h, CURLOPT_TCP_KEEPALIVE, 1L);
    char proxy[512]; if (proxy_of(url, proxy, sizeof proxy)) set(h, CURLOPT_PROXY, proxy);
}

// One request, redirects followed by hand: the token goes only to the server it is for.
void http_run(Req *r, Resp *out) {
    char *url = strdup(r->url), *method = strdup(r->method);
    bool with_headers = true, with_body = true;
    CURL *h = handle_get();
    r->out = out;
    if (!h) out->err = CURLE_FAILED_INIT;
    for (int hop = 0; h && url && method && hop < (r->outside ? 4 : 8); hop++) {
        if (!is_web(url)) { out->err = CURLE_UNSUPPORTED_PROTOCOL; break; }
        r->guard = false;
        if (r->outside && !home_internal()) {
            char *host = host_of(url); bool in = !host || internal_host(host);
            free(host);
            if (in) { out->err = CURLE_REMOTE_ACCESS_DENIED; break; }
            r->guard = !has_proxy(url);
        }
        C.easy_reset(h);
        common(h, url);
        struct curl_slist *hd = lines(with_headers ? r->headers : NULL, NULL);
        r->at = r->got = r->want = r->in_size = 0; r->said = mono_ms(); out->headers.len = out->body.len = 0; out->err = 0;
        if (with_body && r->file) {
            struct stat st;
            if (r->in < 0) r->in = open(r->file, O_RDONLY | O_CLOEXEC);
            if (r->in < 0 || fstat(r->in, &st) || !S_ISREG(st.st_mode)) { out->err = CURLE_FILE_COULDNT_READ_FILE; C.slist_free_all(hd); break; }
            r->in_size = (uint64_t)st.st_size;
        }
        uint64_t total = with_body ? r->body_len + r->in_size + r->tail_len : 0;
        set(h, CURLOPT_CUSTOMREQUEST, method);
        if (total) {
            hd = C.slist_append(hd, "Expect:"); hd = C.slist_append(hd, "Transfer-Encoding:");
            set(h, CURLOPT_UPLOAD, 1L); set(h, CURLOPT_INFILESIZE_LARGE, (curl_off_t)total);
            set(h, CURLOPT_READFUNCTION, body_out); set(h, CURLOPT_READDATA, r); set(h, CURLOPT_SEEKFUNCTION, body_seek); set(h, CURLOPT_SEEKDATA, r); set(h, CURLOPT_UPLOAD_BUFFERSIZE, 262144L);
        } else if (!strcasecmp(method, "HEAD")) set(h, CURLOPT_NOBODY, 1L);
        else if (strcasecmp(method, "GET")) { hd = C.slist_append(hd, "Content-Length: 0"); set(h, CURLOPT_HTTPGET, 1L); set(h, CURLOPT_CUSTOMREQUEST, method); }
        set(h, CURLOPT_HTTPHEADER, hd);
        set(h, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2TLS);
        if (!r->plain) set(h, CURLOPT_ACCEPT_ENCODING, "");
        set(h, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
        set(h, CURLOPT_LOW_SPEED_LIMIT, 1L); set(h, CURLOPT_LOW_SPEED_TIME, (long)(r->timeout_ms + 999) / 1000);
        set(h, CURLOPT_HEADERFUNCTION, head_in); set(h, CURLOPT_HEADERDATA, r);
        set(h, CURLOPT_WRITEFUNCTION, body_in); set(h, CURLOPT_WRITEDATA, r);
        set(h, CURLOPT_NOPROGRESS, 0L); set(h, CURLOPT_XFERINFOFUNCTION, given_up); set(h, CURLOPT_XFERINFODATA, r);
        set(h, CURLOPT_OPENSOCKETFUNCTION, open_socket); set(h, CURLOPT_OPENSOCKETDATA, r);
        char *part = NULL;
        if (r->save) { // a part of its own per download: the same file may be fetched twice at once
            make_parent(r->save);
            if (asprintf(&part, "%s.%llx.part", r->save, (unsigned long long)r->id) < 0) part = NULL;
            r->to = part ? open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666) : -1;
            if (r->to < 0) { out->err = CURLE_WRITE_ERROR; free(part); C.slist_free_all(hd); break; }
        }
        CURLcode e = C.easy_perform(h);
        long st = 0; char *next = NULL;
        C.easy_getinfo(h, CURLINFO_RESPONSE_CODE, &st); C.easy_getinfo(h, CURLINFO_REDIRECT_URL, &next);
        out->err = (int)e; out->status = (int)st;
        C.slist_free_all(hd);
        bool ok = !e && !r->cancelled;
        if (r->save) {
            bool whole = !close(r->to); r->to = -1;
            if (ok && st >= 200 && st < 300) { if (!whole || rename(part, r->save)) { out->err = CURLE_WRITE_ERROR; unlink(part); } }
            else { // what the server had to say instead of the file
                if (ok) { file_get(part, &out->body); if (out->body.len > 1u << 20) out->body.len = 0; }
                unlink(part);
            }
            free(part);
        }
        if (ok && next && (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) && is_web(next) && !(!strncasecmp(url, "https:", 6) && strncasecmp(next, "https:", 6))) {
            char *to = strdup(next);
            if (to && !same_origin(url, to)) with_headers = false;
            if (st == 303 || ((st == 301 || st == 302) && !strcasecmp(method, "POST"))) { free(method); method = strdup("GET"); with_body = false; }
            free(url); url = to;
            free(out->body.p); out->body = (Buf){ 0 };
            continue;
        }
        break;
    }
    if (h) handle_put(h);
    if (r->in >= 0) { close(r->in); r->in = -1; }
    if (r->cancelled) out->err = EB_CANCELLED;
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
static void start(Req *r) { int64_t id = r->id; if (!eb_run(0, http_job, r)) { eb_push(EB_HTTP, id, 0, CURLE_OUT_OF_MEMORY, 0, NULL, 0); req_free(r); } }

// headers: "Name: value\r\n" lines.
void eb_http(int64_t id, const uint8_t *m, size_t mn, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *body, size_t bn, int32_t timeout_ms) {
    char *method = dup8(m, mn); Req *r = method ? req_new(id, method, u, un, hd, hn, timeout_ms) : NULL;
    free(method);
    if (!r) return;
    r->body = (uint8_t *)dup8(body, bn); r->body_len = bn;
    start(r);
}
// POST prefix + the file at path + suffix.
void eb_upload(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *pre, size_t pn, const uint8_t *path, size_t fn, const uint8_t *suf, size_t sn) {
    Req *r = req_new(id, "POST", u, un, hd, hn, 600000);
    if (!r) return;
    r->body = (uint8_t *)dup8(pre, pn); r->body_len = pn;
    r->tail = (uint8_t *)dup8(suf, sn); r->tail_len = sn;
    if (fn) r->file = dup8(path, fn);
    start(r);
}
void eb_download(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *path, size_t fn) {
    Req *r = req_new(id, "GET", u, un, hd, hn, 120000);
    if (!r) return;
    r->save = dup8(path, fn);
    start(r);
}
// Up to n bytes of the file at url from `from` on, for readers that jump about in it. Answers the status (206, or 0 when the
// server is gone or sent something else); *total is the whole file's size, 0 when unknown.
int http_part(int64_t id, const char *url, const char *headers, uint64_t from, uint64_t n, int32_t timeout_ms, uint8_t **out, size_t *len, uint64_t *total) {
    *out = NULL; *len = 0; *total = 0;
    Resp a = { 0 }; char *hd = NULL;
    int k = asprintf(&hd, "%sRange: bytes=%llu-%llu\r\n", headers, (unsigned long long)from, (unsigned long long)(from + n - 1));
    Req *r = k > 0 ? req_new(id, "GET", (const uint8_t *)url, strlen(url), (const uint8_t *)hd, (size_t)k, timeout_ms) : NULL;
    if (k > 0) free(hd);
    if (!r) return 0;
    r->plain = true;
    http_run(r, &a);
    req_free(r);
    buf_add(&a.headers, "", 1);
    int st = a.err ? 0 : a.status;
    if (st == 206 && a.headers.p) {
        const char *h = strcasestr((const char *)a.headers.p, "\r\nContent-Range:"), *e = h ? strchr(h + 2, '\r') : NULL, *s = h ? strchr(h, '/') : NULL;
        if (s && e && s < e) *total = strtoull(s + 1, NULL, 10);
    } else if (st == 200 && !from && a.body.len <= n) { st = 206; *total = a.body.len; } // no parts from this server, but it is all here
    if (st == 206) { *out = a.body.p; *len = a.body.len; a.body.p = NULL; } else if (st == 200) st = 0;
    resp_free(&a);
    return st;
}

// ---------------------------------------------------------------- websocket

// curl opens the connection (proxies, TLS), the rest is by hand: the systems' curl mostly comes without websockets.
typedef struct Ws { int64_t id; char *url, *headers; int wake[2]; pthread_mutex_t mu; Buf out; bool closed, open; int refs; } Ws;
static Ws *g_ws; static pthread_mutex_t g_ws_mu = PTHREAD_MUTEX_INITIALIZER;
static void ws_drop(Ws *w) { // under g_ws_mu
    if (--w->refs) return;
    close(w->wake[0]); close(w->wake[1]); pthread_mutex_destroy(&w->mu); free(w->out.p); free(w->url); free(w->headers); free(w);
}
static void ws_frame(Buf *b, int op, const uint8_t *p, size_t n) {
    uint8_t h[14] = { (uint8_t)(0x80 | op) }; size_t k = 2;
    if (n < 126) h[1] = (uint8_t)(0x80 | n);
    else if (n < 65536) { h[1] = 0x80 | 126; h[2] = (uint8_t)(n >> 8); h[3] = (uint8_t)n; k = 4; }
    else { h[1] = 0x80 | 127; for (int i = 0; i < 8; i++) h[2 + i] = (uint8_t)((uint64_t)n >> (56 - 8 * i)); k = 10; }
    if (getentropy(h + k, 4)) return;
    size_t at = b->len + k + 4;
    if (!buf_add(b, h, k + 4) || !buf_add(b, p, n)) return;
    for (size_t i = 0; i < n; i++) b->p[at + i] ^= h[k + (i & 3)];
}
static void ws_say(Ws *w, int op, const uint8_t *p, size_t n) { pthread_mutex_lock(&w->mu); ws_frame(&w->out, op, p, n); pthread_mutex_unlock(&w->mu); }
// Sends what waits, as far as the socket takes it. False when the connection is gone.
static bool ws_flush(Ws *w, CURL *h, bool *more) {
    bool ok = true;
    pthread_mutex_lock(&w->mu);
    while (w->out.len) {
        size_t k = 0; CURLcode e = C.easy_send(h, w->out.p, w->out.len, &k);
        if (e == CURLE_AGAIN) break;
        if (e) { ok = false; break; }
        memmove(w->out.p, w->out.p + k, w->out.len - k); w->out.len -= k;
    }
    *more = w->out.len > 0;
    pthread_mutex_unlock(&w->mu);
    return ok;
}
static void base64(const uint8_t *p, size_t n, char *out) {
    static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        *out++ = abc[v >> 18]; *out++ = abc[v >> 12 & 63]; *out++ = i + 1 < n ? abc[v >> 6 & 63] : '='; *out++ = i + 2 < n ? abc[v & 63] : '=';
    }
    *out = 0;
}
static char *ws_hello(Ws *w, char accept[32]) {
    uint8_t raw[16], sum[20]; char key[32], both[80], *text = NULL;
    if (getentropy(raw, 16)) return NULL;
    base64(raw, 16, key);
    int bn = snprintf(both, sizeof both, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    sha1(both, (size_t)bn, sum); base64(sum, 20, accept);
    CURLU *u = C.url();
    if (u && !C.url_set(u, CURLUPART_URL, w->url, 0)) {
        char *host = url_part(u, CURLUPART_HOST), *port = url_part(u, CURLUPART_PORT), *path = url_part(u, CURLUPART_PATH), *q = url_part(u, CURLUPART_QUERY);
        bool usual = port && !strcmp(port, !strncasecmp(w->url, "https:", 6) ? "443" : "80");
        if (asprintf(&text, "GET %s%s%s HTTP/1.1\r\nHost: %s%s%s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nUser-Agent: EBAChat\r\n%s\r\n",
                     path ? path : "/", q ? "?" : "", q ? q : "", host ? host : "", usual || !port ? "" : ":", usual || !port ? "" : port, key, w->headers ? w->headers : "") < 0) text = NULL;
        C.free(host); C.free(port); C.free(path); C.free(q);
    }
    if (u) C.url_cleanup(u);
    return text;
}
// Whole frames at the head of `in`: messages go to the app. False when the connection is to end.
static bool ws_read(Ws *w, Buf *in, Buf *msg) {
    size_t at = 0; bool ok = true;
    while (ok && in->len - at >= 2) {
        const uint8_t *p = in->p + at; size_t left = in->len - at, h = 2; uint64_t n = p[1] & 127; int op = p[0] & 15;
        if ((p[0] & 0x70) || (p[1] & 0x80)) return false;
        if (n == 126) { h = 4; if (left < h) break; n = (uint64_t)p[2] << 8 | p[3]; }
        else if (n == 127) { h = 10; if (left < h) break; n = 0; for (int i = 0; i < 8; i++) n = n << 8 | p[2 + i]; }
        if (n > MAX_BODY || msg->len + n > MAX_BODY) return false;
        if (left - h < n) break;
        if (op == 8) { ws_say(w, 8, p + h, n < 2 ? 0 : 2); ok = false; }
        else if (op == 9) ws_say(w, 10, p + h, (size_t)n);
        else if (op <= 2) {
            if (op) msg->len = 0;
            if (!buf_add(msg, p + h, (size_t)n)) return false;
            if (p[0] & 0x80) { eb_push(EB_WS_TEXT, w->id, 0, 0, 0, msg->p, msg->len); *msg = (Buf){ 0 }; }
        }
        at += h + (size_t)n;
    }
    if (at) { memmove(in->p, in->p + at, in->len - at); in->len -= at; }
    return ok;
}
static void *ws_thread(void *a) {
    Ws *w = a; int err = 0; Buf in = { 0 }, msg = { 0 }; char accept[32], *hello = NULL;
    pthread_once(&g_once, curl_load);
    CURL *h = C.ok ? C.easy_init() : NULL;
    curl_socket_t fd = CURL_SOCKET_BAD;
    if (!h) err = CURLE_FAILED_INIT;
    else {
        common(h, w->url);
        set(h, CURLOPT_CONNECT_ONLY, 1L); set(h, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
        err = (int)C.easy_perform(h);
        if (!err) C.easy_getinfo(h, CURLINFO_ACTIVESOCKET, &fd);
        if (!err && (fd == CURL_SOCKET_BAD || !(hello = ws_hello(w, accept)))) err = CURLE_COULDNT_CONNECT;
    }
    if (!err) { pthread_mutex_lock(&w->mu); buf_add(&w->out, hello, strlen(hello)); pthread_mutex_unlock(&w->mu); }
    bool up = false; int64_t heard = mono_ms(), pinged = heard;
    while (!err && !w->closed) {
        bool more = false, gone = !ws_flush(w, h, &more);
        for (size_t k = 0; !gone;) {
            uint8_t chunk[16384];
            CURLcode e = C.easy_recv(h, chunk, sizeof chunk, &k);
            if (e == CURLE_AGAIN) break;
            if (e || !k || !buf_add(&in, chunk, k)) { gone = true; break; }
            heard = mono_ms();
        }
        if (!up && in.len) {
            uint8_t *end = memmem(in.p, in.len, "\r\n\r\n", 4);
            if (end) {
                size_t n = (size_t)(end - in.p) + 4; char *head = dup8(in.p, n), *key = head ? strcasestr(head, "\r\nSec-WebSocket-Accept:") : NULL;
                int st = head && !strncmp(head, "HTTP/1.", 7) ? atoi(head + 8) : 0;
                if (key) { key += 23; key += strspn(key, " \t"); }
                if (st != 101 || !key || strncmp(key, accept, strlen(accept))) err = st && st != 101 ? st : CURLE_WEIRD_SERVER_REPLY;
                free(head);
                if (err) break;
                memmove(in.p, in.p + n, in.len - n); in.len -= n; up = true;
                pthread_mutex_lock(&w->mu); w->open = true; pthread_mutex_unlock(&w->mu);
                eb_push(EB_WS_OPEN, w->id, 0, 0, 0, NULL, 0);
            } else if (in.len > 65536) { err = CURLE_WEIRD_SERVER_REPLY; break; }
        }
        if (up && !ws_read(w, &in, &msg)) { ws_flush(w, h, &more); break; }
        if (gone) { err = CURLE_RECV_ERROR; break; }
        int64_t now = mono_ms();
        if (up && now - pinged > 30000) { pinged = now; ws_say(w, 9, NULL, 0); continue; }
        if (now - heard > (up ? 75000 : 10000)) { err = CURLE_OPERATION_TIMEDOUT; break; } // no word, not even to our pings
        pthread_mutex_lock(&w->mu); more = w->out.len > 0; pthread_mutex_unlock(&w->mu);
        struct pollfd p[2] = { { fd, (short)(POLLIN | (more ? POLLOUT : 0)), 0 }, { w->wake[0], POLLIN, 0 } };
        poll(p, 2, up ? 5000 : 1000);
        if (p[1].revents) { char b[64]; while (read(w->wake[0], b, sizeof b) > 0) {} }
    }
    if (h) C.easy_cleanup(h);
    free(hello); free(in.p); free(msg.p);
    eb_push(EB_WS_CLOSED, w->id, err, 0, 0, NULL, 0);
    pthread_mutex_lock(&g_ws_mu);
    if (g_ws == w) { g_ws = NULL; ws_drop(w); }
    ws_drop(w);
    pthread_mutex_unlock(&g_ws_mu);
    return NULL;
}
static void ws_poke(Ws *w) { if (write(w->wake[1], "", 1) < 0) {} }
void eb_ws_close(void) {
    pthread_mutex_lock(&g_ws_mu);
    Ws *w = g_ws; g_ws = NULL;
    if (w) { w->closed = true; ws_poke(w); ws_drop(w); }
    pthread_mutex_unlock(&g_ws_mu);
}
static bool own_pipe(int p[2]) {
    if (pipe(p)) return false;
    for (int i = 0; i < 2; i++) { fcntl(p[i], F_SETFD, FD_CLOEXEC); fcntl(p[i], F_SETFL, O_NONBLOCK); }
    return true;
}
// One connection at a time: opening a new one ends the last.
void eb_ws_open(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn) {
    eb_ws_close();
    Ws *w = calloc(1, sizeof(Ws)); pthread_t t;
    if (!w || !own_pipe(w->wake)) { free(w); eb_push(EB_WS_CLOSED, id, CURLE_OUT_OF_MEMORY, 0, 0, NULL, 0); return; }
    w->id = id; w->url = dup8(u, un); w->headers = dup8(hd, hn); pthread_mutex_init(&w->mu, NULL); w->refs = 2; // the thread's and g_ws'
    pthread_mutex_lock(&g_ws_mu); g_ws = w; pthread_mutex_unlock(&g_ws_mu);
    if (!pthread_create(&t, NULL, ws_thread, w)) { pthread_detach(t); return; }
    pthread_mutex_lock(&g_ws_mu); g_ws = NULL; w->refs = 1; ws_drop(w); pthread_mutex_unlock(&g_ws_mu);
    eb_push(EB_WS_CLOSED, id, CURLE_OUT_OF_MEMORY, 0, 0, NULL, 0);
}
int32_t eb_ws_send(const uint8_t *s, size_t n) {
    pthread_mutex_lock(&g_ws_mu);
    Ws *w = g_ws; int32_t ok = 0;
    if (w) {
        pthread_mutex_lock(&w->mu);
        if (w->open) { ws_frame(&w->out, 1, s, n); ok = 1; }
        pthread_mutex_unlock(&w->mu);
        if (ok) ws_poke(w);
    }
    pthread_mutex_unlock(&g_ws_mu);
    return ok;
}
