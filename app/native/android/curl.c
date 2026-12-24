// curl's calls (curl/curl.h) over the system's connections (Net.java): HttpURLConnection for a request, a TLS socket for the websocket.
// They bring the system's certificates, its proxy and kept connections; ../unix/net.c stays the same as on Linux and the Mac.
#include "eb.h"
#include <curl/curl.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <sys/socket.h>

typedef size_t (*Io)(char *, size_t, size_t, void *);
typedef struct Easy {
    struct Easy *next; // of those under way
    const char *url, *agent, *method; const struct curl_slist *headers; bool packed, upload, connect_only;
    Io read, write, head; void *read_a, *write_a, *head_a;
    int (*going)(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t); void *going_a;
    curl_socket_t (*open)(void *, curlsocktype, struct curl_sockaddr *); void *open_a;
    long connect_ms, silent_s; curl_off_t size;
    char *link, *said; size_t said_n; // copies of what is only lent for a call
    long status; char *redirect; int fd; CURLcode wrong; bool stopped; jobject conn;
} Easy;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER; static Easy *g_going; static bool g_watched;

CURLcode curl_global_init(long f) { (void)f; return CURLE_OK; }
CURL *curl_easy_init(void) { Easy *h = calloc(1, sizeof *h); if (h) curl_easy_reset(h); return h; }
void curl_easy_reset(CURL *c) {
    Easy *h = c; int fd = h->fd > 0 ? h->fd : -1;
    free(h->redirect);
    *h = (Easy){ .fd = fd, .connect_ms = 10000, .silent_s = 60 };
}
void curl_easy_cleanup(CURL *c) { Easy *h = c; if (h->fd >= 0) close(h->fd); free(h->redirect); free(h); }
CURLcode curl_easy_setopt(CURL *c, CURLoption o, ...) {
    Easy *h = c; va_list v; va_start(v, o);
    if (o == CURLOPT_INFILESIZE_LARGE) h->size = va_arg(v, curl_off_t);
    else if (o > CURLOPT_LONGS) {
        long n = va_arg(v, long);
        switch (o) {
            case CURLOPT_CONNECTTIMEOUT_MS: h->connect_ms = n; break;
            case CURLOPT_LOW_SPEED_TIME: h->silent_s = n; break;
            case CURLOPT_UPLOAD: h->upload = n; break;
            case CURLOPT_CONNECT_ONLY: h->connect_only = n; break;
            case CURLOPT_NOBODY: h->method = "HEAD"; break;
            default: break; // as the system does it: TLS 1.2 and later, keeping connections alive
        }
    } else {
        void *p = va_arg(v, void *);
        switch (o) {
            case CURLOPT_URL: h->url = p; break;
            case CURLOPT_USERAGENT: h->agent = p; break;
            case CURLOPT_CUSTOMREQUEST: h->method = p; break;
            case CURLOPT_HTTPHEADER: h->headers = p; break;
            case CURLOPT_ACCEPT_ENCODING: h->packed = p != NULL; break;
            case CURLOPT_READFUNCTION: memcpy(&h->read, &p, sizeof p); break;
            case CURLOPT_READDATA: h->read_a = p; break;
            case CURLOPT_WRITEFUNCTION: memcpy(&h->write, &p, sizeof p); break;
            case CURLOPT_WRITEDATA: h->write_a = p; break;
            case CURLOPT_HEADERFUNCTION: memcpy(&h->head, &p, sizeof p); break;
            case CURLOPT_HEADERDATA: h->head_a = p; break;
            case CURLOPT_XFERINFOFUNCTION: memcpy(&h->going, &p, sizeof p); break;
            case CURLOPT_XFERINFODATA: h->going_a = p; break;
            case CURLOPT_OPENSOCKETFUNCTION: memcpy(&h->open, &p, sizeof p); break;
            case CURLOPT_OPENSOCKETDATA: h->open_a = p; break;
            default: break; // the proxy is the system's; nothing is sent twice from the middle of a file
        }
    }
    va_end(v);
    return CURLE_OK;
}
CURLcode curl_easy_getinfo(CURL *c, CURLINFO what, ...) {
    Easy *h = c; va_list v; va_start(v, what);
    if (what == CURLINFO_RESPONSE_CODE) *va_arg(v, long *) = h->status;
    else if (what == CURLINFO_REDIRECT_URL) *va_arg(v, char **) = h->redirect;
    else *va_arg(v, curl_socket_t *) = h->fd;
    va_end(v);
    return CURLE_OK;
}

// Whether somebody has given up on one of the requests is asked here, some times a second: Java waits in its read until then.
static void *watch(void *a) {
    (void)a;
    JNIEnv *e = ui_android_env();
    jmethodID stop = (*e)->GetStaticMethodID(e, j_net, "stop", "(Ljava/lang/Object;)V");
    pthread_mutex_lock(&g_mu);
    while (g_going) {
        for (Easy *h = g_going; h; h = h->next) if (h->conn && !h->stopped && h->going && h->going(h->going_a, 0, 0, 0, 0)) { h->stopped = true; (*e)->CallStaticVoidMethod(e, j_net, stop, h->conn); j_threw(e); }
        pthread_mutex_unlock(&g_mu); usleep(250000); pthread_mutex_lock(&g_mu);
    }
    g_watched = false;
    pthread_mutex_unlock(&g_mu);
    return NULL;
}
CURLcode curl_easy_perform(CURL *c) {
    Easy *h = c; JNIEnv *e = ui_android_env(); Buf hd = { 0 };
    if ((*e)->PushLocalFrame(e, 16)) return CURLE_OUT_OF_MEMORY;
    h->wrong = CURLE_OK; h->status = 0; h->stopped = false; free(h->redirect); h->redirect = NULL;
    jbyteArray url = (*e)->NewByteArray(e, (jsize)strlen(h->url)); (*e)->SetByteArrayRegion(e, url, 0, (jsize)strlen(h->url), (const jbyte *)h->url);
    jstring method = (*e)->NewStringUTF(e, h->method ? h->method : "GET"); jint r;
    if (h->connect_only) {
        int two[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, two)) { (*e)->PopLocalFrame(e, NULL); return CURLE_COULDNT_CONNECT; }
        r = (*e)->CallStaticIntMethod(e, j_net, (*e)->GetStaticMethodID(e, j_net, "connect", "([BII)I"), url, (jint)two[1], (jint)h->connect_ms); // which has the second now
        if (j_threw(e)) r = -CURLE_COULDNT_CONNECT;
        if (r >= 0) { fcntl(two[0], F_SETFL, O_NONBLOCK); h->fd = two[0]; } else close(two[0]);
    } else {
        for (const struct curl_slist *l = h->headers; l; l = l->next) { buf_add(&hd, l->data, strlen(l->data)); buf_add(&hd, "\n", 1); }
        if (h->agent) { buf_add(&hd, "User-Agent: ", 12); buf_add(&hd, h->agent, strlen(h->agent)); }
        jbyteArray lines = (*e)->NewByteArray(e, (jsize)hd.len);
        (*e)->SetByteArrayRegion(e, lines, 0, (jsize)hd.len, (jbyte *)hd.p);
        free(hd.p);
        pthread_mutex_lock(&g_mu);
        h->next = g_going; g_going = h;
        pthread_t t; if (!g_watched && !pthread_create(&t, NULL, watch, NULL)) { g_watched = true; pthread_detach(t); }
        pthread_mutex_unlock(&g_mu);
        r = (*e)->CallStaticIntMethod(e, j_net, (*e)->GetStaticMethodID(e, j_net, "run", "(J[BLjava/lang/String;[BJZZII)I"), (jlong)(intptr_t)h, url, method, lines,
                                      (jlong)(h->upload ? h->size : -1), (jboolean)h->packed, (jboolean)(h->open != NULL), (jint)h->connect_ms, (jint)(h->silent_s * 1000));
        if (j_threw(e)) r = -CURLE_RECV_ERROR;
        pthread_mutex_lock(&g_mu);
        for (Easy **p = &g_going; *p; p = &(*p)->next) if (*p == h) { *p = h->next; break; }
        jobject conn = h->conn; h->conn = NULL;
        pthread_mutex_unlock(&g_mu);
        if (conn) (*e)->DeleteGlobalRef(e, conn);
        if (r > 0) h->status = r;
    }
    (*e)->PopLocalFrame(e, NULL);
    return h->stopped ? CURLE_ABORTED_BY_CALLBACK : h->wrong ? h->wrong : r < 0 ? (CURLcode)-r : CURLE_OK;
}

// What Net.java calls while a request runs, on the same thread. `0` or false: it is to end.
#define FN(ret, name) JNIEXPORT ret JNICALL Java_app_ebac_ebachat_blood_Net_##name
FN(void, begun)(JNIEnv *e, jclass k, jlong at, jobject conn) { (void)k; Easy *h = (Easy *)(intptr_t)at; jobject g = (*e)->NewGlobalRef(e, conn); pthread_mutex_lock(&g_mu); h->conn = g; pthread_mutex_unlock(&g_mu); }
FN(jint, out)(JNIEnv *e, jclass k, jlong at, jbyteArray to) {
    (void)k; Easy *h = (Easy *)(intptr_t)at; char b[65536]; jsize room = (*e)->GetArrayLength(e, to);
    size_t n = h->read(b, 1, (size_t)room < sizeof b ? (size_t)room : sizeof b, h->read_a);
    if (n > sizeof b || !n) { h->wrong = CURLE_ABORTED_BY_CALLBACK; return 0; }
    (*e)->SetByteArrayRegion(e, to, 0, (jsize)n, (jbyte *)b);
    return (jint)n;
}
static bool in(JNIEnv *e, Easy *h, Io to, void *a, jbyteArray from, jint n) {
    char b[65536]; bool ok = true;
    for (jint i = 0; ok && i < n;) {
        jint m = n - i < (jint)sizeof b ? n - i : (jint)sizeof b;
        (*e)->GetByteArrayRegion(e, from, i, m, (jbyte *)b);
        ok = to(b, 1, (size_t)m, a) == (size_t)m; i += m;
    }
    if (!ok) h->wrong = CURLE_WRITE_ERROR;
    return ok;
}
FN(jboolean, head)(JNIEnv *e, jclass k, jlong at, jbyteArray line) { (void)k; Easy *h = (Easy *)(intptr_t)at; return in(e, h, h->head, h->head_a, line, (*e)->GetArrayLength(e, line)); }
FN(jboolean, body)(JNIEnv *e, jclass k, jlong at, jbyteArray p, jint n) { (void)k; Easy *h = (Easy *)(intptr_t)at; return in(e, h, h->write, h->write_a, p, n); }
FN(void, moved)(JNIEnv *e, jclass k, jlong at, jstring to) { (void)k; Easy *h = (Easy *)(intptr_t)at; const char *s = (*e)->GetStringUTFChars(e, to, NULL); free(h->redirect); h->redirect = s ? strdup(s) : NULL; if (s) (*e)->ReleaseStringUTFChars(e, to, s); }
// Whether the app lets a connection go to this address (4 or 16 bytes).
FN(jboolean, may)(JNIEnv *e, jclass k, jlong at, jbyteArray ip) {
    (void)k; Easy *h = (Easy *)(intptr_t)at; union { struct curl_sockaddr a; char room[sizeof(struct curl_sockaddr) + sizeof(struct sockaddr_in6)]; } u = { 0 }; bool six = (*e)->GetArrayLength(e, ip) == 16;
    if (!h->open) return true;
    u.a.family = six ? AF_INET6 : AF_INET; u.a.socktype = SOCK_STREAM; u.a.addr.sa_family = (sa_family_t)u.a.family;
    (*e)->GetByteArrayRegion(e, ip, 0, six ? 16 : 4, six ? (jbyte *)&((struct sockaddr_in6 *)&u.a.addr)->sin6_addr : (jbyte *)&((struct sockaddr_in *)&u.a.addr)->sin_addr);
    int f = h->open(h->open_a, CURLSOCKTYPE_IPCXN, &u.a);
    if (f >= 0) close(f); // the word is what counts: the connection is Java's
    return f >= 0;
}

static CURLcode moved(ssize_t k, size_t *n) { *n = k > 0 ? (size_t)k : 0; return k >= 0 ? CURLE_OK : errno == EAGAIN || errno == EINTR ? CURLE_AGAIN : CURLE_RECV_ERROR; }
CURLcode curl_easy_send(CURL *c, const void *p, size_t len, size_t *n) { return moved(send(((Easy *)c)->fd, p, len, MSG_NOSIGNAL), n); }
CURLcode curl_easy_recv(CURL *c, void *p, size_t len, size_t *n) { return moved(recv(((Easy *)c)->fd, p, len, 0), n); }

struct curl_slist *curl_slist_append(struct curl_slist *l, const char *s) {
    struct curl_slist *n = calloc(1, sizeof *n), **at = &l;
    if (!n || !(n->data = strdup(s))) { free(n); return l; }
    while (*at) at = &(*at)->next;
    *at = n;
    return l;
}
void curl_slist_free_all(struct curl_slist *l) { while (l) { struct curl_slist *n = l->next; free(l->data); free(l); l = n; } }

struct CURLU { char *part[CURLUPART_QUERY + 1]; };
CURLU *curl_url(void) { return calloc(1, sizeof(CURLU)); }
static void url_empty(CURLU *u) { for (int i = 0; i <= CURLUPART_QUERY; i++) { free(u->part[i]); u->part[i] = NULL; } }
void curl_url_cleanup(CURLU *u) { url_empty(u); free(u); }
CURLUcode curl_url_set(CURLU *u, CURLUPart w, const char *s, unsigned f) { // a whole http or https address: nothing else is asked here
    (void)f;
    url_empty(u);
    const char *at = strstr(s, "://"), *end, *host, *port = NULL;
    if (w != CURLUPART_URL || !at || at == s) return CURLUE_BAD_HANDLE;
    host = at + 3; end = host + strcspn(host, "/?#\\");
    for (const char *p = host; p < end; p++) if (*p == '@') host = p + 1; // the last one, as browsers read it
    const char *six = *host == '[' ? memchr(host, ']', (size_t)(end - host)) : NULL, *stop = end;
    for (const char *p = six ? six + 1 : host; p < end; p++) if (*p == ':') { port = p + 1; stop = p; break; }
    if (stop == host) return CURLUE_BAD_HANDLE;
    const char *q = end + strcspn(end, "?#"), *frag = end + strcspn(end, "#");
    u->part[CURLUPART_SCHEME] = strndup(s, (size_t)(at - s)); u->part[CURLUPART_HOST] = strndup(host, (size_t)(stop - host));
    u->part[CURLUPART_PORT] = port && port < end ? strndup(port, (size_t)(end - port)) : strdup(!strncasecmp(s, "https", 5) ? "443" : "80");
    u->part[CURLUPART_PATH] = q > end ? strndup(end, (size_t)(q - end)) : strdup("/");
    if (*q == '?' && frag > q + 1) u->part[CURLUPART_QUERY] = strndup(q + 1, (size_t)(frag - q - 1));
    return CURLUE_OK;
}
CURLUcode curl_url_get(CURLU *u, CURLUPart w, char **out, unsigned f) { (void)f; *out = u->part[w] ? strdup(u->part[w]) : NULL; return *out ? CURLUE_OK : CURLUE_BAD_HANDLE; }
void curl_free(void *p) { free(p); }
