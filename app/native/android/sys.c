// EBAChat's Android layer, on top of ../unix: the phone's folders, notifications, files, clipboard. A phone has one window, which is
// the whole screen, no tray, no other copies of the program; what a desktop's program asks about those gets its plain answer here.
#include "eb.h"
#include <android/asset_manager.h>
#include <signal.h>
#include <sys/stat.h>
#include "pack.h"
#include "../../../vendor/ui/android/ui_android.h"

extern AAssetManager *g_assets; extern atomic_bool g_front;

// ---------------------------------------------------------------- the app's own files, in the package

bool pack_there(void) { return true; }
int64_t pack_get(const char *name, size_t n, uint8_t *out, size_t cap) {
    char path[1024]; snprintf(path, sizeof path, "%.*s", (int)n, name);
    AAsset *a = AAssetManager_open(g_assets, path, AASSET_MODE_STREAMING);
    if (!a) return -1;
    int64_t len = AAsset_getLength64(a);
    for (size_t at = 0; len > 0 && (size_t)len <= cap && at < (size_t)len;) { int k = AAsset_read(a, out + at, (size_t)len - at); if (k <= 0) len = -1; else at += (size_t)k; }
    AAsset_close(a);
    return len;
}

// ---------------------------------------------------------------- the window

void os_wake(uint64_t host) { (void)host; ui_android_wake(); }
static void drawn(void) { ask(ASK_DRAWN, 0, 0, NONE, NONE, NONE, NULL); }
static void copy(const uint8_t *s, size_t n) { ask(ASK_COPY, 0, 0, (Part){ s ? s : (const uint8_t *)"", n }, NONE, NONE, NULL); }
static uint8_t *paste(size_t *n) { Buf b = { 0 }; ask(ASK_PASTE, 0, 0, NONE, NONE, NONE, &b); *n = b.len; return b.p; }
void eb_init(void) { signal(SIGPIPE, SIG_IGN); ui_android_drawn = drawn; ui_android_copy = copy; ui_android_paste = paste; }
void eb_window(uint64_t host, int32_t main) { if (main) host_set(host); }
int64_t eb_win(uint64_t host, int32_t cmd, int64_t a) {
    (void)host; (void)a;
    switch (cmd) {
        case EB_W_IS_FRONT: return g_front;
        case EB_W_IS_VISIBLE: return ui_android_visible();
        case EB_W_IS_MAX: case EB_W_PHONE: return 1;
        case EB_W_SCALE: return (int64_t)(ui_android_scale() * 120 + 0.5f);
        default: return 0;
    }
}
int32_t eb_win_place(uint64_t host, float *out, size_t n) { (void)host; (void)out; (void)n; return 0; }
void eb_win_center(uint64_t host, float w, float h) { (void)host; (void)w; (void)h; }
void eb_win_put(uint64_t host, float x, float y, float w, float h, int32_t maximized) { (void)host; (void)x; (void)y; (void)w; (void)h; (void)maximized; }
void eb_win_move(uint64_t host, int32_t x, int32_t y) { (void)host; (void)x; (void)y; }
int64_t eb_key_of(int64_t ch) { return ch >= 'A' && ch <= 'Z' ? (ch + 32) | 0x10000 : ch; }
int64_t eb_idle_ms(void) { return g_front ? 0 : 1 << 30; } // in use for as long as it is what one looks at

// What only a phone has, by the numbers of ASK_*: the field typed into, the bars' colours, the player, staying connected.
int64_t eb_phone(int32_t what, int64_t a, int64_t b, const uint8_t *x, size_t xn, const uint8_t *y, size_t yn, const uint8_t *z, size_t zn) {
#define PART(p) ((Part){ p ? p : (const uint8_t *)"", p##n })
    return ask(what, a, b, PART(x), PART(y), PART(z), NULL);
}

// ---------------------------------------------------------------- clipboard

// As Windows hands it over: a header that says where the document lies in what follows.
int64_t eb_clip_html(uint8_t *out, size_t cap) {
    Buf b = { 0 }; char head[128]; int64_t got = 0;
    ask(ASK_PASTE_HTML, 0, 0, NONE, NONE, NONE, &b);
    int h = snprintf(head, sizeof head, "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010zu\r\n", 0, (size_t)0);
    snprintf(head, sizeof head, "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010zu\r\n", h, (size_t)h + b.len);
    if (b.len && (size_t)h + b.len <= cap) { memcpy(out, head, (size_t)h); memcpy(out + h, b.p, b.len); got = (int64_t)((size_t)h + b.len); }
    free(b.p);
    return got;
}
// Documents and pictures alike, copied to where they can be read, a path a line; how long they are, written when they fit.
int64_t eb_clip_files(uint8_t *out, size_t cap) {
    static Buf had; // it is asked how long first
    if (!had.len) ask(ASK_PASTE_FILES, 0, 0, NONE, NONE, NONE, &had);
    size_t n = had.len;
    if (n <= cap) { if (n) memcpy(out, had.p, n); free(had.p); had = (Buf){ 0 }; }
    return (int64_t)n;
}
int32_t eb_clip_picture(const uint8_t *path, size_t n) { (void)path; (void)n; return 0; } // it came with the files
void eb_clip_put_file(const uint8_t *path, size_t n) { ask(ASK_COPY_PICTURE, 0, 0, (Part){ path, n }, NONE, NONE, NULL); } // lent from there: it stays until the cache is cleaned

// ---------------------------------------------------------------- notifications, staying in touch

void eb_toast(const uint8_t *id, size_t in, const uint8_t *group, size_t gn, const uint8_t *title, size_t tn, const uint8_t *body, size_t bn) {
    Buf w = { 0 };
    for (size_t i = 0; i < tn; i++) buf_add(&w, title[i] == '\n' ? (const uint8_t *)" " : title + i, 1);
    buf_add(&w, "\n", 1); buf_add(&w, body, bn);
    ask(ASK_NOTIFY, 0, 0, (Part){ id ? id : (const uint8_t *)"", in }, (Part){ group ? group : (const uint8_t *)"", gn }, (Part){ w.p, w.len }, NULL);
    free(w.p);
}
void eb_toast_clear(const uint8_t *group, size_t n) { ask(ASK_NOTIFY_CLEAR, 0, 0, (Part){ group, n }, NONE, NONE, NULL); }
int32_t eb_toasts_blocked(void) { return (int32_t)ask(ASK_SILENCED, 0, 0, NONE, NONE, NONE, NULL); }
void eb_badge(const uint8_t *l, size_t ln, const uint8_t *t, size_t tn, int32_t state, int32_t pop) { (void)l; (void)ln; (void)t; (void)tn; (void)state; (void)pop; } // the launcher counts notifications itself
void eb_sound(const uint8_t *s, size_t n) { (void)s; (void)n; } // a notification brings its own
void eb_shell_start(const uint8_t *icon, size_t n) { (void)icon; (void)n; }
void eb_shell_stop(void) {}
int32_t eb_tray_up(void) { return 0; }
void eb_tray_menu(const uint8_t *s, size_t n) { (void)s; (void)n; }
int32_t eb_autostart(int32_t set) { (void)set; return 0; }
void eb_no_window(void) {}
int64_t eb_spawn(const uint8_t *args, size_t n) { (void)args; (void)n; return 0; }
int32_t eb_close_after(int64_t pid) { (void)pid; return 0; }
char *copy_words(void) { return NULL; } // there is never a second copy to talk to
const char *run_dir(void) { const char *s = getenv("XDG_CACHE_HOME"); return s ? s : "."; }

// ---------------------------------------------------------------- time, names, folders

int32_t eb_click_ms(void) { return 500; }
int32_t eb_animations(void) { return (int32_t)ask(ASK_ANIMATIONS, 0, 0, NONE, NONE, NONE, NULL); }
int32_t eb_zone_offset(const uint8_t *zone, size_t n, int64_t ms) { return n ? (int32_t)ask(ASK_ZONE, ms, 0, (Part){ zone, n }, NONE, NONE, NULL) : eb_utc_offset(ms); }
static int64_t words(int what, uint8_t *out, size_t n) { Buf b = { 0 }; ask(what, 0, 0, NONE, NONE, NONE, &b); int64_t k = b.len && b.len <= n ? (int64_t)b.len : 0; if (k) memcpy(out, b.p, b.len); free(b.p); return k; }
int64_t eb_zone_name(uint8_t *out, size_t n) { return words(ASK_ZONE_NAME, out, n); }
int64_t eb_os_name(uint8_t *out, size_t n) { return words(ASK_OS, out, n); }
int64_t eb_folder(int32_t which, uint8_t *out, size_t n) {
    char p[4096];
    if (which == 0) return give(getenv("HOME"), out, n);
    if (which == 1) return give(run_dir(), out, n);
    if (which != 2) return 0;
    // A download comes here first and moves on into the phone's Downloads (ASK_SAVED).
    snprintf(p, sizeof p, "%s/downloads", run_dir()); mkdir(p, 0700);
    return give(p, out, n);
}
const char *exe_path(void) { return ""; }
int32_t eb_update_ready(void) { return 1; }
bool update_put(const uint8_t *p, size_t n, bool asked) { return ask(ASK_INSTALL, asked, 0, (Part){ p, n }, NONE, NONE, NULL) != 0; } // Update.java
void sha1(const void *p, size_t n, uint8_t out[20]) { Buf b = { 0 }; ask(ASK_SHA1, 0, 0, (Part){ p, n }, NONE, NONE, &b); if (b.len == 20) memcpy(out, b.p, 20); else memset(out, 0, 20); free(b.p); }
bool proxy_of(const char *url, char *out, size_t cap) { (void)url; (void)out; (void)cap; return false; } // Java's connections find it themselves
// The session's file is in the app's own folder, which no other app reads: the token stays in it.
int64_t eb_cred_get(const uint8_t *a, size_t an, uint8_t *out, size_t n) { (void)a; (void)an; (void)out; (void)n; return 0; }
int32_t eb_cred_put(const uint8_t *a, size_t an, const uint8_t *s, size_t n) { (void)a; (void)an; (void)s; (void)n; return 0; }
// The phone's keyboard looks after the spelling.
int32_t eb_spell_ok(const uint8_t *w, size_t n) { (void)w; (void)n; return 1; }
int64_t eb_spell_suggest(const uint8_t *w, size_t n, uint8_t *out, size_t cap) { (void)w; (void)n; (void)out; (void)cap; return 0; }
void eb_spell_add(const uint8_t *w, size_t n) { (void)w; (void)n; }
int64_t eb_tools_list(uint8_t *out, size_t cap) { (void)out; (void)cap; return 0; } // the Mac's Writing Tools
void eb_tools_open(int64_t tag, int64_t box, const uint8_t *s, size_t n, int64_t a, int64_t b) { (void)tag; (void)box; (void)s; (void)n; (void)a; (void)b; }

// ---------------------------------------------------------------- files for and from other apps

int32_t eb_open(const uint8_t *what, size_t n, int32_t reveal) { return reveal ? 1 : (int32_t)ask(ASK_OPEN, 0, 0, (Part){ what, n }, NONE, NONE, NULL); } // to show a file: it is told to have been saved instead
void eb_mark_downloaded(const uint8_t *path, size_t n) { (void)path; (void)n; }
void eb_pick_files(int64_t id, uint64_t host, int32_t many) { (void)host; ask(ASK_PICK, id, many, NONE, NONE, NONE, NULL); }
// There is no asking where to: everything goes into Downloads.
void eb_save_as(int64_t id, uint64_t host, const uint8_t *dir, size_t dn, const uint8_t *name, size_t nn) {
    Buf p = { 0 }; (void)host;
    if (nn) { buf_add(&p, dir, dn); buf_add(&p, "/", 1); buf_add(&p, name, nn); buf_add(&p, "\n", 1); }
    eb_push(EB_HTTP, id, 200, 0, (int64_t)p.len, p.p, p.len);
}

// ---------------------------------------------------------------- what the app has other ways for on a phone: the browser, the full-screen player

void eb_web_open(int64_t id, uint64_t host, const uint8_t *page, size_t pn, const uint8_t *url, size_t un, const uint8_t *headers, size_t hn, const uint8_t *mime, size_t mn,
                 const uint8_t *cookies, size_t cn, const uint8_t *dir, size_t dn, uint32_t bg) {
    (void)host; (void)page; (void)pn; (void)url; (void)un; (void)headers; (void)hn; (void)mime; (void)mn; (void)cookies; (void)cn; (void)dir; (void)dn; (void)bg;
    eb_push(EB_WEB, id, 1, 0, 0, NULL, 0);
}
void eb_web_place(int64_t id, int32_t x, int32_t y, int32_t w, int32_t h) { (void)id; (void)x; (void)y; (void)w; (void)h; }
void eb_web_close(int64_t id) { (void)id; }
void eb_film_open(int64_t id, const uint8_t *u, size_t un, const uint8_t *h, size_t hn, int32_t w, int32_t hh) { (void)id; (void)u; (void)un; (void)h; (void)hn; (void)w; (void)hh; }
void eb_film_do(int64_t id, int32_t what, double a) { (void)id; (void)what; (void)a; }
void eb_film_box(int64_t id, int32_t w, int32_t h) { (void)id; (void)w; (void)h; }
void eb_film_close(int64_t id) { (void)id; }
