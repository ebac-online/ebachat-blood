// EBAChat's Linux layer, on top of ../unix: the window, the clipboard, the system's folders and names.
#include "eb.h"
#include "pack.h"
#include <sys/mman.h>
#include <ctype.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/utsname.h>

// ---------------------------------------------------------------- the window

void os_wake(uint64_t host) { ui_linux_wake(host); }
static void news(int32_t what, int64_t a, int64_t b, int64_t c, const uint8_t *data, size_t n) {
    if (what == 1) eb_push(EB_ACTIVE, 0, a, 0, 0, NULL, 0);
    else if (what == 2) eb_push(EB_PLACED, 0, a, b, c, NULL, 0);
    else if (what == 3) {
        Buf paths = { 0 };
        char *list = a == 2 ? dup8(data, n) : NULL, *save = NULL;
        for (char *l = list ? strtok_r(list, "\r\n", &save) : NULL; l; l = strtok_r(NULL, "\r\n", &save)) {
            char *p = l[0] == '#' ? NULL : g_filename_from_uri(l, NULL, NULL);
            if (p) { buf_add(&paths, p, strlen(p)); buf_add(&paths, "\n", 1); }
            g_free(p);
        }
        free(list);
        // Something that is no file of this computer: as if it had left again.
        eb_push(EB_DROP, 0, a == 2 && !paths.len ? 0 : a, b, c, paths.p, paths.len);
    }
}

// Before the first window.
void eb_init(void) {
    signal(SIGPIPE, SIG_IGN);
    ui_linux_on_news(news);
    ebac_ui_file = pack_font;
    desk_init();
}
// A window opened: main 1 for the app's first one, whose thread the results wake.
void eb_window(uint64_t host, int32_t main) { if (main) host_set(host); desk_window(host); }
void eb_max_button(int32_t x, int32_t y, int32_t w, int32_t h) { (void)x; (void)y; (void)w; (void)h; }

int64_t eb_phone(int32_t what, int64_t a, int64_t b, const uint8_t *x, size_t xn, const uint8_t *y, size_t yn, const uint8_t *z, size_t zn) { (void)what; (void)a; (void)b; (void)x; (void)xn; (void)y; (void)yn; (void)z; (void)zn; return 0; } // native/android
int64_t eb_win(uint64_t host, int32_t cmd, int64_t a) {
    if (cmd == EB_W_FLASH) { desk_flash(a != 0); return 1; }
    // A test copy takes nobody's keyboard, but its window is the only one on a screen made for it.
    return ui_linux_win(host, cmd, a);
}
int32_t eb_win_place(uint64_t host, float *out, size_t n) { return n >= 5 && ui_linux_place(host, out); }
void eb_win_center(uint64_t host, float w, float h) { ui_linux_put(host, 0, 0, w, h, false); } // the window manager centres it
void eb_win_put(uint64_t host, float x, float y, float w, float h, int32_t maximized) {
    if (w <= 0) ui_linux_put(host, 0, 0, 1280, 820, false);
    else ui_linux_put(host, x, y, w < 640 ? 640 : w, h < 400 ? 400 : h, maximized != 0);
}
void eb_win_move(uint64_t host, int32_t x, int32_t y) { (void)host; (void)x; (void)y; } // only the tray's menu on Windows asks

// The key that types `ch` on the layout in use, letters as their small Latin ones; bit 16: Shift is down.
int64_t eb_key_of(int64_t ch) {
    bool shift = false;
    uint32_t k = ui_linux_key_of(eb_host(), (uint32_t)ch, &shift);
    return (k & 0xFFFF) | (shift ? 0x10000 : 0);
}
int64_t eb_idle_ms(void) {
    int64_t t = ui_linux_idle_ms(eb_host());
    if (t < 0) t = desk_idle_ms();
    return t < 0 ? ui_linux_quiet_ms(eb_host()) : t; // where nobody tells, using this window is what counts
}

// ---------------------------------------------------------------- clipboard

static uint8_t *clip(const char *const *mimes, size_t *n) { *n = 0; return ui_linux_clip_get(eb_host(), mimes, n); }

// As Windows hands it over: a header that says where the document lies in what follows.
int64_t eb_clip_html(uint8_t *out, size_t cap) {
    size_t n; uint8_t *p = clip((const char *const[]){ "text/html", NULL }, &n);
    if (!p) return 0;
    if (n > 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) { // some programs give it as UTF-16
        gsize k = 0; char *u = g_convert((const char *)p, (gssize)n, "UTF-8", "UTF-16", NULL, &k, NULL);
        free(p);
        p = u ? (uint8_t *)dup8((const uint8_t *)u, k) : NULL; n = k; g_free(u);
        if (!p) return 0;
    }
    char head[128];
    int h = snprintf(head, sizeof head, "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010zu\r\n", 0, (size_t)0);
    snprintf(head, sizeof head, "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010zu\r\n", h, (size_t)h + n);
    int64_t got = 0;
    if ((size_t)h + n <= cap) { memcpy(out, head, (size_t)h); memcpy(out + h, p, n); got = (int64_t)((size_t)h + n); }
    free(p);
    return got;
}
// The copied files' paths, one a line; how long they are, written when they fit.
int64_t eb_clip_files(uint8_t *out, size_t cap) {
    size_t n; uint8_t *p = clip((const char *const[]){ "text/uri-list", NULL }, &n);
    char *list = p ? dup8(p, n) : NULL, *save = NULL; Buf b = { 0 };
    for (char *l = list ? strtok_r(list, "\r\n", &save) : NULL; l; l = strtok_r(NULL, "\r\n", &save)) {
        char *f = l[0] == '#' ? NULL : g_filename_from_uri(l, NULL, NULL);
        if (f) { buf_add(&b, f, strlen(f)); buf_add(&b, "\n", 1); }
        g_free(f);
    }
    if (b.len && b.len <= cap) memcpy(out, b.p, b.len);
    free(list); free(p); free(b.p);
    return (int64_t)b.len;
}
// A copied picture (a screenshot), written as a PNG at path. 1 when there was one.
int32_t eb_clip_picture(const uint8_t *path, size_t pn) {
    size_t n; uint8_t *p = clip((const char *const[]){ "image/png", NULL }, &n);
    Buf png = { p, n, n };
    if (!p && (p = clip((const char *const[]){ "image/jpeg", "image/bmp", "image/webp", "image/tiff", NULL }, &n))) { png = (Buf){ 0 }; pic_to_png(p, n, &png); free(p); }
    char *to = dup8(path, pn);
    bool ok = png.len && to && file_put(to, png.p, png.len);
    free(to); free(png.p);
    return ok;
}
int32_t eb_clip_put_picture(const uint8_t *rgba, size_t n, uint32_t w, uint32_t h, const uint8_t *png, size_t png_n) {
    (void)rgba; (void)n; (void)w; (void)h;
    if (!png_n) return 0;
    ui_linux_clip_set(eb_host(), &(UiLinuxClip){ "image/png", png, png_n }, 1);
    return 1;
}
// The picture file at path onto the clipboard, as PNG at its own size. On a pool thread: big ones take a while.
static void clip_file_job(void *a) {
    char *path = a; Buf b = { 0 }, png = { 0 };
    if (file_get(path, &b)) {
        if (b.len > 4 && !memcmp(b.p, "\x89PNG", 4)) eb_clip_put_picture(NULL, 0, 0, 0, b.p, b.len);
        else if (pic_to_png(b.p, b.len, &png)) eb_clip_put_picture(NULL, 0, 0, 0, png.p, png.len);
        unlink(path);
    }
    free(b.p); free(png.p); free(path);
}
void eb_clip_put_file(const uint8_t *path, size_t pn) { char *p = dup8(path, pn); if (p && !eb_run(0, clip_file_job, p)) free(p); }

// ---------------------------------------------------------------- time

// INT32_MIN: there is no such zone.
int32_t eb_zone_offset(const uint8_t *zone, size_t n, int64_t ms) {
    static char *had; static GTimeZone *tz; // the UI thread's; a list asks for the same few again and again
    char *z = n ? dup8(zone, n) : NULL;
    if (!z) return eb_utc_offset(ms);
    if (!had || strcmp(had, z)) {
        if (tz) g_time_zone_unref(tz);
        // GLib would take "+03" and other rules too: a zone is a name of the time zone database.
        tz = strstr(z, "..") || z[0] == '/' || !(isalpha((unsigned char)z[0])) ? NULL : g_time_zone_new_identifier(z);
        free(had); had = z;
    } else free(z);
    if (!tz) return INT32_MIN;
    int i = g_time_zone_find_interval(tz, G_TIME_TYPE_UNIVERSAL, ms >= 0 ? ms / 1000 : (ms - 999) / 1000);
    return i < 0 ? 0 : g_time_zone_get_offset(tz, i);
}
int64_t eb_zone_name(uint8_t *out, size_t n) {
    GTimeZone *t = g_time_zone_new_local();
    int64_t k = give(g_time_zone_get_identifier(t), out, n);
    g_time_zone_unref(t);
    return k;
}
// ---------------------------------------------------------------- files

const char *exe_path(void) {
    static char p[4096]; // the first call is the UI thread's, before any other thread
    if (!p[0]) {
        ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
        p[n > 0 ? n : 0] = 0;
        char *gone = strstr(p, " (deleted)"); // replaced by an update while it runs
        if (gone && !gone[10]) *gone = 0;
    }
    return p;
}
const char *app_id(void) { const char *s = strrchr(exe_path(), '/'); return s && s[1] ? s + 1 : "ebachat-blood"; }
int64_t eb_folder(int32_t which, uint8_t *out, size_t n) {
    switch (which) {
        case 0: return give(g_get_home_dir(), out, n);
        case 1: return give(g_get_user_cache_dir(), out, n);
        case 2: {
            const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD); char own[4096];
            if (!d) { snprintf(own, sizeof own, "%s/Downloads", g_get_home_dir()); d = own; }
            g_mkdir_with_parents(d, 0755);
            return give(d, out, n); }
        case 3: return give(exe_path(), out, n);
    }
    return 0;
}

// 1: this program's file can be replaced by a newer one, 0: its folder is closed to us, -1: a development build, never updated.
int32_t eb_update_ready(void) {
    if (!pack_there()) return -1;
    char *d = g_path_get_dirname(exe_path()); bool ok = !access(d, W_OK); g_free(d);
    return ok;
}
// The program that runs keeps the file it was started from, though it has no name any more.
bool update_put(const uint8_t *p, size_t n, bool asked) {
    (void)asked;
    char fresh[4200]; struct stat st; snprintf(fresh, sizeof fresh, "%s.new", exe_path());
    bool ok = !stat(exe_path(), &st) && file_put(fresh, p, n) && !chmod(fresh, (st.st_mode & 0777) | S_IXUSR) && !rename(fresh, exe_path());
    if (!ok) unlink(fresh);
    return ok;
}

// A library of ours: it comes out of the program, and the memory it is unpacked to stands in for its file.
void *own_lib(const char *name) {
    Buf b = { 0 }; char path[4600]; snprintf(path, sizeof path, "linux/%s", name);
    if (!asset_get(path, &b)) { fprintf(stderr, "%s: not in the program\n", name); return NULL; }
    int f = memfd_create(name, 0x0010u | MFD_CLOEXEC); // MFD_EXEC: newer systems want it said
    if (f < 0) f = memfd_create(name, MFD_CLOEXEC);
    void *l = NULL; const char *why = "no memory file";
    if (f >= 0) {
        size_t at = 0; ssize_t k = 0;
        while (at < b.len && ((k = write(f, b.p + at, b.len - at)) > 0 || (k < 0 && errno == EINTR))) if (k > 0) at += (size_t)k;
        snprintf(path, sizeof path, "/proc/self/fd/%d", f);
        if (at == b.len && !(l = dlopen(path, RTLD_NOW))) why = dlerror();
        // It stays open: the loader takes a second library at the same path for the first one.
        if (!l) close(f);
    }
    if (!l) { // where programs may not run from memory: a file for as long as it takes to load
        snprintf(path, sizeof path, "%s/ebachat-blood/%s.%d", g_get_user_cache_dir(), name, (int)getpid());
        if (file_put(path, b.p, b.len)) { if (!(l = dlopen(path, RTLD_NOW))) why = dlerror(); unlink(path); }
    }
    if (!l) fprintf(stderr, "%s: %s\n", name, why);
    free(b.p);
    return l;
}
void eb_mark_downloaded(const uint8_t *path, size_t n) { (void)path; (void)n; } // a file that may be run is Windows' worry: here none starts out as a program

// ---------------------------------------------------------------- the system by name

// "Ubuntu 24.04 LTS (Linux 6.8.0, GNOME, wayland)" for the report.
int64_t eb_os_name(uint8_t *out, size_t n) {
    char *name = g_get_os_info(G_OS_INFO_KEY_PRETTY_NAME), all[512]; struct utsname u;
    const char *desk = getenv("XDG_CURRENT_DESKTOP"), *ses = getenv("WAYLAND_DISPLAY") ? "wayland" : "x11";
    if (uname(&u)) strcpy(u.release, "?");
    snprintf(all, sizeof all, "%s (Linux %s%s%s, %s)", name ? name : "Linux", u.release, desk ? ", " : "", desk ? desk : "", ses);
    g_free(name);
    return give(all, out, n);
}
// Pages of the web: Linux has no web view that every system has, so the app shows its own word for it (a card that opens
// the file in the system's player, the page's code) or opens the browser.
void eb_web_open(int64_t id, uint64_t host, const uint8_t *page, size_t pn, const uint8_t *url, size_t un, const uint8_t *headers, size_t hn, const uint8_t *mime, size_t mn,
                 const uint8_t *cookies, size_t cn, const uint8_t *dir, size_t dn, uint32_t bg) {
    (void)host; (void)page; (void)pn; (void)url; (void)un; (void)headers; (void)hn; (void)mime; (void)mn; (void)cookies; (void)cn; (void)dir; (void)dn; (void)bg;
    eb_push(EB_WEB, id, 1, 0, 0, NULL, 0);
}
void eb_web_place(int64_t id, int32_t x, int32_t y, int32_t w, int32_t h) { (void)id; (void)x; (void)y; (void)w; (void)h; }
void eb_web_script(int64_t id, const uint8_t *js, size_t n) { (void)id; (void)js; (void)n; }
void eb_web_close(int64_t id) { (void)id; }

void sha1(const void *p, size_t n, uint8_t out[20]) { gsize k = 20; GChecksum *c = g_checksum_new(G_CHECKSUM_SHA1); g_checksum_update(c, p, (gssize)n); g_checksum_get_digest(c, out, &k); g_checksum_free(c); }
bool proxy_of(const char *url, char *out, size_t cap) { (void)url; (void)out; (void)cap; return false; } // the variables name it, and curl reads those
