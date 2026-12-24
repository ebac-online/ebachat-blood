// What ../unix/pics.c and pdf.c leave to the system, through Pics.java: pictures of every format the phone reads, moving WebP,
// SVG, emoji, PDF, a video's poster.
#include "eb.h"
#include <android/bitmap.h>

#define CALL(ret, name, sig, ...) ({ static jmethodID m; if (!m) m = (*e)->GetStaticMethodID(e, j_pics, name, sig); (*e)->CallStatic##ret##Method(e, j_pics, m, __VA_ARGS__); })
static JNIEnv *enter(void) { JNIEnv *e = ui_android_env(); if ((*e)->PushLocalFrame(e, 16)) { j_threw(e); return NULL; } return e; }
static void done(JNIEnv *e) { j_threw(e); (*e)->PopLocalFrame(e, NULL); }

// The bitmap's pixels as RGBA; a premultiplied one's made straight. False when it isn't w×h.
static bool pixels(JNIEnv *e, jobject bmp, uint32_t w, uint32_t h, bool mixed, uint8_t *out) {
    AndroidBitmapInfo i; void *p = NULL;
    if (j_threw(e) || !bmp || AndroidBitmap_getInfo(e, bmp, &i) || i.width != w || i.height != h || i.format != ANDROID_BITMAP_FORMAT_RGBA_8888 || AndroidBitmap_lockPixels(e, bmp, &p)) return false;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *s = (const uint8_t *)p + (size_t)y * i.stride;
        if (!mixed) { memcpy(out, s, w * 4u); out += w * 4u; continue; }
        for (uint32_t x = 0; x < w; x++, s += 4, out += 4) {
            uint32_t a = s[3];
            for (int k = 0; k < 3; k++) out[k] = a && a < 255 ? (uint8_t)((s[k] * 255u + a / 2) / a) : s[k];
            out[3] = (uint8_t)a;
        }
    }
    AndroidBitmap_unlockPixels(e, bmp);
    CALL(Void, "drop", "(Landroid/graphics/Bitmap;)V", bmp);
    return true;
}

// ---------------------------------------------------------------- still pictures

// Straight RGBA made smaller or bigger: each new row, then each new column, of the old ones it covers, the nearest ones counting most.
static bool line(uint32_t from, uint32_t to, uint32_t **at, float **part, uint32_t *most) {
    double k = (double)from / to, r = k > 1 ? k : 1; uint32_t n = (uint32_t)(r * 2) + 2;
    *at = malloc(to * sizeof(uint32_t)); *part = calloc((size_t)to * n, sizeof(float)); *most = n;
    if (!*at || !*part) return false;
    for (uint32_t i = 0; i < to; i++) {
        double mid = (i + 0.5) * k - 0.5, sum = 0; int64_t a = (int64_t)(mid - r) - 1; float *p = *part + (size_t)i * n;
        while ((double)a <= mid - r) a++;
        if (a < 0) a = 0;
        if (a > (int64_t)from - 1) a = (int64_t)from - 1;
        (*at)[i] = (uint32_t)a;
        for (uint32_t j = 0; j < n && a + j < from; j++) { double d = (double)(a + j) - mid; d = 1 - (d < 0 ? -d : d) / r; if (d > 0) { p[j] = (float)d; sum += d; } }
        if (sum <= 0) { p[0] = 1; sum = 1; }
        for (uint32_t j = 0; j < n; j++) p[j] = (float)(p[j] / sum);
    }
    return true;
}
bool resize(const uint8_t *src, uint32_t W, uint32_t H, uint8_t *dst, uint32_t w, uint32_t h) {
    if (w == W && h == H) { memcpy(dst, src, (size_t)w * h * 4); return true; }
    uint32_t *ax = NULL, *ay = NULL, nx = 0, ny = 0; float *px = NULL, *py = NULL, *sum = malloc((size_t)W * 4 * sizeof(float));
    bool ok = line(W, w, &ax, &px, &nx) && line(H, h, &ay, &py, &ny) && sum;
    for (uint32_t y = 0; ok && y < h; y++) {
        memset(sum, 0, (size_t)W * 4 * sizeof(float));
        for (uint32_t j = 0; j < ny; j++) {
            float k = py[(size_t)y * ny + j]; const uint8_t *s = src + (size_t)(ay[y] + j) * W * 4;
            if (k > 0) for (uint32_t x = 0; x < W; x++, s += 4) { float a = k * s[3]; sum[x * 4] += a * s[0]; sum[x * 4 + 1] += a * s[1]; sum[x * 4 + 2] += a * s[2]; sum[x * 4 + 3] += a; }
        }
        for (uint32_t x = 0; x < w; x++, dst += 4) {
            float v[4] = { 0 }; const float *s = sum + (size_t)ax[x] * 4, *k = px + (size_t)x * nx;
            for (uint32_t j = 0; j < nx && ax[x] + j < W; j++, s += 4) for (int c = 0; c < 4; c++) v[c] += k[j] * s[c];
            for (int c = 0; c < 3; c++) { float q = v[3] > 0 ? v[c] / v[3] + 0.5f : 0; dst[c] = q > 255 ? 255 : (uint8_t)q; }
            dst[3] = v[3] > 254.5f ? 255 : (uint8_t)(v[3] + 0.5f);
        }
    }
    free(ax); free(ay); free(px); free(py); free(sum);
    return ok;
}
// `less` times smaller right out of the file; w×h is what came.
static uint8_t *open_at(const uint8_t *p, size_t n, uint32_t less, uint32_t *w, uint32_t *h, size_t before) {
    JNIEnv *e = enter(); uint8_t *out = NULL; AndroidBitmapInfo i;
    if (!e) return NULL;
    jobject b = CALL(Object, "open", "([BI)Landroid/graphics/Bitmap;", j_bytes(e, p, n), (jint)less);
    if (!j_threw(e) && b && !AndroidBitmap_getInfo(e, b, &i) && (out = malloc(before + (size_t)i.width * i.height * 4))) { *w = i.width; *h = i.height; if (!pixels(e, b, *w, *h, false, out + before)) { free(out); out = NULL; } }
    done(e);
    return out;
}
bool still(const uint8_t *p, size_t n, Fit *f, uint8_t **out) {
    JNIEnv *e = enter(); *out = NULL;
    if (!e) return false;
    uint64_t size = (uint64_t)CALL(Long, "size", "([B)J", j_bytes(e, p, n));
    if (j_threw(e)) size = 0;
    done(e);
    f->W = (uint32_t)size; f->H = (uint32_t)(size >> 32);
    if (!f->W || !f->H || f->W > MAX_SIDE || f->H > MAX_SIDE || (!f->jpeg && (uint64_t)f->W * f->H > MAX_PIXELS) || !fit(f)) return false;
    uint32_t less = 1, w = 0, h = 0;
    while (f->W / (less * 2) >= f->w && f->H / (less * 2) >= f->h) less *= 2;
    uint8_t *px = open_at(p, n, less, &w, &h, 4);
    if (px && w == f->w && h == f->h) *out = px;
    else if (px) { if ((*out = malloc(4 + (size_t)f->w * f->h * 4)) && !resize(px + 4, w, h, *out + 4, f->w, f->h)) { free(*out); *out = NULL; } free(px); }
    return *out != NULL;
}
bool png_make(const uint8_t *rgba, uint32_t w, uint32_t h, Buf *png) {
    JNIEnv *e = enter();
    if (!e) return false;
    jbyteArray a = CALL(Object, "pack", "(Ljava/nio/ByteBuffer;IIZ)[B", (*e)->NewDirectByteBuffer(e, (void *)(uintptr_t)rgba, (jlong)w * h * 4), (jint)w, (jint)h, (jboolean)false);
    bool ok = !j_threw(e) && j_take(e, a, png);
    done(e);
    return ok && png->len;
}

// ---------------------------------------------------------------- WebP: the system opens one picture at a time, so a moving one is taken apart here

typedef struct { const uint8_t *p; size_t n; uint32_t x, y, ms; bool mix, clear; } Part1;
struct Webp { uint32_t W, H, n, at; uint8_t *px; Part1 *f; };
static uint32_t le(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | p[n]; return v; }
bool webp_there(void) { return true; }
Webp *webp_open(const uint8_t *p, size_t n, uint32_t *W, uint32_t *H, uint32_t *frames) {
    if (n < 30 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WEBP", 4)) return NULL;
    Webp *w = calloc(1, sizeof(Webp)); uint32_t room = 0;
    if (!w) return NULL;
    for (size_t at = 12; !memcmp(p + 12, "VP8X", 4) && (p[20] & 2) && at + 8 <= n;) {
        size_t len = le(p + at + 4, 4); const uint8_t *q = p + at + 8;
        if (len > n - at - 8) break;
        if (!memcmp(p + at, "VP8X", 4) && len >= 10) { w->W = le(q + 4, 3) + 1; w->H = le(q + 7, 3) + 1; }
        else if (!memcmp(p + at, "ANMF", 4) && len > 24) {
            if (w->n == room) { Part1 *f = realloc(w->f, (room = room ? room * 2 : 16) * sizeof(Part1)); if (!f) break; w->f = f; }
            w->f[w->n++] = (Part1){ q + 16, len - 16, le(q, 3) * 2, le(q + 3, 3) * 2, le(q + 12, 3), !(q[15] & 2), q[15] & 1 };
        }
        at += 8 + len + (len & 1);
    }
    if (!w->n) { // it stands still
        JNIEnv *e = enter(); uint64_t s = 0;
        if (e) { s = (uint64_t)CALL(Long, "size", "([B)J", j_bytes(e, p, n)); if (j_threw(e)) s = 0; done(e); }
        w->W = (uint32_t)s; w->H = (uint32_t)(s >> 32);
        if ((w->f = calloc(1, sizeof(Part1)))) { w->f[0] = (Part1){ p, n, 0, 0, 0, false, false }; w->n = 1; }
    }
    if (!w->n || !w->W || !w->H || w->W > MAX_SIDE || w->H > MAX_SIDE) { webp_close(w); return NULL; }
    *W = w->W; *H = w->H; *frames = w->n;
    return w;
}
uint32_t webp_delay(Webp *w, uint32_t frame) { return frame < w->n ? w->f[frame].ms : 0; }
static uint8_t *part_open(Part1 *f, uint32_t *w, uint32_t *h) {
    if (!memcmp(f->p, "RIFF", 4)) return open_at(f->p, f->n, 1, w, h, 0);
    // A file of its own around it: with the flag for see-through parts when it has them.
    Buf b = { 0 }; uint8_t head[30] = "RIFF....WEBPVP8X\x0a\0\0\0"; uint32_t size = (uint32_t)f->n + 22;
    const uint8_t *box = f->p - 16 + 6; // its width and height, each less one
    head[20] = memcmp(f->p, "VP8 ", 4) ? 0x10 : 0;
    memcpy(head + 4, &size, 4); memcpy(head + 24, box, 6);
    buf_add(&b, head, sizeof head); buf_add(&b, f->p, f->n);
    uint8_t *px = open_at(b.p, b.len, 1, w, h, 0);
    free(b.p);
    return px;
}
bool webp_next(Webp *w, uint8_t **px) {
    if (w->at >= w->n || (!w->px && !(w->px = calloc((size_t)w->W * w->H, 4)))) return false;
    Part1 *f = &w->f[w->at], *was = w->at ? f - 1 : NULL; uint32_t fw = 0, fh = 0;
    if (!w->at) memset(w->px, 0, (size_t)w->W * w->H * 4);
    if (was && was->clear) { const uint8_t *box = was->p - 10; uint32_t bw = le(box, 3) + 1, bh = le(box + 3, 3) + 1; for (uint32_t y = was->y; y < w->H && y < was->y + bh; y++) if (was->x < w->W) memset(w->px + ((size_t)y * w->W + was->x) * 4, 0, (size_t)(bw < w->W - was->x ? bw : w->W - was->x) * 4); }
    uint8_t *s = part_open(f, &fw, &fh);
    if (!s) return false;
    for (uint32_t y = 0; y < fh && f->y + y < w->H; y++) for (uint32_t x = 0; x < fw && f->x + x < w->W; x++) {
        const uint8_t *q = s + ((size_t)y * fw + x) * 4; uint8_t *d = w->px + ((size_t)(f->y + y) * w->W + f->x + x) * 4; uint32_t a = q[3], b = f->mix ? d[3] * (255 - a) / 255 : 0, all = a + b;
        for (int k = 0; k < 3; k++) d[k] = all ? (uint8_t)((q[k] * a + d[k] * b) / all) : 0;
        d[3] = (uint8_t)all;
    }
    free(s);
    w->at++; *px = w->px;
    return true;
}
void webp_rewind(Webp *w) { w->at = 0; }
void webp_close(Webp *w) { free(w->px); free(w->f); free(w); }

// ---------------------------------------------------------------- SVG, emoji

bool eb_svg_size(const uint8_t *svg, size_t n, float *w, float *h) {
    JNIEnv *e = enter(); float v[2] = { 300, 150 }; bool ok = false;
    if (e) { jfloatArray a = CALL(Object, "svgSize", "([B)[F", j_bytes(e, svg, n)); if (!j_threw(e) && a) { (*e)->GetFloatArrayRegion(e, a, 0, 2, v); ok = true; } done(e); }
    *w = v[0]; *h = v[1];
    return ok;
}
bool eb_svg_draw(const uint8_t *svg, size_t n, uint32_t w, uint32_t h, uint8_t *out) {
    JNIEnv *e = w && h && w <= 8192 && h <= 8192 ? enter() : NULL;
    if (!e) return false;
    bool ok = pixels(e, CALL(Object, "svg", "([BII)Landroid/graphics/Bitmap;", j_bytes(e, svg, n), (jint)w, (jint)h), w, h, true, out);
    done(e);
    return ok;
}
int32_t eb_emoji_box(uint32_t cp, float em, float *out, size_t n) { (void)cp; (void)em; (void)out; (void)n; return 0; } // the middle of its place in the text does
int32_t eb_emoji_draw(const uint8_t *s, size_t n, float em, uint32_t w, uint32_t h, float base, uint32_t ink, uint8_t *out, size_t size) {
    JNIEnv *e = n && w && h && w <= 1024 && h <= 1024 && size >= (size_t)w * h * 4 ? enter() : NULL;
    if (!e) return 0;
    bool ok = pixels(e, CALL(Object, "emoji", "([BFIIFI)Landroid/graphics/Bitmap;", j_bytes(e, s, n), (jfloat)em, (jint)w, (jint)h, (jfloat)base, (jint)(ink & 0xFFFFFF)), w, h, true, out);
    done(e);
    return ok;
}

// ---------------------------------------------------------------- PDF

bool doc_there(void) { return true; }
void *doc_open(const char *path, int *pages) {
    JNIEnv *e = enter(); void *d = NULL;
    if (!e) return NULL;
    jobject o = CALL(Object, "pdf", "([B)Landroid/graphics/pdf/PdfRenderer;", j_bytes(e, path, strlen(path)));
    if (!j_threw(e) && o) { *pages = CALL(Int, "pdfPages", "(Landroid/graphics/pdf/PdfRenderer;)I", o); d = (*e)->NewGlobalRef(e, o); }
    done(e);
    return d;
}
bool doc_size(void *doc, int page, float wh[2]) {
    JNIEnv *e = enter(); bool ok = false;
    if (!e) return false;
    jfloatArray a = CALL(Object, "pdfSize", "(Landroid/graphics/pdf/PdfRenderer;I)[F", (jobject)doc, (jint)page);
    if (!j_threw(e) && a) { (*e)->GetFloatArrayRegion(e, a, 0, 2, wh); ok = true; }
    done(e);
    return ok;
}
bool doc_draw(void *doc, int page, int w, int h, uint8_t *rgba) {
    JNIEnv *e = enter();
    if (!e) return false;
    bool ok = pixels(e, CALL(Object, "pdfPage", "(Landroid/graphics/pdf/PdfRenderer;III)Landroid/graphics/Bitmap;", (jobject)doc, (jint)page, (jint)w, (jint)h), (uint32_t)w, (uint32_t)h, false, rgba);
    done(e);
    return ok;
}
void doc_close(void *doc) { JNIEnv *e = enter(); if (e) { CALL(Void, "pdfClose", "(Landroid/graphics/pdf/PdfRenderer;)V", (jobject)doc); done(e); (*e)->DeleteGlobalRef(e, doc); } }

// ---------------------------------------------------------------- a video's poster

typedef struct { int64_t id; char *url, *headers, *cache; uint32_t w, h; } Poster;
static void poster_free(Poster *p) { free(p->url); free(p->headers); free(p->cache); free(p); }
static void poster_job(void *a) {
    Poster *p = a; Buf j = { 0 }, out = { 0 }; JNIEnv *e = enter(); jlong ms = 0;
    if (e) {
        jlongArray t = (*e)->NewLongArray(e, 1);
        jbyteArray b = CALL(Object, "poster", "([B[BII[J)[B", j_bytes(e, p->url, strlen(p->url)), j_bytes(e, p->headers, strlen(p->headers)), (jint)p->w, (jint)p->h, t);
        if (!j_threw(e) && j_take(e, b, &j)) (*e)->GetLongArrayRegion(e, t, 0, 1, &ms);
        done(e);
    }
    if (j.len > 4) { // its length goes before everything else, as a comment
        char note[64]; size_t m = ms > 0 ? (size_t)snprintf(note, sizeof note, "\xff\xfe..ebachat-duration=%lld.%03lld", (long long)ms / 1000, (long long)ms % 1000) : 0;
        if (m) { note[2] = 0; note[3] = (char)(m - 2); }
        buf_add(&out, j.p, 2); buf_add(&out, note, m); buf_add(&out, j.p + 2, j.len - 2);
    }
    free(j.p);
    pic_made(p->id, p->cache, out.p, out.len);
    poster_free(p);
}
void eb_poster(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *cache, size_t cn, uint32_t w, uint32_t h) {
    Poster *p = calloc(1, sizeof(Poster));
    if (!p) return;
    *p = (Poster){ id, dup8(u, un), dup8(hd, hn), dup8(cache, cn), w ? w : 1, h ? h : 1 };
    if (!p->url || !p->headers || !p->cache || !eb_run(1, poster_job, p)) { poster_free(p); eb_push(EB_PIC_FAILED, id, 0, 0, 0, NULL, 0); }
}
