// The app among the desktop's things: who it is, one copy at a time, windows of their own processes, the icon by the
// clock, notifications, the count on the dock's button, file dialogs, starting with the system, what a crash leaves behind.
// Everything over D-Bus lives on one thread with a GLib loop of its own; the UI thread hands it work with `later`.
#include "eb.h"
#include <dirent.h>
#include <execinfo.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/un.h>

#define NAME "EBAChat"           // what people read
#define LINK_NAME "EBAChat Blood" // the launcher's entry: the Rust client on the same computer owns "EBAChat"

static uint64_t fnv(const void *p, size_t n) { uint64_t h = 0xcbf29ce484222325ull; for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x100000001b3ull; return h; }

// ---------------------------------------------------------------- who this program is

static char g_key[64] = "ebachat-blood";  // its files in the runtime folder; a copy on a session file of its own has its own
static bool g_main_copy = true;           // of the user, not one on a session file of its own (EBACHAT_SESSION)
static bool g_speaks = true;              // has a tray icon, notifications and sounds; a hidden test run (EB_HIDDEN) asks for them with EBACHAT_SHELL=1
static bool g_popout;
static int g_inbox[2] = { -1, -1 };       // sockets: of this process, and of the session's main window

static void run_path(char *out, size_t cap, const char *what) { snprintf(out, cap, "%s/%s%s", g_get_user_runtime_dir(), g_key, what); }
static bool address(struct sockaddr_un *a, const char *what) { *a = (struct sockaddr_un){ .sun_family = AF_UNIX }; char p[4096]; run_path(p, sizeof p, what); return strlen(p) < sizeof a->sun_path && strcpy(a->sun_path, p); }
static int listen_at(const char *what) {
    struct sockaddr_un a; int f = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (f < 0 || !address(&a, what)) { if (f >= 0) close(f); return -1; }
    unlink(a.sun_path);
    if (bind(f, (struct sockaddr *)&a, sizeof a)) { close(f); return -1; }
    return f;
}
// No text: only asks whether anyone is there.
static bool say(const char *what, const void *p, size_t n) {
    struct sockaddr_un a; int f = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0); struct timeval t = { 2, 0 };
    if (f < 0) return false;
    setsockopt(f, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
    bool ok = address(&a, what) && !connect(f, (struct sockaddr *)&a, sizeof a) && (!n || send(f, p, n, MSG_NOSIGNAL) == (ssize_t)n);
    close(f);
    return ok;
}
// Held for as long as the process lives, whatever ends it.
static bool hold(const char *what, int *f) {
    char p[4096]; run_path(p, sizeof p, what);
    if (*f < 0) *f = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    return *f < 0 || !flock(*f, LOCK_EX | LOCK_NB);
}

// Before the first window. 0: another copy runs, it has been called to the front and this one is to end.
int32_t eb_shell_identity(int32_t popout) {
    char own[32];
    const char *session = getenv("EBACHAT_SESSION");
    if (!session || !session[0]) session = getenv("EBAC_MESSENGER_SESSION");
    const char *hidden = getenv("EB_HIDDEN"), *shell = getenv("EBACHAT_SHELL");
    g_speaks = !hidden || !hidden[0] || (shell && shell[0]);
    g_popout = popout != 0;
    g_main_copy = !session || !session[0];
    if (!g_main_copy) snprintf(g_key, sizeof g_key, "ebachat-blood-%016llx", (unsigned long long)fnv(session, strlen(session)));
    snprintf(own, sizeof own, "-%d.sock", (int)getpid());
    g_inbox[0] = listen_at(own);
    // Whoever started this program lets its window come to the front, or the one that is open already.
    const char *token = getenv("XDG_ACTIVATION_TOKEN"); char *show = g_strdup_printf("show:%s", token ? token : "");
    if (token) { ui_linux_token(token); unsetenv("XDG_ACTIVATION_TOKEN"); }
    unsetenv("DESKTOP_STARTUP_ID");
    if (popout || !g_speaks) { g_free(show); return 1; }
    // A copy that is just ending still holds the lock for a moment; one that is starting does not listen yet.
    static int only = -1;
    bool first = false;
    for (int i = 0; i < 30 && !(first = hold(".lock", &only)); i++) {
        if (say(".sock", show, strlen(show))) { g_free(show); if (g_inbox[0] >= 0) { char p[4096]; run_path(p, sizeof p, own); unlink(p); } return 0; }
        usleep(100000);
    }
    g_free(show);
    if (first) g_inbox[1] = listen_at(".sock");
    return 1;
}
int32_t eb_is_main_copy(void) { return g_main_copy; }
int32_t eb_speaks(void) { return g_speaks; }
// One window of the session tells the news: the main one, and once it is gone the first pop-out that asks.
int32_t eb_is_teller(void) { static int f = -1; static bool mine; if (!mine) mine = hold(".news", &f); return mine; }

// ---------------------------------------------------------------- the launcher's entry, starting with the system

static char *entry_path(bool autostart) { char *f = g_strdup_printf("%s.desktop", app_id()), *p = autostart ? g_build_filename(g_get_user_config_dir(), "autostart", f, NULL) : g_build_filename(g_get_user_data_dir(), "applications", f, NULL); g_free(f); return p; }
// A path as an entry's Exec argument: quoted when it needs to be, % doubled (the Desktop Entry specification).
static void exec_arg(GString *o, const char *p) {
    bool q = strpbrk(p, " \t\n\"'\\><~|&;$*?#()`") != NULL;
    if (q) g_string_append_c(o, '"');
    for (; *p; p++) {
        if (*p == '%') g_string_append(o, "%%");
        // The value's own escapes come on top of the argument's.
        else if (*p == '\\') g_string_append(o, "\\\\\\\\");
        else if (q && strchr("\"`$", *p)) { g_string_append(o, "\\\\"); g_string_append_c(o, *p); }
        else g_string_append_c(o, *p);
    }
    if (q) g_string_append_c(o, '"');
}
static bool put_entry(bool autostart, const char *icon) {
    char *path = entry_path(autostart); GString *o = g_string_new("[Desktop Entry]\nType=Application\nName=" LINK_NAME "\nComment=Chat with your team\nExec=");
    exec_arg(o, exe_path());
    g_string_append_printf(o, "%s\nIcon=%s\nTerminal=false\nCategories=Network;Chat;InstantMessaging;\nStartupNotify=true\nStartupWMClass=%s\n%s", autostart ? " --autostart" : "", icon, app_id(), autostart ? "X-GNOME-Autostart-enabled=true\n" : "");
    Buf old = { 0 }; bool same = file_get(path, &old) && old.len == o->len && !memcmp(old.p, o->str, o->len), ok = same || file_put(path, (uint8_t *)o->str, o->len);
    if (!same && ok) chmod(path, 0644);
    free(old.p); g_string_free(o, TRUE); g_free(path);
    return ok;
}
// The launcher, the notifications and the tray's hosts want a file: the one inside the program is put where the user's icons are.
static const char *icon(void) {
    static char *path;
    if (path) return path;
    Buf own = { 0 }, old = { 0 }; char *f = g_strdup_printf("%s.png", app_id()), *p = g_build_filename(g_get_user_data_dir(), "icons", "hicolor", "1024x1024", "apps", f, NULL);
    if (!asset_get("icon.png", &own) || !((file_get(p, &old) && old.len == own.len && !memcmp(old.p, own.p, own.len)) || file_put(p, own.p, own.len))) { g_free(p); p = g_strdup(""); }
    free(own.p); free(old.p); g_free(f);
    return path = p;
}
static uint8_t *icon_px(int side, bool dot) { Buf png = { 0 }; uint8_t *px = asset_get("icon.png", &png) ? icon_argb(&png, side, dot) : NULL; free(png.p); return px; }
void desk_window(uint64_t host) { uint8_t *px = icon_px(64, false); if (px) ui_linux_icon(host, px, 64); free(px); }
int32_t eb_shortcut(int32_t on) { if (on) return put_entry(false, icon()); char *p = entry_path(false); int r = unlink(p); g_free(p); return !r; }
// -1 asks, 0 turns off, 1 turns on. Answers 1 on, 0 off, or minus the system's error.
int32_t eb_autostart(int32_t set) {
    char *p = entry_path(true); int32_t r;
    if (set < 0) r = !access(p, F_OK);
    else if (!g_main_copy) r = -EACCES;
    else if (set) r = put_entry(true, icon()) ? 1 : -(errno ? errno : EIO);
    else r = !unlink(p) || errno == ENOENT ? 0 : -errno;
    g_free(p);
    return r;
}

// ---------------------------------------------------------------- the thread of the desktop's things

static GMainContext *g_ctx; static GMainLoop *g_loop; static pthread_t g_thread; static bool g_running;
static GDBusConnection *g_bus; // the session's; NULL without one
static atomic_int g_tray_up, g_dark, g_still;

static void later(GSourceFunc fn, void *arg) { if (g_running) g_main_context_invoke(g_ctx, fn, arg); }
static char *text(const uint8_t *s, size_t n, glong max) { char *v = g_utf8_make_valid((const char *)s, (gssize)n), *r = g_utf8_strlen(v, -1) > max ? g_utf8_substring(v, 0, max) : g_strdup(v); g_free(v); return r; }

static gboolean inbox(gint fd, GIOCondition c, gpointer u) {
    char b[8192]; ssize_t n; (void)c; (void)u;
    while ((n = recv(fd, b, sizeof b - 1, 0)) > 0) {
        b[n] = 0;
        if (!strncmp(b, "show:", 5)) { if (b[5]) ui_linux_token(b + 5); eb_push(EB_TRAY, 0, 1, 0, 0, NULL, 0); }
        else eb_push_text(EB_TRAY, 0, 3, b);
    }
    return G_SOURCE_CONTINUE;
}
static void watch_fd(int fd, GIOCondition c, GUnixFDSourceFunc fn) {
    if (fd < 0) return;
    GSource *s = g_unix_fd_source_new(fd, c);
    g_source_set_callback(s, G_SOURCE_FUNC(fn), NULL, NULL); g_source_attach(s, g_ctx); g_source_unref(s);
}

// ---------------------------------------------------------------- notifications

#define NOTES "org.freedesktop.Notifications"
#define NOTES_PATH "/org/freedesktop/Notifications"
typedef struct { char *id, *group, *title, *body; } Note;
typedef struct { uint32_t n; char *id, *group; } Shown; // the last ones; the server's `n` names them
#define KEEP 64
static Shown g_shown[KEEP]; static int g_shown_n, g_markup = -1;
static char *g_labels[3]; // Open, Settings, Exit in the user's language

static void shown_drop(int i) { free(g_shown[i].id); free(g_shown[i].group); memmove(g_shown + i, g_shown + i + 1, (size_t)(--g_shown_n - i) * sizeof(Shown)); }
static void note_news(GDBusConnection *c, const gchar *from, const gchar *path, const gchar *iface, const gchar *what, GVariant *v, gpointer u) {
    uint32_t n = 0; (void)c; (void)from; (void)path; (void)iface; (void)u;
    if (!g_variant_n_children(v)) return;
    GVariant *first = g_variant_get_child_value(v, 0);
    if (g_variant_is_of_type(first, G_VARIANT_TYPE_UINT32)) n = g_variant_get_uint32(first);
    g_variant_unref(first);
    for (int i = 0; i < g_shown_n; i++) {
        if (g_shown[i].n != n) continue;
        // The token to come to the front with is told right before the click.
        if (!strcmp(what, "ActivationToken") && g_variant_is_of_type(v, G_VARIANT_TYPE("(us)"))) { const char *t; g_variant_get(v, "(u&s)", NULL, &t); ui_linux_token(t); return; }
        if (!strcmp(what, "ActionInvoked")) eb_push_text(EB_TOAST, 0, 1, g_shown[i].id);
        else if (strcmp(what, "NotificationClosed")) return;
        // The server uses its numbers again: one that is gone is forgotten.
        shown_drop(i);
        return;
    }
}
static gboolean note_show(gpointer a) {
    Note *t = a; uint32_t was = 0; char *body = NULL;
    if (g_bus) {
        if (g_markup < 0) {
            GVariant *r = g_dbus_connection_call_sync(g_bus, NOTES, NOTES_PATH, NOTES, "GetCapabilities", NULL, G_VARIANT_TYPE("(as)"), 0, 3000, NULL, NULL);
            GVariantIter *it = NULL; const char *cap; g_markup = 0;
            if (r) { g_variant_get(r, "(as)", &it); while (g_variant_iter_next(it, "&s", &cap)) if (!strcmp(cap, "body-markup")) g_markup = 1; g_variant_iter_free(it); g_variant_unref(r); } else g_markup = -1;
        }
        body = g_markup == 1 ? g_markup_escape_text(t->body, -1) : g_strdup(t->body);
        for (int i = 0; i < g_shown_n; i++) if (t->id[0] && !strcmp(g_shown[i].id, t->id)) { was = g_shown[i].n; shown_drop(i); break; }
        GVariantBuilder act, hint;
        g_variant_builder_init(&act, G_VARIANT_TYPE("as")); g_variant_builder_add(&act, "s", "default"); g_variant_builder_add(&act, "s", g_labels[0] ? g_labels[0] : "Open");
        g_variant_builder_init(&hint, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&hint, "{sv}", "desktop-entry", g_variant_new_string(app_id())); g_variant_builder_add(&hint, "{sv}", "category", g_variant_new_string("im.received"));
        g_variant_builder_add(&hint, "{sv}", "suppress-sound", g_variant_new_boolean(TRUE)); // the app plays its own
        GError *e = NULL;
        GVariant *r = g_dbus_connection_call_sync(g_bus, NOTES, NOTES_PATH, NOTES, "Notify", g_variant_new("(susssasa{sv}i)", NAME, was, icon(), t->title, body, &act, &hint, -1), G_VARIANT_TYPE("(u)"), 0, 5000, NULL, &e);
        if (r) {
            uint32_t n; g_variant_get(r, "(u)", &n); g_variant_unref(r);
            if (g_shown_n == KEEP) shown_drop(0);
            g_shown[g_shown_n++] = (Shown){ n, strdup(t->id), strdup(t->group) };
        } else { fprintf(stderr, "notification: %s\n", e->message); g_error_free(e); }
        g_free(body);
    }
    g_free(t->id); g_free(t->group); g_free(t->title); g_free(t->body); free(t);
    return G_SOURCE_REMOVE;
}
static gboolean note_clear(gpointer a) {
    char *group = a;
    for (int i = g_shown_n; g_bus && i-- > 0;) if (!strcmp(g_shown[i].group, group)) {
        g_dbus_connection_call(g_bus, NOTES, NOTES_PATH, NOTES, "CloseNotification", g_variant_new("(u)", g_shown[i].n), NULL, 0, -1, NULL, NULL, NULL);
        shown_drop(i);
    }
    free(group);
    return G_SOURCE_REMOVE;
}
void eb_toast(const uint8_t *id, size_t in, const uint8_t *group, size_t gn, const uint8_t *title, size_t tn, const uint8_t *body, size_t bn) {
    Note *t = g_speaks && g_running ? malloc(sizeof(Note)) : NULL;
    if (t) { *t = (Note){ text(id, in, 200), text(group, gn, 200), text(title, tn, 200), text(body, bn, 600) }; later(note_show, t); }
}
void eb_toast_clear(const uint8_t *group, size_t n) { char *g = g_speaks && g_running ? dup8(group, n) : NULL; if (g) later(note_clear, g); }
int32_t eb_toasts_blocked(void) { return 0; } // there is no permission here an app could ask about

// Started from a menu there is no terminal to complain to.
void eb_no_window(void) {
    GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    GVariant *r = c ? g_dbus_connection_call_sync(c, NOTES, NOTES_PATH, NOTES, "Notify", g_variant_new_parsed("(%s, uint32 0, %s, %s, %s, @as [], @a{sv} {}, -1)",
        NAME, icon(), NAME, "The window can't be opened: a Vulkan driver is needed (mesa-vulkan-drivers or your video card's own)."), NULL, 0, 3000, NULL, NULL) : NULL;
    if (r) g_variant_unref(r);
}

// ---------------------------------------------------------------- the icon by the clock

#define ITEM "org.kde.StatusNotifierItem"
#define ITEM_PATH "/StatusNotifierItem"
#define WATCHER "org.kde.StatusNotifierWatcher"
#define MENU "com.canonical.dbusmenu"
#define MENU_PATH "/MenuBar"
static const char ITEM_XML[] = "<node><interface name='" ITEM "'>"
    "<method name='ContextMenu'><arg type='i' direction='in'/><arg type='i' direction='in'/></method><method name='Activate'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>"
    "<method name='SecondaryActivate'><arg type='i' direction='in'/><arg type='i' direction='in'/></method><method name='Scroll'><arg type='i' direction='in'/><arg type='s' direction='in'/></method>"
    "<method name='ProvideXdgActivationToken'><arg type='s' direction='in'/></method>"
    "<property name='Category' type='s' access='read'/><property name='Id' type='s' access='read'/><property name='Title' type='s' access='read'/><property name='Status' type='s' access='read'/>"
    "<property name='WindowId' type='i' access='read'/><property name='IconName' type='s' access='read'/><property name='IconPixmap' type='a(iiay)' access='read'/><property name='IconThemePath' type='s' access='read'/>"
    "<property name='OverlayIconName' type='s' access='read'/><property name='AttentionIconName' type='s' access='read'/><property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
    "<property name='ItemIsMenu' type='b' access='read'/><property name='Menu' type='o' access='read'/>"
    "<signal name='NewIcon'/><signal name='NewToolTip'/><signal name='NewStatus'><arg type='s'/></signal></interface>"
    "<interface name='" MENU "'>"
    "<method name='GetLayout'><arg type='i' direction='in'/><arg type='i' direction='in'/><arg type='as' direction='in'/><arg type='u' direction='out'/><arg type='(ia{sv}av)' direction='out'/></method>"
    "<method name='GetGroupProperties'><arg type='ai' direction='in'/><arg type='as' direction='in'/><arg type='a(ia{sv})' direction='out'/></method>"
    "<method name='GetProperty'><arg type='i' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/></method>"
    "<method name='Event'><arg type='i' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='in'/><arg type='u' direction='in'/></method>"
    "<method name='EventGroup'><arg type='a(isvu)' direction='in'/><arg type='ai' direction='out'/></method><method name='AboutToShow'><arg type='i' direction='in'/><arg type='b' direction='out'/></method>"
    "<method name='AboutToShowGroup'><arg type='ai' direction='in'/><arg type='ai' direction='out'/><arg type='ai' direction='out'/></method>"
    "<property name='Version' type='u' access='read'/><property name='TextDirection' type='s' access='read'/><property name='Status' type='s' access='read'/><property name='IconThemePath' type='as' access='read'/>"
    "<signal name='LayoutUpdated'><arg type='u'/><arg type='i'/></signal></interface></node>";
static char g_tip[256] = NAME; static int g_state; static uint32_t g_menu_rev = 1;

static GVariant *pixmaps(void) {
    static uint8_t *px[2][2]; static const int side[2] = { 32, 64 }; // without the dot, with it
    GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a(iiay)")); int dot = g_state != 0;
    for (int i = 0; i < 2; i++) {
        if (!px[dot][i]) px[dot][i] = icon_px(side[i], dot);
        if (px[dot][i]) g_variant_builder_add(&b, "(ii@ay)", side[i], side[i], g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, px[dot][i], (gsize)(side[i] * side[i] * 4), 1));
    }
    return g_variant_builder_end(&b);
}
static GVariant *menu_props(int id) {
    static const char *const plain[] = { "Open", "Settings", "Exit" };
    GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
    if (!id) g_variant_builder_add(&b, "{sv}", "children-display", g_variant_new_string("submenu"));
    else if (id <= 3) g_variant_builder_add(&b, "{sv}", "label", g_variant_new_string(g_labels[id - 1] ? g_labels[id - 1] : plain[id - 1]));
    return g_variant_builder_end(&b);
}
static void menu_pick(int id, const char *what) { if (!strcmp(what, "clicked") && id >= 1 && id <= 3) eb_push(EB_TRAY, 0, id == 1 ? 1 : id + 2, 0, 0, NULL, 0); }
static void tray_call(GDBusConnection *c, const gchar *from, const gchar *path, const gchar *iface, const gchar *m, GVariant *v, GDBusMethodInvocation *inv, gpointer u) {
    GVariant *out = NULL; (void)c; (void)from; (void)path; (void)u;
    if (!strcmp(iface, ITEM)) {
        if (!strcmp(m, "Activate") || !strcmp(m, "SecondaryActivate")) eb_push(EB_TRAY, 0, 1, 0, 0, NULL, 0);
        else if (!strcmp(m, "ProvideXdgActivationToken")) { const char *t; g_variant_get(v, "(&s)", &t); ui_linux_token(t); }
    } else if (!strcmp(m, "GetLayout")) {
        int at, deep; g_variant_get(v, "(iias)", &at, &deep, NULL);
        GVariantBuilder kids; g_variant_builder_init(&kids, G_VARIANT_TYPE("av"));
        if (!at && deep) for (int i = 1; i <= 3; i++) g_variant_builder_add(&kids, "v", g_variant_new("(i@a{sv}av)", i, menu_props(i), NULL));
        out = g_variant_new("(u(i@a{sv}av))", g_menu_rev, at, menu_props(at), &kids);
    } else if (!strcmp(m, "GetGroupProperties")) {
        GVariantIter *it; int id; bool any = false; g_variant_get(v, "(aias)", &it, NULL);
        GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a(ia{sv})"));
        while (g_variant_iter_next(it, "i", &id)) { any = true; if (id >= 0 && id <= 3) g_variant_builder_add(&b, "(i@a{sv})", id, menu_props(id)); }
        if (!any) for (id = 0; id <= 3; id++) g_variant_builder_add(&b, "(i@a{sv})", id, menu_props(id));
        g_variant_iter_free(it);
        out = g_variant_new("(a(ia{sv}))", &b);
    } else if (!strcmp(m, "GetProperty")) {
        int id; const char *k; g_variant_get(v, "(i&s)", &id, &k);
        GVariant *p = g_variant_ref_sink(menu_props(id)), *x = g_variant_lookup_value(p, k, NULL); g_variant_unref(p);
        if (!x) { g_dbus_method_invocation_return_error(inv, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "no %s", k); return; }
        out = g_variant_new("(v)", x); g_variant_unref(x);
    } else if (!strcmp(m, "Event")) { int id; const char *k; g_variant_get(v, "(i&svu)", &id, &k, NULL, NULL); menu_pick(id, k); }
    else if (!strcmp(m, "EventGroup")) {
        GVariantIter *it; int id; const char *k; g_variant_get(v, "(a(isvu))", &it);
        while (g_variant_iter_next(it, "(i&svu)", &id, &k, NULL, NULL)) menu_pick(id, k);
        g_variant_iter_free(it); out = g_variant_new("(ai)", NULL);
    } else if (!strcmp(m, "AboutToShow")) out = g_variant_new("(b)", FALSE);
    else if (!strcmp(m, "AboutToShowGroup")) out = g_variant_new("(aiai)", NULL, NULL);
    g_dbus_method_invocation_return_value(inv, out);
}
static GVariant *tray_get(GDBusConnection *c, const gchar *from, const gchar *path, const gchar *iface, const gchar *p, GError **e, gpointer u) {
    (void)c; (void)from; (void)path; (void)e; (void)u;
    if (!strcmp(iface, MENU)) return !strcmp(p, "Version") ? g_variant_new_uint32(3) : !strcmp(p, "TextDirection") ? g_variant_new_string("ltr") : !strcmp(p, "Status") ? g_variant_new_string("normal") : g_variant_new_strv(NULL, 0);
    if (!strcmp(p, "Category")) return g_variant_new_string("Communications");
    if (!strcmp(p, "Id")) return g_variant_new_string(app_id());
    if (!strcmp(p, "Title")) return g_variant_new_string(NAME);
    if (!strcmp(p, "Status")) return g_variant_new_string("Active");
    if (!strcmp(p, "WindowId")) return g_variant_new_int32(0);
    if (!strcmp(p, "IconPixmap")) return pixmaps();
    if (!strcmp(p, "ToolTip")) return g_variant_new("(sa(iiay)ss)", "", NULL, g_tip, "");
    if (!strcmp(p, "ItemIsMenu")) return g_variant_new_boolean(FALSE);
    if (!strcmp(p, "Menu")) return g_variant_new_object_path(MENU_PATH);
    return g_variant_new_string("");
}
static void tray_signal(const char *path, const char *iface, const char *what, GVariant *v) { if (g_bus && g_tray_up) g_dbus_connection_emit_signal(g_bus, NULL, path, iface, what, v, NULL); else if (v) g_variant_unref(g_variant_ref_sink(v)); }
// A window may hide only where its icon is seen: the watcher keeps the list, a host (the panel) shows it.
static void tray_seen(GObject *o, GAsyncResult *r, gpointer u) {
    GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, NULL), *in = NULL; (void)u;
    if (v) { g_variant_get(v, "(v)", &in); g_tray_up = g_variant_is_of_type(in, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(in); g_variant_unref(in); g_variant_unref(v); }
}
static void tray_look(GDBusConnection *c) { g_dbus_connection_call(c, WATCHER, "/StatusNotifierWatcher", "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", WATCHER, "IsStatusNotifierHostRegistered"), G_VARIANT_TYPE("(v)"), 0, -1, NULL, tray_seen, NULL); }
static void tray_in(GObject *o, GAsyncResult *r, gpointer u) { (void)u; GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, NULL); if (v) { tray_look(G_DBUS_CONNECTION(o)); g_variant_unref(v); } }
static void tray_news(GDBusConnection *c, const gchar *from, const gchar *path, const gchar *iface, const gchar *what, GVariant *v, gpointer u) { (void)from; (void)path; (void)iface; (void)v; (void)u; if (strstr(what, "HostRegistered") || strstr(what, "HostUnregistered")) tray_look(c); }
static void tray_host(GDBusConnection *c, const gchar *name, const gchar *owner, gpointer u) { (void)name; (void)owner; (void)u; g_dbus_connection_call(c, WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem", g_variant_new("(s)", g_dbus_connection_get_unique_name(c)), NULL, 0, -1, NULL, tray_in, NULL); }
static void tray_gone(GDBusConnection *c, const gchar *name, gpointer u) { (void)c; (void)name; (void)u; g_tray_up = 0; }
static void tray_start(void) {
    static const GDBusInterfaceVTable vt = { tray_call, tray_get, NULL, { 0 } };
    GDBusNodeInfo *n = g_dbus_node_info_new_for_xml(ITEM_XML, NULL);
    if (n && g_dbus_connection_register_object(g_bus, ITEM_PATH, n->interfaces[0], &vt, NULL, NULL, NULL) && g_dbus_connection_register_object(g_bus, MENU_PATH, n->interfaces[1], &vt, NULL, NULL, NULL))
    {
        g_dbus_connection_signal_subscribe(g_bus, NULL, WATCHER, NULL, "/StatusNotifierWatcher", NULL, 0, tray_news, NULL, NULL);
        g_bus_watch_name_on_connection(g_bus, WATCHER, G_BUS_NAME_WATCHER_FLAGS_NONE, tray_host, tray_gone, NULL, NULL);
    }
}
int32_t eb_tray_up(void) { return g_tray_up; }

// The words of the icon's menu, a line each: Open, Settings, Exit.
static gboolean labels(gpointer a) {
    char **l = g_strsplit(a, "\n", 4);
    for (int i = 0; i < 3 && l[i]; i++) { g_free(g_labels[i]); g_labels[i] = g_strdup(l[i]); }
    g_strfreev(l); free(a);
    tray_signal(MENU_PATH, MENU, "LayoutUpdated", g_variant_new("(ui)", ++g_menu_rev, 0));
    return G_SOURCE_REMOVE;
}
void eb_tray_menu(const uint8_t *s, size_t n) { char *t = g_running ? dup8(s, n) : NULL; if (t) later(labels, t); }

// ---------------------------------------------------------------- the count on the dock's button

typedef struct { char *tip; int count, state; } Badge;
static int g_count, g_urgent;
static void launcher(void) {
    if (!g_bus || g_popout || !g_main_copy) return;
    GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&b, "{sv}", "count", g_variant_new_int64(g_count)); g_variant_builder_add(&b, "{sv}", "count-visible", g_variant_new_boolean(g_count > 0)); g_variant_builder_add(&b, "{sv}", "urgent", g_variant_new_boolean(g_urgent));
    char *app = g_strdup_printf("application://%s.desktop", app_id());
    g_dbus_connection_emit_signal(g_bus, NULL, "/com/canonical/unity/launcherentry/ebachat_blood", "com.canonical.Unity.LauncherEntry", "Update", g_variant_new("(sa{sv})", app, &b), NULL);
    g_free(app);
}
static gboolean badge(gpointer a) {
    Badge *b = a; bool icon_too = (b->state != 0) != (g_state != 0);
    g_strlcpy(g_tip, b->tip[0] ? b->tip : NAME, sizeof g_tip); g_state = b->state; g_count = b->count;
    if (icon_too) tray_signal(ITEM_PATH, ITEM, "NewIcon", NULL);
    tray_signal(ITEM_PATH, ITEM, "NewToolTip", NULL);
    launcher();
    g_free(b->tip); free(b);
    return G_SOURCE_REMOVE;
}
// The label on the dock's button ("" none, only numbers fit there), the words over the icon by the clock, whether that one has its dot.
void eb_badge(const uint8_t *label, size_t ln, const uint8_t *tip, size_t tn, int32_t state, int32_t pop) {
    Badge *b = g_speaks && g_running ? malloc(sizeof(Badge)) : NULL; char num[8] = ""; (void)pop;
    if (!b) return;
    if (ln && ln < sizeof num) memcpy(num, label, ln);
    *b = (Badge){ text(tip, tn, 100), atoi(num), state };
    later(badge, b);
}
void eb_badge_again(void) {}
static gboolean urgent(gpointer a) { g_urgent = a != NULL; launcher(); return G_SOURCE_REMOVE; }
void desk_flash(bool on) { if (g_speaks) later(urgent, on ? &g_urgent : NULL); }

// ---------------------------------------------------------------- the desktop's settings, sleep, the clock

#define PORTAL "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define SETTINGS "org.freedesktop.portal.Settings"
static bool setting(const char *space, const char *key, GVariant *v) {
    GVariant *in = g_variant_is_of_type(v, G_VARIANT_TYPE_VARIANT) ? g_variant_get_variant(v) : g_variant_ref(v); int dark = g_dark, still = g_still;
    while (g_variant_is_of_type(in, G_VARIANT_TYPE_VARIANT)) { GVariant *x = g_variant_get_variant(in); g_variant_unref(in); in = x; } // Read wraps its answer twice
    if (!strcmp(space, "org.freedesktop.appearance") && !strcmp(key, "color-scheme") && g_variant_is_of_type(in, G_VARIANT_TYPE_UINT32)) g_dark = g_variant_get_uint32(in) == 1;
    else if (!strcmp(space, "org.freedesktop.appearance") && !strcmp(key, "reduced-motion") && g_variant_is_of_type(in, G_VARIANT_TYPE_UINT32)) g_still = g_variant_get_uint32(in) == 1;
    else if (!strcmp(space, "org.gnome.desktop.interface") && !strcmp(key, "enable-animations") && g_variant_is_of_type(in, G_VARIANT_TYPE_BOOLEAN)) g_still = !g_variant_get_boolean(in);
    else if (!strcmp(space, "org.kde.kdeglobals.KDE") && !strcmp(key, "AnimationDurationFactor") && g_variant_is_of_type(in, G_VARIANT_TYPE_STRING)) g_still = g_ascii_strtod(g_variant_get_string(in, NULL), NULL) == 0;
    g_variant_unref(in);
    if (dark == g_dark && still == g_still) return false;
    eb_push(EB_CLOCK, 0, 2, 0, 0, NULL, 0);
    return true;
}
static void setting_read(GObject *o, GAsyncResult *r, gpointer u) {
    char **k = u; GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, NULL);
    if (v) { GVariant *x = g_variant_get_child_value(v, 0); setting(k[0], k[1], x); g_variant_unref(x); g_variant_unref(v); }
}
static void setting_news(GDBusConnection *c, const gchar *from, const gchar *path, const gchar *iface, const gchar *what, GVariant *v, gpointer u) {
    const char *space, *key; GVariant *x; (void)c; (void)from; (void)path; (void)iface; (void)what; (void)u;
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE("(ssv)"))) return;
    g_variant_get(v, "(&s&s@v)", &space, &key, &x); setting(space, key, x); g_variant_unref(x);
}
int32_t eb_animations(void) { return !g_still; }
int32_t eb_dark_system(void) { return g_dark; }

static void slept(GDBusConnection *c, const gchar *from, const gchar *path, const gchar *iface, const gchar *what, GVariant *v, gpointer u) {
    gboolean down = TRUE; (void)c; (void)from; (void)path; (void)iface; (void)what; (void)u;
    if (g_variant_is_of_type(v, G_VARIANT_TYPE("(b)"))) g_variant_get(v, "(b)", &down);
    if (!down) eb_push(EB_CLOCK, 0, 1, 0, 0, NULL, 0);
}
static void clock_watch(int f) { struct itimerspec far = { .it_value = { .tv_sec = 0x7fffffff } }; timerfd_settime(f, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &far, NULL); }
static gboolean clock_set(gint fd, GIOCondition c, gpointer u) {
    uint64_t n; (void)c; (void)u;
    if (read(fd, &n, sizeof n) < 0 && errno == ECANCELED) { clock_watch(fd); eb_push(EB_CLOCK, 0, 0, 0, 0, NULL, 0); }
    return G_SOURCE_CONTINUE;
}
static void zone_set(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent e, gpointer u) { (void)m; (void)f; (void)o; (void)e; (void)u; tzset(); eb_push(EB_CLOCK, 0, 0, 0, 0, NULL, 0); }

static void *desk_run(void *a) {
    (void)a;
    g_main_context_push_thread_default(g_ctx);
    GError *e = NULL;
    if (g_bus) {
        g_dbus_connection_signal_subscribe(g_bus, NULL, NOTES, NULL, NOTES_PATH, NULL, 0, note_news, NULL, NULL);
        g_dbus_connection_signal_subscribe(g_bus, NULL, SETTINGS, "SettingChanged", PORTAL_PATH, NULL, 0, setting_news, NULL, NULL);
        static const char *keys[][2] = { { "org.freedesktop.appearance", "color-scheme" }, { "org.gnome.desktop.interface", "enable-animations" }, { "org.kde.kdeglobals.KDE", "AnimationDurationFactor" }, { "org.freedesktop.appearance", "reduced-motion" } };
        for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) g_dbus_connection_call(g_bus, PORTAL, PORTAL_PATH, SETTINGS, "Read", g_variant_new("(ss)", keys[i][0], keys[i][1]), NULL, 0, -1, NULL, setting_read, keys[i]);
        if (g_speaks && !g_popout) tray_start();
    }
    GDBusConnection *sys = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &e);
    if (sys) { g_dbus_connection_set_exit_on_close(sys, FALSE); g_dbus_connection_signal_subscribe(sys, "org.freedesktop.login1", "org.freedesktop.login1.Manager", "PrepareForSleep", "/org/freedesktop/login1", NULL, 0, slept, NULL, NULL); }
    if (e) g_error_free(e);
    int t = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
    if (t >= 0) { clock_watch(t); watch_fd(t, G_IO_IN, clock_set); }
    GFile *zone = g_file_new_for_path("/etc/localtime"); GFileMonitor *m = g_file_monitor_file(zone, G_FILE_MONITOR_NONE, NULL, NULL);
    if (m) g_signal_connect(m, "changed", G_CALLBACK(zone_set), NULL);
    for (int i = 0; i < 2; i++) watch_fd(g_inbox[i], G_IO_IN, inbox);
    g_main_loop_run(g_loop);
    g_main_context_pop_thread_default(g_ctx);
    return NULL;
}
void desk_init(void) {
    g_ctx = g_main_context_new(); g_loop = g_main_loop_new(g_ctx, FALSE);
}
void eb_shell_start(const uint8_t *pic, size_t n) {
    (void)pic; (void)n; // icon() has its own place
    // GNOME looks for a window's entry when the window appears; a test copy registers nothing.
    if (g_main_copy && !g_popout) { eb_shortcut(1); if (eb_autostart(-1) == 1) eb_autostart(1); }
    GError *e = NULL;
    // One connection for the whole run: GNOME drops an app's notifications when their sender leaves.
    if (!(g_bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &e))) { fprintf(stderr, "no session bus: %s\n", e->message); g_error_free(e); }
    else g_dbus_connection_set_exit_on_close(g_bus, FALSE);
    g_running = !pthread_create(&g_thread, NULL, desk_run, NULL);
    // Started with the system, the window stays hidden if there is an icon: the panel may still be on its way.
    gchar *args = NULL; gsize len = 0; bool with_system = g_file_get_contents("/proc/self/cmdline", &args, &len, NULL) && memmem(args, len, "\0--autostart", 13);
    g_free(args);
    for (int i = 0; with_system && !g_popout && g_bus && g_speaks && !g_tray_up && i < 50; i++) usleep(100000);
}
static gboolean stop(gpointer a) {
    (void)a; g_count = g_urgent = 0; launcher();
    while (g_shown_n) { if (g_bus) g_dbus_connection_call(g_bus, NOTES, NOTES_PATH, NOTES, "CloseNotification", g_variant_new("(u)", g_shown[0].n), NULL, 0, -1, NULL, NULL, NULL); shown_drop(0); } // nobody would hear their clicks
    if (g_bus) g_dbus_connection_flush_sync(g_bus, NULL, NULL);
    g_main_loop_quit(g_loop);
    return G_SOURCE_REMOVE;
}
void eb_shell_stop(void) {
    char p[4096], own[32]; snprintf(own, sizeof own, "-%d.sock", (int)getpid());
    if (g_running) { struct timespec t; later(stop, NULL); clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += 2; if (pthread_timedjoin_np(g_thread, NULL, &t)) {} g_running = false; }
    if (g_inbox[0] >= 0) { run_path(p, sizeof p, own); unlink(p); }
    if (g_inbox[1] >= 0) { run_path(p, sizeof p, ".sock"); unlink(p); }
}
// How long nobody has touched the computer, where the display server does not say it: GNOME's word, else -1.
int64_t desk_idle_ms(void) {
    static bool none; uint64_t ms = 0;
    if (!g_bus || none) return -1;
    GVariant *r = g_dbus_connection_call_sync(g_bus, "org.gnome.Mutter.IdleMonitor", "/org/gnome/Mutter/IdleMonitor/Core", "org.gnome.Mutter.IdleMonitor", "GetIdletime", NULL, G_VARIANT_TYPE("(t)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 300, NULL, NULL);
    if (!r) { none = true; return -1; }
    g_variant_get(r, "(t)", &ms); g_variant_unref(r);
    return (int64_t)ms;
}

// ---------------------------------------------------------------- other programs

// Starts a program; the token lets its window come to the front. Answers its process, 0 when it did not start.
static GPid spawn(char **argv, bool fresh) {
    char token[256]; GPid pid = 0; GError *e = NULL; char **env = g_get_environ();
    if (fresh && ui_linux_new_token(eb_host(), token, sizeof token)) { env = g_environ_setenv(env, "XDG_ACTIVATION_TOKEN", token, TRUE); env = g_environ_setenv(env, "DESKTOP_STARTUP_ID", token, TRUE); }
    if (!g_spawn_async(NULL, argv, env, G_SPAWN_SEARCH_PATH, NULL, NULL, &pid, &e)) { fprintf(stderr, "%s: %s\n", argv[0], e->message); g_error_free(e); pid = 0; }
    g_strfreev(env);
    return pid;
}
static bool open_it(const char *what) {
    char *tool = g_find_program_in_path("xdg-open"); bool ok;
    if (tool) ok = spawn((char *[]){ tool, (char *)what, NULL }, true) != 0;
    else { char *uri = what[0] == '/' ? g_filename_to_uri(what, NULL, NULL) : g_strdup(what); ok = uri && g_app_info_launch_default_for_uri(uri, NULL, NULL); g_free(uri); }
    g_free(tool);
    return ok;
}
// Opens an address or a file the system's way, or shows the file in its folder.
int32_t eb_open(const uint8_t *what, size_t n, int32_t reveal) {
    // A hidden test run opens nothing on the user's screen: it says what it would open.
    if (getenv("EB_HIDDEN")) { fprintf(stderr, "open: %.*s\n", (int)n, (const char *)what); return 1; }
    char *w = dup8(what, n), *uri = w && reveal ? g_filename_to_uri(w, NULL, NULL) : NULL; bool ok = false;
    if (uri && g_bus) {
        const char *one[] = { uri, NULL }; char token[256] = ""; ui_linux_new_token(eb_host(), token, sizeof token);
        GVariant *r = g_dbus_connection_call_sync(g_bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems", g_variant_new("(^ass)", one, token), NULL, 0, 3000, NULL, NULL);
        if (r) { ok = true; g_variant_unref(r); }
    }
    if (w && reveal && !ok) { char *d = g_path_get_dirname(w); ok = open_it(d); g_free(d); }
    else if (w && !reveal) ok = open_it(w);
    g_free(uri); free(w);
    return ok;
}
// Another copy of this program with these arguments; answers its process, 0 when it did not start.
int64_t eb_spawn(const uint8_t *args, size_t n) {
    char *all = dup8(args, n), *v[64], *save = NULL; int k = 0;
    if (!all) return 0;
    v[k++] = (char *)exe_path();
    for (char *a = strtok_r(all, " ", &save); a && k < 63; a = strtok_r(NULL, " ", &save)) v[k++] = a;
    v[k] = NULL;
    int64_t pid = spawn(v, true);
    free(all);
    return pid;
}
// Says something to the app's window in that process; 0 when there is none any more.
int32_t eb_tell(int64_t pid, const uint8_t *s, size_t n) {
    char to[32]; snprintf(to, sizeof to, "-%d.sock", (int)pid);
    return pid > 0 && n <= 4096 && say(to, s, n);
}
static gboolean main_gone(gint fd, GIOCondition c, gpointer u) { (void)c; (void)u; close(fd); eb_push_text(EB_TRAY, 0, 3, "quit"); return G_SOURCE_REMOVE; }
// Closes this window once that process is gone.
int32_t eb_close_after(int64_t pid) {
    int f = pid > 0 ? (int)syscall(SYS_pidfd_open, (pid_t)pid, 0) : -1;
    if (f < 0) return 0;
    fcntl(f, F_SETFD, FD_CLOEXEC); watch_fd(f, G_IO_IN, main_gone);
    return 1;
}

// ---------------------------------------------------------------- the file dialog

typedef struct { int64_t id; bool many; char *dir, *name; Buf paths; char *handle; guint sub; } Pick;
// The answer is a request's: its "headers" are the paths, one a line.
static void pick_done(Pick *p) {
    eb_push(EB_HTTP, p->id, 200, 0, (int64_t)p->paths.len, p->paths.p, p->paths.len);
    if (p->sub) g_dbus_connection_signal_unsubscribe(g_bus, p->sub);
    free(p->dir); free(p->name); g_free(p->handle); free(p);
}
// Without the portal, the desktops' own small programs.
static void pick_tool(void *a) {
    Pick *p = a; char *z = g_find_program_in_path("zenity"), *k = z ? NULL : g_find_program_in_path("kdialog"), *to = p->name ? g_build_filename(p->dir ? p->dir : "", p->name, NULL) : NULL, *out = NULL;
    char *argv[8] = { 0 }; int n = 0, st = 1;
    if (z) {
        argv[n++] = z; argv[n++] = "--file-selection";
        if (to) { argv[n++] = "--save"; argv[n++] = "--filename"; argv[n++] = to; } else if (p->many) { argv[n++] = "--multiple"; argv[n++] = "--separator=\n"; }
    } else if (k) {
        argv[n++] = k;
        if (to) { argv[n++] = "--getsavefilename"; argv[n++] = to; } else { argv[n++] = "--getopenfilename"; argv[n++] = (char *)g_get_home_dir(); if (p->many) { argv[n++] = "--multiple"; argv[n++] = "--separate-output"; } }
    } else { fprintf(stderr, "no file dialog: neither the desktop's portal, nor zenity, nor kdialog\n"); if (to) { buf_add(&p->paths, to, strlen(to)); buf_add(&p->paths, "\n", 1); } } // the folder it offered will do
    if (n && g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && !st && out) {
        for (char *l = out, *e; *l; l = e + (*e != 0)) { e = l + strcspn(l, "\n"); if (*l == '/') { buf_add(&p->paths, l, (size_t)(e - l)); buf_add(&p->paths, "\n", 1); } }
    }
    g_free(out); g_free(z); g_free(k); g_free(to);
    pick_done(p);
}
static void pick_answer(GDBusConnection *c, const gchar *from, const gchar *path, const gchar *iface, const gchar *what, GVariant *v, gpointer u) {
    Pick *p = u; uint32_t st = 1; GVariant *o = NULL; (void)c; (void)from; (void)path; (void)iface; (void)what;
    if (g_variant_is_of_type(v, G_VARIANT_TYPE("(ua{sv})"))) g_variant_get(v, "(u@a{sv})", &st, &o);
    GVariant *l = o && !st ? g_variant_lookup_value(o, "uris", G_VARIANT_TYPE("as")) : NULL; GVariantIter it; const char *uri;
    if (l) {
        g_variant_iter_init(&it, l);
        while (g_variant_iter_next(&it, "&s", &uri)) { char *f = g_filename_from_uri(uri, NULL, NULL); if (f) { buf_add(&p->paths, f, strlen(f)); buf_add(&p->paths, "\n", 1); } g_free(f); }
        g_variant_unref(l);
    }
    if (o) g_variant_unref(o);
    pick_done(p);
}
static void pick_asked(GObject *o, GAsyncResult *r, gpointer u) {
    Pick *p = u; GError *e = NULL; GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, &e);
    if (v) { // an old portal answers on another path than the one expected
        const char *h; g_variant_get(v, "(&o)", &h);
        if (strcmp(h, p->handle)) { g_dbus_connection_signal_unsubscribe(g_bus, p->sub); p->sub = g_dbus_connection_signal_subscribe(g_bus, NULL, "org.freedesktop.portal.Request", "Response", h, NULL, 0, pick_answer, p, NULL); }
        g_variant_unref(v);
        return;
    }
    g_error_free(e);
    g_dbus_connection_signal_unsubscribe(g_bus, p->sub); p->sub = 0;
    if (!eb_run(0, pick_tool, p)) pick_done(p);
}
static gboolean pick_ask(gpointer a) {
    Pick *p = a; static unsigned serial; char token[32], *me = g_strdup(g_dbus_connection_get_unique_name(g_bus) + 1);
    snprintf(token, sizeof token, "ebachat%u", ++serial);
    p->handle = g_strdup_printf(PORTAL_PATH "/request/%s/%s", g_strdelimit(me, ".", '_'), token); g_free(me);
    p->sub = g_dbus_connection_signal_subscribe(g_bus, NULL, "org.freedesktop.portal.Request", "Response", p->handle, NULL, 0, pick_answer, p, NULL);
    GVariantBuilder o; g_variant_builder_init(&o, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&o, "{sv}", "handle_token", g_variant_new_string(token));
    if (p->many) g_variant_builder_add(&o, "{sv}", "multiple", g_variant_new_boolean(TRUE));
    if (p->name) g_variant_builder_add(&o, "{sv}", "current_name", g_variant_new_string(p->name));
    if (p->name && p->dir) g_variant_builder_add(&o, "{sv}", "current_folder", g_variant_new_bytestring(p->dir));
    // ponytail: the dialog does not know whose it is ("" as its parent); Wayland's xdg-foreign would tell it.
    g_dbus_connection_call(g_bus, PORTAL, PORTAL_PATH, "org.freedesktop.portal.FileChooser", p->name ? "SaveFile" : "OpenFile", g_variant_new("(ssa{sv})", "", "", &o), G_VARIANT_TYPE("(o)"), 0, -1, NULL, pick_asked, p);
    return G_SOURCE_REMOVE;
}
static void pick_start(Pick v) {
    Pick *p = malloc(sizeof(Pick));
    if (!p) return;
    *p = v;
    if (g_bus && g_running) later(pick_ask, p); else if (!eb_run(0, pick_tool, p)) pick_done(p);
}
void eb_pick_files(int64_t id, uint64_t host, int32_t many) { (void)host; pick_start((Pick){ .id = id, .many = many != 0 }); }
void eb_save_as(int64_t id, uint64_t host, const uint8_t *dir, size_t dn, const uint8_t *name, size_t nn) { (void)host; pick_start((Pick){ .id = id, .dir = dn ? dup8(dir, dn) : NULL, .name = (char *)text(name, nn, 250) }); }

// ---------------------------------------------------------------- what a crash leaves behind

static char g_crash[4200]; static struct sigaction g_was[32];
static size_t stamp(char *b, size_t n, time_t at) { struct tm t; localtime_r(&at, &t); return strftime(b, n, "Time: %Y-%m-%d %H:%M:%S\n", &t); }
static void crashed(int sig, siginfo_t *i, void *u) {
    // The memory may be broken: nothing but the stack from here on.
    static atomic_int once; (void)u;
    if (!atomic_exchange(&once, 1)) {
        int f = open(g_crash, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); char b[256]; void *fr[32];
        size_t n = stamp(b, sizeof b, time(NULL)); n += (size_t)snprintf(b + n, sizeof b - n, "signal %d at %p\nbacktrace:\n", sig, i ? i->si_addr : NULL);
        if (f >= 0) { if (write(f, b, n) > 0) backtrace_symbols_fd(fr, backtrace(fr, 32), f); close(f); }
    }
    sigaction(sig, &g_was[sig], NULL); // the fault comes again, to whoever was there before
}
// A trap writes its words to stderr and ends the process: with nobody reading it, they go to a file here,
// and the next start makes `last-panic.txt` of what an ended copy left.
void eb_crash_file(const uint8_t *dir, size_t n) {
    char *d = dup8(dir, n), p[4400];
    if (!d) return;
    snprintf(g_crash, sizeof g_crash, "%.4000s/last-panic.txt", d);
    make_parent(g_crash);
    void *warm[2]; backtrace(warm, 2); // loads what it needs now, not in the middle of a crash
    static const int sig[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    struct sigaction s = { .sa_sigaction = crashed, .sa_flags = SA_SIGINFO | SA_ONSTACK };
    for (size_t i = 0; i < 5; i++) sigaction(sig[i], &s, &g_was[sig[i]]);
    DIR *l = opendir(d);
    for (struct dirent *e; l && (e = readdir(l));) {
        if (strncmp(e->d_name, "stderr-", 7)) continue;
        snprintf(p, sizeof p, "%.4000s/%.255s", d, e->d_name);
        int f = open(p, O_RDONLY | O_CLOEXEC); char b[8300]; struct stat st;
        if (f < 0) continue;
        if (!flock(f, LOCK_EX | LOCK_NB) && !fstat(f, &st)) { // held while its owner lives
            size_t k = stamp(b, 100, st.st_mtim.tv_sec); ssize_t got = read(f, b + k, 8192); b[k + (size_t)(got > 0 ? got : 0)] = 0;
            if (strstr(b, "blood trap")) file_put(g_crash, (uint8_t *)b, strlen(b));
            unlink(p);
        }
        close(f);
    }
    if (l) closedir(l);
    struct stat st, null;
    // A terminal, a pipe or a file is read by somebody; the journal's socket and /dev/null are not.
    if (!fstat(2, &st) && !S_ISSOCK(st.st_mode) && !(S_ISCHR(st.st_mode) && !stat("/dev/null", &null) && st.st_rdev == null.st_rdev)) { free(d); return; }
    snprintf(p, sizeof p, "%.4000s/stderr-%d.txt", d, (int)getpid());
    int f = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (f >= 0) { flock(f, LOCK_EX | LOCK_NB); dprintf(f, "program at %p\n", (void *)&g_was); dup2(f, 2); } // left open: it holds the lock
    free(d);
}
