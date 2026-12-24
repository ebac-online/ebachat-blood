// The network and the pictures of app/native/{linux,unix} against srv.py (run.sh starts both); tools/mac/build.sh takes it for the
// Mac too. T: the folder of the files, O: where to write.
#include "eb.h"
#ifdef __APPLE__
static void nap(void) { CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.002, false); } // some of it is done on the main thread
#else
#define T "/t"
#define O "/tmp"
static void nap(void) { usleep(2000); }
#endif
#define S(x) (const uint8_t *)(x), strlen(x)
void eb_init(void); int32_t eb_next(int64_t *, size_t); uint64_t eb_data(uint64_t, uint8_t *, size_t);
void eb_http(int64_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, int32_t);
void eb_upload(int64_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t);
void eb_download(int64_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t);
void eb_home(const uint8_t *, size_t); void eb_ws_open(int64_t, const uint8_t *, size_t, const uint8_t *, size_t); int32_t eb_ws_send(const uint8_t *, size_t); void eb_ws_close(void);
void eb_pic(int64_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, uint32_t, uint32_t, int32_t);
int32_t eb_png_write(const uint8_t *, size_t, const uint8_t *, size_t, uint32_t, uint32_t);
int32_t eb_emoji_draw(const uint8_t *, size_t, float, uint32_t, uint32_t, float, uint32_t, uint8_t *, size_t);
void eb_film(int64_t, const uint8_t *, size_t, uint32_t, uint32_t); int32_t eb_film_frame(int64_t, uint32_t, uint8_t *, size_t);
int32_t eb_utc_offset(int64_t); int32_t eb_zone_offset(const uint8_t *, size_t, int64_t); int64_t eb_zone_name(uint8_t *, size_t); int64_t eb_os_name(uint8_t *, size_t); int64_t eb_folder(int32_t, uint8_t *, size_t);
void eb_poster(int64_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, uint32_t, uint32_t); void eb_sound(const uint8_t *, size_t);
static int64_t v[8]; static uint8_t *d; static size_t dn;
static bool take(int ms) { // the next result
    for (int64_t end = mono_ms() + ms; mono_ms() < end; nap()) if (eb_next(v, 8)) {
        free(d); d = calloc(1, (size_t)v[5] + 1); dn = 0;
        for (uint64_t k; dn < (size_t)v[5] && (k = eb_data(dn, d + dn, (size_t)v[5] - dn));) dn += k;
        return true;
    }
    return false;
}
static bool want(int64_t kind, int64_t id, int ms) { while (take(ms)) if (v[0] == kind && v[1] == id) return true; printf("  nothing came for %d/%d\n", (int)kind, (int)id); memset(v, 0, sizeof v); return false; }
static int bad; static void ok(bool y, const char *what) { printf("%s %s\n", y ? "ok  " : "FAIL", what); bad += !y; }
#define B "http://127.0.0.1:8099"
static bool body(const char *t) { return dn == (size_t)v[4] + strlen(t) && !memcmp(d + v[4], t, strlen(t)); }
static void pic(int id, const char *name, int bw, int bh, int fl) { char u[200], c[200]; snprintf(u, 200, B "/%s", name); snprintf(c, 200, O "/c/%d", id); eb_pic(id, S(u), S(""), S(c), (uint32_t)bw, (uint32_t)bh, fl); }
// A film from a server far away, asked for in little parts as WebKit does: it has to come faster than it plays.
static void *closer(void *a) { usleep(100000); ahead_close(a); return NULL; }
static void far_film(void) {
    enum { ALL = 8 << 20, ONE = 65536 }; uint8_t *all = calloc(1, ALL), *b = malloc(ONE), *p = NULL; size_t n; uint64_t total; int k; pthread_t t;
    FILE *f = fopen(T "/big.bin", "rb"); size_t got = f ? fread(all, 1, ALL, f) : 0; if (f) fclose(f);
    int64_t t0 = mono_ms(); for (int i = 0; i < 4; i++) { http_part(40, B "/far/big.bin", "", (uint64_t)i * ONE, ONE, 5000, &p, &n, &total); free(p); } int64_t each = (mono_ms() - t0) / 4;
    Ahead *a = ahead_open(41, B "/far/big.bin", ""); bool same = got == ALL; int64_t worst = 0, first = 0; t0 = mono_ms();
    for (int64_t at = 0; at < ALL; at += k) {
        int64_t t1 = mono_ms(); k = ahead_read(a, at, b, ONE); t1 = mono_ms() - t1;
        if (k <= 0 || memcmp(b, all + at, (size_t)k)) { same = false; break; }
        if (!at) first = t1; else if (t1 > worst) worst = t1;
    }
    int64_t took = mono_ms() - t0; ok(same, "a film read ahead is the file"); ok(took < 5000, "it comes faster than it plays");
    printf("     8 MB in %lld ms, the first part after %lld, the longest wait %lld; one by one %lld ms each\n", (long long)took, (long long)first, (long long)worst, (long long)each);
    t0 = mono_ms(); k = ahead_read(a, 29999990, b, ONE); ok(k == 10 && ahead_size(a) == 30000000 && mono_ms() - t0 < 1500, "its end"); ok(!ahead_read(a, 30000000, b, ONE) && !ahead_read(a, 1ll << 40, b, ONE), "past its end");
    t0 = mono_ms(); pthread_create(&t, NULL, closer, a); k = ahead_read(a, 15000000, b, ONE); ok(k == -1 && mono_ms() - t0 < 1000, "closed while somebody waits"); pthread_join(t, NULL); eb_cancel(41); ahead_drop(a);
    t0 = mono_ms(); a = ahead_open(42, B "/404", ""); k = ahead_read(a, 0, b, ONE); ok(k == -1 && mono_ms() - t0 < 6000, "a film that isn't there"); printf("     told after %lld ms\n", (long long)(mono_ms() - t0)); ahead_close(a); ahead_drop(a);
    free(all); free(b);
}
int main(void) {
    eb_init(); eb_home(S("127.0.0.1"));
    uint8_t t[4096]; int64_t n;
    eb_http(1, S("GET"), S(B "/hello"), S("X-T: да\r\n"), S(""), 5000); want(1, 1, 6000); ok(v[2] == 200 && body("hi да") && strstr((char *)d, "X-Answer: 42"), "GET with a header");
    eb_http(2, S("GET"), S(B "/redir"), S(""), S(""), 5000); want(1, 2, 6000); ok(v[2] == 200 && body("hi -"), "redirect");
    eb_http(3, S("GET"), S(B "/away"), S("Authorization: Bearer s3cret\r\n"), S(""), 5000); want(1, 3, 6000); ok(!strstr((char *)d + v[4], "s3cret"), "a redirect elsewhere takes no token"); printf("     %d %d %s\n", (int)v[2], (int)v[3], d + v[4]);
    eb_http(4, S("GET"), S(B "/loop"), S(""), S(""), 5000); want(1, 4, 6000); ok(v[2] != 200, "endless redirects end");
    eb_http(5, S("GET"), S(B "/404"), S(""), S(""), 5000); want(1, 5, 6000); ok(v[2] == 404 && v[3] == 0 && body("{\"message\":\"no\"}"), "an error's words");
    int64_t at = mono_ms(); eb_http(6, S("GET"), S(B "/slow"), S(""), S(""), 1000); want(1, 6, 6000); ok(v[2] == 0 && v[3] && mono_ms() - at < 2500, "timeout"); printf("     err %d\n", (int)v[3]);
    eb_http(7, S("GET"), S(B "/slow"), S(""), S(""), 10000); usleep(200000); at = mono_ms(); eb_cancel(7); want(1, 7, 6000); ok(v[3] == EB_CANCELLED && mono_ms() - at < 1500, "cancel");
    eb_http(8, S("GET"), S("http://127.0.0.1:1/x"), S(""), S(""), 5000); want(1, 8, 6000); ok(v[2] == 0 && v[3], "nobody there"); printf("     err %d\n", (int)v[3]);
    eb_http(9, S("POST"), S(B "/x"), S("Content-Type: application/json\r\n"), S("{\"a\":1}"), 5000); want(1, 9, 6000); ok(v[2] == 201 && !strncmp((char *)d + v[4], "7 ", 2) && strstr((char *)d + v[4], "application/json"), "POST");
    eb_http(10, S("DELETE"), S(B "/x"), S(""), S(""), 5000); want(1, 10, 6000); ok(v[2] == 201, "DELETE");
    eb_upload(11, S(B "/up"), S("Content-Type: multipart/x\r\n"), S("<pre>"), S(T "/big.bin"), S("<suf>"));
    int prog = 0; while (take(9000) && v[0] != 1) prog += v[0] == 2 && v[1] == 11; char *h = getenv("UP"); ok(v[2] == 201 && prog && h && strstr((char *)d + v[4], h), "upload"); printf("     %d news of it, %s\n", prog, d + v[4]);
    eb_download(12, S(B "/big.bin"), S(""), S(O "/dl/got.bin")); prog = 0; while (take(9000) && v[0] != 1) prog += v[0] == 2; ok(v[2] == 200 && !system("cmp '" T "/big.bin' '" O "/dl/got.bin'"), "download"); printf("     %d news of it, status %d err %d\n", prog, (int)v[2], (int)v[3]);
    uint8_t *p = NULL; size_t len = 0; uint64_t total = 0; int st = http_part(13, B "/big.bin", "", 1000, 5000, 5000, &p, &len, &total); ok(st == 206 && len == 5000 && total == 30000000, "a part"); free(p);
    far_film();
    eb_ws_open(20, S(B "/ws"), S("")); ok(take(5000) && v[0] == 3, "websocket opens"); printf("     kind %d err %d\n", (int)v[0], (int)v[2]);
    ok(want(4, 20, 5000) && dn == 200004 && !memcmp(d, "big:xx", 6), "a long message in pieces"); ok(want(4, 20, 5000) && !strcmp((char *)d, "pong:pp"), "answers a ping");
    eb_ws_send(S("при вет")); ok(want(4, 20, 5000) && !strcmp((char *)d, "echo:при вет"), "sends");
    char *big = malloc(70001); memset(big, 'q', 70000); big[70000] = 0; eb_ws_send(S(big)); ok(want(4, 20, 5000) && dn == 70005, "sends a long one");
    eb_ws_send(S("пока")); ok(want(5, 20, 5000), "is told of its end");
    eb_ws_open(21, S(B "/hello"), S("")); ok(want(5, 21, 5000), "no websocket there");
    static const struct { const char *f; int bw, bh, w, h, W, H, n; } pics[] = { { "a.png", 0, 0, 300, 200, 300, 200, 1 }, { "a.png", 100, 100, 100, 67, 300, 200, 1 }, { "o6.jpg", 0, 0, 200, 300, 200, 300, 1 }, { "a.gif", 0, 0, 60, 40, 60, 40, 3 }, { "a.webp", 0, 0, 300, 200, 300, 200, 1 }, { "an.webp", 0, 0, 60, 40, 60, 40, 3 }, { "a.svg", 0, 0, 200, 100, 100, 50, 1 }, { "a.bmp", 0, 0, 300, 200, 300, 200, 1 } };
    for (int i = 0; i < 8; i++) {
        pic(30 + i, pics[i].f, pics[i].bw, pics[i].bh, 0); bool y = want(6, 30 + i, 5000); int w = (int)(v[2] & 0xffffffff), hh = (int)(v[2] >> 32), W = (int)(v[4] & 0xffffffff), H = (int)(v[4] >> 32);
        ok(y && w == pics[i].w && hh == pics[i].h && W == pics[i].W && H == pics[i].H && v[3] == pics[i].n, pics[i].f); printf("     %dx%d of %dx%d, %d frames, %zu bytes\n", w, hh, W, H, (int)v[3], dn);
        
    }
    pic(50, "junk.png", 0, 0, 0); ok(want(7, 50, 5000), "junk is no picture"); pic(51, "none.png", 0, 0, 0); ok(want(7, 51, 5000) && v[2] == 404, "a missing one");
    pic(30, "none.png", 0, 0, 0); ok(want(6, 30, 5000), "from the kept file");
    uint8_t *e = calloc(1, 128 * 128 * 4); ok(eb_emoji_draw(S("😀"), 96, 128, 128, 100, 0xff000000, e, 128 * 128 * 4), "an emoji"); free(e);
#ifndef __APPLE__
    Buf png = { 0 }; uint8_t *ic = asset_get("icon.png", &png) ? icon_argb(&png, 64, true) : NULL; ok(ic != NULL, "the tray's icon");
#endif
    ok(eb_zone_offset(S("America/Sao_Paulo"), 1766500000000) == -180 || eb_zone_offset(S("America/Sao_Paulo"), 1766500000000) == -10800, "a zone"); printf("     %d %d\n", eb_zone_offset(S("America/Sao_Paulo"), 1766500000000), eb_utc_offset(1766500000000));
    n = eb_zone_name(t, 4096); printf("     zone %.*s\n", (int)n, t); n = eb_os_name(t, 4096); printf("     os %.*s\n", (int)n, t); for (int i = 0; i < 4; i++) { n = eb_folder(i, t, 4096); printf("     folder %d %.*s\n", i, (int)n, t); }
    eb_poster(60, S(B "/big.bin"), S(""), S(O "/c/60"), 100, 100); ok(want(7, 60, 8000), "noise has no poster");
    static const char *const videos[] = { "v.mp4", "up.mp4", "cut.mp4" };
    for (int i = 0; i < 3; i++) { char u[99], c[99]; snprintf(u, 99, B "/%s", videos[i]); snprintf(c, 99, O "/c/%d", 62 + i); eb_poster(62 + i, S(u), S(""), S(c), 100, 100); ok(want(i < 2 ? 6 : 7, 62 + i, 8000), videos[i]); }
    Buf jpeg = { 0 }; ok(file_get(O "/c/62", &jpeg) && jpeg.len > 40 && !memcmp(jpeg.p + 6, "ebachat-duration=2.000", 22), "a video's length");
#ifndef __APPLE__
    eb_sound(S("sounds/bing.mp3")); Buf raw = { 0 }; for (int i = 0; i < 100 && raw.len < 184320; i++) { usleep(30000); free(raw.p); raw = (Buf){ 0 }; file_get("/tmp/sound.raw", &raw); }
    int loud = 0; for (size_t i = 0; i + 1 < raw.len; i += 2) { int s = abs((int16_t)(raw.p[i] | raw.p[i + 1] << 8)); if (s > loud) loud = s; } ok(raw.len == 184320 && loud > 11000 && loud < 12000, "a notification's sound"); printf("     %zu bytes, peak %d\n", raw.len, loud);
#endif
    printf("%d bad\n", bad); return bad != 0;
}
