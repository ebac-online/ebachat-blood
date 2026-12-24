// What the program carries in itself (the folder `assets`, and under Linux the libraries it can't expect to find there), put
// after its own end by tools/pack.py, on a Mac into a file of its bundle: the packed files, an index, and 16 bytes that say
// where the index is. A development build has nothing there and reads the project's folder.
#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <limits.h>
#include <mach-o/dyld.h>
#endif
#else
#include <windows.h>
#endif
#include <stdlib.h>
#include <string.h>
#include "pack.h"

// ---------------------------------------------------------------- LZMA: one raw stream of a known size, lc 3, lp 0, pb 2

typedef struct { const uint8_t *p, *end; uint32_t range, code; } Rc;
typedef struct { uint16_t choice[2], low[16][8], mid[16][8], high[256]; } Len;
typedef struct { uint16_t match[12][16], rep[12], rep_g0[12], rep_g1[12], rep_g2[12], rep0_long[12][16], slot[4][64], dist[128], align[16]; Len len, rep_len; uint16_t lit[8][0x300]; } Odds;
static inline void more(Rc *r) { if (r->range < 1u << 24) { r->range <<= 8; r->code = r->code << 8 | (r->p < r->end ? *r->p++ : 0); } }
static inline unsigned bit(Rc *r, uint16_t *p) {
    uint32_t bound = (r->range >> 11) * *p; unsigned b = r->code >= bound;
    if (b) { r->code -= bound; r->range -= bound; *p -= *p >> 5; } else { r->range = bound; *p += (2048 - *p) >> 5; }
    more(r);
    return b;
}
static unsigned tree(Rc *r, uint16_t *p, int bits) { unsigned m = 1; for (int i = 0; i < bits; i++) m = m << 1 | bit(r, p + m); return m - (1u << bits); }
static unsigned back(Rc *r, uint16_t *p, int bits) { unsigned m = 1, v = 0; for (int i = 0; i < bits; i++) { unsigned b = bit(r, p + m); m = m << 1 | b; v |= b << i; } return v; }
static unsigned length(Rc *r, Len *l, unsigned at) { return !bit(r, &l->choice[0]) ? 2 + tree(r, l->low[at], 3) : !bit(r, &l->choice[1]) ? 10 + tree(r, l->mid[at], 3) : 18 + tree(r, l->high, 8); }
static bool unpack(const uint8_t *in, size_t n, uint8_t *out, size_t size) {
    Odds *o = malloc(sizeof *o); Rc r = { in + 1, in + n, 0xFFFFFFFFu, 0 };
    if (!o || n < 5) { free(o); return false; }
    for (size_t i = 0; i < sizeof *o / 2; i++) ((uint16_t *)o)[i] = 1024;
    for (int i = 0; i < 4; i++) r.code = r.code << 8 | *r.p++;
    size_t at = 0, rep[4] = { 0 }; unsigned st = 0;
    while (at < size) {
        unsigned pos = at & 3, len;
        if (!bit(&r, &o->match[st][pos])) {
            uint16_t *p = o->lit[at ? out[at - 1] >> 5 : 0]; unsigned m = 1;
            if (st >= 7) {
                if (rep[0] >= at) break;
                unsigned like = out[at - rep[0] - 1];
                do { unsigned b = like >> 7 & 1, got = bit(&r, p + ((1 + b) << 8) + m); like <<= 1; m = m << 1 | got; if (b != got) break; } while (m < 0x100);
            }
            while (m < 0x100) m = m << 1 | bit(&r, p + m);
            out[at++] = (uint8_t)m;
            st = st < 4 ? 0 : st < 10 ? st - 3 : st - 6;
            continue;
        }
        if (bit(&r, &o->rep[st])) {
            if (!bit(&r, &o->rep_g0[st])) {
                if (!bit(&r, &o->rep0_long[st][pos])) { if (rep[0] >= at) break; out[at] = out[at - rep[0] - 1]; at++; st = st < 7 ? 9 : 11; continue; }
            } else {
                size_t d;
                if (!bit(&r, &o->rep_g1[st])) d = rep[1];
                else { if (!bit(&r, &o->rep_g2[st])) d = rep[2]; else { d = rep[3]; rep[3] = rep[2]; } rep[2] = rep[1]; }
                rep[1] = rep[0]; rep[0] = d;
            }
            len = length(&r, &o->rep_len, pos); st = st < 7 ? 8 : 11;
        } else {
            rep[3] = rep[2]; rep[2] = rep[1]; rep[1] = rep[0];
            len = length(&r, &o->len, pos); st = st < 7 ? 7 : 10;
            unsigned slot = tree(&r, o->slot[len < 6 ? len - 2 : 3], 6); uint32_t d = slot;
            if (slot >= 4) {
                int bits = (int)(slot >> 1) - 1; d = (2 | (slot & 1)) << bits;
                if (slot < 14) d += back(&r, o->dist + d - slot, bits);
                else {
                    uint32_t v = 0;
                    for (int i = 0; i < bits - 4; i++) { r.range >>= 1; unsigned b = r.code >= r.range; if (b) r.code -= r.range; v = v << 1 | b; more(&r); }
                    d += (v << 4) + back(&r, o->align, 4);
                }
            }
            rep[0] = d;
        }
        if (rep[0] >= at || len > size - at) break;
        for (const uint8_t *from = out + at - rep[0] - 1; len--;) out[at++] = *from++;
    }
    free(o);
    return at == size;
}

// ---------------------------------------------------------------- the program's own file

static const uint8_t *g_pack, *g_index; static uint32_t g_count; // the packed files, then their index up to the 16 bytes
static uint32_t le(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | p[n]; return v; }
static void find_pack(const uint8_t *p, uint64_t n) {
    if (!p || n < 16 || memcmp(p + n - 4, "EBPK", 4)) return;
    uint64_t whole = le(p + n - 16, 4), index = le(p + n - 12, 4); // the pack's length, the index's place in it
    if (whole > n || index + 16 > whole) return;
    g_pack = p + n - whole; g_index = g_pack + index; g_count = le(p + n - 8, 4);
}
#ifdef _WIN32
static BOOL CALLBACK open_self(PINIT_ONCE a, PVOID b, PVOID *c) {
    (void)a; (void)b; (void)c;
    static wchar_t own[32768]; LARGE_INTEGER n;
    GetModuleFileNameW(NULL, own, 32768);
    HANDLE f = CreateFileW(own, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL), m = NULL;
    if (f != INVALID_HANDLE_VALUE && GetFileSizeEx(f, &n) && (m = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL))) find_pack(MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0), (uint64_t)n.QuadPart);
    if (m) CloseHandle(m);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    return TRUE;
}
static void ready(void) { static INIT_ONCE once = INIT_ONCE_STATIC_INIT; InitOnceExecuteOnce(&once, open_self, NULL, NULL); }
#else
static int open_own(void) {
#ifdef __APPLE__
    // A signed program ends where its signature does: the pack is a file of the bundle's.
    char raw[PATH_MAX], own[PATH_MAX + 32]; uint32_t n = sizeof raw;
    if (_NSGetExecutablePath(raw, &n) || !realpath(raw, own)) return -1;
    strcpy(strrchr(own, '/'), "/../Resources/assets.pack");
    return open(own, O_RDONLY | O_CLOEXEC);
#else
    return open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
#endif
}
static void open_self(void) {
    int f = open_own(); struct stat st;
    if (f >= 0 && !fstat(f, &st)) { void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, f, 0); if (p != MAP_FAILED) find_pack(p, (uint64_t)st.st_size); }
    if (f >= 0) close(f);
}
static void ready(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, open_self); }
#endif

bool pack_there(void) { ready(); return g_pack != NULL; }
int64_t pack_get(const char *name, size_t n, uint8_t *out, size_t cap) {
    ready();
    const uint8_t *e = g_index; // where it is, its length packed and unpacked, its name's
    for (uint32_t i = 0; i < g_count; i++, e += 14 + le(e + 12, 2)) {
        if (le(e + 12, 2) != n || memcmp(e + 14, name, n)) continue;
        const uint8_t *p = g_pack + le(e, 4); uint32_t packed = le(e + 4, 4), size = le(e + 8, 4);
        if (cap < size || !size) return size;
        if (packed == size) memcpy(out, p, size); else if (!unpack(p, packed, out, size)) return -1;
        return size;
    }
    return -1;
}
const uint8_t *pack_font(const char *name, size_t *n) {
    static struct { char name[64]; uint8_t *p; size_t n; } kept[8];
    if (!pack_there() || strncmp(name, "assets/", 7) || strlen(name) >= sizeof kept[0].name) return NULL;
    for (int i = 0; i < 8; i++) {
        if (kept[i].p) { if (strcmp(kept[i].name, name)) continue; *n = kept[i].n; return kept[i].p; }
        int64_t k = pack_get(name + 7, strlen(name + 7), NULL, 0); uint8_t *p = k > 0 ? malloc((size_t)k) : NULL;
        if (!p || pack_get(name + 7, strlen(name + 7), p, (size_t)k) != k) { free(p); return NULL; }
        strcpy(kept[i].name, name); kept[i].p = p; *n = kept[i].n = (size_t)k;
        return p;
    }
    return NULL;
}
