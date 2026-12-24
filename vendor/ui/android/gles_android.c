// Drawing on Android: instanced quads, pictures and glyphs by OpenGL ES 3.0, which every phone of Android 8 and later has. The same
// frame as ../linux/vulkan_linux.c draws, by the same shaders (../linux/gx), its things in bands: a band's quads, pictures, letters.
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include "ui_android.h"
#include "../ui_clips.h"
#include "es.inc"

#define MAX_IMAGES    2048u
#define MAX_GLYPHS    131072u
#define MAX_RUN_CLIPS 65535u // a glyph names its clip in 16 bits
#define CLIP_ROW      512u   // clips in a row of their picture, two dots each
#define BANDS         (UI_MAX_DRAW_BAND + 1u)
#define SAY(...) __android_log_print(ANDROID_LOG_ERROR, "ebachat", __VA_ARGS__)

typedef struct { GLuint p, vao, buf; GLint gamma, viewport, scale, contrast, clip_count; } Pipe;
static struct {
    EGLDisplay dpy; EGLConfig cfg; EGLContext ctx; EGLSurface none, win;
    Pipe quad, image, glyph;
    GLuint atlas, clips, images[MAX_IMAGES];
    uint32_t clip_rows; GLint max_side;
    GlyphInst *glyphs; ClipRect *clip; uint8_t *sorted; size_t sorted_cap; uint32_t *order; uint32_t order_cap;
} G;

static GLuint compile(GLenum kind, const char *src) {
    static const char head[] = "#version 300 es\n#define ES\nprecision highp float; precision highp int; precision highp sampler2D;\n";
    const char *s[] = { head, kind == GL_VERTEX_SHADER ? "#define VERT\n" : "", es_common, src };
    GLuint sh = glCreateShader(kind); GLint ok = 0;
    glShaderSource(sh, 4, s, NULL); glCompileShader(sh); glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[1024] = ""; glGetShaderInfoLog(sh, sizeof log, NULL, log); SAY("shader: %s", log); }
    return sh;
}

// `floats` attributes of four floats from the start (a letter has one, of two), then `words` words from `at`.
static bool pipe_make(Pipe *p, const char *vs, const char *fs) {
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs); GLint ok = 0;
    p->p = glCreateProgram(); glAttachShader(p->p, v); glAttachShader(p->p, f); glLinkProgram(p->p); glDeleteShader(v); glDeleteShader(f);
    glGetProgramiv(p->p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[1024] = ""; glGetProgramInfoLog(p->p, sizeof log, NULL, log); SAY("program: %s", log); return false; }
#define AT(n) p->n = glGetUniformLocation(p->p, "fr." #n)
    AT(gamma); AT(viewport); AT(scale); AT(contrast); AT(clip_count);
    glUseProgram(p->p);
    glUniform1i(glGetUniformLocation(p->p, "clip_rows"), 1);
    glUniform1i(glGetUniformLocation(p->p, "pic"), 0); glUniform1i(glGetUniformLocation(p->p, "atlas"), 0); // -1 where there is none: no harm
    glGenVertexArrays(1, &p->vao); glGenBuffers(1, &p->buf);
    return true;
}

static GLuint tex(GLint filter) {
    GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

bool ui_gl_open(void) {
    static const EGLint want[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
    static const EGLint three[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE }, dot[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
    EGLint n = 0;
    G.dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(G.dpy, NULL, NULL) || !eglChooseConfig(G.dpy, want, &G.cfg, 1, &n) || n < 1) { SAY("EGL has no OpenGL ES 3: %x", eglGetError()); return false; }
    G.ctx = eglCreateContext(G.dpy, G.cfg, EGL_NO_CONTEXT, three);
    G.none = eglCreatePbufferSurface(G.dpy, G.cfg, dot);
    if (!eglMakeCurrent(G.dpy, G.none, G.none, G.ctx)) { SAY("no OpenGL ES 3 context: %x", eglGetError()); return false; }
    if (!pipe_make(&G.quad, es_quad_vert, es_quad_frag) || !pipe_make(&G.image, es_image_vert, es_image_frag) || !pipe_make(&G.glyph, es_glyph_vert, es_glyph_frag)) return false;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &G.max_side);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    G.atlas = tex(GL_NEAREST); glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, UI_ATLAS_DIM, UI_ATLAS_DIM);
    G.clips = tex(GL_NEAREST);
    G.glyphs = malloc(MAX_GLYPHS * sizeof *G.glyphs); G.clip = malloc((MAX_RUN_CLIPS + CLIP_ROW) * sizeof *G.clip);
    return G.glyphs && G.clip;
}

bool ui_gl_window(ANativeWindow *w) {
    if (G.win) { eglMakeCurrent(G.dpy, G.none, G.none, G.ctx); eglDestroySurface(G.dpy, G.win); G.win = EGL_NO_SURFACE; }
    if (!w) return true;
    G.win = eglCreateWindowSurface(G.dpy, G.cfg, w, NULL);
    if (!G.win || !eglMakeCurrent(G.dpy, G.win, G.win, G.ctx)) {
        SAY("no surface: %x", eglGetError());
        if (G.win) eglDestroySurface(G.dpy, G.win);
        G.win = EGL_NO_SURFACE; eglMakeCurrent(G.dpy, G.none, G.none, G.ctx);
        return false;
    }
    eglSwapInterval(G.dpy, 1);
    return true;
}

uint32_t ui_gl_image(uint32_t image, const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h) {
    if (!rgba || !w || !h || w > (uint32_t)G.max_side || h > (uint32_t)G.max_side || (uint64_t)w * h * 4u > len || image > MAX_IMAGES) return 0;
    uint32_t at = image;
    if (!at) { while (at < MAX_IMAGES && G.images[at]) at++; if (at++ == MAX_IMAGES) return 0; }
    // A new texture rather than new dots in the old one, which a frame under way may still read.
    if (G.images[at - 1]) glDeleteTextures(1, &G.images[at - 1]);
    G.images[at - 1] = tex(GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    return at;
}
void ui_gl_release(uint32_t image) {
    if (!image || image > MAX_IMAGES || !G.images[image - 1]) return;
    glDeleteTextures(1, &G.images[image - 1]); G.images[image - 1] = 0;
}

static bool room(size_t bytes, uint32_t n) {
    if (bytes > G.sorted_cap) { uint8_t *p = realloc(G.sorted, bytes * 2); if (!p) return false; G.sorted = p; G.sorted_cap = bytes * 2; }
    if (n > G.order_cap) { uint32_t *p = realloc(G.order, n * 2 * sizeof *p); if (!p) return false; G.order = p; G.order_cap = n * 2; }
    return true;
}
// Where each band's things begin once `n` of them are put in the order of their bands; `at[BANDS]` is `n`.
#define ORDER(n, band_of, put) do { \
    memset(at, 0, sizeof at); \
    for (uint32_t i = 0; i < (n); i++) at[(band_of) + 1]++; \
    for (uint32_t b = 0; b < BANDS; b++) at[b + 1] += at[b]; \
    uint32_t to[BANDS]; memcpy(to, at, sizeof to); \
    for (uint32_t i = 0; i < (n); i++) { uint32_t k = to[band_of]++; put; } } while (0)

static void fill(const Pipe *p, const void *data, size_t n) {
    glBindBuffer(GL_ARRAY_BUFFER, p->buf);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)n, data, GL_STREAM_DRAW); // a new store each time: the last frame keeps its own
}
static void use(const Pipe *p, uint32_t w, uint32_t h, float scale, uint32_t clip_n) {
    // GPUI's ratios for gamma 1.8, and its contrast for text of one coverage a pixel.
    static const float n13 = 65536.0f / (255.0f * 255.0f), n24 = 256.0f / 255.0f;
    glUseProgram(p->p);
    glUniform4f(p->gamma, 0.1469f * n13, -0.8911f * n24, 1.4644f * n13, -0.3234f * n24);
    glUniform2f(p->viewport, (float)w, (float)h); glUniform1f(p->scale, scale); glUniform1f(p->contrast, 1.0f); glUniform1ui(p->clip_count, clip_n);
}
// `n` things from the `first` on. ES 3.0 can't begin at another than the first: the attributes are moved.
static void draw(const Pipe *p, size_t size, uint32_t first, uint32_t n) {
    glBindVertexArray(p->vao); glBindBuffer(GL_ARRAY_BUFFER, p->buf);
    uintptr_t at = first * size; bool letter = p == &G.glyph;
#define FLOATS(i, count, off) (glEnableVertexAttribArray(i), glVertexAttribDivisor(i, 1), glVertexAttribPointer(i, count, GL_FLOAT, GL_FALSE, (GLsizei)size, (void *)(at + (off))))
#define WORDS(i, count, off) (glEnableVertexAttribArray(i), glVertexAttribDivisor(i, 1), glVertexAttribIPointer(i, count, GL_UNSIGNED_INT, (GLsizei)size, (void *)(at + (off))))
    if (letter) { FLOATS(0, 2, 0); WORDS(3, 4, 8); WORDS(4, 2, 24); }
    else if (p == &G.image) { FLOATS(0, 4, 0); FLOATS(1, 4, 16); FLOATS(2, 4, 32); WORDS(3, 4, 48); }
    else { FLOATS(0, 4, 0); FLOATS(1, 4, 16); WORDS(3, 4, 32); WORDS(4, 4, 48); WORDS(5, 4, 64); }
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)n);
}
_Static_assert(sizeof(QuadInst) == 80 && sizeof(ImageInst) == 64 && sizeof(GlyphInst) == 32, "the shaders' attributes");

bool ui_gl_render(UiText *t, uint32_t w, uint32_t h, float scale, const QuadInst *quads, uint32_t quad_n, const ImageInst *images, uint32_t image_n,
                  const TextRun *runs, uint32_t run_n, const uint8_t *text, uint64_t text_len, const ClipRect *clips, uint32_t clip_n) {
    if (!G.win) return false;
    if (!quads) quad_n = 0;
    if (!images) image_n = 0;
    if (!runs || !text) run_n = 0;
    // Letters first: a glyph's clips follow the frame's own.
    uint32_t cn = clips ? (clip_n < MAX_RUN_CLIPS ? clip_n : MAX_RUN_CLIPS) : 0, own = cn, gn = 0, most = run_n > image_n ? run_n : image_n;
    uint32_t at[BANDS + 1], g_at[BANDS + 1], q_at[BANDS + 1], i_at[BANDS + 1];
    size_t qs = quad_n * sizeof *quads, is = image_n * sizeof *images;
    if (!room(qs > is ? qs : is, most)) return false;
    if (cn) memcpy(G.clip, clips, cn * sizeof *clips);
    ORDER(run_n, ui_run_band(&runs[i]), G.order[k] = i);
    for (int again = 0; again < 2; again++) {
        ui_text_begin_frame(t);
        gn = 0; cn = own;
        for (uint32_t b = 0; b < BANDS; b++) {
            g_at[b] = gn;
            for (uint32_t i = at[b]; i < at[b + 1]; i++) ui_text_run(t, &runs[G.order[i]], text, text_len, G.glyphs, &gn, MAX_GLYPHS, G.clip, &cn, MAX_RUN_CLIPS, own);
        }
        if (!ui_text_full(t)) break; // the atlas filled up on the way: once more, from an empty one
    }
    g_at[BANDS] = gn;

    uint32_t y0, y1;
    glActiveTexture(GL_TEXTURE0);
    if (ui_text_take_dirty(t, &y0, &y1)) {
        glBindTexture(GL_TEXTURE_2D, G.atlas);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, (GLint)y0, UI_ATLAS_DIM, (GLsizei)(y1 - y0), GL_RED, GL_UNSIGNED_BYTE, ui_text_atlas(t) + (size_t)y0 * UI_ATLAS_DIM);
    }
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, G.clips);
    uint32_t rows = (cn + CLIP_ROW - 1) / CLIP_ROW;
    if (rows > G.clip_rows || !G.clip_rows) { G.clip_rows = rows ? rows * 2 : 1; glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, CLIP_ROW * 2, (GLsizei)G.clip_rows, 0, GL_RGBA, GL_FLOAT, NULL); }
    if (rows) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, CLIP_ROW * 2, (GLsizei)rows, GL_RGBA, GL_FLOAT, G.clip);
    glActiveTexture(GL_TEXTURE0);

    { QuadInst *q = (QuadInst *)G.sorted; ORDER(quad_n, ui_draw_band(quads[i].flags), q[k] = quads[i]); memcpy(q_at, at, sizeof at); fill(&G.quad, q, qs); }
    { ImageInst *m = (ImageInst *)G.sorted; ORDER(image_n, ui_draw_band(images[i].flags), (m[k] = images[i], G.order[k] = images[i].image)); memcpy(i_at, at, sizeof at); fill(&G.image, m, is); }
    fill(&G.glyph, G.glyphs, gn * sizeof *G.glyphs);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, (GLsizei)w, (GLsizei)h);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glEnable(GL_BLEND); glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    const Pipe *all[] = { &G.quad, &G.image, &G.glyph };
    for (int i = 0; i < 3; i++) use(all[i], w, h, scale, cn);
    for (uint32_t b = 0; b < BANDS; b++) {
        if (q_at[b + 1] > q_at[b]) { glUseProgram(G.quad.p); draw(&G.quad, sizeof(QuadInst), q_at[b], q_at[b + 1] - q_at[b]); }
        if (i_at[b + 1] > i_at[b]) glUseProgram(G.image.p);
        for (uint32_t i = i_at[b]; i < i_at[b + 1];) {
            uint32_t id = G.order[i], j = i + 1;
            while (j < i_at[b + 1] && G.order[j] == id) j++;
            if (id && id <= MAX_IMAGES && G.images[id - 1]) { glBindTexture(GL_TEXTURE_2D, G.images[id - 1]); draw(&G.image, sizeof(ImageInst), i, j - i); }
            i = j;
        }
        if (g_at[b + 1] > g_at[b]) { glUseProgram(G.glyph.p); glBindTexture(GL_TEXTURE_2D, G.atlas); draw(&G.glyph, sizeof(GlyphInst), g_at[b], g_at[b + 1] - g_at[b]); }
    }
    if (eglSwapBuffers(G.dpy, G.win)) return true;
    // ponytail: a lost context (a driver's reset) takes every picture with it, and the app has let its copies go: the program ends and
    // opens anew at the next touch. Keep the pictures' bytes if phones turn out to do this.
    if (eglGetError() == EGL_CONTEXT_LOST) { SAY("the graphics were reset"); _exit(3); }
    return false;
}
