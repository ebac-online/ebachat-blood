// EBAChat's Linux layer, what ../ebwin.c is on Windows: the queue of results, the threads, the window, the clipboard,
// files. Work runs on a small thread pool; results come back through one queue that the UI thread empties (eb_next,
// eb_data). Nothing here calls back into Blood.
#include "eb.h"
#include "pack.h"
#include <sys/mman.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/utsname.h>

bool buf_add(Buf *b, const void *p, size_t n) {
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 16384;
        while (cap < b->len + n) cap *= 2;
        uint8_t *q = realloc(b->p, cap);
        if (!q) return false;
        b->p = q; b->cap = cap;
    }
    if (n) memcpy(b->p + b->len, p, n);
    b->len += n;
    return true;
}
char *dup8(const uint8_t *s, size_t n) {
    char *p = malloc(n + 1);
    if (p) { if (n) memcpy(p, s, n); p[n] = 0; }
    return p;
}
int64_t mono_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
int64_t give(const char *s, uint8_t *out, size_t n) {
    size_t k = s ? strlen(s) : 0;
    if (!k || k > n) return 0;
    memcpy(out, s, k);
    return (int64_t)k;
}

// ---------------------------------------------------------------- the queue

typedef struct Ev { struct Ev *next; int64_t f[6]; uint8_t *data; size_t len; } Ev;
static pthread_mutex_t g_ev_mu = PTHREAD_MUTEX_INITIALIZER;
static Ev *g_head, *g_tail, *g_cur;
static _Atomic uint64_t g_host;
uint64_t eb_host(void) { return g_host; }

// Takes ownership of data (malloc).
void eb_push(int64_t kind, int64_t id, int64_t a, int64_t b, int64_t c, uint8_t *data, size_t len) {
    Ev *e = calloc(1, sizeof(Ev));
    if (!e) { free(data); return; }
    e->f[0] = kind; e->f[1] = id; e->f[2] = a; e->f[3] = b; e->f[4] = c; e->f[5] = (int64_t)len;
    e->data = data; e->len = len;
    pthread_mutex_lock(&g_ev_mu);
    if (g_tail) g_tail->next = e; else g_head = e;
    g_tail = e;
    pthread_mutex_unlock(&g_ev_mu);
    if (g_host) ui_linux_wake(g_host);
}
void eb_push_text(int64_t kind, int64_t id, int64_t a, const char *text) {
    size_t n = text ? strlen(text) : 0;
    eb_push(kind, id, a, 0, 0, n ? (uint8_t *)dup8((const uint8_t *)text, n) : NULL, n);
}
// The next result: kind, id, a, b, c, payload length. 0 when there is none.
int32_t eb_next(int64_t *out, size_t n) {
    if (g_cur) { free(g_cur->data); free(g_cur); g_cur = NULL; }
    pthread_mutex_lock(&g_ev_mu);
    Ev *e = g_head;
    if (e) { g_head = e->next; if (!g_head) g_tail = NULL; }
    pthread_mutex_unlock(&g_ev_mu);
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

typedef struct Job { struct Job *next; void (*run)(void *); void *arg; } Job;
typedef struct { pthread_mutex_t mu; pthread_cond_t cv; Job *head, *tail; int idle, n, max; } Pool;
static Pool g_pool[2] = { // 0 the API and files, 1 pictures
    { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .max = 12 },
    { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .max = 6 },
};
static void *worker(void *a) {
    Pool *p = a;
    pthread_mutex_lock(&p->mu);
    for (;;) {
        if (!p->head) {
            struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += 30;
            p->idle++;
            int r = pthread_cond_timedwait(&p->cv, &p->mu, &t);
            p->idle--;
            if (r && !p->head) break; // nothing to do for half a minute
            if (!p->head) continue;
        }
        Job *j = p->head;
        p->head = j->next; if (!p->head) p->tail = NULL;
        pthread_mutex_unlock(&p->mu);
        j->run(j->arg); free(j);
        pthread_mutex_lock(&p->mu);
    }
    p->n--;
    pthread_mutex_unlock(&p->mu);
    return NULL;
}
bool eb_run(int pool, void (*run)(void *), void *arg) {
    Pool *p = &g_pool[pool ? 1 : 0];
    Job *j = calloc(1, sizeof(Job));
    if (!j) return false;
    j->run = run; j->arg = arg;
    bool ok = true;
    pthread_mutex_lock(&p->mu);
    if (p->tail) p->tail->next = j; else p->head = j;
    p->tail = j;
    int waiting = 0;
    for (Job *q = p->head; q; q = q->next) waiting++;
    if (waiting > p->idle && p->n < p->max) {
        pthread_t t; pthread_attr_t at;
        pthread_attr_init(&at); pthread_attr_setstacksize(&at, 1u << 20); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        if (!pthread_create(&t, &at, worker, p)) p->n++;
        else if (!p->n) { // nobody would ever run it
            ok = false;
            if (p->head == j) p->head = p->tail = NULL;
            free(j);
        }
        pthread_attr_destroy(&at);
    }
    pthread_cond_signal(&p->cv);
    pthread_mutex_unlock(&p->mu);
    return ok;
}

// ---------------------------------------------------------------- the window

static void news(int32_t what, int64_t a, int64_t b, int64_t c, const uint8_t *data, size_t n) {
    if (what == 1) eb_push(EB_ACTIVE, 0, a, 0, 0, NULL, 0);
    else if (what == 2) eb_push(EB_PLACED, 0, a, b, c, NULL, 0);
    else if (what == 3) {
        Buf paths = { 0 };
        char *list = a == 2 ? dup8(data, n) : NULL, *save = NULL;
        for (char *l = list ? strtok_r(list, "\r\n", &save) : NULL; l; l = strtok_r(NULL, "\r\n", &save)) {
            char *p = l[0] == '#' ? NULL : g_filename_from_uri(l, NULL, NULL);
            if (p) { buf_add(&paths, p, strlen(p)); buf_add(&paths, "\n", 1); }
            g_free(p);
        }
        free(list);
        // Something that is no file of this computer: as if it had left again.
        eb_push(EB_DROP, 0, a == 2 && !paths.len ? 0 : a, b, c, paths.p, paths.len);
    }
}

// Before the first window.
void eb_init(void) {
    signal(SIGPIPE, SIG_IGN);
    ui_linux_on_news(news);
    ebac_ui_file = pack_font;
    desk_init();
}
// A window opened: main 1 for the app's first one, whose thread the results wake.
void eb_window(uint64_t host, int32_t main) { if (main) g_host = host; desk_window(host); }
void eb_max_button(int32_t x, int32_t y, int32_t w, int32_t h) { (void)x; (void)y; (void)w; (void)h; }

int64_t eb_win(uint64_t host, int32_t cmd, int64_t a) {
    if (cmd == EB_W_FLASH) { desk_flash(a != 0); return 1; }
    // A test copy takes nobody's keyboard, but its window is the only one on a screen made for it.
    return ui_linux_win(host, cmd, a);
}
int32_t eb_win_place(uint64_t host, float *out, size_t n) { return n >= 5 && ui_linux_place(host, out); }
void eb_win_center(uint64_t host, float w, float h) { ui_linux_put(host, 0, 0, w, h, false); } // the window manager centres it
void eb_win_put(uint64_t host, float x, float y, float w, float h, int32_t maximized) {
    if (w <= 0) ui_linux_put(host, 0, 0, 1280, 820, false);
    else ui_linux_put(host, x, y, w < 640 ? 640 : w, h < 400 ? 400 : h, maximized != 0);
}
void eb_win_move(uint64_t host, int32_t x, int32_t y) { (void)host; (void)x; (void)y; } // only the tray's menu on Windows asks

// The key that types `ch` on the layout in use, letters as their small Latin ones; bit 16: Shift is down.
int64_t eb_key_of(int64_t ch) {
    bool shift = false;
    uint32_t k = ui_linux_key_of(g_host, (uint32_t)ch, &shift);
    return (k & 0xFFFF) | (shift ? 0x10000 : 0);
}
int64_t eb_idle_ms(void) {
    int64_t t = ui_linux_idle_ms(g_host);
    if (t < 0) t = desk_idle_ms();
    return t < 0 ? ui_linux_quiet_ms(g_host) : t; // where nobody tells, using this window is what counts
}

// ---------------------------------------------------------------- clipboard

static uint8_t *clip(const char *const *mimes, size_t *n) { *n = 0; return ui_linux_clip_get(g_host, mimes, n); }

// As Windows hands it over: a header that says where the document lies in what follows.
int64_t eb_clip_html(uint8_t *out, size_t cap) {
    size_t n; uint8_t *p = clip((const char *const[]){ "text/html", NULL }, &n);
    if (!p) return 0;
    if (n > 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) { // some programs give it as UTF-16
        gsize k = 0; char *u = g_convert((const char *)p, (gssize)n, "UTF-8", "UTF-16", NULL, &k, NULL);
        free(p);
        p = u ? (uint8_t *)dup8((const uint8_t *)u, k) : NULL; n = k; g_free(u);
        if (!p) return 0;
    }
    char head[128];
    int h = snprintf(head, sizeof head, "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010zu\r\n", 0, (size_t)0);
    snprintf(head, sizeof head, "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010zu\r\n", h, (size_t)h + n);
    int64_t got = 0;
    if ((size_t)h + n <= cap) { memcpy(out, head, (size_t)h); memcpy(out + h, p, n); got = (int64_t)((size_t)h + n); }
    free(p);
    return got;
}
// The copied files' paths, one a line; how long they are, written when they fit.
int64_t eb_clip_files(uint8_t *out, size_t cap) {
    size_t n; uint8_t *p = clip((const char *const[]){ "text/uri-list", NULL }, &n);
    char *list = p ? dup8(p, n) : NULL, *save = NULL; Buf b = { 0 };
    for (char *l = list ? strtok_r(list, "\r\n", &save) : NULL; l; l = strtok_r(NULL, "\r\n", &save)) {
        char *f = l[0] == '#' ? NULL : g_filename_from_uri(l, NULL, NULL);
        if (f) { buf_add(&b, f, strlen(f)); buf_add(&b, "\n", 1); }
        g_free(f);
    }
    if (b.len && b.len <= cap) memcpy(out, b.p, b.len);
    free(list); free(p); free(b.p);
    return (int64_t)b.len;
}
// A copied picture (a screenshot), written as a PNG at path. 1 when there was one.
int32_t eb_clip_picture(const uint8_t *path, size_t pn) {
    size_t n; uint8_t *p = clip((const char *const[]){ "image/png", NULL }, &n);
    Buf png = { p, n, n };
    if (!p && (p = clip((const char *const[]){ "image/jpeg", "image/bmp", "image/webp", "image/tiff", NULL }, &n))) { png = (Buf){ 0 }; pic_to_png(p, n, &png); free(p); }
    char *to = dup8(path, pn);
    bool ok = png.len && to && file_put(to, png.p, png.len);
    free(to); free(png.p);
    return ok;
}
int32_t eb_clip_put_picture(const uint8_t *rgba, size_t n, uint32_t w, uint32_t h, const uint8_t *png, size_t png_n) {
    (void)rgba; (void)n; (void)w; (void)h;
    if (!png_n) return 0;
    ui_linux_clip_set(g_host, &(UiLinuxClip){ "image/png", png, png_n }, 1);
    return 1;
}
// The picture file at path onto the clipboard, as PNG at its own size. On a pool thread: big ones take a while.
static void clip_file_job(void *a) {
    char *path = a; Buf b = { 0 }, png = { 0 };
    if (file_get(path, &b)) {
        if (b.len > 4 && !memcmp(b.p, "\x89PNG", 4)) eb_clip_put_picture(NULL, 0, 0, 0, b.p, b.len);
        else if (pic_to_png(b.p, b.len, &png)) eb_clip_put_picture(NULL, 0, 0, 0, png.p, png.len);
        unlink(path);
    }
    free(b.p); free(png.p); free(path);
}
void eb_clip_put_file(const uint8_t *path, size_t pn) { char *p = dup8(path, pn); if (p && !eb_run(0, clip_file_job, p)) free(p); }

// ---------------------------------------------------------------- time

// Seconds east of UTC here at that moment (milliseconds since 1970).
int32_t eb_utc_offset(int64_t ms) {
    time_t t = (time_t)(ms >= 0 ? ms / 1000 : (ms - 999) / 1000); struct tm l;
    return localtime_r(&t, &l) ? (int32_t)l.tm_gmtoff : 0;
}
// INT32_MIN: there is no such zone.
int32_t eb_zone_offset(const uint8_t *zone, size_t n, int64_t ms) {
    static char *had; static GTimeZone *tz; // the UI thread's; a list asks for the same few again and again
    char *z = n ? dup8(zone, n) : NULL;
    if (!z) return eb_utc_offset(ms);
    if (!had || strcmp(had, z)) {
        if (tz) g_time_zone_unref(tz);
        // GLib would take "+03" and other rules too: a zone is a name of the time zone database.
        tz = strstr(z, "..") || z[0] == '/' || !(isalpha((unsigned char)z[0])) ? NULL : g_time_zone_new_identifier(z);
        free(had); had = z;
    } else free(z);
    if (!tz) return INT32_MIN;
    int i = g_time_zone_find_interval(tz, G_TIME_TYPE_UNIVERSAL, ms >= 0 ? ms / 1000 : (ms - 999) / 1000);
    return i < 0 ? 0 : g_time_zone_get_offset(tz, i);
}
int64_t eb_zone_name(uint8_t *out, size_t n) {
    GTimeZone *t = g_time_zone_new_local();
    int64_t k = give(g_time_zone_get_identifier(t), out, n);
    g_time_zone_unref(t);
    return k;
}
int64_t eb_now_ms(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

int64_t eb_env(const uint8_t *name, size_t nn, uint8_t *out, size_t n) {
    char *k = dup8(name, nn); int64_t got = k ? give(getenv(k), out, n) : 0;
    free(k);
    return got;
}

// ---------------------------------------------------------------- files

const char *exe_path(void) {
    static char p[4096]; // the first call is the UI thread's, before any other thread
    if (!p[0]) {
        ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
        p[n > 0 ? n : 0] = 0;
        char *gone = strstr(p, " (deleted)"); // replaced by an update while it runs
        if (gone && !gone[10]) *gone = 0;
    }
    return p;
}
const char *app_id(void) { const char *s = strrchr(exe_path(), '/'); return s && s[1] ? s + 1 : "ebachat-blood"; }
int64_t eb_folder(int32_t which, uint8_t *out, size_t n) {
    switch (which) {
        case 0: return give(g_get_home_dir(), out, n);
        case 1: return give(g_get_user_cache_dir(), out, n);
        case 2: {
            const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD); char own[4096];
            if (!d) { snprintf(own, sizeof own, "%s/Downloads", g_get_home_dir()); d = own; }
            g_mkdir_with_parents(d, 0755);
            return give(d, out, n); }
        case 3: return give(exe_path(), out, n);
    }
    return 0;
}

static int64_t read_into(const char *path, uint8_t *out, size_t n) {
    int f = open(path, O_RDONLY | O_CLOEXEC); struct stat st;
    if (f < 0) return -1;
    int64_t len = !fstat(f, &st) && S_ISREG(st.st_mode) && st.st_size < (256 << 20) ? st.st_size : -1;
    for (size_t at = 0; len >= 0 && n && (size_t)len <= n && at < (size_t)len;) {
        ssize_t k = read(f, out + at, (size_t)len - at);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; len = -1; } else at += (size_t)k;
    }
    close(f);
    return len;
}
bool file_get(const char *path, Buf *b) {
    int64_t n = read_into(path, NULL, 0);
    if (n <= 0 || (size_t)n > MAX_BODY || !(b->p = malloc((size_t)n))) return false;
    if (read_into(path, b->p, (size_t)n) != n) { free(b->p); *b = (Buf){ 0 }; return false; }
    b->len = b->cap = (size_t)n;
    return true;
}
// The size of a file of ours (its bytes too, when they fit in out); -1 when there is none.
static int64_t asset(const char *name, uint8_t *out, size_t cap) {
    if (pack_there()) return pack_get(name, strlen(name), out, cap);
    char path[1024]; snprintf(path, sizeof path, "assets/%s", name); // a development build, from the project's folder
    return read_into(path, out, cap);
}
int64_t eb_asset(const uint8_t *name, size_t n, uint8_t *out, size_t cap) {
    char *s = dup8(name, n); int64_t len = s ? asset(s, out, cap) : -1;
    free(s);
    return len;
}
bool asset_get(const char *name, Buf *b) {
    int64_t n = asset(name, NULL, 0);
    if (n <= 0 || !(b->p = malloc((size_t)n + 1))) return false;
    if (asset(name, b->p, (size_t)n) != n) { free(b->p); *b = (Buf){ 0 }; return false; }
    b->len = (size_t)n; b->cap = b->len + 1; b->p[n] = 0;
    return true;
}
// A library of ours: it comes out of the program, and the memory it is unpacked to stands in for its file.
void *own_lib(const char *name) {
    Buf b = { 0 }; char path[4600]; snprintf(path, sizeof path, "linux/%s", name);
    if (!asset_get(path, &b)) { fprintf(stderr, "%s: not in the program\n", name); return NULL; }
    int f = memfd_create(name, 0x0010u | MFD_CLOEXEC); // MFD_EXEC: newer systems want it said
    if (f < 0) f = memfd_create(name, MFD_CLOEXEC);
    void *l = NULL; const char *why = "no memory file";
    if (f >= 0) {
        size_t at = 0; ssize_t k = 0;
        while (at < b.len && ((k = write(f, b.p + at, b.len - at)) > 0 || (k < 0 && errno == EINTR))) if (k > 0) at += (size_t)k;
        snprintf(path, sizeof path, "/proc/self/fd/%d", f);
        if (at == b.len && !(l = dlopen(path, RTLD_NOW))) why = dlerror();
        // It stays open: the loader takes a second library at the same path for the first one.
        if (!l) close(f);
    }
    if (!l) { // where programs may not run from memory: a file for as long as it takes to load
        snprintf(path, sizeof path, "%s/ebachat-blood/%s.%d", g_get_user_cache_dir(), name, (int)getpid());
        if (file_put(path, b.p, b.len)) { if (!(l = dlopen(path, RTLD_NOW))) why = dlerror(); unlink(path); }
    }
    if (!l) fprintf(stderr, "%s: %s\n", name, why);
    free(b.p);
    return l;
}
int64_t eb_file_read(const uint8_t *path, size_t n, uint8_t *out, size_t cap) {
    char *p = dup8(path, n); int64_t len = p ? read_into(p, out, cap) : -1;
    free(p);
    return len;
}
int64_t eb_file_size(const uint8_t *path, size_t n) {
    char *p = dup8(path, n); struct stat st;
    int64_t len = p && !stat(p, &st) && S_ISREG(st.st_mode) ? st.st_size : -1;
    free(p);
    return len;
}
int32_t eb_exists(const uint8_t *path, size_t n) { char *p = dup8(path, n); int32_t ok = p && !access(p, F_OK); free(p); return ok; }
int64_t eb_file_time(const uint8_t *path, size_t n) {
    char *p = dup8(path, n); struct stat st;
    int64_t t = p && !stat(p, &st) ? (int64_t)st.st_mtim.tv_sec * 1000 + st.st_mtim.tv_nsec / 1000000 : 0;
    free(p);
    return t;
}
// How old the file is, in hours; also marks it as used now when `touch`.
int64_t file_age(const char *path, bool touch) {
    struct stat st;
    if (stat(path, &st)) return 0;
    if (touch) utimensat(AT_FDCWD, path, NULL, 0);
    return (time(NULL) - st.st_mtim.tv_sec) / 3600;
}
void make_parent(const char *path) {
    char *d = g_path_get_dirname(path);
    g_mkdir_with_parents(d, 0700); // messages and pictures: nobody else's business
    g_free(d);
}
bool file_put(const char *path, const uint8_t *p, size_t n) {
    static atomic_int serial;
    char tmp[4200];
    make_parent(path);
    snprintf(tmp, sizeof tmp, "%s.%x.%x.tmp", path, (unsigned)getpid(), (unsigned)atomic_fetch_add(&serial, 1));
    int f = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (f < 0) return false;
    bool ok = true;
    for (size_t at = 0; ok && at < n;) {
        ssize_t k = write(f, p + at, n - at);
        if (k < 0 && errno == EINTR) continue;
        ok = k > 0; at += ok ? (size_t)k : 0;
    }
    ok = !close(f) && ok && !rename(tmp, path);
    if (!ok) unlink(tmp);
    return ok;
}
typedef struct { char *path; uint8_t *p; size_t n; } Put;
static void put_job(void *a) { Put *p = a; file_put(p->path, p->p, p->n); free(p->path); free(p->p); free(p); }
// Writes the whole file at once, making its folder. `later` does it on another thread and answers 1.
int32_t eb_file_write(const uint8_t *path, size_t pn, const uint8_t *bytes, size_t n, int32_t later) {
    char *to = dup8(path, pn);
    if (!to) return 0;
    if (later) {
        Put *p = calloc(1, sizeof(Put));
        if (p) { *p = (Put){ to, (uint8_t *)dup8(bytes, n), n }; if (p->p && eb_run(0, put_job, p)) return 1; free(p->p); free(p); }
    }
    bool ok = file_put(to, bytes, n);
    free(to);
    return ok;
}
void eb_file_remove(const uint8_t *path, size_t n) { char *p = dup8(path, n); if (p) unlink(p); free(p); }
void eb_mark_downloaded(const uint8_t *path, size_t n) { (void)path; (void)n; } // a file that may be run is Windows' worry: here none starts out as a program

typedef struct { char *path; int64_t at, size; } Kept;
static void walk(const char *dir, int depth, Kept **list, size_t *n, size_t *cap) {
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        char p[4096]; struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p || lstat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) { if (depth < 4) walk(p, depth + 1, list, n, cap); continue; }
        if (!S_ISREG(st.st_mode) || !strcmp(e->d_name, "pending-drafts.json") || !strcmp(e->d_name, "icon.png") || !strcmp(e->d_name, "last-panic.txt")) continue;
        if (*n == *cap) { size_t c = *cap ? *cap * 2 : 256; Kept *l = realloc(*list, c * sizeof(Kept)); if (!l) break; *list = l; *cap = c; }
        (*list)[(*n)++] = (Kept){ strdup(p), st.st_mtim.tv_sec, st.st_size };
    }
    closedir(d);
}
static int by_age(const void *a, const void *b) { int64_t x = ((const Kept *)a)->at, y = ((const Kept *)b)->at; return x < y ? -1 : x > y; }
// Files under dir: removes those older than `days` (0 all, <0 none), then the oldest until they fit in max_bytes; answers what is left.
int64_t eb_cache_tidy(const uint8_t *dir, size_t dn, int32_t days, int64_t max_bytes) {
    char *w = dup8(dir, dn); Kept *l = NULL; size_t n = 0, cap = 0; int64_t total = 0;
    if (!w) return 0;
    walk(w, 0, &l, &n, &cap);
    int64_t old = days < 0 ? INT64_MIN : days == 0 ? INT64_MAX : time(NULL) - (int64_t)days * 86400;
    if (n) qsort(l, n, sizeof(Kept), by_age);
    for (size_t i = 0; i < n; i++) total += l[i].size;
    int64_t want = total > max_bytes ? max_bytes / 10 * 9 : max_bytes;
    for (size_t i = 0; i < n; i++) {
        if (l[i].path && (l[i].at < old || total > want) && !unlink(l[i].path)) total -= l[i].size;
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

// ---------------------------------------------------------------- the system by name

// An error of the system in its own words.
int64_t eb_error_text(int32_t code, uint8_t *out, size_t n) { return give(strerror(code), out, n); }
// "Ubuntu 24.04 LTS (Linux 6.8.0, GNOME, wayland)" for the report.
int64_t eb_os_name(uint8_t *out, size_t n) {
    char *name = g_get_os_info(G_OS_INFO_KEY_PRETTY_NAME), all[512]; struct utsname u;
    const char *desk = getenv("XDG_CURRENT_DESKTOP"), *ses = getenv("WAYLAND_DISPLAY") ? "wayland" : "x11";
    if (uname(&u)) strcpy(u.release, "?");
    snprintf(all, sizeof all, "%s (Linux %s%s%s, %s)", name ? name : "Linux", u.release, desk ? ", " : "", desk ? desk : "", ses);
    g_free(name);
    return give(all, out, n);
}
int32_t eb_pid(void) { return (int32_t)getpid(); }

// Pages of the web: Linux has no web view that every system has, so the app shows its own word for it (a card that opens
// the file in the system's player, the page's code) or opens the browser.
void eb_web_open(int64_t id, uint64_t host, const uint8_t *page, size_t pn, const uint8_t *url, size_t un, const uint8_t *headers, size_t hn, const uint8_t *mime, size_t mn,
                 const uint8_t *dir, size_t dn, uint32_t bg) {
    (void)host; (void)page; (void)pn; (void)url; (void)un; (void)headers; (void)hn; (void)mime; (void)mn; (void)dir; (void)dn; (void)bg;
    eb_push(EB_WEB, id, 1, 0, 0, NULL, 0);
}
void eb_web_window(int64_t id, uint64_t host, const uint8_t *url, size_t un, const uint8_t *base, size_t bn, const uint8_t *title, size_t tn, const uint8_t *cookies, size_t cn,
                   const uint8_t *script, size_t sn, const uint8_t *dir, size_t dn) {
    (void)host; (void)url; (void)un; (void)base; (void)bn; (void)title; (void)tn; (void)cookies; (void)cn; (void)script; (void)sn; (void)dir; (void)dn;
    eb_push(EB_WEB, id, 1, 0, 0, NULL, 0);
}
void eb_web_place(int64_t id, int32_t x, int32_t y, int32_t w, int32_t h) { (void)id; (void)x; (void)y; (void)w; (void)h; }
void eb_web_script(int64_t id, const uint8_t *js, size_t n) { (void)id; (void)js; (void)n; }
void eb_web_close(int64_t id) { (void)id; }
