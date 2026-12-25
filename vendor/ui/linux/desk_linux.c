// What a chat window needs beyond the engine's own calls: window commands, a clipboard of several formats,
// dropped files, dead keys. Included by shell_linux.c after the Wayland and X11 code; the ui_linux_* functions
// (ui_linux.h) are for the app's own native layer.

#define CLIP_ITEMS 6u
static pthread_mutex_t g_desk_mu = PTHREAD_MUTEX_INITIALIZER;
static UiLinuxNews     g_news;
static ClipItem        g_clip[CLIP_ITEMS], g_clip_next[CLIP_ITEMS]; // on the clipboard now, and put there by the UI thread's next turn
static uint32_t        g_clip_n, g_clip_next_n;
static bool            g_clip_due;
static char            g_token[256];

void ui_linux_on_news(UiLinuxNews fn) { g_news = fn; }
UI_LINUX_INTERNAL void desk_tell(LinuxShell *s, int32_t what, int64_t a, int64_t b, int64_t c, const uint8_t *data, size_t n) {
    (void)s;
    if (g_news) g_news(what, a, b, c, data, n);
}
UI_LINUX_INTERNAL void desk_drop(LinuxShell *s, int32_t what, double x, double y, const uint8_t *uris, size_t n) {
    desk_tell(s, UI_LINUX_DROP, what, (int64_t)x, (int64_t)y, uris, n);
}
void ui_linux_wake(uint64_t host) { BORROW_SHELL(s, host); if (s) signal_wake(s); }
void ui_linux_token(const char *token) {
    pthread_mutex_lock(&g_desk_mu);
    snprintf(g_token, sizeof g_token, "%s", token ? token : "");
    pthread_mutex_unlock(&g_desk_mu);
}

// ---- Clipboard ----------------------------------------------------------------------------------

static void clip_clear(ClipItem *v, uint32_t *n) {
    for (uint32_t i = 0; i < *n; i++) { ui_linux_scrub(v[i].p, v[i].n); free(v[i].p); }
    memset(v, 0, CLIP_ITEMS * sizeof *v);
    *n = 0;
}
static void clip_fill(ClipItem *v, uint32_t *n, const UiLinuxClip *items, size_t count) {
    clip_clear(v, n);
    for (size_t i = 0; i < count && *n < CLIP_ITEMS; i++) {
        uint8_t *p = items[i].n ? malloc(items[i].n) : NULL;
        if (!p) continue;
        memcpy(p, items[i].p, items[i].n);
        ClipItem *to = &v[(*n)++];
        snprintf(to->mime, sizeof to->mime, "%s", items[i].mime); to->p = p; to->n = items[i].n;
    }
}
#define CLIP_TEXT "text/plain;charset=utf-8"
static const char *const k_text_names[] = { CLIP_TEXT, "UTF8_STRING", "text/plain", "STRING", "TEXT", NULL };
static bool clip_is_text(const char *mime) {
    for (int i = 0; k_text_names[i]; i++) if (!strcmp(mime, k_text_names[i])) return true;
    return false;
}
UI_LINUX_INTERNAL const ClipItem *clip_item(const char *mime) {
    if (clip_is_text(mime)) mime = CLIP_TEXT;
    for (uint32_t i = 0; i < g_clip_n; i++) if (!strcmp(g_clip[i].mime, mime)) return &g_clip[i];
    return NULL;
}
UI_LINUX_INTERNAL uint32_t clip_items(const ClipItem **out) { *out = g_clip; return g_clip_n; }
UI_LINUX_INTERNAL void clip_lost(void) { clip_clear(g_clip, &g_clip_n); }
static bool clip_offer(LinuxShell *s) {
    if (s->kind == UI_SURFACE_XCB) return x11_offer_clip(s);
    if (s->kind == UI_SURFACE_WAYLAND) { wayland_offer_clip(s); return true; }
    return false;
}
void ui_linux_clip_set(uint64_t host, const UiLinuxClip *items, size_t count) {
    pthread_mutex_lock(&g_desk_mu);
    clip_fill(g_clip_next, &g_clip_next_n, items, count);
    g_clip_due = true;
    pthread_mutex_unlock(&g_desk_mu);
    ui_linux_wake(host);
}
// What other threads asked of the window, on its own one.
UI_LINUX_INTERNAL void desk_run_pending(LinuxShell *s) {
    pthread_mutex_lock(&g_desk_mu);
    bool due = g_clip_due;
    if (due) {
        clip_clear(g_clip, &g_clip_n);
        memcpy(g_clip, g_clip_next, sizeof g_clip); g_clip_n = g_clip_next_n;
        memset(g_clip_next, 0, sizeof g_clip_next); g_clip_next_n = 0;
        g_clip_due = false;
    }
    pthread_mutex_unlock(&g_desk_mu);
    if (due) (void)clip_offer(s);
}
static uint8_t *clip_get(LinuxShell *s, const char *const *mimes, size_t *n) {
    desk_run_pending(s);
    *n = 0;
    if (!s->dead && s->kind == UI_SURFACE_XCB) return x11_clip_get(s, mimes, n);
    if (!s->dead && s->kind == UI_SURFACE_WAYLAND) return wayland_clip_get(s, mimes, n);
    return NULL;
}
uint8_t *ui_linux_clip_get(uint64_t host, const char *const *mimes, size_t *n) {
    BORROW_SHELL(s, host);
    *n = 0;
    return s ? clip_get(s, mimes, n) : NULL;
}
// The engine asks for the length first and for the bytes right after it: what was read is kept in between.
static uint8_t *g_text; static size_t g_text_n; static uint64_t g_text_ns;
uint64_t blood_ui_clipboard_read(uint64_t host, uint8_t *out, uint64_t cap) {
    BORROW_SHELL(s, host);
    if (!s) return 0uLL;
    if (!out || !cap || !g_text || mono_ns() - g_text_ns > 1000000000uLL) { free(g_text); g_text = clip_get(s, k_text_names, &g_text_n); g_text_ns = mono_ns(); }
    uint64_t n = g_text_n;
    if (!out || !cap) return n;
    if (n > cap) n = 0; else if (n) { memcpy(out, g_text, n); if (n < cap) out[n] = 0; }
    ui_linux_scrub(g_text, g_text_n); free(g_text); g_text = NULL; g_text_n = 0;
    return n;
}
uint64_t blood_ui_clipboard_write(uint64_t host, const uint8_t *text, uint64_t len) {
    BORROW_SHELL(s, host);
    if (!s || s->dead || (len && !text) || (len && ui_utf8_clamp(text, len, len) != len)) return 0uLL;
    pthread_mutex_lock(&g_desk_mu);
    clip_fill(g_clip, &g_clip_n, &(UiLinuxClip){ CLIP_TEXT, text, len }, 1);
    g_clip_due = false;
    pthread_mutex_unlock(&g_desk_mu);
    return clip_offer(s);
}

// ---- Keys ---------------------------------------------------------------------------------------

static uint32_t key_char(struct xkb_keymap *map, uint32_t kc, uint32_t lay, uint32_t lvl) {
    const xkb_keysym_t *v = NULL;
    return xkb_keymap_key_get_syms_by_level(map, kc, lay, lvl, &v) == 1 ? xkb_keysym_to_utf32(v[0]) : 0u;
}
// The character a shortcut names a key by: the layout's own when it is ASCII, else the one another of the
// user's layouts has there, else the US keyboard's. Ctrl+C stays Ctrl+C on a Cyrillic layout.
UI_LINUX_INTERNAL uint32_t latin_of_key(struct xkb_keymap *map, uint32_t kc, uint32_t layout) {
    uint32_t n = map ? xkb_keymap_num_layouts_for_key(map, kc) : 0u;
    for (uint32_t i = 0; i <= n; i++) {
        uint32_t lay = i == 0 ? layout : i - 1u;
        if (lay >= n) continue;
        uint32_t a = key_char(map, kc, lay, 0), b = key_char(map, kc, lay, 1);
        if (b >= '0' && b <= '9') return b; // the digits of a French keyboard are typed with Shift
        if (a > 32u && a < 127u) return a;
    }
    static const char us[] = "\0\0" "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./";
    return kc >= 8u && kc - 8u < sizeof us - 1u ? (uint8_t)us[kc - 8u] : 0u;
}
uint32_t ui_linux_key_of(uint64_t host, uint32_t ch, bool *shift) {
    BORROW_SHELL(s, host);
    *shift = s && (s->last_mods & MOD_SHIFT) != 0u;
    if (!s || !s->xkb_map) return ch;
    for (uint32_t kc = xkb_keymap_min_keycode(s->xkb_map); kc <= xkb_keymap_max_keycode(s->xkb_map); kc++) {
        uint32_t n = xkb_keymap_num_layouts_for_key(s->xkb_map, kc);
        for (uint32_t lay = 0; lay < n; lay++) for (uint32_t lvl = 0; lvl < 2u; lvl++) if (key_char(s->xkb_map, kc, lay, lvl) == ch) {
            uint32_t l = latin_of_key(s->xkb_map, kc, lay);
            return l >= 'a' && l <= 'z' ? l : ch;
        }
    }
    return ch;
}
int64_t ui_linux_idle_ms(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s) return -1;
    if (s->kind == UI_SURFACE_XCB) return s->dead ? -1 : x11_idle_ms(s);
    if (!s->idle_note) return -1;
    return s->idle_since ? (int64_t)((mono_ns() - s->idle_since) / 1000000uLL) : 0;
}

int64_t ui_linux_quiet_ms(uint64_t host) { BORROW_SHELL(s, host); return s && s->input_ns ? (int64_t)((mono_ns() - s->input_ns) / 1000000uLL) : 0; }
void ui_linux_icon(uint64_t host, const uint8_t *argb, int side) { BORROW_SHELL(s, host); if (s && !s->dead && s->kind == UI_SURFACE_XCB) x11_set_icon(s, argb, side); }
bool ui_linux_new_token(uint64_t host, char *out, size_t cap) {
    BORROW_SHELL(s, host);
    out[0] = 0;
    if (!s || s->dead) return false;
    if (s->kind == UI_SURFACE_WAYLAND) return wayland_new_token(s, out, cap);
    static unsigned serial;
    if (s->kind == UI_SURFACE_XCB) snprintf(out, cap, "ebachat-%d-%u_TIME%u", (int)getpid(), ++serial, s->x11_time);
    return out[0] != 0;
}

// ---- The window ---------------------------------------------------------------------------------

static int64_t desk_show(LinuxShell *s, uint64_t host, int64_t on) {
    if (!on) return (int64_t)blood_linux_set_visible(host, 0);
    char token[sizeof g_token];
    pthread_mutex_lock(&g_desk_mu);
    memcpy(token, g_token, sizeof token); g_token[0] = 0;
    pthread_mutex_unlock(&g_desk_mu);
    (void)blood_linux_set_visible(host, 1);
    if (s->kind == UI_SURFACE_WAYLAND) wayland_activate(s, token);
    else if (s->kind == UI_SURFACE_XCB) {
        const char *t = strstr(token, "_TIME"); // the click's, in a startup id
        x11_root_message(s, s->net_active, 2u, t ? (uint32_t)strtoul(t + 5, NULL, 10) : s->x11_time, 0u, 0u);
    }
    return 1;
}
int64_t ui_linux_win(uint64_t host, int32_t cmd, int64_t a) {
    BORROW_SHELL(s, host);
    if (!s || s->dead) return 0;
    bool wl = s->kind == UI_SURFACE_WAYLAND && s->xdg_top, x11 = s->kind == UI_SURFACE_XCB;
    int64_t r = 1;
    switch (cmd) {
        case UI_LINUX_W_MINIMIZE:
            if (wl) xdg_toplevel_set_minimized(s->xdg_top);
            else if (x11) x11_root_message(s, s->wm_change_state, 3u, 0u, 0u, 0u); // IconicState
            break;
        case UI_LINUX_W_TOGGLE_MAX:
            if (wl) { if (s->maximized) xdg_toplevel_unset_maximized(s->xdg_top); else xdg_toplevel_set_maximized(s->xdg_top); }
            else if (x11) x11_root_message(s, s->net_state, 2u, s->net_max_v, s->net_max_h, 1u);
            break;
        case UI_LINUX_W_CLOSE: push(s, (HostEvent){ .kind = EV_QUIT, .t_ns = mono_ns() }); break;
        case UI_LINUX_W_DRAG: s->drag_armed = s->own_frame && (s->btn_down & 1u); break;
        case UI_LINUX_W_MENU: if (wl && s->own_frame && s->wl_seat) xdg_toplevel_show_window_menu(s->xdg_top, s->wl_seat, s->press_serial, (int32_t)s->ptr_x, (int32_t)s->ptr_y); break;
        case UI_LINUX_W_SHOW: return desk_show(s, host, a);
        case UI_LINUX_W_IS_MAX: return s->maximized;
        case UI_LINUX_W_IS_FRONT: return s->focused;
        case UI_LINUX_W_IS_VISIBLE: return s->kind == UI_SURFACE_HEADLESS || (ui_shell_core_is_visible(&s->core) && !s->minimized);
        case UI_LINUX_W_DPI: return lroundf(effective_scale(s) * 96.0f);
        case UI_LINUX_W_SCALE_120: return lroundf(effective_scale(s) * 120.0f);
        case UI_LINUX_W_HOVERED: return s->hovered;
        case UI_LINUX_W_IS_FULL: return s->fullscreen;
        case UI_LINUX_W_OWN_FRAME: return s->own_frame;
        case UI_LINUX_W_CANT: return s->cant;
        default: r = 0;
    }
    if (wl && wl_display_flush(s->wl_dpy) < 0 && errno != EAGAIN) shell_die(s);
    return r;
}
bool ui_linux_place(uint64_t host, float out[5]) {
    BORROW_SHELL(s, host);
    if (!s || s->dead) return false;
    out[0] = out[1] = 0.0f;
    if (s->kind == UI_SURFACE_XCB) x11_position(s, &out[0], &out[1]);
    out[2] = (float)(s->rest_w ? s->rest_w : s->w_pt); out[3] = (float)(s->rest_h ? s->rest_h : s->h_pt);
    out[4] = s->maximized;
    return true;
}
bool ui_linux_put(uint64_t host, float x, float y, float w, float h, bool maximized) {
    BORROW_SHELL(s, host);
    if (!s || s->dead) return false;
    // No bigger than the screen it is to be on.
    UiDisplayMetrics m;
    if ((s->kind == UI_SURFACE_XCB && fill_x11_display(s, false, &m)) || (s->kind == UI_SURFACE_WAYLAND && fill_wayland_display(s, &m))) {
        if (m.visible[2] > 200.0f && w > m.visible[2]) w = m.visible[2];
        if (m.visible[3] > 200.0f && h > m.visible[3]) h = m.visible[3];
    }
    if (s->kind == UI_SURFACE_XCB && (x != 0.0f || y != 0.0f)) x11_put(s, x, y, w);
    s->rest_w = (uint32_t)w; s->rest_h = (uint32_t)h;
    blood_ui_set_logical_size(host, (uint32_t)w, (uint32_t)h);
    // Nobody else tells the app: a size the compositor leaves to us comes back in no configure event.
    push(s, (HostEvent){ .kind = EV_RESIZE, .a = (int32_t)(s->w_pt * 16u), .b = (int32_t)(s->h_pt * 16u), .t_ns = mono_ns() });
    if (maximized) {
        s->maximized = true; // asked for as the window shows
        if (s->kind == UI_SURFACE_WAYLAND) wayland_sync_attrs(s);
    }
    return true;
}
