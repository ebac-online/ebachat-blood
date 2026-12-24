// What the Linux and the Mac layers have in common, first part (../ebwin.c is Windows'): the queue of results, the threads, files.
// Work runs on a small thread pool; results come back through one queue that the UI thread empties (eb_next, eb_data).
// Nothing here calls back into Blood.
#include "unix.h"
#include "pack.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef __APPLE__
#define ST_MTIM st_mtimespec
#else
#define ST_MTIM st_mtim
#endif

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
void host_set(uint64_t host) { g_host = host; }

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
    if (g_host) os_wake(g_host);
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

// ---------------------------------------------------------------- time and the environment

// Seconds east of UTC here at that moment (milliseconds since 1970).
int32_t eb_utc_offset(int64_t ms) {
    time_t t = (time_t)(ms >= 0 ? ms / 1000 : (ms - 999) / 1000); struct tm l;
    return localtime_r(&t, &l) ? (int32_t)l.tm_gmtoff : 0;
}
int64_t eb_now_ms(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

int64_t eb_env(const uint8_t *name, size_t nn, uint8_t *out, size_t n) {
    char *k = dup8(name, nn); int64_t got = k ? give(getenv(k), out, n) : 0;
    free(k);
    return got;
}

// ---------------------------------------------------------------- files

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
    int64_t t = p && !stat(p, &st) ? (int64_t)st.ST_MTIM.tv_sec * 1000 + st.ST_MTIM.tv_nsec / 1000000 : 0;
    free(p);
    return t;
}
// How old the file is, in hours; also marks it as used now when `touch`.
int64_t file_age(const char *path, bool touch) {
    struct stat st;
    if (stat(path, &st)) return 0;
    if (touch) utimensat(AT_FDCWD, path, NULL, 0);
    return (time(NULL) - st.ST_MTIM.tv_sec) / 3600;
}
void make_parent(const char *path) {
    char *d = strdup(path);
    for (char *p = d ? strchr(d + 1, '/') : NULL; p; p = strchr(p + 1, '/')) { *p = 0; mkdir(d, 0700); *p = '/'; } // messages and pictures: nobody else's business
    free(d);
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
static void update_job(void *a) { Put *p = a; eb_push(EB_UPDATE, 0, update_put(p->p, p->n, p->path != NULL), 0, 0, NULL, 0); free(p->path); free(p->p); free(p); }
// A newer version of the program, whose bytes are checked by now, in place of this one. UPDATE says how it went.
// `asked`: somebody has pressed the button, a phone may ask them back.
void eb_update(const uint8_t *bytes, size_t n, int32_t asked) {
    Put *p = calloc(1, sizeof(Put));
    if (p) { *p = (Put){ asked ? strdup("") : NULL, (uint8_t *)dup8(bytes, n), n }; if (p->p && eb_run(0, update_job, p)) return; free(p->path); free(p->p); free(p); }
    eb_push(EB_UPDATE, 0, 0, 0, 0, NULL, 0);
}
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
        (*list)[(*n)++] = (Kept){ strdup(p), st.ST_MTIM.tv_sec, st.st_size };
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

// An error of the system in its own words.
int64_t eb_error_text(int32_t code, uint8_t *out, size_t n) { return give(strerror(code), out, n); }
int32_t eb_pid(void) { return (int32_t)getpid(); }
