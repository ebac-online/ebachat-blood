// A file of the server for a player: read ahead, a few blocks at once, so that the little parts players ask for are here
// already. Each of them fetched by itself would take the whole way to the server and back, and the picture would stand still.
#include "unix.h"

#define BLOCK ((int64_t)512 << 10)
#define BLOCKS 96 // kept of the file
#define AHEAD 32  // read before they are needed
#define HANDS 4   // at once

typedef struct Wait { struct Wait *next; int64_t ix; } Wait;
struct Ahead {
    int64_t id; char *url, *headers; int refs;
    pthread_mutex_t mu; pthread_cond_t go;
    struct { int64_t ix; uint8_t *p; size_t n; uint64_t used; bool coming; } block[BLOCKS];
    Wait *waits;        // who stands still until a block is here
    int64_t size, want; // size 0: not known yet; want: the block read last
    uint64_t tick; int64_t rest; int bad;
    bool begun, cut, closed;
};

static int find(const Ahead *a, int64_t ix) { for (int i = 0; i < BLOCKS; i++) if ((a->block[i].p || a->block[i].coming) && a->block[i].ix == ix) return i; return -1; }
static bool lacks(const Ahead *a, int64_t ix) { return find(a, ix) < 0 && !(a->size && ix * BLOCK >= a->size); }
static int64_t next(const Ahead *a) { // the block to fetch, -1: none
    if (!a->begun) return find(a, 0) < 0 ? 0 : -1; // the first one tells how long the file is
    for (const Wait *w = a->waits; w; w = w->next) if (lacks(a, w->ix)) return w->ix;
    for (int64_t ix = a->want; ix < a->want + AHEAD; ix++) if (lacks(a, ix)) return ix;
    return -1;
}
static void *hand(void *x) {
    Ahead *a = x;
    pthread_mutex_lock(&a->mu);
    while (!a->closed) {
        int64_t ix = a->cut ? -1 : next(a), left = ix < 0 ? 0 : a->rest - mono_ms();
        if (ix < 0) { pthread_cond_wait(&a->go, &a->mu); continue; }
        if (left > 0) {
            struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
            t.tv_nsec += left % 1000 * 1000000; t.tv_sec += left / 1000 + t.tv_nsec / 1000000000; t.tv_nsec %= 1000000000;
            pthread_cond_timedwait(&a->go, &a->mu, &t);
            continue;
        }
        int to = -1; // an empty place, or the one not touched for the longest
        for (int i = 0; i < BLOCKS; i++) if (!a->block[i].coming && (to < 0 || (a->block[to].p && (!a->block[i].p || a->block[i].used < a->block[to].used)))) to = i;
        free(a->block[to].p); a->block[to].p = NULL; a->block[to].ix = ix; a->block[to].coming = true;
        pthread_mutex_unlock(&a->mu);
        uint8_t *b = NULL; size_t n = 0; uint64_t total = 0;
        bool ok = http_part(a->id, a->url, a->headers, (uint64_t)(ix * BLOCK), (uint64_t)BLOCK, 30000, &b, &n, &total) == 206 && n;
        pthread_mutex_lock(&a->mu);
        a->block[to].coming = false;
        if (ok) {
            a->block[to].p = b; a->block[to].n = n; a->block[to].used = ++a->tick; a->bad = 0; a->begun = true;
            if (total) a->size = (int64_t)total; else if ((int64_t)n < BLOCK) a->size = ix * BLOCK + (int64_t)n;
        } else { free(b); int all = a->begun ? HANDS : 1; if (++a->bad > 3 * all) a->cut = true; a->rest = mono_ms() + 400 * (a->bad / all + 1); }
        pthread_cond_broadcast(&a->go);
    }
    pthread_mutex_unlock(&a->mu);
    ahead_drop(a);
    return NULL;
}

Ahead *ahead_open(int64_t id, const char *url, const char *headers) {
    Ahead *a = calloc(1, sizeof(Ahead)); int n = 0;
    if (!a) return NULL;
    a->id = id; a->url = strdup(url); a->headers = strdup(headers); a->refs = 1;
    pthread_mutex_init(&a->mu, NULL); pthread_cond_init(&a->go, NULL);
    for (int i = 0; a->url && a->headers && i < HANDS; i++) {
        pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 1u << 20); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        ahead_hold(a);
        if (pthread_create(&t, &at, hand, a)) ahead_drop(a); else n++;
        pthread_attr_destroy(&at);
    }
    if (!n) { ahead_drop(a); return NULL; }
    return a;
}
void ahead_hold(Ahead *a) { pthread_mutex_lock(&a->mu); a->refs++; pthread_mutex_unlock(&a->mu); }
void ahead_drop(Ahead *a) {
    if (!a) return;
    pthread_mutex_lock(&a->mu); bool last = !--a->refs; pthread_mutex_unlock(&a->mu);
    if (!last) return;
    for (int i = 0; i < BLOCKS; i++) free(a->block[i].p);
    pthread_mutex_destroy(&a->mu); pthread_cond_destroy(&a->go); free(a->url); free(a->headers); free(a);
}
// Nobody waits any more; what is on its way is stopped by eb_cancel with the same id.
void ahead_close(Ahead *a) { if (!a) return; pthread_mutex_lock(&a->mu); a->closed = true; pthread_cond_broadcast(&a->go); pthread_mutex_unlock(&a->mu); }
void ahead_again(Ahead *a) { pthread_mutex_lock(&a->mu); if (a->cut) { a->cut = false; a->bad = 0; pthread_cond_broadcast(&a->go); } pthread_mutex_unlock(&a->mu); }
int64_t ahead_size(Ahead *a) { pthread_mutex_lock(&a->mu); int64_t n = a->size; pthread_mutex_unlock(&a->mu); return n; }
int ahead_read(Ahead *a, int64_t at, uint8_t *to, int n) {
    int i, k = 0; Wait w = { NULL, at / BLOCK };
    pthread_mutex_lock(&a->mu);
    if (a->want != w.ix) { a->want = w.ix; pthread_cond_broadcast(&a->go); }
    if ((i = find(a, w.ix)) < 0 || !a->block[i].p) {
        w.next = a->waits; a->waits = &w; pthread_cond_broadcast(&a->go);
        while (((i = find(a, w.ix)) < 0 || !a->block[i].p) && !a->closed && !a->cut && !(a->size && at >= a->size)) pthread_cond_wait(&a->go, &a->mu);
        for (Wait **p = &a->waits; *p; p = &(*p)->next) if (*p == &w) { *p = w.next; break; }
    }
    if (i >= 0 && a->block[i].p) {
        size_t off = (size_t)(at - w.ix * BLOCK), left = a->block[i].n > off ? a->block[i].n - off : 0;
        k = left < (size_t)n ? (int)left : n; memcpy(to, a->block[i].p + off, (size_t)k); a->block[i].used = ++a->tick;
    } else if (a->closed || a->cut) k = -1;
    pthread_mutex_unlock(&a->mu);
    return k;
}
