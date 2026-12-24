// Text on Android: the system measures and draws it (Text.java: Paint and Canvas), so that any script and any letter a font lacks
// come out as in every other app; here a line is cut into clusters, each is measured and drawn once, and what was drawn is kept in
// one R8 atlas in four quarter-pixel bins. A cluster is a letter with its marks, in the scripts whose letters join, a word: no
// kerning and no ligatures otherwise, as on the other systems. Positions and sizes count as in ../linux/text_linux.c.
#include <android/bitmap.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "ui_android.h"
#include "../ui_clips.h"

#define CLUSTER_CAP 32768u // powers of two
#define SHAPED_CAP  8192u
#define GLYPH_W     1024u  // Text.java's sheet
#define GLYPH_H     256u

typedef struct { uint16_t x, y, w, h; int16_t bx, by; bool there; } Glyph;
typedef struct { uint64_t hash; uint8_t *s; uint32_t len; uint16_t slot, em; float adv; Glyph g[4]; bool blank; } Cluster;
typedef struct { uint32_t c, at; float adv; } Letter; // c: 1 + index of the cluster, 0 a blank
typedef struct { uint64_t hash; uint32_t face, em, len, n; float wide; uint8_t *text; Letter *letters; } Shaped;
typedef struct { bool there, mono; float asc, desc, line, cap; } Slot; // of one em

struct UiText {
    float    scale;
    Slot     slots[UI_FACE_SLOTS];
    Cluster  clusters[CLUSTER_CAP];
    uint32_t cluster_n;
    Shaped   shaped[SHAPED_CAP];
    uint8_t *atlas;
    uint32_t x, y, row; // the shelf being filled
    uint32_t dirty0, dirty1;
    bool     full; // something found no room: start over
    Letter  *run;
    uint32_t run_cap;
    jobject  sheet;
    jmethodID face, advance, draw;
};

static uint64_t hash_of(uint64_t h, const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ s[i]) * 1099511628211ull;
    return h ^ (h >> 29);
}
static uint32_t scalar(const uint8_t *s, uint32_t len, uint32_t i, uint32_t *n) {
    uint8_t c = s[i];
    uint32_t w = c < 0x80 ? 1 : c < 0xC0 ? 0 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : c < 0xF8 ? 4 : 0;
    if (w == 0 || i + w > len) { *n = 1; return 0xFFFD; }
    uint32_t v = w == 1 ? c : c & (0x7Fu >> w);
    for (uint32_t k = 1; k < w; k++) {
        if ((s[i + k] & 0xC0) != 0x80) { *n = 1; return 0xFFFD; }
        v = v << 6 | (s[i + k] & 0x3F);
    }
    *n = w;
    return v;
}

static jstring java_text(JNIEnv *e, const uint8_t *s, uint32_t len) {
    jchar small[256], *u = len < 256 ? small : malloc(len * sizeof *u);
    jsize n = 0;
    if (!u) return NULL;
    for (uint32_t i = 0, w; i < len; i += w) {
        uint32_t cp = scalar(s, len, i, &w);
        if (cp >= 0x10000 && cp <= 0x10FFFF) { u[n++] = (jchar)(0xD7C0 + (cp >> 10)); u[n++] = (jchar)(0xDC00 | (cp & 0x3FF)); }
        else u[n++] = cp > 0xFFFF || (cp & 0xF800) == 0xD800 ? 0xFFFD : (jchar)cp;
    }
    jstring r = (*e)->NewString(e, u, n);
    if (u != small) free(u);
    return r;
}
static bool threw(JNIEnv *e) { if (!(*e)->ExceptionCheck(e)) return false; (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); return true; }

static void forget_shapes(UiText *t) {
    for (uint32_t i = 0; i < SHAPED_CAP; i++) { free(t->shaped[i].text); free(t->shaped[i].letters); }
    memset(t->shaped, 0, sizeof t->shaped);
}
static void forget_clusters(UiText *t) {
    forget_shapes(t);
    for (uint32_t i = 0; i < CLUSTER_CAP; i++) free(t->clusters[i].s);
    memset(t->clusters, 0, sizeof t->clusters);
    t->cluster_n = 0;
    t->full = true; // what they drew takes room in the atlas for nothing
}
static void forget_glyphs(UiText *t) {
    for (uint32_t i = 0; i < CLUSTER_CAP; i++) memset(t->clusters[i].g, 0, sizeof t->clusters[i].g);
    t->x = t->y = 1; t->row = 0;
    t->full = false;
}

// file: in the app's assets, NULL for the system's monospace; other: for the letters it lacks. Fills the slot's measures.
static bool set_face(UiText *t, uint32_t slot, const char *file, const char *other, bool bold, bool slant) {
    JNIEnv *e = ui_android_env();
    jstring f = file ? (*e)->NewStringUTF(e, file) : NULL, o = other ? (*e)->NewStringUTF(e, other) : NULL;
    jfloatArray a = (*e)->CallStaticObjectMethod(e, ui_android_text, t->face, (jint)slot, f, o, (jboolean)bold, (jboolean)slant);
    bool ok = !threw(e) && a;
    if (ok) {
        float m[4];
        (*e)->GetFloatArrayRegion(e, a, 0, 4, m);
        t->slots[slot] = (Slot){ true, !file, m[0], m[1], fmaxf(m[2], m[0] + m[1]), m[3] };
    }
    if (a) (*e)->DeleteLocalRef(e, a);
    if (f) (*e)->DeleteLocalRef(e, f);
    if (o) (*e)->DeleteLocalRef(e, o);
    return ok;
}

UiText *ui_text_create(float scale) {
    UiText *t = calloc(1, sizeof *t);
    JNIEnv *e = ui_android_env();
    if (!t || !(t->atlas = calloc((size_t)UI_ATLAS_DIM * UI_ATLAS_DIM, 1))) { free(t); return NULL; }
    t->scale = scale;
    t->face = (*e)->GetStaticMethodID(e, ui_android_text, "face", "(ILjava/lang/String;Ljava/lang/String;ZZ)[F");
    t->advance = (*e)->GetStaticMethodID(e, ui_android_text, "advance", "(IFLjava/lang/String;)F");
    t->draw = (*e)->GetStaticMethodID(e, ui_android_text, "draw", "(IFLjava/lang/String;F)J");
    jfieldID sheet = (*e)->GetStaticFieldID(e, ui_android_text, "sheet", "Landroid/graphics/Bitmap;");
    if (threw(e)) { free(t->atlas); free(t); return NULL; }
    t->sheet = (*e)->NewGlobalRef(e, (*e)->GetStaticObjectField(e, ui_android_text, sheet));
    set_face(t, 0, "fonts/OpenSans-Regular.ttf", NULL, false, false);
    set_face(t, UI_FACE_MONO, NULL, NULL, false, false);
    forget_glyphs(t);
    t->dirty0 = 0; t->dirty1 = UI_ATLAS_DIM;
    return t;
}
void ui_text_set_scale(UiText *t, float scale) { t->scale = scale; } // sizes are part of every key
bool ui_text_full(const UiText *t) { return t->full; }
void ui_text_begin_frame(UiText *t) { if (t->full) forget_glyphs(t); }

// `weight`: 0 regular, 1 medium, 2 semibold, 3 bold; 4 more asks for the italic. "file|file" names in its second part what stands
// in for the letters the first lacks. A name without a dot is the system's monospace: the app asks for no other by name.
bool ui_text_register_face(UiText *t, uint32_t face, const uint8_t *spec, uint64_t spec_len, uint32_t weight) {
    static const char dir[] = "assets/"; // what the names begin with: an asset's own name goes without
    char name[512];
    if (face < UI_FACE_USER || face >= UI_FACE_SLOTS || !spec || !spec_len || spec_len >= sizeof name || memchr(spec, 0, spec_len)) return false;
    memcpy(name, spec, spec_len);
    name[spec_len] = 0;
    char *file = name, *other = strchr(name, '|');
    if (other) *other++ = 0;
    if (!strchr(file, '.')) file = NULL;
    else if (!strncmp(file, dir, sizeof dir - 1)) file += sizeof dir - 1;
    if (other && !strncmp(other, dir, sizeof dir - 1)) other += sizeof dir - 1;
    bool ok = set_face(t, face, file, other, (weight & 3) >= 2 && !(file && strstr(file, "Bold")), weight & 4);
    forget_clusters(t);
    return ok;
}

static uint32_t slot_of(const UiText *t, uint32_t face) { return face < UI_FACE_SLOTS && t->slots[face].there ? face : 0; }
static uint32_t em_of(float pt, float scale) { // sixteenths of a pixel
    float q = roundf((pt < 6.0f ? 6.0f : pt) * scale * 16.0f);
    return q > 65535.0f ? 65535u : (uint32_t)q;
}

// Joins the letter before it: a mark, a joiner, a variation selector, a skin tone, a tag.
static bool joins(uint32_t c) {
    if (c < 0x300) return false;
    return c <= 0x36F || (c >= 0x483 && c <= 0x489) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) || c == 0x200D || (c >= 0x20D0 && c <= 0x20FF)
        || c == 0x3099 || c == 0x309A || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xFE20 && c <= 0xFE2F) || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0000 && c <= 0xE01EF);
}
// Of a script whose letters change by their neighbours or are written over each other: from Hebrew to Khmer but for Georgian, Hangul's
// parts, Ethiopic and what lies between them; and the forms and the scripts of the kind further on.
// ponytail: a whole word of these is one cluster, so a caret stands only between words. BreakIterator in Text.java, if they are typed here.
static bool woven(uint32_t c) {
    return (c >= 0x590 && c < 0x10A0) || (c >= 0x1700 && c < 0x1C80) || (c >= 0x1CD0 && c < 0x1D00) || (c >= 0xA800 && c < 0xA960) || (c >= 0xA980 && c < 0xAC00)
        || (c >= 0xFB1D && c < 0xFE00) || (c >= 0xFE70 && c < 0xFEFF) || (c >= 0x10800 && c < 0x12000) || (c >= 0x1E800 && c < 0x1F000);
}

static uint32_t cluster(UiText *t, uint32_t slot, uint32_t em16, const uint8_t *s, uint32_t len, bool blank) {
    uint64_t h = hash_of(((uint64_t)slot << 32 | em16) * 0x9E3779B97F4A7C15ull ^ 14695981039346656037ull, s, len);
    for (uint32_t p = 0; p < 64; p++) {
        uint32_t i = (uint32_t)(h + p) & (CLUSTER_CAP - 1);
        Cluster *c = &t->clusters[i];
        if (c->s) { if (c->hash == h && c->len == len && c->slot == slot && c->em == em16 && !memcmp(c->s, s, len)) return i + 1; continue; }
        if (!(c->s = malloc(len))) return 0;
        memcpy(c->s, s, len);
        c->hash = h; c->len = len; c->slot = (uint16_t)slot; c->em = (uint16_t)em16; c->blank = blank;
        JNIEnv *e = ui_android_env();
        jstring js = java_text(e, s, len);
        c->adv = (*e)->CallStaticFloatMethod(e, ui_android_text, t->advance, (jint)slot, (jfloat)em16 / 16.0f, js);
        if (threw(e)) c->adv = 0;
        (*e)->DeleteLocalRef(e, js);
        t->cluster_n++;
        return i + 1;
    }
    return 0;
}

static bool add(UiText *t, uint32_t *n, Letter l) {
    if (*n == t->run_cap) {
        uint32_t cap = t->run_cap ? t->run_cap * 2 : 256;
        Letter *p = realloc(t->run, cap * sizeof *p);
        if (!p) return false;
        t->run = p; t->run_cap = cap;
    }
    t->run[(*n)++] = l;
    return true;
}

// Cuts one line into its clusters; they stay valid until the next call.
static const Letter *shape(UiText *t, uint32_t slot, const uint8_t *s, uint32_t len, uint32_t em16, uint32_t *n_out, float *wide_out) {
    uint64_t h = hash_of(((uint64_t)slot << 32 | em16) * 0x9E3779B97F4A7C15ull ^ 14695981039346656037ull, s, len);
    Shaped *e = &t->shaped[h & (SHAPED_CAP - 1)];
    if (e->text && e->hash == h && e->face == slot && e->em == em16 && e->len == len && memcmp(e->text, s, len) == 0) { *n_out = e->n; *wide_out = e->wide; return e->letters; }
    if (t->cluster_n > CLUSTER_CAP / 4 * 3) forget_clusters(t);
    float wide = 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < len;) {
        uint32_t w, w2, from = i, cp = scalar(s, len, i, &w);
        i += w;
        Letter l = { .at = from };
        if (cp < 32) { // a tab is blank: four spaces in code, one in other text; so is a line break or another control
            if (cp == '\t' && (l.c = cluster(t, slot, em16, (const uint8_t *)" ", 1, false))) l.adv = t->clusters[l.c - 1].adv * (t->slots[slot].mono ? 4.0f : 1.0f);
            l.c = 0;
        } else {
            // The app draws emoji as pictures: here they only take their place.
            bool word = woven(cp), blank = cp >= 0x1F000;
            uint32_t last = cp;
            while (i < len) {
                uint32_t next = scalar(s, len, i, &w2);
                bool flag = last == cp && cp >= 0x1F1E6 && cp <= 0x1F1FF && next >= 0x1F1E6 && next <= 0x1F1FF && i == from + w;
                if (!joins(next) && !flag && !(word && woven(next)) && !(last == 0x200D && next >= 0x2000)) break;
                blank = blank || next == 0xFE0F;
                last = next; i += w2;
            }
            if ((l.c = cluster(t, slot, em16, s + from, i - from, blank))) l.adv = t->clusters[l.c - 1].adv;
        }
        wide += l.adv;
        if (!add(t, &n, l)) break;
    }
    *n_out = n; *wide_out = wide;
    if (len > 4096) return t->run; // a rare long one is not kept
    uint8_t *text = malloc(len ? len : 1);
    Letter *letters = malloc((n ? n : 1) * sizeof *letters);
    if (!text || !letters) { free(text); free(letters); return t->run; }
    memcpy(text, s, len);
    if (n) memcpy(letters, t->run, n * sizeof *letters);
    free(e->text); free(e->letters);
    *e = (Shaped){ h, slot, em16, len, n, wide, text, letters };
    return letters;
}

static const Glyph *raster(UiText *t, uint32_t at, uint32_t bin) {
    Cluster *c = &t->clusters[at - 1];
    Glyph *g = &c->g[bin];
    if (g->there) return g;
    JNIEnv *e = ui_android_env();
    *g = (Glyph){ .there = true }; // a blank unless something is drawn below
    if (c->blank || (c->len == 1 && c->s[0] == ' ')) return g;
    jstring js = java_text(e, c->s, c->len);
    uint64_t box = (uint64_t)(*e)->CallStaticLongMethod(e, ui_android_text, t->draw, (jint)c->slot, (jfloat)c->em / 16.0f, js, (jfloat)bin * 0.25f);
    (*e)->DeleteLocalRef(e, js);
    uint32_t w = box & 0xFFFF, h = box >> 16 & 0xFFFF;
    if (threw(e) || !w || !h || w > GLYPH_W || h > GLYPH_H) return g;
    if (t->x + w + 1 >= UI_ATLAS_DIM) { t->x = 1; t->y += t->row + 1; t->row = 0; }
    if (t->y + h + 1 >= UI_ATLAS_DIM) { t->full = true; g->there = false; return NULL; }
    AndroidBitmapInfo in; void *px;
    if (AndroidBitmap_getInfo(e, t->sheet, &in) || AndroidBitmap_lockPixels(e, t->sheet, &px)) return g;
    for (uint32_t r = 0; r < h; r++) memcpy(t->atlas + (size_t)(t->y + r) * UI_ATLAS_DIM + t->x, (uint8_t *)px + (size_t)r * in.stride, w);
    AndroidBitmap_unlockPixels(e, t->sheet);
    g->x = (uint16_t)t->x; g->y = (uint16_t)t->y; g->w = (uint16_t)w; g->h = (uint16_t)h;
    g->bx = (int16_t)(box >> 32 & 0xFFFF); g->by = (int16_t)(box >> 48);
    ui_text_mark_dirty(t, t->y, t->y + h);
    t->x += w + 1;
    if (h > t->row) t->row = h;
    return g;
}

// The letters of one run, after `n` others in `out`; they are cut to the run's clip, given one of `clips` for it.
void ui_text_run(UiText *t, const TextRun *tr, const uint8_t *text, uint64_t text_len, GlyphInst *out, uint32_t *n, uint32_t cap,
                 ClipRect *clips, uint32_t *clip_n, uint32_t clip_cap, uint32_t own) {
    if (!tr->byte_len || !tr->size_milli || !tr->rgba[3] || (uint64_t)tr->byte_off + tr->byte_len > text_len) return;
    uint32_t clip = UI_NO_CLIP;
    if (tr->align & UI_RUN_CLIP_INDEX) {
        memcpy(&clip, &tr->clip, sizeof clip);
        if (clip != UI_NO_CLIP && clip >= own) return;
    } else if (tr->clip[2] != 0.0f || tr->clip[3] != 0.0f) {
        if (*clip_n >= clip_cap) return;
        clip = (*clip_n)++;
        clips[clip] = (ClipRect){ .rect = tr->clip };
    }
    uint32_t slot = slot_of(t, tr->face), em16 = em_of((float)tr->size_milli / 16.0f, t->scale), count = 0;
    float wide, sc = t->scale, em = (float)em16 / 16.0f;
    const Letter *ls = shape(t, slot, text + tr->byte_off, tr->byte_len, em16, &count, &wide);
    float pen = tr->rect[0] * sc, base = tr->rect[1] * sc + (tr->rect[3] * sc + (t->slots[slot].asc - t->slots[slot].desc) * em) * 0.5f;
    float spare = tr->rect[2] * sc - wide;
    if (spare > 0.0f && (tr->align & 3) == 1) pen += spare * 0.5f;
    if (spare > 0.0f && (tr->align & 3) == 2) pen += spare;
    blood_f16x4 ink = { (_Float16)(tr->rgba[0] / 255.0f), (_Float16)(tr->rgba[1] / 255.0f), (_Float16)(tr->rgba[2] / 255.0f), (_Float16)(tr->rgba[3] / 255.0f) };
    const float inv = 1.0f / UI_ATLAS_DIM;
    for (uint32_t i = 0; i < count; i++) {
        float gx = pen;
        pen += ls[i].adv;
        if (!ls[i].c || !isfinite(gx) || !isfinite(base) || *n >= cap) continue;
        float q = ceilf(gx * 4.0f - 0.5f), whole = floorf(q * 0.25f); // the nearest quarter, half down, as GPUI
        const Glyph *g = raster(t, ls[i].c, (uint32_t)(q - whole * 4.0f) & 3);
        if (!g || !g->w) continue;
        out[(*n)++] = (GlyphInst){
            .pos = { whole + (float)g->bx, roundf(base) + (float)g->by }, .color = ink,
            .size = { (_Float16)g->w, (_Float16)g->h }, .uv_pos = { (_Float16)(g->x * inv), (_Float16)(g->y * inv) },
            .uv_size = { (_Float16)(g->w * inv), (_Float16)(g->h * inv) }, .clip_ix = clip,
        };
    }
}

void ui_text_mark_dirty(UiText *t, uint32_t y0, uint32_t y1) {
    if (y0 < t->dirty0) t->dirty0 = y0;
    if (y1 > t->dirty1) t->dirty1 = y1;
}
bool ui_text_take_dirty(UiText *t, uint32_t *y0, uint32_t *y1) {
    if (t->dirty1 <= t->dirty0) return false;
    *y0 = t->dirty0; *y1 = t->dirty1;
    t->dirty0 = UI_ATLAS_DIM; t->dirty1 = 0;
    return true;
}
const uint8_t *ui_text_atlas(const UiText *t) { return t->atlas; }

static bool sane(const uint8_t *text, uint64_t len, float pt) { return text && len && len <= 0x100000 && pt > 0.0f && isfinite(pt); }
float ui_text_measure(UiText *t, const uint8_t *text, uint64_t len, float size_pt, uint32_t face) {
    uint32_t n; float wide;
    if (!sane(text, len, size_pt)) return 0.0f;
    shape(t, slot_of(t, face), text, (uint32_t)len, em_of(size_pt, t->scale), &n, &wide);
    return wide / t->scale;
}
// How far (in points) each of the ascending byte positions is into one shaped line.
uint64_t ui_text_field_offsets(UiText *t, const uint8_t *text, uint64_t len, float size_pt, uint32_t face, const uint64_t *bytes, uint64_t count, float *out) {
    uint32_t n, i = 0;
    float wide, pen = 0.0f, inv = 1.0f / t->scale;
    if (!sane(text, len, size_pt)) return 0;
    const Letter *ls = shape(t, slot_of(t, face), text, (uint32_t)len, em_of(size_pt, t->scale), &n, &wide);
    for (uint64_t k = 0; k < count; k++) {
        while (i < n && (bytes[k] >= len || ls[i].at < bytes[k])) pen += ls[i++].adv;
        out[k] = pen * inv;
    }
    return count;
}
bool ui_text_font_metrics(UiText *t, float size_pt, uint32_t face, float out[4]) {
    if (!(size_pt > 0.0f) || !isfinite(size_pt)) return false;
    const Slot *s = &t->slots[slot_of(t, face)];
    float em = size_pt < 6.0f ? 6.0f : size_pt;
    out[0] = s->asc * em; out[1] = s->desc * em; out[2] = (s->line - s->asc - s->desc) * em; out[3] = s->cap * em;
    return true;
}
