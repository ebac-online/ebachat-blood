// A video's poster: FFmpeg (../film.c) reads only as much of the server's file as it needs for one frame.
#include "unix.h"

#define TIMEOUT_MS 20000               // past it the video counts as failed
#define READ_MAX ((uint64_t)64 << 20)  // the most of one video read for its poster
#define PART_MIN ((uint64_t)256 << 10) // after a jump
#define PART_MAX ((uint64_t)4 << 20)   // while it is read through

typedef struct { int64_t id; char *url, *headers, *cache; uint32_t w, h; } Poster;
typedef struct { const Poster *p; int64_t deadline; uint64_t size, spent; uint8_t *part; uint64_t part_at; size_t part_len; } Remote;
// The server's file with Range requests, all within one deadline and READ_MAX bytes.
static bool fetch(Remote *r, uint64_t at) {
    int64_t now = mono_ms(); uint64_t total = 0, ask = r->part && at == r->part_at + r->part_len ? (uint64_t)r->part_len * 2 : PART_MIN; uint8_t *p = NULL; size_t len = 0;
    if (ask > PART_MAX) ask = PART_MAX;
    if (now >= r->deadline || r->spent >= READ_MAX) return false;
    if (http_part(r->p->id, r->p->url, r->p->headers, at, ask, (int32_t)(r->deadline - now), &p, &len, &total) != 206 || !len) { free(p); return false; }
    free(r->part); r->part = p; r->part_at = at; r->part_len = len; r->spent += len;
    if (total) r->size = total;
    return true;
}
static int remote_read(void *o, int64_t at, uint8_t *to, int n) {
    Remote *r = o; uint64_t from = (uint64_t)at;
    if (!(r->part && from >= r->part_at && from < r->part_at + r->part_len) && !fetch(r, from)) return -1;
    size_t left = (size_t)(r->part_at + r->part_len - from), k = (size_t)n < left ? (size_t)n : left;
    memcpy(to, r->part + (from - r->part_at), k);
    return (int)k;
}
// w×h pixels as a JPEG, with the video's length in a comment before everything else.
static uint8_t *encode(uint8_t *px, double secs, int w, int h, size_t *len) {
    Buf j = { 0 }; uint8_t *out = NULL; char note[64] = "";
    if (jpeg_make(px, w, h, &j) && j.len > 4) {
        long long ms = secs > 0 && secs < 1e9 ? (long long)(secs * 1000 + 0.5) : 0;
        size_t m = ms ? (size_t)snprintf(note, sizeof note, "\xff\xfe..ebachat-duration=%lld.%03lld", ms / 1000, ms % 1000) : 0;
        if (m) { note[2] = 0; note[3] = (char)(m - 2); }
        if ((out = malloc(j.len + m))) { memcpy(out, j.p, 2); memcpy(out + 2, note, m); memcpy(out + 2 + m, j.p + 2, j.len - 2); *len = j.len + m; }
    }
    free(j.p);
    return out;
}
static uint8_t *poster(const Poster *p, size_t *len) {
    Remote r = { .p = p, .deadline = mono_ms() + TIMEOUT_MS }; uint8_t *jpeg = NULL; double secs = 0;
    if (film_ready() && fetch(&r, 0)) { // which says how long the file is, too
        FilmFile f = { &r, (int64_t)r.size, remote_read }; uint8_t *px = FILM.poster(&f, (int)p->w, (int)p->h, 0, &secs);
        if (px) jpeg = encode(px, secs, (int)p->w, (int)p->h, len);
        FILM.free(px);
    }
    free(r.part);
    return jpeg;
}
static void poster_free(Poster *p) { free(p->url); free(p->headers); free(p->cache); free(p); }
static void poster_job(void *a) {
    Poster *p = a; size_t len = 0;
    uint8_t *jpeg = p->url && p->headers ? poster(p, &len) : NULL;
    pic_made(p->id, p->cache, jpeg, len);
    poster_free(p);
}
// A frame of the video at url, cut to w×h and kept at cache; comes back as a picture (EB_PIC), its length before it (EB_FRAME).
void eb_poster(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *cache, size_t cn, uint32_t w, uint32_t h) {
    Poster *p = calloc(1, sizeof(Poster));
    if (!p) return;
    *p = (Poster){ id, dup8(u, un), dup8(hd, hn), dup8(cache, cn), w ? w : 1, h ? h : 1 };
    if (!eb_run(1, poster_job, p)) { poster_free(p); eb_push(EB_PIC_FAILED, id, 0, 0, 0, NULL, 0); }
}
