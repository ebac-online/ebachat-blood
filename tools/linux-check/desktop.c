// A stand-in desktop: notifications, the tray's watcher, the settings' and files' portal, the file manager. Says what it was told.
#include <gio/gio.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static GDBusConnection *B; static GMainLoop *L; static uint32_t N; static char *item;
static const char X[] = "<node>"
"<interface name='org.freedesktop.Notifications'><method name='GetCapabilities'><arg type='as' direction='out'/></method><method name='Notify'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='as' direction='in'/><arg type='a{sv}' direction='in'/><arg type='i' direction='in'/><arg type='u' direction='out'/></method><method name='CloseNotification'><arg type='u' direction='in'/></method><signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal><signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal></interface>"
"<interface name='org.kde.StatusNotifierWatcher'><method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method><property name='IsStatusNotifierHostRegistered' type='b' access='read'/></interface>"
"<interface name='org.freedesktop.portal.Settings'><method name='Read'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/></method><signal name='SettingChanged'><arg type='s'/><arg type='s'/><arg type='v'/></signal></interface>"
"<interface name='org.freedesktop.portal.FileChooser'><method name='OpenFile'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method><method name='SaveFile'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method></interface>"
"<interface name='org.freedesktop.FileManager1'><method name='ShowItems'><arg type='as' direction='in'/><arg type='s' direction='in'/></method></interface></node>";
static void say(const char *m, GVariant *v) { char *s = v ? g_variant_print(v, FALSE) : g_strdup(""); if (strlen(s) > 700) strcpy(s + 700, "..."); printf("desktop: %s %s\n", m, s); fflush(stdout); g_free(s); }
static gboolean click(gpointer p) { uint32_t n = GPOINTER_TO_UINT(p); g_dbus_connection_emit_signal(B, NULL, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "ActivationToken", g_variant_new("(us)", n, "tok"), NULL); g_dbus_connection_emit_signal(B, NULL, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "ActionInvoked", g_variant_new("(us)", n, "default"), NULL); return FALSE; }
static gboolean poke(gpointer p) {
    (void)p; static const char *const what[][3] = { { "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "GetAll" }, { "/MenuBar", "com.canonical.dbusmenu", "GetLayout" }, { "/MenuBar", "com.canonical.dbusmenu", "GetGroupProperties" }, { "/MenuBar", "com.canonical.dbusmenu", "Event" }, { "/MenuBar", "com.canonical.dbusmenu", "Event" }, { "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate" } };
    for (int i = 0; i < 6; i++) {
        GVariant *a = i == 0 ? g_variant_new("(s)", "org.kde.StatusNotifierItem") : i == 1 ? g_variant_new("(iias)", 0, -1, NULL) : i == 2 ? g_variant_new_parsed("([0, 1, 2, 3], @as [])") : i < 5 ? g_variant_new("(isvu)", i - 1, "clicked", g_variant_new_int32(0), 0) : g_variant_new("(ii)", 1, 1);
        GError *e = NULL; GVariant *r = g_dbus_connection_call_sync(B, item, what[i][0], what[i][1], what[i][2], a, NULL, 0, 2000, NULL, &e);
        if (r && !i) { GVariant *d = g_variant_get_child_value(r, 0), *px = g_variant_lookup_value(d, "IconPixmap", NULL); printf("desktop: icon %d sizes, tip ", px ? (int)g_variant_n_children(px) : -1); say("", g_variant_lookup_value(d, "ToolTip", NULL)); } else if (r) say(what[i][2], r); else say(e->message, NULL);
    }
    return FALSE;
}
static gboolean dark(gpointer p) { (void)p; g_dbus_connection_emit_signal(B, NULL, "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Settings", "SettingChanged", g_variant_new("(ssv)", "org.freedesktop.appearance", "color-scheme", g_variant_new_uint32(0)), NULL); return FALSE; }
static gboolean picked(gpointer p) { char **a = p; g_dbus_connection_emit_signal(B, a[1], a[0], "org.freedesktop.portal.Request", "Response", a[2][0] == 'S' ? g_variant_new_parsed("(uint32 0, {'uris': <['file:///tmp/save%20me.txt']>})") : g_variant_new_parsed("(uint32 0, {'uris': <['file:///tmp/a%20b.txt', 'file:///tmp/%D1%84.png']>})"), NULL); return FALSE; }
static void call(GDBusConnection *c, const char *from, const char *path, const char *iface, const char *m, GVariant *v, GDBusMethodInvocation *i, gpointer u) {
    (void)c; (void)path; (void)iface; (void)u; GVariant *o = NULL; say(m, v);
    if (!strcmp(m, "GetCapabilities")) o = g_variant_new_parsed("(['body', 'body-markup', 'actions'],)");
    else if (!strcmp(m, "Notify")) { uint32_t was; g_variant_get_child(v, 1, "u", &was); if (!was) was = ++N; o = g_variant_new("(u)", was); if (was == 2) g_timeout_add(100, click, GUINT_TO_POINTER(was)); }
    else if (!strcmp(m, "RegisterStatusNotifierItem")) { item = g_strdup(from); if (!g_getenv("QUIET")) g_timeout_add(300, poke, NULL); }
    else if (!strcmp(m, "Read")) { const char *k; g_variant_get(v, "(&s&s)", NULL, &k); if (!strcmp(k, "color-scheme")) { o = g_variant_new("(v)", g_variant_new_variant(g_variant_new_uint32(1))); g_timeout_add(1500, dark, NULL); } else { g_dbus_method_invocation_return_dbus_error(i, "org.x.No", "none"); return; } }
    else if (!strcmp(m, "OpenFile") || !strcmp(m, "SaveFile")) { GVariant *d = g_variant_get_child_value(v, 2); const char *t = ""; g_variant_lookup(d, "handle_token", "&s", &t); char *me = g_strdelimit(g_strdup(from + 1), ".", '_'); char **a = g_new0(char *, 3); a[0] = g_strdup_printf("/org/freedesktop/portal/desktop/request/%s/%s", me, t); a[1] = g_strdup(from); a[2] = g_strdup(m); g_timeout_add(100, picked, a); o = g_variant_new("(o)", a[0]); }
    g_dbus_method_invocation_return_value(i, o);
}
static GVariant *get(GDBusConnection *c, const char *f, const char *p, const char *i, const char *n, GError **e, gpointer u) { (void)c; (void)f; (void)p; (void)i; (void)n; (void)e; (void)u; return g_variant_new_boolean(TRUE); }
static void unity(GDBusConnection *c, const char *f, const char *p, const char *i, const char *n, GVariant *v, gpointer u) { (void)c; (void)f; (void)p; (void)i; (void)u; say(n, v); }
int main(void) {
    static const GDBusInterfaceVTable vt = { call, get, NULL, { 0 } }; B = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); L = g_main_loop_new(NULL, FALSE);
    GDBusNodeInfo *n = g_dbus_node_info_new_for_xml(X, NULL); static const char *const P[] = { "/org/freedesktop/Notifications", "/StatusNotifierWatcher", "/org/freedesktop/portal/desktop", "/org/freedesktop/portal/desktop", "/org/freedesktop/FileManager1" };
    for (int i = 0; i < 5; i++) if (!g_dbus_connection_register_object(B, P[i], n->interfaces[i], &vt, NULL, NULL, NULL)) puts("no object");
    g_dbus_connection_signal_subscribe(B, NULL, "com.canonical.Unity.LauncherEntry", NULL, NULL, NULL, 0, unity, NULL, NULL);
    static const char *const names[] = { "org.freedesktop.Notifications", "org.kde.StatusNotifierWatcher", "org.freedesktop.portal.Desktop", "org.freedesktop.FileManager1" };
    for (int i = 0; i < 4; i++) g_bus_own_name_on_connection(B, names[i], 0, NULL, NULL, NULL, NULL);
    g_main_loop_run(L);
}
