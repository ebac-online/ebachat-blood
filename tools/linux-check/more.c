// PDF, spelling, the player and the keyring of app/native/linux with the libraries the program carries; run.sh starts it.
#include "eb.h"
#include <math.h>
#define S(x) (const uint8_t *)(x), strlen(x)
void eb_init(void); int32_t eb_next(int64_t *, size_t); uint64_t eb_data(uint64_t, uint8_t *, size_t); void eb_home(const uint8_t *, size_t);
void eb_pdf_open(int64_t, const uint8_t *, size_t); void eb_pdf_page(int64_t, uint32_t, uint32_t, uint32_t); void eb_pdf_close(int64_t);
int32_t eb_spell_ok(const uint8_t *, size_t); int64_t eb_spell_suggest(const uint8_t *, size_t, uint8_t *, size_t); void eb_spell_add(const uint8_t *, size_t);
void eb_film_open(int64_t, const uint8_t *, size_t, const uint8_t *, size_t, int32_t, int32_t); void eb_film_do(int64_t, int32_t, double); void eb_film_box(int64_t, int32_t, int32_t); void eb_film_close(int64_t);
int32_t eb_shell_identity(int32_t); void eb_shell_start(const uint8_t *, size_t); int64_t eb_cred_get(const uint8_t *, size_t, uint8_t *, size_t); int32_t eb_cred_put(const uint8_t *, size_t, const uint8_t *, size_t);
static int64_t v[8]; static uint8_t *d; static size_t dn;
static bool take(int ms) {
    for (int64_t end = mono_ms() + ms; mono_ms() < end; usleep(1000)) if (eb_next(v, 8)) {
        free(d); d = calloc(1, (size_t)v[5] + 1); dn = 0;
        for (uint64_t k; dn < (size_t)v[5] && (k = eb_data(dn, d + dn, (size_t)v[5] - dn));) dn += k;
        return true;
    }
    return false;
}
static bool want(int64_t kind, int64_t what, int ms) { for (int64_t end = mono_ms() + ms; mono_ms() < end;) if (take(50) && v[0] == kind && (what < 0 || v[2] == what)) return true; printf("  nothing came for %d/%d\n", (int)kind, (int)what); memset(v, 0, sizeof v); return false; }
static int bad; static void ok(bool y, const char *what) { printf("%s %s\n", y ? "ok  " : "FAIL", what); bad += !y; }
static bool has(const uint8_t *t, int64_t n, const char *w) { size_t k = strlen(w); for (int64_t i = 0; i + (int64_t)k < n; i++) if ((!i || t[i - 1] == '\n') && !memcmp(t + i, w, k) && t[i + (int64_t)k] == '\n') return true; return false; }
#define B "http://127.0.0.1:8099/"
static double picture(int ms) { return want(EB_FILM, 2, ms) ? (eb_film_do(v[1], 4, 0), (double)v[4] / 1000) : -1; }

static void player(void) {
    ok(film_ready(), "the player's library");
    eb_film_open(80, S(B "talk.mp4"), S(""), 640, 360);
    ok(want(EB_FILM, 1, 5000) && v[3] == (160LL << 32 | 90) && v[4] > 3900 && v[4] < 4200, "a video opens"); printf("     %d ms\n", (int)v[4]);
    ok(picture(3000) == 0 && dn == 160 * 90 * 4 && v[3] == (160LL << 32 | 90), "its first picture, paused"); ok(picture(300) < 0, "no more of them until it plays");
    eb_film_do(80, 1, 1); int64_t t0 = 0, t1 = 0; double first = 0, worst = 0, last = 0; int n = 0; bool end = false;
    for (int64_t stop = mono_ms() + 8000; !end && mono_ms() < stop;) {
        if (!take(50) || v[0] != EB_FILM) continue;
        if (v[2] == 3 && v[3] == 3) { end = true; t1 = mono_ms(); }
        if (v[2] != 2) continue;
        eb_film_do(80, 4, 0); last = (double)v[4] / 1000; n++;
        if (last < 0.5) continue; // the sound server is still waking up
        if (!t0) { t0 = mono_ms(); first = last; }
        double off = fabs((double)(mono_ms() - t0) / 1000 - (last - first)); if (off > worst) worst = off;
    }
    ok(end && n > 85 && last > 3.9, "it plays to its end"); ok(worst < 0.1, "at its own pace"); printf("     %d pictures, the last at %.2f, off by %.0f ms at most, %.2f s from 0.5 to the end\n", n, last, worst * 1000, (double)(t1 - t0) / 1000);
    eb_film_do(80, 2, 2.5); double p = picture(3000); ok(p > 2.45 && p < 2.6, "a jump"); printf("     to %.2f\n", p);
    eb_film_do(80, 1, 1); usleep(400000); eb_film_do(80, 1, 0); while (take(100)) {} eb_film_do(80, 4, 0); eb_film_do(80, 4, 0); ok(picture(300) < 0, "stops");
    eb_film_box(80, 80, 45); ok(picture(3000) > 2.6 && dn == 80 * 45 * 4, "a smaller window"); eb_film_close(80);
    eb_film_open(81, S(B "sounds/bing.mp3"), S(""), 640, 360); ok(want(EB_FILM, 1, 5000) && v[3] == 0 && v[4] > 500, "sound alone"); printf("     %d ms\n", (int)v[4]);
    eb_film_do(81, 1, 1); bool over = false; for (int64_t stop = mono_ms() + 4000; !over && mono_ms() < stop;) over = take(50) && v[0] == EB_FILM && v[2] == 3 && v[3] == 3; ok(over, "it plays, too"); eb_film_close(81);
    static const char *const no[] = { "big.bin", "cut.mp4", "none.mp4" };
    for (int i = 0; i < 3; i++) { char u[99]; snprintf(u, 99, B "%s", no[i]); eb_film_open(82 + i, S(u), S(""), 640, 360); ok(want(EB_FILM, 4, 15000), no[i]); eb_film_close(82 + i); }
    for (int i = 0; i < 30; i++) { eb_film_open(100 + i, S(B "talk.mp4"), S(""), 640, 360); usleep((useconds_t)(i * 3000)); eb_film_do(100 + i, 1, 1); eb_film_do(100 + i, 2, i * 0.1); eb_film_close(100 + i); }
    usleep(500000); ok(true, "opened and closed at once, thirty times");
}
static void pdf(void) {
    eb_pdf_open(61, S("/t/a.pdf")); ok(want(EB_PDF, 1, 5000) && v[3] == 2 && dn == 16 && ((float *)(void *)d)[0] == 200 && ((float *)(void *)d)[3] == 50, "a PDF's pages");
    eb_pdf_page(61, 0, 400, 200); ok(want(EB_PDF, 2, 5000) && dn == 400 * 200 * 4 && d[(100 * 400 + 100) * 4] > 200 && d[(100 * 400 + 100) * 4 + 2] < 60 && d[(100 * 400 + 300) * 4 + 2] == 255, "a page is drawn, red is red");
    eb_pdf_close(61); eb_pdf_open(62, S("/tmp/x/junk.pdf")); ok(want(EB_PDF, 1, 5000) && v[3] == 0, "junk is no PDF"); eb_pdf_close(62);
}
static void spelling(void) {
    uint8_t t[4096]; int64_t n, at = mono_ms();
    ok(eb_spell_ok(S("слово")) == -1 && want(EB_SPELL, -1, 5000), "the dictionaries are read"); printf("     in %d ms\n", (int)(mono_ms() - at));
    static const char *const yes[] = { "привет", "Ёлка", "hello", "obrigado", "gracias", "não", "mañana", "12" }, *const no[] = { "превет", "helo", "obrigdao" };
    for (int i = 0; i < 8; i++) if (eb_spell_ok(S(yes[i])) != 1) { ok(false, yes[i]); }
    for (int i = 0; i < 3; i++) if (eb_spell_ok(S(no[i])) != 0) { ok(false, no[i]); }
    n = eb_spell_suggest(S("превет"), t, 4096); ok(has(t, n, "привет"), "suggests a word"); n = eb_spell_suggest(S("helo"), t, 4096); ok(has(t, n, "hello"), "and an English one");
    ok(!eb_spell_ok(S("ебачат")), "a word nobody knows"); eb_spell_add(S("ебачат")); ok(eb_spell_ok(S("ебачат")) == 1 && !system("grep -qx ебачат ~/.local/share/ebachat-blood/words.txt"), "is learned");
}
static void keyring(void) {
    uint8_t t[100] = { 0 }; ok(eb_shell_identity(0) && (eb_shell_start(S("")), eb_cred_get(S("me"), t, 100)) == 0, "nothing in the keyring yet");
    ok(eb_cred_put(S("me"), S("t0ken")) == 1 && eb_cred_get(S("me"), t, 100) == 5 && !memcmp(t, "t0ken", 5), "keeps a token");
    ok(eb_cred_put(S("me"), S("other")) == 1 && eb_cred_get(S("me"), t, 100) == 5 && !memcmp(t, "other", 5) && eb_cred_get(S("you"), t, 100) == 0, "a new one in its place");
    eb_cred_get(S("me"), t, 100); eb_cred_put(S("me"), S("")); ok(eb_cred_get(S("me"), t, 100) == 0, "forgets it");
}
int main(int n, char **a) {
    eb_init(); eb_home(S("127.0.0.1"));
    if (n > 1 && !strcmp(a[1], "keyring")) keyring(); else if (n > 1) player(); else { pdf(); spelling(); }
    printf("%d bad\n", bad); return bad != 0;
}
