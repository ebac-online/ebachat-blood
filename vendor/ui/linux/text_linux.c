// Text on Linux: HarfBuzz shapes, FreeType draws into one R8 atlas in four quarter-pixel bins, Fontconfig finds
// the fonts. Written for the app in place of upstream's: every letter a face lacks comes from the font
// Fontconfig would show it in, positions are not hinted (as DirectWrite's natural ones on Windows), kerning is
// off as there, sizes count in sixteenths of a pixel, and a shaped stretch is kept for the next frames.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include "ui_linux.h"
#include "../ui_clips.h"
#if UI_LINUX_HAS_TEXT
#include <linux/limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#include <hb.h>
#include <hb-ot.h>

#define MAX_FONTS   1024u
#define GLYPH_BITS  14u
#define GLYPH_CAP   (1u << GLYPH_BITS)
#define GLYPH_MAX   256u
#define SHAPED_CAP  8192u // a power of two
#define LACK_CAP    4096u // a power of two
#define EMOJI_WIDE  1.245f // Noto Color Emoji's advance, for emoji no font here has

// A font file: opened when first used, `hb` in design units so that one does for every size.
typedef struct {
    char      *path;
    int        index;
    FT_Face    ft;
    hb_font_t *hb;
    float      upem;
    uint32_t   size; // what FreeType is set to, 26.6
    bool       bold, slant; // made so here: the file has neither
    bool       failed;
} Font;

typedef struct {
    uint16_t   font; // 1 + index into `fonts`
    uint16_t   other; // asked first for the letters it lacks, 0 none
    uint32_t   weight; // 0..3, | 4 italic
    bool       mono;
    FcFontSet *else_; // Fontconfig's order of fonts for the letters it lacks
} Slot;

typedef struct { uint64_t key; uint16_t x, y, w, h; int16_t bx, by; bool used; } Glyph;
typedef struct { uint32_t gid, at; uint16_t font; float adv, dx, dy; } Letter;
typedef struct { uint64_t hash; uint32_t face, em, len, n; float wide; uint8_t *text; Letter *letters; } Shaped;

struct UiText {
    FT_Library   ft;
    float        scale;
    Font         fonts[MAX_FONTS];
    uint32_t     font_n;
    Slot         slots[UI_FACE_SLOTS];
    Glyph        glyphs[GLYPH_CAP];
    Shaped       shaped[SHAPED_CAP];
    uint64_t     lack_key[LACK_CAP]; // slot and character, 0 none
    uint16_t     lack_font[LACK_CAP];
    uint8_t     *atlas;
    uint32_t     x, y, row; // the shelf being filled
    uint32_t     dirty0, dirty1;
    bool         full; // a glyph did not fit: start over
    hb_buffer_t *buf;
    Letter      *run;
    uint32_t     run_cap;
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

// ebachat patch: a font file the app carries in itself, there for good; NULL: look on the disk.
const uint8_t *(*ebac_ui_file)(const char *name, size_t *n) = NULL;

static uint16_t add_font(UiText *t, const char *path, int index, bool bold, bool slant) {
    for (uint32_t i = 0; i < t->font_n; i++) {
        Font *f = &t->fonts[i];
        if (f->index == index && f->bold == bold && f->slant == slant && strcmp(f->path, path) == 0) return (uint16_t)(i + 1);
    }
    char *copy = t->font_n < MAX_FONTS ? strdup(path) : NULL;
    if (!copy) return 0;
    t->fonts[t->font_n] = (Font){ .path = copy, .index = index, .bold = bold, .slant = slant };
    return (uint16_t)++t->font_n;
}

static Font *font_of(UiText *t, uint16_t id) {
    if (id == 0 || id > t->font_n) return NULL;
    Font *f = &t->fonts[id - 1];
    if (f->hb) return f;
    if (f->failed) return NULL;
    f->failed = true;
    size_t n = 0; const uint8_t *own = ebac_ui_file ? ebac_ui_file(f->path, &n) : NULL;
    if ((own ? FT_New_Memory_Face(t->ft, own, (FT_Long)n, f->index, &f->ft) : FT_New_Face(t->ft, f->path, f->index, &f->ft)) != 0) { f->ft = NULL; return NULL; }
    hb_blob_t *blob = own ? hb_blob_create((const char *)own, (unsigned)n, HB_MEMORY_MODE_READONLY, NULL, NULL) : hb_blob_create_from_file_or_fail(f->path);
    if (!blob) return NULL;
    hb_face_t *face = hb_face_create(blob, (unsigned)f->index & 0xFFFF);
    hb_blob_destroy(blob);
    f->hb = hb_font_create(face);
    f->upem = (float)hb_face_get_upem(face);
    // A named instance of a variable font.
    if (f->index >> 16) hb_font_set_var_named_instance(f->hb, (unsigned)(f->index >> 16) - 1);
    hb_face_destroy(face);
    if (!(f->upem > 0)) f->upem = 1000;
    f->failed = false;
    return f;
}

static bool has_char(UiText *t, uint16_t id, uint32_t cp) {
    Font *f = font_of(t, id);
    hb_codepoint_t g;
    return f && hb_font_get_nominal_glyph(f->hb, cp, &g);
}

static FcPattern *wanted(const char *family, uint32_t weight, bool mono) {
    static const int w[4] = { FC_WEIGHT_REGULAR, FC_WEIGHT_MEDIUM, FC_WEIGHT_SEMIBOLD, FC_WEIGHT_BOLD };
    FcPattern *p = FcPatternCreate();
    if (!p) return NULL;
    if (family) FcPatternAddString(p, FC_FAMILY, (const FcChar8 *)family);
    FcPatternAddString(p, FC_FAMILY, (const FcChar8 *)(mono ? "monospace" : "sans-serif"));
    FcPatternAddInteger(p, FC_WEIGHT, w[weight & 3]);
    FcPatternAddInteger(p, FC_SLANT, weight & 4 ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    FcPatternAddBool(p, FC_SCALABLE, FcTrue);
    FcConfigSubstitute(NULL, p, FcMatchPattern);
    FcDefaultSubstitute(p);
    return p;
}

// The font of a Fontconfig answer, thickened or slanted here where the family has no such face.
static uint16_t font_from(UiText *t, FcPattern *m, uint32_t weight) {
    FcChar8 *file = NULL;
    int index = 0, w = FC_WEIGHT_REGULAR, slant = FC_SLANT_ROMAN;
    FcBool color = FcFalse;
    if (FcPatternGetString(m, FC_FILE, 0, &file) != FcResultMatch || !file) return 0;
    FcPatternGetInteger(m, FC_INDEX, 0, &index);
    FcPatternGetBool(m, FC_COLOR, 0, &color);
    bool ranged = FcPatternGetInteger(m, FC_WEIGHT, 0, &w) != FcResultMatch;
    FcPatternGetInteger(m, FC_SLANT, 0, &slant);
    return add_font(t, (const char *)file, index, !color && !ranged && (weight & 3) >= 2 && w < FC_WEIGHT_DEMIBOLD, !color && (weight & 4) && slant == FC_SLANT_ROMAN);
}

// The font shown for a character the slot's own lacks; the slot's own when none has it.
static uint16_t font_for(UiText *t, uint32_t slot, uint32_t cp, bool emoji) {
    Slot *s = &t->slots[slot];
    uint64_t key = (uint64_t)cp << 10 | (uint64_t)emoji << 9 | slot << 1 | 1u;
    uint32_t at = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 52) & (LACK_CAP - 1);
    if (t->lack_key[at] == key) return t->lack_font[at];
    uint16_t got = !emoji && s->other && has_char(t, s->other, cp) ? s->other : 0;
    if (!got && !s->else_) {
        FcPattern *p = wanted(NULL, s->weight, s->mono);
        FcResult r;
        if (p) { s->else_ = FcFontSort(NULL, p, FcTrue, NULL, &r); FcPatternDestroy(p); }
    }
    // An emoji: a coloured font first; anything else: a coloured one last.
    for (int pass = 0; pass < 2 && !got && s->else_; pass++) {
        for (int i = 0; i < s->else_->nfont && !got; i++) {
            FcCharSet *cs = NULL;
            FcBool color = FcFalse;
            FcPatternGetBool(s->else_->fonts[i], FC_COLOR, 0, &color);
            if ((color == FcTrue) != (emoji == (pass == 0))) continue;
            if (FcPatternGetCharSet(s->else_->fonts[i], FC_CHARSET, 0, &cs) != FcResultMatch || !FcCharSetHasChar(cs, cp)) continue;
            uint16_t f = font_from(t, s->else_->fonts[i], s->weight);
            if (has_char(t, f, cp)) got = f;
        }
    }
    if (!got) got = s->font;
    t->lack_key[at] = key;
    t->lack_font[at] = got;
    return got;
}

static void forget_shapes(UiText *t) {
    for (uint32_t i = 0; i < SHAPED_CAP; i++) { free(t->shaped[i].text); free(t->shaped[i].letters); }
    memset(t->shaped, 0, sizeof t->shaped);
}

static void forget_glyphs(UiText *t) {
    memset(t->glyphs, 0, sizeof t->glyphs);
    t->x = t->y = 1; t->row = 0;
    t->full = false;
}

UiText *ui_text_create(float scale) {
    UiText *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->atlas = calloc((size_t)UI_ATLAS_DIM * UI_ATLAS_DIM, 1);
    t->buf = hb_buffer_create();
    if (!t->atlas || !hb_buffer_allocation_successful(t->buf) || FT_Init_FreeType(&t->ft) != 0 || !FcInit()) { ui_text_destroy(t); return NULL; }
    t->scale = isfinite(scale) && scale >= 0.25f ? scale : 1.0f;
    for (uint32_t i = 0; i <= UI_FACE_TABULAR_MONO; i++) {
        bool mono = i == UI_FACE_MONO || i == UI_FACE_TABULAR_MONO;
        uint32_t w = i < 4 ? i : 0;
        FcResult r;
        FcPattern *p = wanted(NULL, w, mono), *m = p ? FcFontMatch(NULL, p, &r) : NULL;
        t->slots[i] = (Slot){ .font = m ? font_from(t, m, w) : 0, .weight = w, .mono = mono };
        if (m) FcPatternDestroy(m);
        if (p) FcPatternDestroy(p);
    }
    if (!t->slots[0].font) fprintf(stderr, "ui text: Fontconfig knows no sans-serif font\n");
    forget_glyphs(t);
    t->dirty0 = 0; t->dirty1 = UI_ATLAS_DIM;
    return t;
}

void ui_text_destroy(UiText *t) {
    if (!t) return;
    forget_shapes(t);
    for (uint32_t i = 0; i < t->font_n; i++) {
        if (t->fonts[i].hb) hb_font_destroy(t->fonts[i].hb);
        if (t->fonts[i].ft) FT_Done_Face(t->fonts[i].ft);
        free(t->fonts[i].path);
    }
    for (uint32_t i = 0; i < UI_FACE_SLOTS; i++) if (t->slots[i].else_) FcFontSetDestroy(t->slots[i].else_);
    if (t->buf) hb_buffer_destroy(t->buf);
    if (t->ft) FT_Done_FreeType(t->ft);
    free(t->run);
    free(t->atlas);
    free(t);
}

void ui_text_set_scale(UiText *t, float scale) {
    if (t && isfinite(scale) && scale >= 0.25f) t->scale = scale; // sizes are part of every key
}

bool ui_text_full(const UiText *t) { return t && t->full; }
void ui_text_begin_frame(UiText *t) { if (t && t->full) forget_glyphs(t); }

// A path from the app's own folder (where its `assets` are), or from the current one.
static bool find_file(const char *name, char out[PATH_MAX]) {
    size_t n; if (ebac_ui_file && ebac_ui_file(name, &n)) { strcpy(out, name); return true; }
    if (name[0] != '/') {
        ssize_t n = readlink("/proc/self/exe", out, PATH_MAX - 1);
        if (n > 0) {
            out[n] = 0;
            char *cut = strrchr(out, '/');
            if (cut && (size_t)(cut + 1 - out) + strlen(name) < PATH_MAX) { strcpy(cut + 1, name); if (access(out, R_OK) == 0) return true; }
        }
    }
    return snprintf(out, PATH_MAX, "%s", name) < PATH_MAX && access(out, R_OK) == 0;
}

// `weight`: 0 regular, 1 medium, 2 semibold, 3 bold; 4 more asks for the italic. A file gets the weight it lacks here.
// "file|file" names in its second part what stands in for the letters the first lacks.
bool ui_text_register_face(UiText *t, uint32_t face, const uint8_t *spec, uint64_t spec_len, uint32_t weight) {
    char name[512], path[PATH_MAX];
    if (!t || face < UI_FACE_USER || face >= UI_FACE_SLOTS || !spec || !spec_len || spec_len >= sizeof name || memchr(spec, 0, spec_len)) return false;
    memcpy(name, spec, spec_len);
    name[spec_len] = 0;
    Slot s = { .weight = weight & 7 };
    char *bar = strchr(name, '|');
    if (bar) { *bar = 0; if (find_file(bar + 1, path)) s.other = add_font(t, path, 0, false, false); }
    if (strchr(name, '/')) {
        if (find_file(name, path)) {
            s.font = add_font(t, path, 0, false, false);
            Font *f = font_of(t, s.font);
            const TT_OS2 *os2 = f ? FT_Get_Sfnt_Table(f->ft, FT_SFNT_OS2) : NULL;
            if (!f) s.font = 0;
            else if ((weight & 3) >= 2 && os2 && os2->usWeightClass < 600) s.font = add_font(t, path, 0, true, false);
        }
    } else {
        s.mono = strcasecmp(name, "monospace") == 0;
        FcResult r;
        FcPattern *p = wanted(name, weight, s.mono), *m = p ? FcFontMatch(NULL, p, &r) : NULL;
        if (m) { s.font = font_from(t, m, weight); FcPatternDestroy(m); }
        if (p) FcPatternDestroy(p);
    }
    if (t->slots[face].else_) FcFontSetDestroy(t->slots[face].else_);
    t->slots[face] = s;
    forget_shapes(t);
    memset(t->lack_key, 0, sizeof t->lack_key);
    return s.font != 0;
}

static uint32_t slot_of(const UiText *t, uint32_t face) { return face < UI_FACE_SLOTS && t->slots[face].font ? face : 0; }
static uint32_t em_of(float pt, float scale) { // sixteenths of a pixel
    float q = roundf((pt < 6.0f ? 6.0f : pt) * scale * 16.0f);
    return q > 65535.0f ? 65535u : (uint32_t)q;
}

// Joins the letter before it: a mark, a joiner, a variation selector, a skin tone, a tag.
static bool joins(uint32_t cp) {
    if (cp == 0x200D || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0x20E3 || (cp >= 0x1F3FB && cp <= 0x1F3FF) || (cp >= 0xE0020 && cp <= 0xE007F)) return true;
    if (cp < 0x300) return false;
    hb_unicode_general_category_t c = hb_unicode_general_category(hb_unicode_funcs_get_default(), cp);
    return c == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK || c == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK || c == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK;
}

static bool room(UiText *t, uint32_t n) {
    if (n <= t->run_cap) return true;
    Letter *p = realloc(t->run, (n * 2 + 256) * sizeof *p);
    if (!p) return false;
    t->run = p; t->run_cap = n * 2 + 256;
    return true;
}

static uint32_t shape_part(UiText *t, uint32_t slot, uint16_t font, hb_script_t script, const uint8_t *s, uint32_t len, uint32_t a, uint32_t b, float em, uint32_t n, float *wide) {
    static const hb_feature_t kern_off = { HB_TAG('k', 'e', 'r', 'n'), 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END };
    Font *f = font_of(t, font);
    if (!f || a >= b) return n;
    hb_buffer_clear_contents(t->buf);
    hb_buffer_add_utf8(t->buf, (const char *)s, (int)len, a, (int)(b - a));
    // Left to right always, as on Windows: the app lays lines out in the order of their bytes.
    hb_buffer_set_direction(t->buf, HB_DIRECTION_LTR);
    hb_buffer_set_script(t->buf, script == HB_SCRIPT_INVALID ? HB_SCRIPT_LATIN : script);
    hb_buffer_set_language(t->buf, hb_language_get_default());
    hb_shape(f->hb, t->buf, &kern_off, 1);
    unsigned count = 0;
    const hb_glyph_info_t *in = hb_buffer_get_glyph_infos(t->buf, &count);
    const hb_glyph_position_t *po = hb_buffer_get_glyph_positions(t->buf, &count);
    if (!room(t, n + count)) return n;
    float k = em / f->upem;
    for (unsigned i = 0; i < count; i++) {
        Letter l = { .gid = in[i].codepoint, .at = in[i].cluster, .font = font, .adv = (float)po[i].x_advance * k, .dx = (float)po[i].x_offset * k, .dy = (float)po[i].y_offset * k };
        uint32_t w, cp = scalar(s, len, l.at, &w);
        // A tab is blank: four spaces in code, one in other text. So is a line break or another control.
        if (cp < 32) {
            hb_codepoint_t sp = 0;
            hb_font_get_nominal_glyph(f->hb, ' ', &sp);
            l.gid = 0x1000000u;
            l.adv = cp == '\t' ? (float)hb_font_get_glyph_h_advance(f->hb, sp) * k * (t->slots[slot].mono ? 4.0f : 1.0f) : 0.0f;
        } else if (l.gid == 0 && cp >= 0x1F000) { l.gid = 0x1000000u; l.adv = joins(cp) ? 0.0f : em * EMOJI_WIDE; }
        t->run[n++] = l;
        *wide += l.adv;
    }
    return n;
}

// Shapes one line; its letters stay valid until the next call.
static const Letter *shape(UiText *t, uint32_t slot, const uint8_t *s, uint32_t len, uint32_t em16, uint32_t *n_out, float *wide_out) {
    uint64_t h = hash_of(((uint64_t)slot << 32 | em16) * 0x9E3779B97F4A7C15ull ^ 14695981039346656037ull, s, len);
    Shaped *e = &t->shaped[h & (SHAPED_CAP - 1)];
    if (e->text && e->hash == h && e->face == slot && e->em == em16 && e->len == len && memcmp(e->text, s, len) == 0) { *n_out = e->n; *wide_out = e->wide; return e->letters; }
    float em = (float)em16 / 16.0f, wide = 0;
    uint32_t n = 0, from = 0, i = 0;
    uint16_t own = t->slots[slot].font, font = 0;
    hb_script_t script = HB_SCRIPT_INVALID;
    hb_unicode_funcs_t *uf = hb_unicode_funcs_get_default();
    while (i < len) {
        uint32_t w, w2, cp = scalar(s, len, i, &w);
        if (!(font && joins(cp))) {
            bool emoji = cp >= 0x1F000 || (i + w < len && scalar(s, len, i + w, &w2) == 0xFE0F);
            uint16_t f = !emoji && (cp < 32 || has_char(t, own, cp)) ? own : font_for(t, slot, cp, emoji);
            hb_script_t sc = hb_unicode_script(uf, cp);
            bool plain = sc == HB_SCRIPT_COMMON || sc == HB_SCRIPT_INHERITED || sc == HB_SCRIPT_UNKNOWN;
            if (font && (f != font || (!plain && script != HB_SCRIPT_INVALID && sc != script))) {
                n = shape_part(t, slot, font, script, s, len, from, i, em, n, &wide);
                from = i;
                script = HB_SCRIPT_INVALID;
            }
            font = f;
            if (!plain) script = sc;
        }
        i += w;
    }
    n = shape_part(t, slot, font, script, s, len, from, len, em, n, &wide);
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

static const Glyph *raster(UiText *t, uint16_t font, uint32_t em16, uint32_t gid, uint32_t bin) {
    uint64_t key = (uint64_t)font << 44 | (uint64_t)em16 << 28 | (uint64_t)(gid & 0xFFFFFF) << 2 | bin;
    uint32_t home = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> (64 - GLYPH_BITS)), ix = GLYPH_CAP;
    for (uint32_t p = 0; p < 64; p++) {
        uint32_t i = (home + p) & (GLYPH_CAP - 1);
        if (!t->glyphs[i].used) { ix = i; break; }
        if (t->glyphs[i].key == key) return &t->glyphs[i];
    }
    if (ix == GLYPH_CAP) { t->full = true; return NULL; }
    Glyph *g = &t->glyphs[ix];
    Font *f = font_of(t, font);
    *g = (Glyph){ .key = key, .used = true }; // a blank unless something is drawn below
    if (!f || !FT_IS_SCALABLE(f->ft)) return g;
    if (f->size != em16 * 4) { if (FT_Set_Char_Size(f->ft, 0, (FT_F26Dot6)(em16 * 4), 72, 72) != 0) return g; f->size = em16 * 4; }
    // Heights are fitted to pixels, widths never: the same letter stands at four offsets.
    if (FT_Load_Glyph(f->ft, gid, FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP) != 0) return g;
    FT_GlyphSlot s = f->ft->glyph;
    if (s->format != FT_GLYPH_FORMAT_OUTLINE) return g;
    if (f->bold) { FT_Pos by = (FT_Pos)(em16 * 4 / 34); FT_Outline_EmboldenXY(&s->outline, by, by / 2); }
    if (f->slant) { FT_Matrix m = { 0x10000, 0x366A, 0, 0x10000 }; FT_Outline_Transform(&s->outline, &m); }
    FT_Outline_Translate(&s->outline, (FT_Pos)(bin * 16), 0);
    if (FT_Render_Glyph(s, FT_RENDER_MODE_NORMAL) != 0) return g;
    const FT_Bitmap *b = &s->bitmap;
    if (!b->width || !b->rows || b->width > GLYPH_MAX || b->rows > GLYPH_MAX || b->pixel_mode != FT_PIXEL_MODE_GRAY) return g;
    if (t->x + b->width + 1 >= UI_ATLAS_DIM) { t->x = 1; t->y += t->row + 1; t->row = 0; }
    if (t->y + b->rows + 1 >= UI_ATLAS_DIM) { t->full = true; g->used = false; return NULL; }
    for (uint32_t r = 0; r < b->rows; r++) memcpy(t->atlas + (size_t)(t->y + r) * UI_ATLAS_DIM + t->x, b->buffer + (ptrdiff_t)r * b->pitch, b->width);
    g->x = (uint16_t)t->x; g->y = (uint16_t)t->y; g->w = (uint16_t)b->width; g->h = (uint16_t)b->rows;
    g->bx = (int16_t)s->bitmap_left; g->by = (int16_t)s->bitmap_top;
    ui_text_mark_dirty(t, t->y, t->y + b->rows);
    t->x += b->width + 1;
    if (b->rows > t->row) t->row = b->rows;
    return g;
}

static void metrics(UiText *t, uint32_t slot, float em, float *asc, float *desc, float *line, float *cap) {
    Font *f = font_of(t, t->slots[slot].font);
    *asc = em * 0.93f; *desc = em * 0.24f; *line = em * 1.17f; *cap = em * 0.7f;
    if (!f || !FT_IS_SCALABLE(f->ft)) return;
    float k = em / f->upem;
    const TT_OS2 *os2 = FT_Get_Sfnt_Table(f->ft, FT_SFNT_OS2);
    *asc = (float)f->ft->ascender * k;
    *desc = -(float)f->ft->descender * k;
    *line = fmaxf((float)f->ft->height * k, *asc + *desc);
    if (os2 && os2->version >= 2 && os2->version != 0xFFFF && os2->sCapHeight > 0) *cap = (float)os2->sCapHeight * k;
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
    float asc, desc, line, cp, wide, sc = t->scale;
    metrics(t, slot, (float)em16 / 16.0f, &asc, &desc, &line, &cp);
    const Letter *ls = shape(t, slot, text + tr->byte_off, tr->byte_len, em16, &count, &wide);
    float pen = tr->rect[0] * sc, base = tr->rect[1] * sc + (tr->rect[3] * sc + asc - desc) * 0.5f;
    float spare = tr->rect[2] * sc - wide;
    if (spare > 0.0f && (tr->align & 3) == 1) pen += spare * 0.5f;
    if (spare > 0.0f && (tr->align & 3) == 2) pen += spare;
    blood_f16x4 ink = { (_Float16)(tr->rgba[0] / 255.0f), (_Float16)(tr->rgba[1] / 255.0f), (_Float16)(tr->rgba[2] / 255.0f), (_Float16)(tr->rgba[3] / 255.0f) };
    const float inv = 1.0f / UI_ATLAS_DIM;
    for (uint32_t i = 0; i < count; i++) {
        const Letter *l = &ls[i];
        float gx = pen + l->dx, gy = base - l->dy;
        pen += l->adv;
        if (l->gid > 0xFFFFFF || !isfinite(gx) || !isfinite(gy) || *n >= cap) continue;
        float q = ceilf(gx * 4.0f - 0.5f), whole = floorf(q * 0.25f); // the nearest quarter, half down, as GPUI
        const Glyph *g = raster(t, l->font, em16, l->gid, (uint32_t)(q - whole * 4.0f) & 3);
        if (!g || !g->w) continue;
        out[(*n)++] = (GlyphInst){
            .pos = { whole + (float)g->bx, roundf(gy) - (float)g->by }, .color = ink,
            .size = { (_Float16)g->w, (_Float16)g->h }, .uv_pos = { (_Float16)(g->x * inv), (_Float16)(g->y * inv) },
            .uv_size = { (_Float16)(g->w * inv), (_Float16)(g->h * inv) }, .clip_ix = clip,
        };
    }
}

void ui_text_mark_dirty(UiText *t, uint32_t y0, uint32_t y1) {
    if (y1 <= y0) return;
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

float ui_text_measure(UiText *t, float scale, const uint8_t *text, uint64_t len, float size_pt, uint32_t face, const uint8_t *family, uint64_t family_len) {
    (void)family; (void)family_len; // the app names its faces by number
    if (!t || !text || !len || len > 0x100000 || !(size_pt > 0.0f) || !isfinite(size_pt)) return 0.0f;
    uint32_t n;
    float wide, sc = isfinite(scale) && scale >= 0.25f ? scale : t->scale;
    shape(t, slot_of(t, face), text, (uint32_t)len, em_of(size_pt, sc), &n, &wide);
    return wide / sc;
}

// How far (in points) each of the ascending byte positions is into one shaped line.
uint64_t ui_text_field_offsets(UiText *t, const uint8_t *text, uint64_t len, float size_pt, uint32_t face, const uint64_t *bytes, uint64_t count, float *out) {
    if (!t || !text || !len || len > 0x100000 || !(size_pt > 0.0f) || !isfinite(size_pt)) return 0;
    uint32_t n, i = 0;
    float wide, pen = 0.0f, inv = 1.0f / t->scale;
    const Letter *ls = shape(t, slot_of(t, face), text, (uint32_t)len, em_of(size_pt, t->scale), &n, &wide);
    for (uint64_t k = 0; k < count; k++) {
        while (i < n && (bytes[k] >= len || ls[i].at < bytes[k])) pen += ls[i++].adv;
        out[k] = pen * inv;
    }
    return count;
}

bool ui_text_font_metrics(UiText *t, float size_pt, uint32_t face, float out[4]) {
    if (!t || !(size_pt > 0.0f) || !isfinite(size_pt)) return false;
    float asc, desc, line, cap;
    metrics(t, slot_of(t, face), size_pt < 6.0f ? 6.0f : size_pt, &asc, &desc, &line, &cap);
    out[0] = asc; out[1] = desc; out[2] = line - asc - desc; out[3] = cap;
    return true;
}
#endif
