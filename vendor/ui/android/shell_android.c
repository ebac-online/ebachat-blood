// The window of a phone: one, the activity's surface, which comes and goes while the program runs on. The program has a thread of its
// own; Java's main thread leaves events and surfaces here (ui_android.h) and never waits, but for a surface that is being taken away.
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ui_android.h"
#include "../ui_inbox.h"

#define RING 1024u // a power of two
static struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    HostEvent ring[RING];
    uint32_t head, tail; // free-running
    bool woken, changed, fresh; // changed: `next` waits to be taken; fresh: nothing was drawn on it yet
    ANativeWindow *next, *win;
    int w, h;
    float scale;
    UiText *text;
} S = { .mu = PTHREAD_MUTEX_INITIALIZER, .scale = 1 };
__attribute__((constructor)) static void clock_set(void) { pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a, CLOCK_MONOTONIC); pthread_cond_init(&S.cv, &a); }
void (*ui_android_drawn)(void);
void (*ui_android_copy)(const uint8_t *s, size_t n);
uint8_t *(*ui_android_paste)(size_t *n);
jclass ui_android_text;

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static void push(HostEvent e) { // locked
    // The finger's way is only as good as its last word.
    if (S.tail != S.head) {
        HostEvent *l = &S.ring[(S.tail - 1) & (RING - 1)];
        if (l->kind == e.kind && l->mods == e.mods && e.kind == UI_INBOX_EV_MOVE) { *l = e; return; }
        if (l->kind == e.kind && l->mods == e.mods && e.kind == UI_INBOX_EV_SCROLL) { l->a += e.a; l->b += e.b; return; }
    }
    if (S.tail - S.head == RING) S.head++; // nobody looked for a thousand events: the oldest goes
    S.ring[S.tail++ & (RING - 1)] = e;
    pthread_cond_signal(&S.cv);
}
void ui_android_event(uint32_t kind, uint32_t mods, float x, float y) {
    pthread_mutex_lock(&S.mu);
    push((HostEvent){ .kind = kind, .mods = mods, .a = (int32_t)lroundf(x * 16 / S.scale), .b = (int32_t)lroundf(y * 16 / S.scale), .t_ns = now_ns() });
    pthread_mutex_unlock(&S.mu);
}
void ui_android_key(uint32_t kind, uint32_t mods, int32_t a, int32_t b) {
    pthread_mutex_lock(&S.mu);
    push((HostEvent){ .kind = kind, .mods = mods, .a = a, .b = b, .t_ns = now_ns() });
    pthread_mutex_unlock(&S.mu);
}
void ui_android_wake(void) { pthread_mutex_lock(&S.mu); S.woken = true; pthread_cond_signal(&S.cv); pthread_mutex_unlock(&S.mu); }

static void until(uint64_t ns) { // locked
    struct timespec t = { (time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull) };
    pthread_cond_timedwait(&S.cv, &S.mu, &t);
}
static void sized(int width, int height, float scale) { // locked
    S.w = width; S.h = height; S.scale = scale;
    push((HostEvent){ .kind = UI_INBOX_EV_RESIZE, .a = (int32_t)lroundf((float)width * 16 / scale), .b = (int32_t)lroundf((float)height * 16 / scale), .t_ns = now_ns() });
}
void ui_android_size(int width, int height, float scale) { pthread_mutex_lock(&S.mu); if (!S.next && !S.win) sized(width, height, scale); pthread_mutex_unlock(&S.mu); }
void ui_android_surface(ANativeWindow *w, int width, int height, float scale) {
    pthread_mutex_lock(&S.mu);
    if (S.changed && S.next) ANativeWindow_release(S.next);
    S.next = w; S.changed = true;
    if (w) sized(width, height, scale);
    pthread_cond_signal(&S.cv);
    // Once this returns there is nothing to draw on; the program looks in many times a second, unless it hangs.
    if (!w) for (uint64_t end = now_ns() + 2000000000ull; S.changed && now_ns() < end;) { pthread_mutex_unlock(&S.mu); nanosleep(&(struct timespec){ 0, 1000000 }, NULL); pthread_mutex_lock(&S.mu); }
    pthread_mutex_unlock(&S.mu);
}
bool ui_android_visible(void) { pthread_mutex_lock(&S.mu); bool on = S.changed ? S.next != NULL : S.win != NULL; pthread_mutex_unlock(&S.mu); return on; }
float ui_android_scale(void) { pthread_mutex_lock(&S.mu); float s = S.scale; pthread_mutex_unlock(&S.mu); return s; }

static void take_surface(void) { // locked, on the program's thread
    ANativeWindow *was = S.win;
    S.win = S.next; S.next = NULL; S.fresh = S.win != NULL;
    if (S.text) ui_text_set_scale(S.text, S.scale);
    ui_gl_window(S.win); // also for a new size of the same window: the buffers of the old one would be stretched
    if (was) ANativeWindow_release(was);
    S.changed = false;
}

uint64_t blood_ui_open(uint64_t w, uint64_t h, const uint8_t *title, uint64_t title_len, uint64_t kind) {
    (void)w; (void)h; (void)title; (void)title_len; (void)kind;
    if (!ui_gl_open()) return 0;
    pthread_mutex_lock(&S.mu);
    float scale = S.scale;
    pthread_mutex_unlock(&S.mu);
    return (S.text = ui_text_create(scale)) ? 1 : 0;
}
uint64_t blood_ui_poll(uint64_t host, uint64_t wait_ms, HostEvent *ev, uint64_t cap) {
    (void)host;
    uint64_t n = 0, end = now_ns() + wait_ms * 1000000ull;
    pthread_mutex_lock(&S.mu);
    while (S.head == S.tail && !S.woken && !S.changed && now_ns() < end) until(end);
    S.woken = false;
    if (S.changed) take_surface();
    while (n < cap && S.head != S.tail) ev[n++] = S.ring[S.head++ & (RING - 1)];
    pthread_mutex_unlock(&S.mu);
    return n;
}
uint64_t blood_ui_present_frame(
    uint64_t host, const QuadInst *quads, uint64_t quad_n, const TriInst *tris, uint64_t tri_n, const IconRun *icons, uint64_t icon_n,
    const TextRun *runs, uint64_t run_n, const uint8_t *text, uint64_t text_len, const StrokeInst *strokes, uint64_t stroke_n,
    const ImageInst *images, uint64_t image_n, const ClipRect *clips, uint64_t clip_n, uint64_t flags, uint64_t sidebar
) {
    (void)host; (void)tris; (void)tri_n; (void)icons; (void)icon_n; (void)strokes; (void)stroke_n; (void)flags; (void)sidebar;
    pthread_mutex_lock(&S.mu);
    if (S.changed) take_surface();
    uint32_t w = (uint32_t)S.w, h = (uint32_t)S.h; float scale = S.scale; bool on = S.win != NULL, fresh = S.fresh;
    pthread_mutex_unlock(&S.mu);
    if (!on || !ui_gl_render(S.text, w, h, scale, quads, (uint32_t)quad_n, images, (uint32_t)image_n, runs, (uint32_t)run_n, text, text_len, clips, (uint32_t)clip_n)) return 0;
    if (fresh) { S.fresh = false; if (ui_android_drawn) ui_android_drawn(); }
    return 1;
}
uint64_t blood_ui_close(uint64_t host) { (void)host; return 1; } // the process goes with it
uint64_t blood_ui_font(uint64_t host, uint64_t face, const uint8_t *spec, uint64_t n, uint64_t weight) { (void)host; return ui_text_register_face(S.text, (uint32_t)face, spec, n, (uint32_t)weight); }
uint64_t blood_ui_font_metrics(uint64_t host, float pt, uint64_t face, float *out, uint64_t cap) { (void)host; return cap >= 4 && ui_text_font_metrics(S.text, pt, (uint32_t)face, out) ? 4 : 0; }
uint64_t blood_ui_field_offsets(uint64_t host, const uint8_t *text, uint64_t n, float pt, uint64_t face, const uint64_t *bytes, uint64_t count, float *out, uint64_t cap) {
    (void)host;
    return ui_text_field_offsets(S.text, text, n, pt, (uint32_t)face, bytes, count < cap ? count : cap, out);
}
uint64_t blood_ui_image(uint64_t host, uint64_t id, const uint8_t *rgba, uint64_t n, uint64_t w, uint64_t h) { (void)host; return ui_gl_image((uint32_t)id, rgba, n, (uint32_t)w, (uint32_t)h); }
uint64_t blood_ui_image_release(uint64_t host, uint64_t id) { (void)host; ui_gl_release((uint32_t)id); return 1; }
uint64_t blood_ui_now_ns(void) { return now_ns(); }
uint64_t blood_ui_clipboard_write(uint64_t host, const uint8_t *s, uint64_t n) { (void)host; if (ui_android_copy) ui_android_copy(s, n); return 1; }
uint64_t blood_ui_clipboard_read(uint64_t host, uint8_t *out, uint64_t cap) {
    (void)host;
    size_t n = 0; uint8_t *p = ui_android_paste ? ui_android_paste(&n) : NULL;
    if (p && n <= cap) memcpy(out, p, n);
    free(p);
    return n;
}
// What a phone has none of: a title, a pointer, a size of one's own. What is being typed comes through the app's own layer (Keys.java).
uint64_t blood_ui_set_visible(uint64_t host, uint64_t on) { (void)host; (void)on; return 1; }
uint64_t blood_ui_set_title(uint64_t host, const uint8_t *s, uint64_t n) { (void)host; (void)s; (void)n; return 1; }
uint64_t blood_ui_set_min_size(uint64_t host, float w, float h) { (void)host; (void)w; (void)h; return 1; }
uint64_t blood_ui_set_cursor(uint64_t host, uint32_t kind) { (void)host; (void)kind; return 1; }
static _Atomic float g_caret = -1;
float ui_android_caret(void) { return g_caret; }
uint64_t blood_ui_set_ime_cursor(uint64_t host, const ImeCursor *c, uint64_t n) { (void)host; if (n) g_caret = (c->y + c->h / 2) * ui_android_scale(); return 1; }
uint64_t blood_ui_ime_preedit(uint64_t host, uint8_t *out, uint64_t cap) { (void)host; (void)out; (void)cap; return 0; }
uint64_t blood_ui_ime_commit(uint64_t host, uint8_t *out, uint64_t cap) { (void)host; (void)out; (void)cap; return 0; }
uint64_t blood_ui_toggle_fullscreen(uint64_t host) { (void)host; return 0; }
