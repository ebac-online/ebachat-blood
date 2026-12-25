// Sounds, PDF, spelling and the token. The libraries that do the work are in the program itself (assets/linux,
// tools/libs.sh) and are loaded when they are first needed; only the sound's way out is the system's own.
// What somebody sent is read on the pool: a file these can't make sense of gives no picture.
#include "eb.h"
#include <ctype.h>
#include <gio/gio.h>
#include <math.h>

typedef struct { const char *name; void *to; } Sym;
static bool lib(void *l, const Sym *f, size_t n) {
    bool ok = l != NULL;
    for (size_t i = 0; l && i < n; i++) { void *p = dlsym(l, f[i].name); ok = ok && p; memcpy(f[i].to, &p, sizeof p); }
    return ok;
}
#define LIB(from, ...) lib(from, (const Sym[]){ __VA_ARGS__ }, sizeof((const Sym[]){ __VA_ARGS__ }) / sizeof(Sym))
#define ONCE(fn) do { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, fn); } while (0)

// ---------------------------------------------------------------- a notification's sound

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "../minimp3.h" // github.com/lieff/minimp3, CC0, untouched

#define SOUND_MAX (48000 * 10) // ten seconds: these are short
typedef struct { int16_t *p; size_t n; int hz, channels; } Pcm; // n: moments, a sample a channel each
static Pcm mp3(const Buf *f) {
    Pcm s = { 0 }; mp3dec_t d; int16_t part[MINIMP3_MAX_SAMPLES_PER_FRAME]; mp3dec_frame_info_t i; Buf all = { 0 };
    mp3dec_init(&d);
    for (size_t at = 0; at < f->len && s.n < SOUND_MAX; at += (size_t)i.frame_bytes) {
        size_t left = f->len - at;
        int n = mp3dec_decode_frame(&d, f->p + at, left > 1 << 20 ? 1 << 20 : (int)left, part, &i);
        if (!i.frame_bytes) break;
        if (!n) continue;
        if (!s.hz) { s.hz = i.hz; s.channels = i.channels; }
        if (i.hz != s.hz || i.channels != s.channels || !buf_add(&all, part, (size_t)n * (size_t)i.channels * 2)) break;
        s.n += (size_t)n;
    }
    s.p = (int16_t *)(void *)all.p;
    return s;
}
// The sound server's simple door (PulseAudio's, PipeWire answers it too), or ALSA when there is none.
static struct { void *(*new)(const char *, const char *, int, const char *, const char *, const void *, const void *, const void *, int *); int (*put)(void *, const void *, size_t, int *), (*drain)(void *, int *); void (*end)(void *); uint64_t (*late)(void *, int *); bool ok; } PA;
static struct { int (*open)(void **, const char *, int, int), (*set)(void *, int, int, unsigned, unsigned, int, unsigned), (*recover)(void *, int, int), (*drain)(void *), (*end)(void *), (*delay)(void *, long *); long (*put)(void *, const void *, unsigned long); bool ok; } AL;
static void sound_load(void) {
    PA.ok = LIB(dlopen("libpulse-simple.so.0", RTLD_NOW), { "pa_simple_new", &PA.new }, { "pa_simple_write", &PA.put }, { "pa_simple_drain", &PA.drain }, { "pa_simple_free", &PA.end }, { "pa_simple_get_latency", &PA.late });
    AL.ok = LIB(dlopen("libasound.so.2", RTLD_NOW), { "snd_pcm_open", &AL.open }, { "snd_pcm_set_params", &AL.set }, { "snd_pcm_writei", &AL.put }, { "snd_pcm_recover", &AL.recover }, { "snd_pcm_drain", &AL.drain }, { "snd_pcm_close", &AL.end }, { "snd_pcm_delay", &AL.delay });
}
// ahead: how many seconds of it wait in the device.
bool sound_open(SoundOut *o, int hz, int channels, double ahead) {
    ONCE(sound_load);
    struct { int format; uint32_t rate; uint8_t channels; } spec = { 3, (uint32_t)hz, (uint8_t)channels }; // PA_SAMPLE_S16LE
    struct { uint32_t max, target, start, least, record; } room = { UINT32_MAX, (uint32_t)(hz * ahead) * (uint32_t)channels * 2, (uint32_t)(hz / 50) * (uint32_t)channels * 2, UINT32_MAX, UINT32_MAX };
    *o = (SoundOut){ .hz = hz, .channels = channels };
    if (PA.ok && (o->h = PA.new(NULL, "EBAChat", 1, NULL, "EBAChat", &spec, NULL, &room, NULL))) { o->pulse = true; return true; } // PA_STREAM_PLAYBACK
    if (!AL.ok || AL.open(&o->h, "default", 0, 0) < 0) { o->h = NULL; return false; } // SND_PCM_STREAM_PLAYBACK
    if (AL.set(o->h, 2, 3, (unsigned)channels, (unsigned)hz, 1, (unsigned)(ahead * 1e6)) < 0) sound_close(o); // SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, resampled when it must be
    return o->h != NULL;
}
// Waits until it is taken. left: how many seconds are still to be heard then.
bool sound_write(SoundOut *o, const int16_t *p, size_t n, double *left) {
    *left = 0;
    if (o->pulse) {
        int e = 0; if (PA.put(o->h, p, n * (size_t)o->channels * 2, &e) < 0) return false;
        uint64_t us = PA.late(o->h, &e); if (us < 5000000) *left = (double)us / 1e6;
        return true;
    }
    for (size_t at = 0; at < n;) {
        long k = AL.put(o->h, p + at * (size_t)o->channels, n - at);
        if (k < 0 && AL.recover(o->h, (int)k, 1) < 0) return false;
        if (k > 0) at += (size_t)k;
    }
    long d = 0; if (AL.delay(o->h, &d) >= 0 && d > 0) *left = (double)d / o->hz;
    return true;
}
void sound_rest(SoundOut *o) { if (o->h && o->pulse) PA.drain(o->h, NULL); else if (o->h) { AL.drain(o->h); AL.recover(o->h, -EPIPE, 1); } }
void sound_close(SoundOut *o) { if (o->h && o->pulse) PA.end(o->h); else if (o->h) AL.end(o->h); o->h = NULL; }
static void sound_job(void *a) {
    Buf f = { 0 };
    if (asset_get(a, &f)) { Pcm s = mp3(&f); SoundOut o; double left; if (s.p && s.n && sound_open(&o, s.hz, s.channels, 0.2)) { if (sound_write(&o, s.p, s.n, &left)) sound_rest(&o); sound_close(&o); } free(s.p); }
    free(f.p); free(a);
}
void eb_sound(const uint8_t *name, size_t n) { char *s = eb_speaks() ? dup8(name, n) : NULL; if (s && !eb_run(0, sound_job, s)) free(s); }

// ---------------------------------------------------------------- a video's poster

static void film_load(void) {
    FILM.ok = LIB(own_lib("libfilm.so"), { "film_open", &FILM.open }, { "film_close", &FILM.close }, { "film_about", &FILM.about }, { "film_next", &FILM.next }, { "film_draw", &FILM.draw },
                  { "film_sound", &FILM.sound }, { "film_seek", &FILM.seek }, { "film_poster", &FILM.poster }, { "film_free", &FILM.free });
}
FilmLib FILM;
bool film_ready(void) { ONCE(film_load); return FILM.ok; }

// ---------------------------------------------------------------- PDF

static struct { void (*init)(void); void *(*open)(const char *, const char *); void (*close)(void *); int (*pages)(void *); int (*size)(void *, int, float *); void *(*page)(void *, int); void (*page_close)(void *);
    void *(*bitmap)(int, int, int, void *, int); void (*bitmap_free)(void *); void (*render)(void *, void *, int, int, int, int, int, int); bool ok; } PF;
static void pdfium_load(void) {
    PF.ok = LIB(own_lib("libpdfium.so"), { "FPDF_InitLibrary", &PF.init }, { "FPDF_LoadDocument", &PF.open }, { "FPDF_CloseDocument", &PF.close }, { "FPDF_GetPageCount", &PF.pages }, { "FPDF_GetPageSizeByIndexF", &PF.size },
                { "FPDF_LoadPage", &PF.page }, { "FPDF_ClosePage", &PF.page_close }, { "FPDFBitmap_CreateEx", &PF.bitmap }, { "FPDFBitmap_Destroy", &PF.bitmap_free }, { "FPDF_RenderPageBitmap", &PF.render });
    if (PF.ok) PF.init();
}
bool doc_there(void) { ONCE(pdfium_load); return PF.ok; }
void *doc_open(const char *path, int *pages) { void *d = doc_there() ? PF.open(path, NULL) : NULL; if (d) *pages = PF.pages(d); return d; }
bool doc_size(void *d, int page, float wh[2]) { return PF.size(d, page, wh); }
void doc_close(void *d) { PF.close(d); }
bool doc_draw(void *d, int n, int w, int h, uint8_t *px) {
    void *page = PF.page(d, n), *b = page ? PF.bitmap(w, h, 3, px, w * 4) : NULL; size_t size = (size_t)w * (size_t)h * 4; // FPDFBitmap_BGRx
    memset(px, 255, size); // white paper
    if (b) { PF.render(b, page, 0, 0, w, h, 0, 0x01 | 0x10); PF.bitmap_free(b); } // FPDF_ANNOT, FPDF_REVERSE_BYTE_ORDER
    for (size_t i = 3; i < size; i += 4) px[i] = 255;
    if (page) PF.page_close(page);
    return b != NULL;
}

// ---------------------------------------------------------------- spelling

// Hunspell with the four dictionaries the program carries, the system's own for the user's language when it is none of these,
// and the words the user added. A word is right when any dictionary of its alphabet knows it.
#define MAX_DICTS 6
static struct { void *(*open)(const char *, size_t, const char *, size_t); int (*ok)(void *, const char *); char *(*suggest)(void *, const char *, int); void (*add)(void *, const char *); } HS;
static struct { void *h; bool cyrillic; int alone; } g_dicts[MAX_DICTS]; static int g_dict_n; // under g_spell_mu; alone: words no other one knew
static pthread_mutex_t g_spell_mu = PTHREAD_MUTEX_INITIALIZER; static atomic_int g_spell; // 0 not asked for yet, 1 being read, 2 there
static bool cyrillic(const char *w) { for (; *w; w++) if ((uint8_t)*w >= 0xD0 && (uint8_t)*w <= 0xD4) return true; return false; }
static char *words_path(void) { return g_build_filename(g_get_user_data_dir(), "ebachat-blood", "words.txt", NULL); }
static void dict_add(const Buf *aff, const Buf *dic, bool cy) { if (g_dict_n < MAX_DICTS && (g_dicts[g_dict_n].h = HS.open((char *)aff->p, aff->len, (char *)dic->p, dic->len))) g_dicts[g_dict_n++].cyrillic = cy; }
// ponytail: only a dictionary in UTF-8 and only with a Latin or Cyrillic alphabet; the others would need converting with their flags.
static void system_dict(const char *tag) {
    static const char *const own[] = { "ru", "en", "pt", "es" }; char path[256]; Buf aff = { 0 }, dic = { 0 };
    for (int i = 0; i < 4; i++) if (!strncmp(tag, own[i], 2) && !isalpha((unsigned char)tag[2])) return;
    if (strlen(tag) < 2 || strlen(tag) > 15 || strpbrk(tag, "./@")) return;
    snprintf(path, sizeof path, "/usr/share/hunspell/%s.aff", tag);
    if (file_get(path, &aff) && buf_add(&aff, "", 1) && (strstr((char *)aff.p, "SET UTF-8") || strstr((char *)aff.p, "SET UTF8"))) {
        strcpy(path + strlen(path) - 3, "dic");
        if (file_get(path, &dic)) { static const char *const cy[] = { "uk", "be", "bg", "sr", "mk", "kk", "ky", "mn", "tg", "tt" }; bool c = false; for (int i = 0; i < 10; i++) c |= !strncmp(tag, cy[i], 2); aff.len--; dict_add(&aff, &dic, c); }
    }
    free(aff.p); free(dic.p);
}
static void spell_job(void *u) {
    (void)u;
    pthread_mutex_lock(&g_spell_mu);
    if (LIB(own_lib("libspell.so"), { "spell_open", &HS.open }, { "spell_ok", &HS.ok }, { "spell_suggest", &HS.suggest }, { "spell_add", &HS.add })) {
        const char *own[] = { "en_US", "pt_BR", "es_MX", "ru_RU" }, *first = g_get_language_names()[0];
        for (int i = 1; i < 3; i++) if (!strncmp(first, own[i], 2)) { const char *t = own[0]; own[0] = own[i]; own[i] = t; } // the user's language has the first say
        for (int i = 0; i < 4; i++) {
            Buf aff = { 0 }, dic = { 0 }; char name[64];
            snprintf(name, sizeof name, "spell/%s.aff", own[i]); bool ok = asset_get(name, &aff);
            snprintf(name, sizeof name, "spell/%s.dic", own[i]);
            if (ok && asset_get(name, &dic)) dict_add(&aff, &dic, i == 3);
            free(aff.p); free(dic.p);
        }
        for (const char *const *l = g_get_language_names(); *l && g_dict_n < 5; l++) system_dict(*l);
        char *p = words_path(); Buf b = { 0 };
        if (file_get(p, &b) && buf_add(&b, "", 1)) for (char *w = strtok((char *)b.p, "\n"); w; w = strtok(NULL, "\n")) for (int i = 0; i < g_dict_n; i++) if (g_dicts[i].cyrillic == cyrillic(w)) HS.add(g_dicts[i].h, w);
        free(b.p); g_free(p);
    }
    pthread_mutex_unlock(&g_spell_mu);
    g_spell = 2;
    eb_push(EB_SPELL, 0, 0, 0, 0, NULL, 0);
}
static bool spell_ready(void) {
    int none = 0;
    if (atomic_compare_exchange_strong(&g_spell, &none, 1) && !eb_run(0, spell_job, NULL)) g_spell = 0;
    return g_spell == 2;
}
// 1 right, 0 wrong, -1 not known yet: EB_SPELL comes when the dictionaries are read.
int32_t eb_spell_ok(const uint8_t *word, size_t n) {
    if (!spell_ready()) return -1;
    char *w = dup8(word, n); bool cy = w && cyrillic(w), any = false; int knew = 0, last = 0;
    pthread_mutex_lock(&g_spell_mu);
    for (int i = 0; w && i < g_dict_n; i++) if (g_dicts[i].cyrillic == cy) { any = true; if (HS.ok(g_dicts[i].h, w)) { knew++; last = i; } }
    if (knew == 1) g_dicts[last].alone++;
    pthread_mutex_unlock(&g_spell_mu);
    free(w);
    return knew || !any;
}
int64_t eb_spell_suggest(const uint8_t *word, size_t n, uint8_t *out, size_t cap) {
    if (!spell_ready()) return 0;
    char *w = dup8(word, n); bool cy = w && cyrillic(w); size_t at = 0; int main_ = 0; char *of[MAX_DICTS] = { 0 }, *at_[MAX_DICTS];
    pthread_mutex_lock(&g_spell_mu);
    for (int i = 0; w && i < g_dict_n; i++) if (g_dicts[i].cyrillic == cy) { of[i] = HS.suggest(g_dicts[i].h, w, 5); if (!of[main_] || g_dicts[i].alone > g_dicts[main_].alone) main_ = i; }
    pthread_mutex_unlock(&g_spell_mu);
    // The language that alone knew most of what was written goes first, then each one's best, their second ones and so on.
    memcpy(at_, of, sizeof of);
    for (int n_ = 0; n_ < 4 + 5 * MAX_DICTS; n_++) {
        int i = n_ < 4 ? main_ : (n_ - 4) % MAX_DICTS; char *e = at_[i] ? strchr(at_[i], '\n') : NULL; size_t u = e ? (size_t)(e + 1 - at_[i]) : 0;
        if (u && at + u <= cap) { memcpy(out + at, at_[i], u); at += u; }
        at_[i] = e ? e + 1 : NULL;
    }
    for (int i = 0; i < MAX_DICTS; i++) free(of[i]);
    free(w); return (int64_t)at;
}
int64_t eb_tools_list(uint8_t *out, size_t cap) { (void)out; (void)cap; return 0; } // the Mac's Writing Tools
void eb_tools_open(int64_t tag, int64_t box, const uint8_t *s, size_t n, int64_t a, int64_t b) { (void)tag; (void)box; (void)s; (void)n; (void)a; (void)b; }
void eb_spell_add(const uint8_t *word, size_t n) {
    char *w = spell_ready() ? dup8(word, n) : NULL;
    if (!w || strchr(w, '\n')) { free(w); return; }
    pthread_mutex_lock(&g_spell_mu);
    for (int i = 0; i < g_dict_n; i++) if (g_dicts[i].cyrillic == cyrillic(w)) HS.add(g_dicts[i].h, w);
    char *p = words_path(); Buf b = { 0 };
    file_get(p, &b);
    if (buf_add(&b, w, strlen(w)) && buf_add(&b, "\n", 1)) file_put(p, b.p, b.len);
    pthread_mutex_unlock(&g_spell_mu);
    free(b.p); g_free(p); free(w);
}

// ---------------------------------------------------------------- the token

// The desktop's keyring (GNOME's, KDE's, KeePassXC) over the session bus: the Secret Service, without its library. The secret
// goes as it is ("plain"): the bus is this user's own.
#define SS "org.freedesktop.secrets"
#define SSI "org.freedesktop.Secret."
static GDBusConnection *g_sec; static char *g_sec_session; static bool g_sec_tried;
static char *g_kept; static bool g_locked; // what is in the store as far as we know; it could not be asked
static GVariant *sec(const char *path, const char *iface, const char *method, GVariant *args, const char *type, GError **e) {
    char i[64]; snprintf(i, sizeof i, SSI "%s", iface);
    return g_dbus_connection_call_sync(g_sec, SS, path, i, method, args, type ? G_VARIANT_TYPE(type) : NULL, 0, 10000, NULL, e);
}
static bool secrets(void) {
    if (!g_sec_tried) {
        g_sec_tried = true;
        // A hidden test run never asks the user to unlock anything.
        if (eb_speaks() && (g_sec = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL))) {
            GVariant *r = sec("/org/freedesktop/secrets", "Service", "OpenSession", g_variant_new("(sv)", "plain", g_variant_new_string("")), "(vo)", NULL);
            if (r) { g_variant_get(r, "(vo)", NULL, &g_sec_session); g_variant_unref(r); }
        }
    }
    return g_sec_session != NULL;
}
typedef struct { GMainLoop *loop; bool yes; } Ask;
static void asked(GDBusConnection *c, const char *s, const char *p, const char *i, const char *n, GVariant *v, gpointer u) { (void)c; (void)s; (void)p; (void)i; (void)n; Ask *a = u; gboolean no = TRUE; g_variant_get_child(v, 0, "b", &no); a->yes = !no; g_main_loop_quit(a->loop); }
static gboolean gave_up(gpointer u) { g_main_loop_quit(((Ask *)u)->loop); return G_SOURCE_REMOVE; }
// The keyring asks the user something in a window of its own ("/": it does not). True when they agreed.
static bool prompt(const char *path) {
    if (!path || !strcmp(path, "/")) return true;
    GMainContext *c = g_main_context_new(); g_main_context_push_thread_default(c);
    Ask a = { g_main_loop_new(c, FALSE), false };
    guint id = g_dbus_connection_signal_subscribe(g_sec, SS, SSI "Prompt", "Completed", path, NULL, G_DBUS_SIGNAL_FLAGS_NONE, asked, &a, NULL);
    GVariant *r = sec(path, "Prompt", "Prompt", g_variant_new("(s)", ""), NULL, NULL);
    GSource *late = g_timeout_source_new_seconds(120); g_source_set_callback(late, gave_up, &a, NULL); g_source_attach(late, c);
    if (r) { g_variant_unref(r); g_main_loop_run(a.loop); }
    g_dbus_connection_signal_unsubscribe(g_sec, id); g_source_destroy(late); g_source_unref(late);
    g_main_loop_unref(a.loop); g_main_context_pop_thread_default(c); g_main_context_unref(c);
    return a.yes;
}
static bool unlock(const char *path) {
    const char *one[] = { path, NULL }; char *ask = NULL;
    GVariant *r = sec("/org/freedesktop/secrets", "Service", "Unlock", g_variant_new("(^ao)", one), "(aoo)", NULL);
    if (!r) return false;
    g_variant_get(r, "(aoo)", NULL, &ask); g_variant_unref(r);
    bool ok = prompt(ask); g_free(ask);
    return ok;
}
static GVariant *attributes(const char *acc) { GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a{ss}")); g_variant_builder_add(&b, "{ss}", "xdg:schema", "org.ebachat.Session"); g_variant_builder_add(&b, "{ss}", "account", acc); return g_variant_builder_end(&b); }
// Our entry's path, unlocked; NULL: there is none, or (*shut) the user would not open the keyring.
static char *entry(const char *acc, bool *shut) {
    GError *e = NULL; char **open = NULL, **locked = NULL, *p = NULL;
    GVariant *r = sec("/org/freedesktop/secrets", "Service", "SearchItems", g_variant_new("(@a{ss})", attributes(acc)), "(aoao)", &e);
    *shut = r == NULL;
    if (e) { fprintf(stderr, "keyring: %s\n", e->message); g_error_free(e); }
    if (!r) return NULL;
    g_variant_get(r, "(^ao^ao)", &open, &locked); g_variant_unref(r);
    if (open[0]) p = strdup(open[0]);
    else if (locked[0]) { if (unlock(locked[0])) p = strdup(locked[0]); else *shut = true; }
    g_strfreev(open); g_strfreev(locked);
    return p;
}
static char *secret_of(const char *path) {
    GVariant *r = sec(path, "Item", "GetSecret", g_variant_new("(o)", g_sec_session), "((oayays))", NULL), *v = NULL; char *s = NULL;
    if (!r) return NULL;
    g_variant_get(r, "((o@ay@ays))", NULL, NULL, &v, NULL);
    gsize n = 0; const uint8_t *p = v ? g_variant_get_fixed_array(v, &n, 1) : NULL;
    s = dup8(p ? p : (const uint8_t *)"", n);
    if (v) g_variant_unref(v);
    g_variant_unref(r);
    return s;
}
static bool secret_put(const char *acc, const char *v) {
    static const char *const home = "/org/freedesktop/secrets/aliases/default"; char *item = NULL, *ask = NULL; GError *e = NULL;
    GVariant *shut = g_dbus_connection_call_sync(g_sec, SS, home, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", SSI "Collection", "Locked"), G_VARIANT_TYPE("(v)"), 0, 10000, NULL, NULL);
    if (shut) { GVariant *b = NULL; g_variant_get(shut, "(v)", &b); bool yes = b && g_variant_is_of_type(b, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(b); if (b) g_variant_unref(b); g_variant_unref(shut); if (yes && !unlock(home)) return false; }
    GVariantBuilder p; g_variant_builder_init(&p, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&p, "{sv}", SSI "Item.Label", g_variant_new_string("EBAChat")); g_variant_builder_add(&p, "{sv}", SSI "Item.Attributes", attributes(acc));
    GVariant *s = g_variant_new("(o@ay@ays)", g_sec_session, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, "", 0, 1), g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, v, strlen(v), 1), "text/plain");
    GVariant *r = sec(home, "Collection", "CreateItem", g_variant_new("(a{sv}@(oayays)b)", &p, s, TRUE), "(oo)", &e);
    if (e) { fprintf(stderr, "keyring: %s\n", e->message); g_error_free(e); }
    if (!r) return false;
    g_variant_get(r, "(oo)", &item, &ask); g_variant_unref(r);
    bool ok = prompt(ask); g_free(item); g_free(ask);
    return ok;
}
int64_t eb_cred_get(const uint8_t *acc, size_t an, uint8_t *out, size_t n) {
    if (!secrets()) return 0;
    char *a = dup8(acc, an), *p = a ? entry(a, &g_locked) : NULL, *v = p ? secret_of(p) : NULL;
    int64_t got = give(v, out, n);
    free(g_kept); g_kept = v; free(p); free(a);
    return got;
}
// 0: there is no store, the session's file keeps the token then (nobody else can read that file).
int32_t eb_cred_put(const uint8_t *acc, size_t an, const uint8_t *s, size_t n) {
    if (!secrets()) return 0;
    char *a = dup8(acc, an), *v = dup8(s, n); int32_t ok = 0;
    // The session is saved often, its token rarely changes. A store that would not take it once is not asked again.
    if (a && v && n) { ok = (g_kept && !strcmp(g_kept, v)) || secret_put(a, v); if (ok) { free(g_kept); g_kept = strdup(v); g_locked = false; } else { g_free(g_sec_session); g_sec_session = NULL; } }
    // A token the locked store kept to itself is not thrown away for that.
    else if (a && v) {
        ok = 1; bool shut = false; char *p = !g_locked && g_kept ? entry(a, &shut) : NULL, *ask = NULL;
        GVariant *r = p ? sec(p, "Item", "Delete", NULL, "(o)", NULL) : NULL;
        if (r) { g_variant_get(r, "(o)", &ask); g_variant_unref(r); prompt(ask); g_free(ask); }
        if (p) { free(g_kept); g_kept = NULL; free(p); }
    }
    free(a); free(v);
    return ok;
}
