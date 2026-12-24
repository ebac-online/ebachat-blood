// Pictures: the usual formats through the system's gdk-pixbuf, SVG through librsvg, WebP through libwebp. GIF is read
// here, since gdk-pixbuf keeps every frame of one.
#include "eb.h"
#include <cairo.h>
#include <ctype.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <webp/demux.h>

#define MAX_SIDE 16384u
#define MAX_PIXELS 120000000ull         // of a picture that has to be unpacked whole before it is made smaller
#define MAX_CANVAS (64u * 1024u * 1024u) // of an animation, bytes
#define MAX_FRAMES 10000u

// ---------------------------------------------------------------- GIF

typedef struct { size_t pal; uint32_t pal_n, x, y, w, h, delay, disposal; int clear; bool laced; size_t data; } GifFrame;

static size_t gif_skip(const uint8_t *p, size_t n, size_t at) { while (at < n && p[at]) at += p[at] + 1u; return at < n ? at + 1 : n; }
// The frame described next from *at on; false at the end of the file.
static bool gif_next(const uint8_t *p, size_t n, size_t *at, GifFrame *f) {
    *f = (GifFrame){ .delay = 100, .clear = -1 };
    while (*at < n) {
        size_t i = *at;
        if (p[i] == 0x21 && i + 2 < n) {
            if (p[i + 1] == 0xF9 && i + 7 < n && p[i + 2] >= 4) {
                f->disposal = p[i + 3] >> 2 & 7; f->clear = p[i + 3] & 1 ? p[i + 6] : -1;
                f->delay = (uint32_t)(p[i + 4] | p[i + 5] << 8) * 10; if (f->delay < 11) f->delay = 100; // almost no pause: as in browsers
            }
            *at = gif_skip(p, n, i + 2);
        } else if (p[i] == 0x2C && i + 10 < n) {
            f->x = p[i + 1] | p[i + 2] << 8; f->y = p[i + 3] | p[i + 4] << 8; f->w = p[i + 5] | p[i + 6] << 8; f->h = p[i + 7] | p[i + 8] << 8;
            f->laced = p[i + 9] & 0x40; i += 10;
            if (p[*at + 9] & 0x80) { f->pal = i; f->pal_n = 2u << (p[*at + 9] & 7); i += f->pal_n * 3; }
            else if (p[10] & 0x80) { f->pal = 13; f->pal_n = 2u << (p[10] & 7); }
            if (i >= n || f->pal + f->pal_n * 3 > n) return false;
            f->data = i; *at = gif_skip(p, n, i + 1);
            return true;
        } else return false; // the trailer, or nothing that belongs here
    }
    return false;
}
// The frame's pixels onto the canvas, as far as the file goes.
static void gif_draw(const uint8_t *p, size_t n, const GifFrame *f, uint8_t *canvas, uint32_t W, uint32_t H) {
    uint16_t prev[4096]; uint8_t last[4096], stack[4097];
    size_t at = f->data; uint32_t min = p[at++], bits = 0, have = 0, left = 0, size = min + 1, next = (1u << min) + 2, old = 4096, first = 0;
    const uint32_t clear = 1u << min;
    if (min < 1 || min > 11 || !f->w || !f->h) return;
    uint32_t x = 0, y = 0, pass = 0; static const uint8_t from[] = { 0, 4, 2, 1 }, step[] = { 8, 8, 4, 2 };
    for (uint32_t i = 0; i < clear; i++) { prev[i] = 4096; last[i] = (uint8_t)i; }
    for (;;) {
        while (have < size) {
            if (!left) { if (at >= n || !p[at]) return; left = p[at++]; }
            if (at >= n) return;
            bits |= (uint32_t)p[at++] << have; have += 8; left--;
        }
        uint32_t code = bits & ((1u << size) - 1), k = 0, c; bits >>= size; have -= size;
        if (code == clear) { size = min + 1; next = clear + 2; old = 4096; continue; }
        if (code == clear + 1) return;
        if (old == 4096 ? code >= clear : code > next || (code == next && next >= 4096)) return;
        c = code;
        if (code == next) { stack[k++] = (uint8_t)first; c = old; }
        while (c >= clear) { if (k > 4095) return; stack[k++] = last[c]; c = prev[c]; }
        first = last[c]; stack[k++] = (uint8_t)first;
        if (old != 4096 && next < 4096) { prev[next] = (uint16_t)old; last[next++] = (uint8_t)first; if (next == 1u << size && size < 12) size++; }
        old = code;
        while (k) {
            uint32_t v = stack[--k];
            if ((int)v != f->clear && v < f->pal_n && x + f->x < W && y + f->y < H) {
                uint8_t *q = canvas + ((size_t)(y + f->y) * W + x + f->x) * 4;
                memcpy(q, p + f->pal + v * 3, 3); q[3] = 255;
            }
            if (++x < f->w) continue;
            x = 0;
            if (!f->laced) y++;
            else for (y += step[pass]; y >= f->h && pass < 3;) y = from[++pass];
            if (y >= f->h) return;
        }
    }
}

// ---------------------------------------------------------------- WebP

static struct {
    int (*options)(WebPAnimDecoderOptions *, int); WebPAnimDecoder *(*make)(const WebPData *, const WebPAnimDecoderOptions *, int); int (*info)(const WebPAnimDecoder *, WebPAnimInfo *);
    int (*next)(WebPAnimDecoder *, uint8_t **, int *); void (*reset)(WebPAnimDecoder *); const WebPDemuxer *(*demuxer)(const WebPAnimDecoder *); void (*drop)(WebPAnimDecoder *);
    int (*frame)(const WebPDemuxer *, int, WebPIterator *); void (*frame_drop)(WebPIterator *); bool ok;
} WP;
static void webp_load(void) {
    void *l = dlopen("libwebpdemux.so.2", RTLD_NOW);
    const struct { const char *name; void *to; } f[] = {
        { "WebPAnimDecoderOptionsInitInternal", &WP.options }, { "WebPAnimDecoderNewInternal", &WP.make }, { "WebPAnimDecoderGetInfo", &WP.info }, { "WebPAnimDecoderGetNext", &WP.next },
        { "WebPAnimDecoderReset", &WP.reset }, { "WebPAnimDecoderGetDemuxer", &WP.demuxer }, { "WebPAnimDecoderDelete", &WP.drop }, { "WebPDemuxGetFrame", &WP.frame }, { "WebPDemuxReleaseIterator", &WP.frame_drop },
    };
    WP.ok = l != NULL;
    for (size_t i = 0; l && i < sizeof f / sizeof *f; i++) { void *p = dlsym(l, f[i].name); WP.ok = WP.ok && p; memcpy(f[i].to, &p, sizeof p); }
}
static bool is_webp(const uint8_t *p, size_t n) { return n > 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4); }
static bool is_gif(const uint8_t *p, size_t n) { return n > 13 && !memcmp(p, "GIF8", 4); }

// ---------------------------------------------------------------- animations

// A picture being read frame after frame. An animation keeps its file and one canvas instead of all its frames, as browsers do.
typedef struct Gif {
    struct Gif *next; int64_t id; uint8_t *src; size_t len;
    bool open; uint32_t frames, at, W, H, w, h; uint8_t *canvas; size_t pos; WebPAnimDecoder *webp;
} Gif;

static size_t gif_start(const uint8_t *p) { return 13 + (p[10] & 0x80 ? (size_t)(2u << (p[10] & 7)) * 3 : 0); }
static void gif_shut(Gif *f) { if (f->webp) WP.drop(f->webp); free(f->canvas); f->webp = NULL; f->canvas = NULL; f->open = false; f->at = 0; }
static bool gif_open(Gif *f) {
    const uint8_t *p = f->src;
    if (is_gif(p, f->len)) {
        f->W = p[6] | p[7] << 8; f->H = p[8] | p[9] << 8; f->pos = gif_start(p);
        GifFrame g; size_t at = f->pos;
        for (f->frames = 0; f->frames < MAX_FRAMES && gif_next(p, f->len, &at, &g); f->frames++)
            if (!f->frames && (!f->W || !f->H)) { f->W = g.w; f->H = g.h; }
    } else {
        static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, webp_load);
        WebPAnimDecoderOptions o; WebPAnimInfo i; WebPData d = { p, f->len };
        if (!WP.ok || !is_webp(p, f->len) || !WP.options(&o, WEBP_DEMUX_ABI_VERSION)) return false;
        o.color_mode = MODE_RGBA; o.use_threads = 0;
        // Its canvas is its own: looked at before it is made.
        if (f->len < 30) return false;
        if (!memcmp(p + 12, "VP8X", 4)) { uint64_t W = 1 + (p[24] | p[25] << 8 | p[26] << 16), H = 1 + (p[27] | p[28] << 8 | p[29] << 16); if (W * H * 4 > MAX_CANVAS * 4ull) return false; }
        if (!(f->webp = WP.make(&d, &o, WEBP_DEMUX_ABI_VERSION)) || !WP.info(f->webp, &i)) return false;
        f->W = i.canvas_width; f->H = i.canvas_height; f->frames = i.frame_count < MAX_FRAMES ? i.frame_count : MAX_FRAMES;
    }
    return f->open = f->frames && f->W && f->H && f->W <= MAX_SIDE && f->H <= MAX_SIDE;
}
static void delays(Gif *f, uint8_t *out) { // all but the first, which it answers in front of them
    GifFrame g; WebPIterator it; size_t at = f->webp ? 0 : gif_start(f->src); uint32_t d = 0;
    for (uint32_t i = 0; i < f->frames; i++) {
        if (f->webp) { d = 100; memset(&it, 0, sizeof it); if (WP.frame(WP.demuxer(f->webp), (int)i + 1, &it)) { d = it.duration < 11 ? 100 : (uint32_t)it.duration; WP.frame_drop(&it); } }
        else { gif_next(f->src, f->len, &at, &g); d = g.delay; }
        memcpy(out + i * 4, &d, 4);
    }
}
// Straight RGBA made smaller.
static bool resize(const uint8_t *src, uint32_t W, uint32_t H, uint8_t *dst, uint32_t w, uint32_t h) {
    if (w == W && h == H) { memcpy(dst, src, (size_t)w * h * 4); return true; }
    GdkPixbuf *a = gdk_pixbuf_new_from_data(src, GDK_COLORSPACE_RGB, TRUE, 8, (int)W, (int)H, (int)W * 4, NULL, NULL), *b = gdk_pixbuf_new_from_data(dst, GDK_COLORSPACE_RGB, TRUE, 8, (int)w, (int)h, (int)w * 4, NULL, NULL);
    if (a && b) gdk_pixbuf_scale(a, b, 0, 0, (int)w, (int)h, 0, 0, (double)w / W, (double)h / H, GDK_INTERP_BILINEAR);
    if (a) g_object_unref(a);
    if (b) g_object_unref(b);
    return a && b;
}
// The next frame, w×h of straight RGBA at dst; without one it is only drawn onto the canvas.
static bool gif_step(Gif *f, uint8_t *dst) {
    bool ok = true;
    if (f->webp) { uint8_t *px = NULL; int t; ok = WP.next(f->webp, &px, &t) && px && (!dst || resize(px, f->W, f->H, dst, f->w, f->h)); }
    else {
        size_t all = (size_t)f->W * f->H * 4; GifFrame g; uint8_t *keep = NULL;
        if (!f->canvas && !(f->canvas = calloc(all, 1))) return false;
        if (!gif_next(f->src, f->len, &f->pos, &g)) return false;
        if (g.disposal == 3 && (keep = malloc(all))) memcpy(keep, f->canvas, all);
        gif_draw(f->src, f->len, &g, f->canvas, f->W, f->H);
        ok = !dst || resize(f->canvas, f->W, f->H, dst, f->w, f->h);
        if (g.disposal == 2) for (uint32_t y = g.y; y < g.y + g.h && y < f->H; y++) if (g.x < f->W) memset(f->canvas + ((size_t)y * f->W + g.x) * 4, 0, (size_t)(g.w < f->W - g.x ? g.w : f->W - g.x) * 4);
        if (keep) memcpy(f->canvas, keep, all);
        free(keep);
    }
    if (ok) f->at++;
    return ok;
}

// ---------------------------------------------------------------- still pictures

static uint32_t rd(const uint8_t *p, bool big, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= (uint32_t)p[i] << 8 * (big ? n - 1 - i : i); return v; }
// How a photo is to be turned (1-8), out of a JPEG's EXIF.
static uint32_t orientation(const uint8_t *p, size_t n) {
    if (n < 4 || memcmp(p, "\xFF\xD8", 2)) return 1;
    for (size_t i = 2; i + 4 < n && p[i] == 0xFF && p[i + 1] != 0xDA;) {
        size_t len = (size_t)p[i + 2] << 8 | p[i + 3]; const uint8_t *t = p + i + 10;
        if (p[i + 1] == 0xE1 && len > 16 && i + 2 + len <= n && !memcmp(p + i + 4, "Exif\0\0", 6)) {
            size_t m = len - 8; bool big = t[0] == 'M'; size_t d = rd(t + 4, big, 4);
            if (d > m || m - d < 2) return 1;
            for (uint32_t k = 0, c = rd(t + d, big, 2); k < c && d + 2 + (size_t)(k + 1) * 12 <= m; k++) {
                const uint8_t *e = t + d + 2 + k * 12;
                if (rd(e, big, 2) == 0x112) { uint32_t v = rd(e + 8, big, 2); return v >= 1 && v <= 8 ? v : 1; }
            }
            return 1;
        }
        i += 2 + len;
    }
    return 1;
}

typedef struct { double bw, bh; bool cover, jpeg; uint32_t W, H, w, h; } Fit; // the box is the picture's as it lies in the file
static bool fit(Fit *f) {
    double k = 1.0;
    if (f->cover) { double c = f->bw / f->W > f->bh / f->H ? f->bw / f->W : f->bh / f->H; if (c > 0 && c < 1) k = c; }
    else {
        if (f->bw > 0 && f->W * k > f->bw) k = f->bw / f->W;
        if (f->bh > 0 && f->H * k > f->bh) k = f->bh / f->H;
    }
    f->w = (uint32_t)(f->W * k + 0.5); f->h = (uint32_t)(f->H * k + 0.5);
    if (!f->w) f->w = 1;
    if (!f->h) f->h = 1;
    return (uint64_t)f->w * f->h * 4 <= MAX_CANVAS * 2ull;
}
static void sized(GdkPixbufLoader *l, int W, int H, gpointer a) {
    Fit *f = a; f->W = (uint32_t)W; f->H = (uint32_t)H;
    // 0×0: nothing is unpacked. A JPEG comes out smaller right away.
    if (W <= 0 || H <= 0 || f->W > MAX_SIDE || f->H > MAX_SIDE || (!f->jpeg && (uint64_t)W * (uint64_t)H > MAX_PIXELS) || !fit(f)) { f->w = 0; gdk_pixbuf_loader_set_size(l, 0, 0); }
    else gdk_pixbuf_loader_set_size(l, (int)f->w, (int)f->h);
}
static bool still(const uint8_t *p, size_t n, Fit *f, uint8_t **out) {
    GdkPixbufLoader *l = gdk_pixbuf_loader_new(); *out = NULL;
    g_signal_connect(l, "size-prepared", G_CALLBACK(sized), f);
    bool ok = gdk_pixbuf_loader_write(l, p, n, NULL), closed = gdk_pixbuf_loader_close(l, NULL);
    GdkPixbuf *pb = ok && closed && f->w ? gdk_pixbuf_loader_get_pixbuf(l) : NULL;
    if (pb && gdk_pixbuf_get_width(pb) == (int)f->w && gdk_pixbuf_get_height(pb) == (int)f->h && (*out = malloc(4 + (size_t)f->w * f->h * 4))) {
        const uint8_t *s = gdk_pixbuf_read_pixels(pb); int row = gdk_pixbuf_get_rowstride(pb), ch = gdk_pixbuf_get_n_channels(pb); uint8_t *d = *out + 4;
        for (uint32_t y = 0; y < f->h; y++, s += row)
            if (ch == 4) { memcpy(d, s, f->w * 4u); d += f->w * 4u; }
            else for (uint32_t x = 0; x < f->w; x++, d += 4) { memcpy(d, s + x * 3, 3); d[3] = 255; }
    }
    g_object_unref(l);
    return *out != NULL;
}

// A picture, straight RGBA, no bigger than the box. data: a u32 delay (ms) and the first frame's pixels;
// after them, for an animation, the other frames' delays and the file itself (eb_film).
static uint8_t *decode(const uint8_t *p, size_t n, uint32_t box_w, uint32_t box_h, int32_t flags, uint32_t *ow, uint32_t *oh, uint32_t *of, uint32_t *full_w, uint32_t *full_h, size_t *olen) {
    Gif f = { .src = (uint8_t *)p, .len = n }; uint8_t *out = NULL; uint32_t orient = orientation(p, n), w, h; size_t px, more = 0;
    // Quarter turns the reader asked for, on top of the picture's own.
    static const uint8_t turned[] = { 0, 6, 7, 8, 5, 2, 3, 4, 1 };
    for (int i = flags >> 4 & 3; i; i--) orient = turned[orient];
    bool swap = orient >= 5;
    Fit t = { swap ? box_h : box_w, swap ? box_w : box_h, (flags & 4) != 0, n > 2 && !memcmp(p, "\xFF\xD8", 2), 0, 0, 0, 0 };
    f.frames = 1;
    if (is_gif(p, n) || is_webp(p, n)) {
        if (!gif_open(&f)) { if (is_gif(p, n) || WP.ok) goto end; goto plain; }
        if (flags & 1) f.frames = 1;
        t.W = f.W; t.H = f.H;
        // A canvas made to take the memory is refused.
        if (!fit(&t) || ((f.frames > 1 || !f.webp) && (size_t)f.W * f.H * 4 > MAX_CANVAS)) goto end;
        f.w = t.w; f.h = t.h; px = (size_t)t.w * t.h * 4;
        more = f.frames > 1 ? (size_t)(f.frames - 1) * 4 + n : 0;
        out = malloc(4 + px + more);
        if (!out || !gif_step(&f, out + 4)) { free(out); out = NULL; goto end; }
        memset(out, 0, 4);
        if (more) {
            uint8_t *d = malloc((size_t)f.frames * 4);
            if (!d) { free(out); out = NULL; goto end; }
            delays(&f, d); memcpy(out, d, 4); memcpy(out + 4 + px, d + 4, (size_t)(f.frames - 1) * 4); memcpy(out + 4 + px + more - n, p, n);
            free(d);
        }
    } else {
plain:
        if (!still(p, n, &t, &out)) goto end;
        memset(out, 0, 4); px = (size_t)t.w * t.h * 4;
    }
    w = t.w; h = t.h;
    if (orient > 1 && f.frames == 1) {
        uint32_t *s = (uint32_t *)(out + 4), *q = malloc(px);
        if (q) {
            uint32_t nw = swap ? h : w, nh = swap ? w : h;
            for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
                uint32_t X, Y;
                switch (orient) {
                    case 2: X = w - 1 - x; Y = y; break;          case 3: X = w - 1 - x; Y = h - 1 - y; break;
                    case 4: X = x; Y = h - 1 - y; break;          case 5: X = y; Y = x; break;
                    case 6: X = h - 1 - y; Y = x; break;          case 7: X = h - 1 - y; Y = w - 1 - x; break;
                    default: X = y; Y = w - 1 - x; break;
                }
                q[(size_t)Y * nw + X] = s[(size_t)y * w + x];
            }
            memcpy(s, q, px); free(q); w = nw; h = nh;
        }
    }
    *full_w = swap ? t.H : t.W; *full_h = swap ? t.W : t.H;
    *ow = w; *oh = h; *of = f.frames; *olen = 4 + px + more;
end:
    gif_shut(&f);
    return out;
}

// The animations on the UI thread, by their pictures' ids.
static Gif *g_gifs;
static void film_drop(int64_t id) {
    for (Gif **q = &g_gifs; *q; q = &(*q)->next) if ((*q)->id == id) { Gif *f = *q; *q = f->next; gif_shut(f); free(f->src); free(f); return; }
}
// Plays this file as picture id, drawn w×h; no bytes: the picture is let go.
void eb_film(int64_t id, const uint8_t *p, size_t n, uint32_t w, uint32_t h) {
    film_drop(id);
    Gif *f = n ? calloc(1, sizeof(Gif)) : NULL;
    if (!f) return;
    f->id = id; f->len = n; f->w = w; f->h = h; f->src = malloc(n);
    if (!f->src) { free(f); return; }
    memcpy(f->src, p, n); f->next = g_gifs; g_gifs = f;
}
// Frame k of it, from the start again when it lies behind. 0: it can't be read, the one before stays.
int32_t eb_film_frame(int64_t id, uint32_t k, uint8_t *out, size_t n) {
    Gif *f = g_gifs; while (f && f->id != id) f = f->next;
    if (!f || !n || n != (size_t)f->w * f->h * 4) return 0;
    if (!f->open && (!gif_open(f) || (size_t)f->W * f->H * 4 > MAX_CANVAS)) { gif_shut(f); return 0; }
    if (k < f->at) { f->at = 0; if (f->webp) WP.reset(f->webp); else { f->pos = gif_start(f->src); if (f->canvas) memset(f->canvas, 0, (size_t)f->W * f->H * 4); } }
    while (f->at <= k) if (!gif_step(f, f->at == k ? out : NULL)) return 0;
    return 1;
}

// ---------------------------------------------------------------- SVG

// SVG text, by its first bytes: after a byte-order mark and white space a declaration, a comment, a doctype or <svg> itself.
// An error page with a drawing in it is none, nor is a packed .svgz; one over 2 MB is not drawn.
static bool is_svg(const uint8_t *p, size_t n) {
    if (n > (2u << 20)) return false;
    size_t i = n > 3 && !memcmp(p, "\xEF\xBB\xBF", 3) ? 3 : 0;
    while (i < n && (p[i] == ' ' || (p[i] >= 9 && p[i] <= 13))) i++;
    static const char *const heads[] = { "<?xml", "<svg", "<!--", "<!doctype svg" };
    for (int k = 0; k < 4; k++) { size_t m = strlen(heads[k]); if (n - i >= m && !strncasecmp((const char *)p + i, heads[k], m)) return true; }
    return false;
}
static RsvgHandle *svg_open(const uint8_t *p, size_t n) {
    if (n > (2u << 20)) return NULL;
    char *s = dup8(p, n);
    if (!s) return NULL;
    // Pictures inside a drawing are never read, embedded ones either: a small file could unpack into gigabytes.
    for (size_t i = 1; i + 5 < n; i++) if (s[i] == 'i' && !memcmp(s + i, "image", 5) && strchr("<:/", s[i - 1])) s[i] = 'I';
    RsvgHandle *h = rsvg_handle_new_from_data((const guint8 *)s, n, NULL);
    free(s);
    if (h) rsvg_handle_set_dpi(h, 96);
    return h;
}
// The document's own size: its width and height, else its viewBox, else 300×150.
bool eb_svg_size(const uint8_t *svg, size_t n, float *w, float *h) {
    RsvgHandle *r = svg_open(svg, n); gboolean hw, hh, hv; RsvgLength lw, lh; RsvgRectangle v;
    *w = 300; *h = 150;
    if (!r) return false;
    rsvg_handle_get_intrinsic_dimensions(r, &hw, &lw, &hh, &lh, &hv, &v);
    g_object_unref(r);
    if (hw && hh && lw.unit == RSVG_UNIT_PX && lh.unit == RSVG_UNIT_PX && lw.length > 0 && lh.length > 0) { *w = (float)lw.length; *h = (float)lh.length; }
    else if (hv && v.width > 0 && v.height > 0) { *w = (float)v.width; *h = (float)v.height; }
    return true;
}
// A cairo picture's pixels as straight RGBA.
static void take(cairo_surface_t *s, uint32_t w, uint32_t h, uint8_t *out) {
    cairo_surface_flush(s);
    const uint8_t *p = cairo_image_surface_get_data(s); int row = cairo_image_surface_get_stride(s);
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++, out += 4) {
        uint32_t v; memcpy(&v, p + (size_t)y * (size_t)row + x * 4u, 4);
        uint32_t a = v >> 24, r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255;
        if (a && a < 255) { r = (r * 255 + a / 2) / a; g = (g * 255 + a / 2) / a; b = (b * 255 + a / 2) / a; }
        out[0] = (uint8_t)r; out[1] = (uint8_t)g; out[2] = (uint8_t)b; out[3] = (uint8_t)a;
    }
}
// Draws the document fitted into w×h, straight RGBA. False when it isn't an SVG that can be drawn.
bool eb_svg_draw(const uint8_t *svg, size_t n, uint32_t w, uint32_t h, uint8_t *out) {
    if (!w || !h || w > 8192 || h > 8192) return false;
    RsvgHandle *r = svg_open(svg, n);
    if (!r) return false;
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)w, (int)h); cairo_t *c = cairo_create(s);
    RsvgRectangle v = { 0, 0, w, h };
    bool ok = rsvg_handle_render_document(r, c, &v, NULL) && cairo_status(c) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(c);
    if (ok) take(s, w, h, out);
    cairo_surface_destroy(s); g_object_unref(r);
    return ok;
}
int32_t eb_svg(const uint8_t *p, size_t n, uint32_t w, uint32_t h, uint8_t *out, size_t cap) { return cap >= (size_t)w * h * 4 && eb_svg_draw(p, n, w, h, out); }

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

// ---------------------------------------------------------------- the app's pictures

typedef struct Pic { Req *req; char *cache; uint8_t *mem; size_t mem_len; uint32_t box_w, box_h; int32_t flags; } Pic;

// The pictures drawn off the network; the system would take more, with whatever loaders it has.
static bool known_pic(const uint8_t *p, size_t n) { return n > 4 && (!memcmp(p, "\x89PNG", 4) || !memcmp(p, "\xFF\xD8", 2) || is_gif(p, n) || is_webp(p, n) || !memcmp(p, "BM", 2)); }

// A video's length rides in its poster as the JPEG's first comment (media.c). Milliseconds, 0 without one.
static int64_t poster_ms(const Buf *b) {
    static const char tag[] = "ebachat-duration=";
    char t[64] = { 0 };
    if (b->len < 6 || memcmp(b->p, "\xff\xd8\xff\xfe", 4)) return 0;
    size_t n = (size_t)(b->p[4] << 8 | b->p[5]);
    if (n < 2 + sizeof tag || n - 2 >= sizeof t || b->len < 4 + n) return 0;
    memcpy(t, b->p + 6, n - 2);
    double s = strncmp(t, tag, sizeof tag - 1) ? 0 : g_ascii_strtod(t + sizeof tag - 1, NULL);
    return s > 0 && s < 1e9 ? (int64_t)(s * 1000) : 0;
}
static void pic_show(int64_t id, const Pic *j, const Buf *b, int64_t status, int64_t err) {
    uint32_t w = 0, h = 0, n = 1, W = 0, H = 0; size_t len = 0; uint8_t *px = NULL;
    int64_t ms = err ? 0 : poster_ms(b);
    if (ms) eb_push(EB_FRAME, id, ms, 0, 0, NULL, 0);
    if (!err && b->len) {
        if (is_svg(b->p, b->len)) px = draw_svg(b->p, b->len, j->box_w, j->box_h, &w, &h, &W, &H, &len);
        else if (!j->req || !req_url(j->req) || !req_url(j->req)[0] || known_pic(b->p, b->len)) px = decode(b->p, b->len, j->box_w, j->box_h, j->flags, &w, &h, &n, &W, &H, &len);
    }
    if (px) eb_push(EB_PIC, id, ((int64_t)h << 32) | w, n, ((int64_t)H << 32) | W, px, len);
    else eb_push(EB_PIC_FAILED, id, status, err, 0, NULL, 0);
}
// A picture off the network. Mattermost's emoji files drop U+FE0F for some sequences.
static int64_t get_pic(Req *r, Resp *out) {
    for (int go = 0;; go++) {
        http_run(r, out);
        int64_t err = out->err ? out->err : out->status == 200 ? 0 : EPROTO;
        char *url = req_url(r);
        if (!err || go || !strstr(url, "/static/emoji/") || !strstr(url, "-fe0f")) return err;
        for (char *p; (p = strstr(url, "-fe0f"));) memmove(p, p + 5, strlen(p + 5) + 1);
        resp_free(out);
    }
}
static void pic_job(void *a) {
    Pic *j = a; Req *r = j->req; int64_t id = req_id(r), ttl = j->flags >> 8;
    Buf b = { 0 }; bool shown = false, net = req_url(r) && req_url(r)[0];
    if (j->mem) { b = (Buf){ j->mem, j->mem_len, j->mem_len }; j->mem = NULL; pic_show(id, j, &b, 0, 0); shown = true; }
    else if (j->cache && file_get(j->cache, &b)) {
        bool old = file_age(j->cache, !ttl) > ttl && ttl > 0;
        pic_show(id, j, &b, 304, 0);
        shown = !old || !net;
    }
    if (!shown) {
        Resp out = { 0 };
        int64_t err = net ? get_pic(r, &out) : ENOENT;
        bool same = !err && b.len && b.len == out.body.len && !memcmp(b.p, out.body.p, b.len);
        if (!err && out.body.len && j->cache) { if (same) file_age(j->cache, true); else file_put(j->cache, out.body.p, out.body.len); }
        if (!same && (!err || !b.len)) pic_show(id, j, &out.body, out.status, err);
        resp_free(&out);
    }
    free(b.p); free(j->cache); free(j); req_free(r);
}
// A picture made here instead of fetched: kept at cache, then shown as any other. Takes p; NULL: there is none.
void pic_made(int64_t id, const char *cache, uint8_t *p, size_t n) {
    Pic j = { 0 }; Buf b = { p, n, n };
    if (p && cache && cache[0]) file_put(cache, p, n);
    pic_show(id, &j, &b, 0, p ? 0 : ENOENT);
    free(p);
}
static void pic_go(Pic *j, int64_t id) {
    if (j->req && eb_run(1, pic_job, j)) return;
    if (j->req) req_free(j->req);
    free(j->cache); free(j->mem); free(j); eb_push(EB_PIC_FAILED, id, 0, 0, 0, NULL, 0);
}
// The picture at url (kept at cache), or the one already at cache, no bigger than the box. flags 1: only its first frame; 2: an address outside;
// bits 4-5: quarter turns to the right; from bit 8, the hours after which the kept file is shown and then asked for again.
void eb_pic(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *cache, size_t cn, uint32_t box_w, uint32_t box_h, int32_t flags) {
    Pic *j = calloc(1, sizeof(Pic));
    if (!j) return;
    *j = (Pic){ .req = req_new(id, "GET", u, un, hd, hn, 60000), .cache = cn ? dup8(cache, cn) : NULL, .box_w = box_w, .box_h = box_h, .flags = flags };
    if (j->req && (flags & 2)) req_outside(j->req);
    pic_go(j, id);
}
void eb_pic_mem(int64_t id, const uint8_t *p, size_t n, uint32_t box_w, uint32_t box_h, int32_t flags) {
    Pic *j = calloc(1, sizeof(Pic));
    if (!j) return;
    *j = (Pic){ .req = req_new(id, "GET", NULL, 0, NULL, 0, 0), .mem = (uint8_t *)dup8(p, n), .mem_len = n, .box_w = box_w, .box_h = box_h, .flags = flags };
    pic_go(j, id);
}

static void fetch_job(void *a) {
    char *list = a; int failed = 0;
    for (char *p = list; *p && failed < 20;) { // 20 in a row: the server is out of reach, the next run tries again
        char *tab = strchr(p, '\t'), *end = strchr(p, '\n');
        if (!tab || !end || tab > end) break;
        char *path = dup8((uint8_t *)tab + 1, (size_t)(end - tab - 1));
        // Used now, as far as the clean-up is concerned, but not written anew at every start.
        if (path && !access(path, F_OK)) { if (file_age(path, false) > 20 * 24) file_age(path, true); }
        else if (path) {
            Req *r = req_new(0, "GET", (uint8_t *)p, (size_t)(tab - p), NULL, 0, 30000); Resp out = { 0 };
            if (r && !get_pic(r, &out) && out.body.len) { file_put(path, out.body.p, out.body.len); failed = 0; } else failed++;
            resp_free(&out);
            if (r) req_free(r);
            usleep(20000);
        }
        free(path); p = end + 1;
    }
    free(list);
}
// Pictures for later, one at a time: lines of an address, a tab and the file it goes to, which is left alone when it is there.
void eb_fetch_files(const uint8_t *list, size_t n) { char *l = dup8(list, n); if (l && !eb_run(1, fetch_job, l)) free(l); }

// ---------------------------------------------------------------- PNG

static bool png_make(const uint8_t *rgba, uint32_t w, uint32_t h, Buf *png) {
    GdkPixbuf *b = gdk_pixbuf_new_from_data(rgba, GDK_COLORSPACE_RGB, TRUE, 8, (int)w, (int)h, (int)w * 4, NULL, NULL); gchar *p = NULL; gsize n = 0;
    if (b && gdk_pixbuf_save_to_buffer(b, &p, &n, "png", NULL, NULL)) buf_add(png, p, n);
    g_free(p);
    if (b) g_object_unref(b);
    return png->len > 0;
}
bool pic_to_png(const uint8_t *p, size_t n, Buf *png) {
    uint32_t w, h, k, W, H; size_t len; uint8_t *px = decode(p, n, 0, 0, 1, &w, &h, &k, &W, &H, &len);
    bool ok = px && png_make(px + 4, w, h, png);
    free(px);
    return ok;
}
// Straight RGBA as a PNG file. 1 when written.
int32_t eb_png_write(const uint8_t *path, size_t pn, const uint8_t *rgba, size_t n, uint32_t w, uint32_t h) {
    Buf png = { 0 }; char *to = dup8(path, pn);
    bool ok = to && w && h && w <= 32767 && h <= 32767 && n >= (size_t)w * h * 4 && png_make(rgba, w, h, &png) && file_put(to, png.p, png.len);
    free(to); free(png.p);
    return ok;
}

// The app's picture for the tray: ARGB in bytes, with the red dot of unread messages if asked.
uint8_t *icon_argb(const Buf *png, int side, bool dot) {
    GInputStream *in = g_memory_input_stream_new_from_data(png->p, (gssize)png->len, NULL); GdkPixbuf *b = gdk_pixbuf_new_from_stream_at_scale(in, side, side, FALSE, NULL, NULL); g_object_unref(in);
    uint8_t *out = b ? malloc((size_t)side * (size_t)side * 4) : NULL;
    if (out) {
        const uint8_t *s = gdk_pixbuf_read_pixels(b); int row = gdk_pixbuf_get_rowstride(b), ch = gdk_pixbuf_get_n_channels(b);
        float u = (float)side / 1024.0f, r = 210 * u, cut = r + 44 * u;
        for (int y = 0; y < side; y++) for (int x = 0; x < side; x++) {
            const uint8_t *q = s + y * row + x * ch; uint8_t *o = out + ((size_t)y * (size_t)side + (size_t)x) * 4;
            float d = hypotf((float)x + 0.5f - 814 * u, (float)y + 0.5f - 210 * u), da = ch == 4 ? q[3] / 255.0f : 1, a = 0;
            if (dot) { float c = d - cut + 0.5f; da *= c < 0 ? 0 : c > 1 ? 1 : c; a = r - d + 0.5f; a = a < 0 ? 0 : a > 1 ? 1 : a; }
            float oa = a + da * (1 - a); static const float red[] = { 224, 30, 90 };
            o[0] = (uint8_t)lroundf(oa * 255);
            for (int i = 0; i < 3; i++) o[1 + i] = oa <= 0 ? 0 : (uint8_t)lroundf((red[i] * a + (float)q[i] * da * (1 - a)) / oa);
        }
    }
    if (b) g_object_unref(b);
    return out;
}

// ---------------------------------------------------------------- emoji by the system's font

// Where the ink of an emoji lies: the picture takes the middle of its place in the text, whatever font is here.
int32_t eb_emoji_box(uint32_t cp, float em, float *out, size_t n) { (void)cp; (void)em; (void)out; (void)n; return 0; }

// An emoji as the system's font colours it, from the left edge of w×h with its baseline at `base`; `ink` (0xRRGGBB) for what has no colours.
int32_t eb_emoji_draw(const uint8_t *s, size_t n, float em, uint32_t w, uint32_t h, float base, uint32_t ink, uint8_t *out, size_t size) {
    static struct {
        void *(*layout)(cairo_t *); void (*text)(void *, const char *, int); void *(*desc)(const char *); void (*abs_size)(void *, double); void (*set_desc)(void *, const void *);
        void (*free_desc)(void *); int (*baseline)(void *); void (*pixel_size)(void *, int *, int *); void (*show)(cairo_t *, void *); bool tried, ok;
    } P; // librsvg brings Pango along
    if (!P.tried) {
        void *l = dlopen("libpangocairo-1.0.so.0", RTLD_NOW); // the others are what it needs itself
        const struct { const char *name; void *to; } f[] = {
            { "pango_cairo_create_layout", &P.layout }, { "pango_layout_set_text", &P.text }, { "pango_font_description_from_string", &P.desc }, { "pango_font_description_set_absolute_size", &P.abs_size },
            { "pango_layout_set_font_description", &P.set_desc }, { "pango_font_description_free", &P.free_desc }, { "pango_layout_get_baseline", &P.baseline }, { "pango_layout_get_pixel_size", &P.pixel_size }, { "pango_cairo_show_layout", &P.show },
        };
        P.tried = true; P.ok = l != NULL;
        for (size_t i = 0; l && i < sizeof f / sizeof *f; i++) { void *p = dlsym(l, f[i].name); P.ok = P.ok && p; memcpy(f[i].to, &p, sizeof p); }
    }
    if (!P.ok || !n || !w || !h || w > 1024 || h > 1024 || size < (size_t)w * h * 4) return 0;
    cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)w, (int)h); cairo_t *c = cairo_create(sf);
    void *l = P.layout(c), *d = P.desc("emoji"); int tw = 0, th = 0;
    P.abs_size(d, em * 1024.0); P.set_desc(l, d); P.free_desc(d);
    P.text(l, (const char *)s, (int)(n < 192 ? n : 192));
    P.pixel_size(l, &tw, &th);
    double up = P.baseline(l) / 1024.0, k = tw > (int)w ? (double)w / tw : 1; // the text had a narrower place for it: a font without this emoji measured it
    cairo_set_source_rgb(c, (ink >> 16 & 255) / 255.0, (ink >> 8 & 255) / 255.0, (ink & 255) / 255.0);
    cairo_translate(c, 0, base); cairo_scale(c, k, k); cairo_translate(c, 0, -up);
    P.show(c, l);
    g_object_unref(l);
    bool ok = cairo_status(c) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(c);
    if (ok) take(sf, w, h, out);
    cairo_surface_destroy(sf);
    return ok;
}
