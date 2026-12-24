// What ../unix/pics.c leaves to the system: the usual formats through gdk-pixbuf, SVG through librsvg, WebP through libwebp,
// emoji through Pango.
#include "eb.h"
#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <webp/demux.h>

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
struct Webp { WebPAnimDecoder *d; };
bool webp_there(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, webp_load); return WP.ok; }
Webp *webp_open(const uint8_t *p, size_t n, uint32_t *W, uint32_t *H, uint32_t *frames) {
    WebPAnimDecoderOptions o; WebPAnimInfo i; WebPData d = { p, n };
    if (!webp_there() || !WP.options(&o, WEBP_DEMUX_ABI_VERSION)) return NULL;
    o.color_mode = MODE_RGBA; o.use_threads = 0;
    Webp *w = malloc(sizeof(Webp));
    if (w && (w->d = WP.make(&d, &o, WEBP_DEMUX_ABI_VERSION)) && WP.info(w->d, &i)) { *W = i.canvas_width; *H = i.canvas_height; *frames = i.frame_count; return w; }
    if (w) webp_close(w);
    return NULL;
}
uint32_t webp_delay(Webp *w, uint32_t frame) {
    WebPIterator it; uint32_t d = 0; memset(&it, 0, sizeof it);
    if (WP.frame(WP.demuxer(w->d), (int)frame + 1, &it)) { d = it.duration < 0 ? 0 : (uint32_t)it.duration; WP.frame_drop(&it); }
    return d;
}
bool webp_next(Webp *w, uint8_t **px) { int t; return WP.next(w->d, px, &t); }
void webp_rewind(Webp *w) { WP.reset(w->d); }
void webp_close(Webp *w) { if (w->d) WP.drop(w->d); free(w); }

// ---------------------------------------------------------------- still pictures

// Straight RGBA made smaller.
bool resize(const uint8_t *src, uint32_t W, uint32_t H, uint8_t *dst, uint32_t w, uint32_t h) {
    if (w == W && h == H) { memcpy(dst, src, (size_t)w * h * 4); return true; }
    GdkPixbuf *a = gdk_pixbuf_new_from_data(src, GDK_COLORSPACE_RGB, TRUE, 8, (int)W, (int)H, (int)W * 4, NULL, NULL), *b = gdk_pixbuf_new_from_data(dst, GDK_COLORSPACE_RGB, TRUE, 8, (int)w, (int)h, (int)w * 4, NULL, NULL);
    if (a && b) gdk_pixbuf_scale(a, b, 0, 0, (int)w, (int)h, 0, 0, (double)w / W, (double)h / H, GDK_INTERP_BILINEAR);
    if (a) g_object_unref(a);
    if (b) g_object_unref(b);
    return a && b;
}
static void sized(GdkPixbufLoader *l, int W, int H, gpointer a) {
    Fit *f = a; f->W = (uint32_t)W; f->H = (uint32_t)H;
    // 0×0: nothing is unpacked. A JPEG comes out smaller right away.
    if (W <= 0 || H <= 0 || f->W > MAX_SIDE || f->H > MAX_SIDE || (!f->jpeg && (uint64_t)W * (uint64_t)H > MAX_PIXELS) || !fit(f)) { f->w = 0; gdk_pixbuf_loader_set_size(l, 0, 0); }
    else gdk_pixbuf_loader_set_size(l, (int)f->w, (int)f->h);
}
bool still(const uint8_t *p, size_t n, Fit *f, uint8_t **out) {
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

bool png_make(const uint8_t *rgba, uint32_t w, uint32_t h, Buf *png) {
    GdkPixbuf *b = gdk_pixbuf_new_from_data(rgba, GDK_COLORSPACE_RGB, TRUE, 8, (int)w, (int)h, (int)w * 4, NULL, NULL); gchar *p = NULL; gsize n = 0;
    if (b && gdk_pixbuf_save_to_buffer(b, &p, &n, "png", NULL, NULL)) buf_add(png, p, n);
    g_free(p);
    if (b) g_object_unref(b);
    return png->len > 0;
}
bool jpeg_make(uint8_t *px, int w, int h, Buf *jpeg) {
    for (size_t i = 0, n = (size_t)w * (size_t)h; i < n; i++) memmove(px + i * 3, px + i * 4, 3);
    GdkPixbuf *b = gdk_pixbuf_new_from_data(px, GDK_COLORSPACE_RGB, FALSE, 8, w, h, w * 3, NULL, NULL); gchar *p = NULL; gsize n = 0;
    if (b && gdk_pixbuf_save_to_buffer(b, &p, &n, "jpeg", NULL, "quality", "80", NULL)) buf_add(jpeg, p, n);
    g_free(p);
    if (b) g_object_unref(b);
    return jpeg->len > 0;
}

// ---------------------------------------------------------------- SVG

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

// ---------------------------------------------------------------- the icon, emoji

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
