// A video or a sound played in the window: film.h's decoders, the file read ahead block by block, the pictures handed over by the
// clock the sound keeps. Three threads a player: one fetches, one decodes, one shows and sounds; the window's never waits.
#include "eb.h"
#include <math.h>

#define BLOCK ((int64_t)512 << 10)
#define BLOCKS 32    // kept of the file
#define AHEAD 12     // read before they are needed
#define PICS_MAX 90  // decoded and waiting, when the file has its sound and pictures far apart
#define PICS_BYTES ((size_t)256 << 20)
#define SOUND_MAX (FILM_HZ * 20)
#define STEP 480     // pairs written at a time: 10 ms

enum { SAY_OPEN = 1, SAY_PICTURE, SAY_STATE, SAY_FAILED };
enum { PAUSED, PLAYING, WAITING, ENDED };
typedef struct { double at; uint8_t *px; int w, h; } Pic;
typedef struct Player {
    struct Player *next;
    int64_t id; char *url, *headers; int refs;
    pthread_mutex_t mu; pthread_cond_t go;
    // What the window asks for.
    bool closed, playing; double seek; float volume; int box_w, box_h;
    // The file.
    struct { int64_t ix; uint8_t *p; size_t n; uint64_t used; } block[BLOCKS]; int64_t size, want; uint64_t tick; bool cut;
    // Decoded and not shown yet.
    Pic pic[PICS_MAX]; int pics; int16_t *ring; size_t ring_at, ring_n; double ring_time, pic_time; bool video, sound, over, fresh; unsigned turn;
    // Where it is.
    double pos, secs; int64_t stamp; bool running; int state; atomic_int on_way; // pictures the window has not taken yet
} Player;
static Player *g_players; static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

static void clear(Player *p) { for (int i = 0; i < p->pics; i++) free(p->pic[i].px); p->pics = 0; p->ring_at = p->ring_n = 0; }
static void drop(Player *p) {
    pthread_mutex_lock(&g_mu); bool last = !--p->refs; pthread_mutex_unlock(&g_mu);
    if (!last) return;
    clear(p); for (int i = 0; i < BLOCKS; i++) free(p->block[i].p);
    pthread_mutex_destroy(&p->mu); pthread_cond_destroy(&p->go); free(p->ring); free(p->url); free(p->headers); free(p);
}
static Player *find(int64_t id) { // locked; done() it
    pthread_mutex_lock(&g_mu);
    Player *p = g_players;
    while (p && p->id != id) p = p->next;
    if (p) p->refs++;
    pthread_mutex_unlock(&g_mu);
    if (p) pthread_mutex_lock(&p->mu);
    return p;
}
static void done(Player *p) { pthread_cond_broadcast(&p->go); pthread_mutex_unlock(&p->mu); drop(p); }
static void wait_ms(Player *p, int ms) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_nsec += ms * 1000000L; t.tv_sec += t.tv_nsec / 1000000000L; t.tv_nsec %= 1000000000L;
    pthread_cond_timedwait(&p->go, &p->mu, &t);
}
static double now_at(const Player *p) { return p->running ? p->pos + (double)(mono_ms() - p->stamp) / 1000 : p->pos; }
static void state(Player *p, int s) { p->state = s; eb_push(EB_FILM, p->id, SAY_STATE, s, (int64_t)(now_at(p) * 1000), NULL, 0); }

// ---------------------------------------------------------------- the file

static int have(const Player *p, int64_t ix) { for (int i = 0; i < BLOCKS; i++) if (p->block[i].p && p->block[i].ix == ix) return i; return -1; }
static void *fetcher(void *a) {
    Player *p = a; int bad = 0;
    pthread_mutex_lock(&p->mu);
    while (!p->closed) {
        int64_t ix = p->want, end = p->want + AHEAD;
        while (ix < end && have(p, ix) >= 0) ix++;
        if (ix == end || p->cut || (p->size && ix * BLOCK >= p->size)) { pthread_cond_wait(&p->go, &p->mu); continue; }
        pthread_mutex_unlock(&p->mu);
        uint8_t *b = NULL; size_t n = 0; uint64_t total = 0;
        bool ok = http_part(p->id, p->url, p->headers, (uint64_t)(ix * BLOCK), (uint64_t)BLOCK, 30000, &b, &n, &total) == 206 && n;
        pthread_mutex_lock(&p->mu);
        if (ok) {
            int to = 0; bad = 0;
            for (int i = 0; i < BLOCKS; i++) { if (!p->block[i].p) { to = i; break; } if (p->block[i].used < p->block[to].used) to = i; }
            free(p->block[to].p);
            p->block[to].ix = ix; p->block[to].p = b; p->block[to].n = n; p->block[to].used = ++p->tick;
            if (total) p->size = (int64_t)total;
        } else { free(b); if (++bad > 3) p->cut = true; else if (!p->closed) wait_ms(p, 400 * bad); }
        pthread_cond_broadcast(&p->go);
    }
    pthread_mutex_unlock(&p->mu);
    drop(p);
    return NULL;
}
static int file_read(void *o, int64_t at, uint8_t *to, int n) {
    Player *p = o; int64_t ix = at / BLOCK; int i;
    pthread_mutex_lock(&p->mu);
    if (p->want != ix) { p->want = ix; pthread_cond_broadcast(&p->go); }
    while ((i = have(p, ix)) < 0 && !p->closed && !p->cut && !(p->size && at >= p->size)) pthread_cond_wait(&p->go, &p->mu);
    int k = i < 0 ? (p->closed || p->cut ? -1 : 0) : 0;
    if (i >= 0) {
        size_t off = (size_t)(at - ix * BLOCK), left = p->block[i].n > off ? p->block[i].n - off : 0;
        k = left < (size_t)n ? (int)left : n; memcpy(to, p->block[i].p + off, (size_t)k); p->block[i].used = ++p->tick;
    }
    pthread_mutex_unlock(&p->mu);
    return k;
}

// ---------------------------------------------------------------- decoding

// One of the two is silent for a while, or over before the other: nobody waits for it.
static bool no_sound_yet(const Player *p) { return !p->sound || (p->pics && p->pic_time > p->ring_time + 1); }
static bool no_picture_yet(const Player *p) { return !p->video || (p->ring_n && p->ring_time + (double)p->ring_n / FILM_HZ > p->pic_time + 1); }
static bool enough(const Player *p) {
    size_t one = p->pics ? (size_t)p->pic[0].w * (size_t)p->pic[0].h * 4 : 0; int few = one > (size_t)16 << 20 ? 4 : 8;
    return p->pics >= PICS_MAX || one * (size_t)p->pics > PICS_BYTES || p->ring_n >= SOUND_MAX || ((p->pics >= few || no_picture_yet(p)) && (p->ring_n >= FILM_HZ / 2 || no_sound_yet(p)));
}
static void sound_in(Player *p, const int16_t *s, size_t n, double at) {
    if (!p->ring_n) { p->ring_time = at; p->ring_at = 0; }
    if (n > SOUND_MAX * 2 - p->ring_n) n = SOUND_MAX * 2 - p->ring_n;
    if (p->ring_at + p->ring_n + n > SOUND_MAX * 2) { memmove(p->ring, p->ring + p->ring_at * 2, p->ring_n * 4); p->ring_at = 0; }
    memcpy(p->ring + (p->ring_at + p->ring_n) * 2, s, n * 4); p->ring_n += n;
}
static void *decoder(void *a) {
    Player *p = a; FilmFile file = { p, 0, file_read }; uint8_t probe; int w = 0, h = 0, sound = 0; double secs = 0, from = 0;
    Film *f = NULL;
    if (film_ready() && file_read(p, 0, &probe, 1) == 1) { pthread_mutex_lock(&p->mu); file.size = p->size; pthread_mutex_unlock(&p->mu); f = FILM.open(&file); }
    if (f) FILM.about(f, &w, &h, &sound, &secs);
    pthread_mutex_lock(&p->mu);
    p->ring = f && sound ? malloc((size_t)SOUND_MAX * 2 * 4) : NULL;
    if (!f || p->closed || (sound && !p->ring)) { if (!p->closed) eb_push(EB_FILM, p->id, SAY_FAILED, 0, 0, NULL, 0); p->closed = true; }
    else { p->video = w > 0 && h > 0; p->sound = sound; p->secs = secs; p->fresh = true; eb_push(EB_FILM, p->id, SAY_OPEN, ((int64_t)w << 32) | h, (int64_t)(secs * 1000), NULL, 0); }
    while (!p->closed) {
        if (p->seek >= 0) {
            from = p->secs > 0 && p->seek > p->secs - 0.1 ? fmax(0, p->secs - 0.1) : p->seek;
            clear(p); p->seek = -1; p->turn++; p->pos = from; p->stamp = mono_ms(); p->over = false; p->fresh = true; p->ring_time = p->pic_time = from;
            pthread_mutex_unlock(&p->mu); FILM.seek(f, from); pthread_mutex_lock(&p->mu);
            continue;
        }
        if (p->over || enough(p)) { pthread_cond_wait(&p->go, &p->mu); continue; }
        int bw = p->box_w, bh = p->box_h; unsigned turn = p->turn;
        pthread_mutex_unlock(&p->mu);
        double at = 0; int k = FILM.next(f, &at); Pic c = { .at = at }; const int16_t *pcm = NULL; int n = 0;
        // After a jump the pictures on the way from the key one are only decoded.
        if (k == 1 && at >= from - 0.02 && bw > 0 && bh > 0) {
            double z = fmin(fmin((double)bw / w, (double)bh / h), 1); c.w = (int)fmax(1, lround(w * z)); c.h = (int)fmax(1, lround(h * z)); // no bigger than it is: the GPU does the rest
            c.px = malloc((size_t)c.w * (size_t)c.h * 4);
            if (c.px && !FILM.draw(f, c.px, c.w, c.h, 0)) { free(c.px); c.px = NULL; }
        }
        if (k == 2) n = FILM.sound(f, &pcm);
        pthread_mutex_lock(&p->mu);
        if (p->closed || p->seek >= 0 || turn != p->turn) { free(c.px); continue; }
        if (c.px) { p->pic[p->pics++] = c; p->pic_time = at; }
        if (n > 0) sound_in(p, pcm, (size_t)n, at);
        if (k <= 0) p->over = true;
        pthread_cond_broadcast(&p->go);
    }
    pthread_cond_broadcast(&p->go);
    pthread_mutex_unlock(&p->mu);
    if (f) FILM.close(f);
    drop(p);
    return NULL;
}

// ---------------------------------------------------------------- showing

static void show(Player *p) {
    int due = -1; double t = now_at(p) + 0.005;
    for (int i = 0; i < p->pics && (p->pic[i].at <= t || (p->fresh && !i)); i++) due = i;
    if (due < 0) return;
    Pic c = p->pic[due];
    for (int i = 0; i < due; i++) free(p->pic[i].px);
    p->pics -= due + 1; memmove(p->pic, p->pic + due + 1, (size_t)p->pics * sizeof(Pic));
    // A window that can't keep up misses some.
    if (p->on_way < 2 || p->fresh) { p->on_way++; eb_push(EB_FILM, p->id, SAY_PICTURE, ((int64_t)c.w << 32) | c.h, (int64_t)(c.at * 1000), c.px, (size_t)c.w * (size_t)c.h * 4); } else free(c.px);
    p->fresh = false;
    pthread_cond_broadcast(&p->go);
}
static void *shower(void *a) {
    Player *p = a; SoundOut out = { 0 }; bool tried = false; int16_t part[STEP * 2]; int64_t said = 0;
    pthread_mutex_lock(&p->mu);
    while (!p->closed) {
        if (p->seek >= 0 || !(p->video || p->sound)) { if (p->running) { p->pos = now_at(p); p->running = false; } wait_ms(p, 20); continue; }
        bool dry = (!p->ring_n && !no_sound_yet(p)) || (!p->pics && !no_picture_yet(p)), end = p->over && !p->ring_n && !p->pics, run = p->playing && !end && (!dry || p->over || enough(p));
        // The last picture stays for its moment.
        if (end && p->playing && p->secs > 0 && !p->sound && now_at(p) < p->secs) run = true;
        if (run != p->running) { p->pos = now_at(p); p->stamp = mono_ms(); p->running = run; }
        int s = end && !run && (p->playing || p->state == ENDED) ? ENDED : !p->playing ? PAUSED : run ? PLAYING : WAITING;
        if (s == ENDED && p->playing) { p->playing = false; if (p->secs > 0) p->pos = p->secs; if (out.h) { pthread_mutex_unlock(&p->mu); sound_rest(&out); pthread_mutex_lock(&p->mu); } }
        if (s != p->state || (s == PLAYING && mono_ms() - said > 200)) { said = mono_ms(); state(p, s); }
        show(p);
        if (run && p->ring_n) {
            size_t n = p->ring_n < STEP ? p->ring_n : STEP; double at = p->ring_time; unsigned turn = p->turn;
            double late = at - now_at(p);
            if (late > 0.25) { wait_ms(p, 10); continue; } // its sound begins later than its pictures
            if (tried && !out.h && late > 0) { wait_ms(p, 5); continue; } // no sound here: it goes by at its own pace
            for (size_t i = 0; i < n * 2; i++) part[i] = (int16_t)lrintf((float)p->ring[p->ring_at * 2 + i] * p->volume);
            p->ring_at += n; p->ring_n -= n; p->ring_time += (double)n / FILM_HZ;
            pthread_cond_broadcast(&p->go);
            pthread_mutex_unlock(&p->mu);
            if (!tried) { tried = true; sound_open(&out, FILM_HZ, 2, 0.1); }
            double left = -1;
            if (out.h && !sound_write(&out, part, n, &left)) sound_close(&out);
            pthread_mutex_lock(&p->mu);
            // What is heard now keeps the time.
            if (out.h && left >= 0 && turn == p->turn && p->running) { p->pos = at + (double)n / FILM_HZ - left; p->stamp = mono_ms(); }
            continue;
        }
        wait_ms(p, run ? 5 : 50);
    }
    pthread_mutex_unlock(&p->mu);
    sound_close(&out);
    drop(p);
    return NULL;
}

// ---------------------------------------------------------------- the window's side

// Opens the file at url, paused on its first picture. EB_FILM comes back with 1 and its size (w << 32 | h, 0 for sound alone) and
// length in ms, or 4: it can't be played; then 2 and a picture (its size, its time, RGBA), 3 and the state with the time.
void eb_film_open(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, int32_t w, int32_t h) {
    Player *p = calloc(1, sizeof(Player)); pthread_condattr_t c;
    if (!p) return;
    p->id = id; p->url = dup8(u, un); p->headers = dup8(hd, hn); p->refs = 1; p->seek = -1; p->volume = 1; p->box_w = w; p->box_h = h;
    pthread_mutex_init(&p->mu, NULL); pthread_condattr_init(&c); pthread_condattr_setclock(&c, CLOCK_MONOTONIC); pthread_cond_init(&p->go, &c); pthread_condattr_destroy(&c);
    pthread_mutex_lock(&g_mu); p->next = g_players; g_players = p; pthread_mutex_unlock(&g_mu);
    void *(*const run[])(void *) = { fetcher, decoder, shower };
    for (int i = 0; i < 3; i++) {
        pthread_t t;
        pthread_mutex_lock(&g_mu); p->refs++; pthread_mutex_unlock(&g_mu);
        if (!p->url || !p->headers || pthread_create(&t, NULL, run[i], p)) { drop(p); eb_push(EB_FILM, id, SAY_FAILED, 0, 0, NULL, 0); return; }
        pthread_detach(t);
    }
}
// 1 plays (a: 1) or stops (0), 2 goes to a seconds, 3 sets how loud, 0..1; 4 the window took a picture.
void eb_film_do(int64_t id, int32_t what, double a) {
    Player *p = find(id);
    if (!p) return;
    if (what < 3) p->cut = false; // the network may be back
    switch (what) {
        case 1: if (a != 0 && p->state == ENDED) { p->seek = 0; p->state = PAUSED; } p->playing = a != 0; break;
        case 2: p->seek = a > 0 ? a : 0; if (p->state == ENDED) p->state = PAUSED; break;
        case 3: p->volume = a < 0 ? 0 : a > 1 ? 1 : (float)a; break;
        case 4: if (p->on_way > 0) p->on_way--; break;
    }
    done(p);
}
// The place it has in the window, in pixels.
void eb_film_box(int64_t id, int32_t w, int32_t h) {
    Player *p = find(id);
    if (!p) return;
    if (w != p->box_w || h != p->box_h) { p->box_w = w; p->box_h = h; if (!p->playing && p->state != ENDED && p->video && p->seek < 0) p->seek = p->pos; }
    done(p);
}
void eb_film_close(int64_t id) {
    pthread_mutex_lock(&g_mu);
    Player *p = NULL;
    for (Player **q = &g_players; *q; q = &(*q)->next) if ((*q)->id == id) { p = *q; *q = p->next; break; }
    pthread_mutex_unlock(&g_mu);
    if (!p) return;
    pthread_mutex_lock(&p->mu); p->closed = true; pthread_cond_broadcast(&p->go); pthread_mutex_unlock(&p->mu);
    eb_cancel(id);
    drop(p);
}
