// X11/XCB fallback backend for the Linux ui host (pkg/ui/linux/x11_linux.c):
// window creation, EWMH atoms & state messages, event pumping, and RandR display metrics.
#include "shell_linux.h"

#if UI_LINUX_HAS_SHELL
#include <dlfcn.h>
#include <sys/uio.h>
#include <xcb/xcbext.h>
#ifndef UI_LINUX_SHELL_UNITY
UI_LINUX_DEP_LIB("xcb");
#if UI_LINUX_HAS_XRANDR
UI_LINUX_DEP_LIB("xcb-randr");
#endif
#endif

// Pure X11 key repeat classification (no xcb types) so the host and the unit test share one rule:
// X11 reports repeats as a release immediately followed by a press with the same keycode and time.
static inline bool x11_repeat_consume_press(
    bool *has_rel, uint8_t last_detail, uint32_t last_time,
    bool synthetic, uint8_t detail, uint32_t ev_time, uint32_t current_time
) {
    bool is_rep = !synthetic && ev_time != current_time
        && *has_rel && last_detail == detail && last_time == ev_time;
    *has_rel = false;
    return is_rep;
}

static inline void x11_repeat_record_release(
    bool *has_rel, uint8_t *last_detail, uint32_t *last_time,
    bool no_key, bool synthetic, uint8_t detail, uint32_t ev_time, uint32_t current_time
) {
    if (!no_key && !synthetic && ev_time != current_time) {
        *last_detail = detail;
        *last_time = ev_time;
        *has_rel = true;
    } else {
        *has_rel = false;
    }
}

UI_LINUX_INTERNAL void configure_x11_window_size(LinuxShell *s) {
    if (!s || s->kind != UI_SURFACE_XCB || !s->xcb || !s->xwin) return;
    float es = effective_scale(s);
    long lpw = lroundf((float)s->w_pt * es);
    long lph = lroundf((float)s->h_pt * es);
    uint32_t pw = lpw < 16L ? 16u : (lpw > 65535L ? 65535u : (uint32_t)lpw);
    uint32_t ph = lph < 16L ? 16u : (lph > 65535L ? 65535u : (uint32_t)lph);
    uint32_t vals[2] = { pw, ph };
    xcb_configure_window(s->xcb, s->xwin, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, vals);
    xcb_flush(s->xcb);
}

static inline bool x11_configure_size_pt(uint16_t width_px, uint16_t height_px, float eff_scale, uint32_t *w_out, uint32_t *h_out) {
    if (width_px == 0u || height_px == 0u) return false;
    float es = (isfinite(eff_scale) && eff_scale > 0.0f) ? eff_scale : 1.0f;
    float w_pt = (float)width_px / es;
    float h_pt = (float)height_px / es;
    uint32_t nw = (!isfinite(w_pt) || w_pt >= 16384.0f) ? 16384u : (uint32_t)(lroundf(w_pt) < 1L ? 0L : lroundf(w_pt));
    uint32_t nh = (!isfinite(h_pt) || h_pt >= 16384.0f) ? 16384u : (uint32_t)(lroundf(h_pt) < 1L ? 0L : lroundf(h_pt));
    if (nw < 1u || nh < 1u) return false;
    if (w_out) *w_out = nw;
    if (h_out) *h_out = nh;
    return true;
}

static inline void x11_pack_size_hints(float min_w_pt, float min_h_pt, float eff_scale, uint32_t hints[18]) {
    // ICCCM WM_SIZE_HINTS (18 32-bit fields): flags[0] = PMinSize (1<<4), min_width[5], min_height[6].
    memset(hints, 0, 18u * sizeof(hints[0]));
    bool has_w = isfinite(min_w_pt) && min_w_pt > 0.0f;
    bool has_h = isfinite(min_h_pt) && min_h_pt > 0.0f;
    if (!has_w && !has_h) return;
    float es = (isfinite(eff_scale) && eff_scale > 0.0f) ? eff_scale : 1.0f;
    uint32_t mw = 1u;
    if (has_w) {
        float w_px = ceilf(min_w_pt) * es;
        if (!isfinite(w_px) || w_px >= 65535.0f) mw = 65535u;
        else { long r = lroundf(w_px); mw = r < 1L ? 1u : (uint32_t)r; }
    }
    uint32_t mh = 1u;
    if (has_h) {
        float h_px = ceilf(min_h_pt) * es;
        if (!isfinite(h_px) || h_px >= 65535.0f) mh = 65535u;
        else { long r = lroundf(h_px); mh = r < 1L ? 1u : (uint32_t)r; }
    }
    hints[0] = 1u << 4;
    hints[5] = mw;
    hints[6] = mh;
}

static inline size_t x11_format_wm_class(const char *inst, char buf[512]) {
    size_t pos = 0u;
    bool has_nonspace = false;
    for (size_t i = 0u; inst && inst[i] != '\0' && pos < 254u; i++) {
        unsigned char c = (unsigned char)inst[i];
        if (c >= 0x20u && c <= 0x7Eu) {
            buf[pos++] = (char)c;
            if (c != ' ') has_nonspace = true;
        }
    }
    if (!has_nonspace) { memcpy(buf, "blood", 5u); pos = 5u; }
    size_t ilen = pos;
    buf[pos++] = '\0';
    memcpy(buf + pos, buf, ilen);
    if (buf[pos] >= 'a' && buf[pos] <= 'z') buf[pos] = (char)(buf[pos] - 'a' + 'A');
    pos += ilen;
    buf[pos++] = '\0';
    return pos;
}

static void x11_apply_min_size(LinuxShell *s) {
    uint32_t hints[18];
    x11_pack_size_hints(s->min_w_pt, s->min_h_pt, effective_scale(s), hints);
    if (s->put) hints[0] |= 1u; // USPosition: the window opens where it is
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin,
                        XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 32u, 18u, hints);
    xcb_flush(s->xcb);
}

UI_LINUX_INTERNAL void sync_x11_min_size(LinuxShell *s) {
    if (!s || s->kind != UI_SURFACE_XCB || !s->xcb || !s->xwin) return;
    x11_apply_min_size(s);
}

#define X11_CLIP_MAX (64u * 1024u * 1024u)

typedef struct X11Clip {
    xcb_atom_t   clipboard, targets, prop, incr, utf8;
    bool         reading, done, ok, in_parts;
    xcb_atom_t   sel, target;
    uint8_t     *buf;
    size_t       len, cap;
    // A drag over the window (XDND): who drags, and where the pointer was last.
    xcb_atom_t   dnd_aware, dnd_enter, dnd_position, dnd_status, dnd_leave, dnd_drop, dnd_finished, dnd_selection, dnd_types, dnd_copy, uri_list;
    xcb_window_t dnd_from;
    bool         files;
    double       dnd_x, dnd_y;
} X11Clip;

static xcb_atom_t intern(xcb_connection_t *c, const char *name);

static bool x11_clip_append(X11Clip *c, const uint8_t *src, size_t n) {
    if (n > X11_CLIP_MAX - c->len) return false;
    if (c->len + n > c->cap) {
        size_t cap = (c->len + n) * 2u + 4096u;
        uint8_t *p = realloc(c->buf, cap);
        if (!p) return false;
        c->buf = p; c->cap = cap;
    }
    memcpy(c->buf + c->len, src, n);
    c->len += n;
    return true;
}
// A piece of what another program answered, or all of it.
static void x11_clip_read_prop(LinuxShell *s, X11Clip *c, xcb_atom_t prop) {
    xcb_get_property_reply_t *r = xcb_get_property_reply(
        s->xcb, xcb_get_property(s->xcb, 1, s->xwin, prop, XCB_GET_PROPERTY_TYPE_ANY, 0u, X11_CLIP_MAX / 4u), NULL);
    if (r && !c->in_parts && c->incr != XCB_ATOM_NONE && r->type == c->incr) {
        c->in_parts = true;
    } else {
        int n = r ? xcb_get_property_value_length(r) : -1;
        bool ok = n >= 0 && r->bytes_after == 0u && x11_clip_append(c, xcb_get_property_value(r), (size_t)n);
        if (!ok || !c->in_parts || n == 0) { c->done = true; c->ok = ok; }
    }
    free(r);
    xcb_flush(s->xcb);
}
// What the owner of a selection gives in one format; NULL when it has none or stays silent for a second.
static uint8_t *x11_sel_get(LinuxShell *s, xcb_atom_t sel, xcb_atom_t target, xcb_timestamp_t t, size_t *n) {
    X11Clip *c = s->x11_clip;
    *n = 0;
    if (!c || c->reading || sel == XCB_ATOM_NONE || target == XCB_ATOM_NONE) return NULL;
    c->reading = true;
    c->done = c->ok = c->in_parts = false;
    c->sel = sel; c->target = target; c->buf = NULL; c->len = c->cap = 0;
    xcb_delete_property(s->xcb, s->xwin, c->prop);
    xcb_convert_selection(s->xcb, s->xwin, sel, target, c->prop, t);
    xcb_flush(s->xcb);
    size_t had = 0;
    uint64_t end = mono_ns() + 1000000000uLL;
    while (!c->done && !s->dead) {
        pump_x11(s);
        if (c->done) break;
        if (c->len > had) { had = c->len; end = mono_ns() + 1000000000uLL; }
        uint64_t now = mono_ns();
        if (now >= end) break;
        struct pollfd f = { .fd = xcb_get_file_descriptor(s->xcb), .events = POLLIN };
        if (poll(&f, 1, (int)((end - now) / 1000000uLL) + 1) > 0 && (f.revents & (POLLHUP | POLLERR | POLLNVAL))) shell_die(s);
    }
    c->reading = false;
    uint8_t *p = c->buf;
    c->buf = NULL;
    if (!c->done || !c->ok || !c->len) { free(p); return NULL; }
    *n = c->len;
    return p;
}
static uint8_t *x11_clip_get(LinuxShell *s, const char *const *mimes, size_t *n) {
    X11Clip *c = s->x11_clip;
    if (!c) return NULL;
    pump_x11(s);
    const ClipItem *v;
    if (clip_items(&v)) { // ours: nobody has taken the clipboard since
        for (; *mimes; mimes++) {
            const ClipItem *it = clip_item(*mimes);
            uint8_t *p = it ? malloc(it->n) : NULL;
            if (p) { memcpy(p, it->p, it->n); *n = it->n; return p; }
        }
        return NULL;
    }
    size_t tn = 0;
    xcb_atom_t *has = (xcb_atom_t *)x11_sel_get(s, c->clipboard, c->targets, XCB_CURRENT_TIME, &tn);
    uint8_t *p = NULL;
    for (; has && !p && *mimes; mimes++) {
        xcb_atom_t want = intern(s->xcb, *mimes);
        for (size_t i = 0; i < tn / sizeof *has; i++) if (has[i] == want) { p = x11_sel_get(s, c->clipboard, want, XCB_CURRENT_TIME, n); break; }
    }
    free(has);
    return p;
}
UI_LINUX_INTERNAL bool x11_offer_clip(LinuxShell *s) {
    X11Clip *c = s->x11_clip;
    const ClipItem *v;
    if (!c || c->clipboard == XCB_ATOM_NONE) return false;
    xcb_set_selection_owner(s->xcb, clip_items(&v) ? s->xwin : XCB_WINDOW_NONE, c->clipboard, s->x11_time);
    if (xcb_flush(s->xcb) <= 0) { shell_die(s); return false; }
    return true;
}
// Another program pastes what was copied here.
// ponytail: one piece, so what the server takes in one request (16 MB as a rule) is the most.
static void x11_clip_handle_request(LinuxShell *s, X11Clip *c, const xcb_selection_request_event_t *q) {
    xcb_selection_notify_event_t a;
    memset(&a, 0, sizeof a);
    a.response_type = XCB_SELECTION_NOTIFY;
    a.time = q->time; a.requestor = q->requestor; a.selection = q->selection; a.target = q->target;
    xcb_atom_t prop = q->property != XCB_ATOM_NONE ? q->property : q->target;
    const ClipItem *v;
    uint32_t n = clip_items(&v);
    if (c && n && q->selection == c->clipboard) {
        if (q->target == c->targets) {
            xcb_atom_t list[16] = { c->targets };
            uint32_t k = 1;
            for (uint32_t i = 0; i < n; i++) list[k++] = intern(s->xcb, v[i].mime);
            if (clip_item("text/plain")) { list[k++] = c->utf8; list[k++] = intern(s->xcb, "text/plain"); list[k++] = XCB_ATOM_STRING; }
            xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, q->requestor, prop, XCB_ATOM_ATOM, 32u, k, list);
            a.property = prop;
        } else {
            xcb_get_atom_name_reply_t *r = xcb_get_atom_name_reply(s->xcb, xcb_get_atom_name(s->xcb, q->target), NULL);
            char name[64] = "";
            if (r && xcb_get_atom_name_name_length(r) < (int)sizeof name) memcpy(name, xcb_get_atom_name_name(r), (size_t)xcb_get_atom_name_name_length(r));
            free(r);
            const ClipItem *it = name[0] ? clip_item(name) : NULL;
            if (it && it->n + 1024u <= (uint64_t)xcb_get_maximum_request_length(s->xcb) * 4u) {
                xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, q->requestor, prop, q->target, 8u, (uint32_t)it->n, it->p);
                a.property = prop;
            }
        }
    }
    xcb_send_event(s->xcb, 0, q->requestor, XCB_EVENT_MASK_NO_EVENT, (const char *)&a);
    xcb_flush(s->xcb);
}

void x11_set_icon(LinuxShell *s, const uint8_t *argb, int side) {
    size_t n = (size_t)side * (size_t)side;
    uint32_t *v = malloc((n + 2) * 4);
    if (!v) return;
    v[0] = v[1] = (uint32_t)side;
    for (size_t i = 0; i < n; i++) v[i + 2] = (uint32_t)argb[i * 4] << 24 | (uint32_t)argb[i * 4 + 1] << 16 | (uint32_t)argb[i * 4 + 2] << 8 | argb[i * 4 + 3];
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, intern(s->xcb, "_NET_WM_ICON"), XCB_ATOM_CARDINAL, 32u, (uint32_t)(n + 2), v);
    xcb_flush(s->xcb);
    free(v);
}

// ---- Files dropped on the window (XDND 5) -------------------------------------------------------

static void x11_send_to(LinuxShell *s, xcb_window_t to, xcb_atom_t type, const uint32_t v[5]) {
    xcb_client_message_event_t m;
    memset(&m, 0, sizeof m);
    m.response_type = XCB_CLIENT_MESSAGE; m.format = 32; m.window = to; m.type = type;
    memcpy(m.data.data32, v, 5u * sizeof *v);
    xcb_send_event(s->xcb, 0, to, XCB_EVENT_MASK_NO_EVENT, (const char *)&m);
    xcb_flush(s->xcb);
}
static bool x11_dnd_message(LinuxShell *s, const xcb_client_message_event_t *m) {
    X11Clip *c = s->x11_clip;
    const uint32_t *v = m->data.data32;
    if (!c || m->format != 32 || m->type == XCB_ATOM_NONE) return false;
    if (m->type == c->dnd_enter) {
        c->dnd_from = v[0];
        c->files = v[2] == c->uri_list || v[3] == c->uri_list || v[4] == c->uri_list;
        if (v[1] & 1u) { // more than three formats: they are in a property of the window dragged from
            xcb_get_property_reply_t *r = xcb_get_property_reply(s->xcb, xcb_get_property(s->xcb, 0, c->dnd_from, c->dnd_types, XCB_ATOM_ATOM, 0, 256), NULL);
            const xcb_atom_t *a = r ? xcb_get_property_value(r) : NULL;
            for (int i = 0; r && i < xcb_get_property_value_length(r) / 4; i++) if (a[i] == c->uri_list) c->files = true;
            free(r);
        }
    } else if (m->type == c->dnd_position) {
        xcb_translate_coordinates_reply_t *r = xcb_translate_coordinates_reply(
            s->xcb, xcb_translate_coordinates(s->xcb, s->xroot, s->xwin, (int16_t)(v[2] >> 16), (int16_t)(v[2] & 0xFFFFu)), NULL);
        if (r) { c->dnd_x = r->dst_x / (double)effective_scale(s); c->dnd_y = r->dst_y / (double)effective_scale(s); }
        free(r);
        x11_send_to(s, v[0], c->dnd_status, (uint32_t[5]){ s->xwin, c->files ? 1u : 0u, 0u, 0u, c->files ? c->dnd_copy : XCB_ATOM_NONE });
        if (c->files) desk_drop(s, 1, c->dnd_x, c->dnd_y, NULL, 0);
    } else if (m->type == c->dnd_leave) {
        if (c->files) desk_drop(s, 0, 0, 0, NULL, 0);
        c->files = false;
    } else if (m->type == c->dnd_drop) {
        size_t n = 0;
        bool files = c->files;
        uint8_t *p = files ? x11_sel_get(s, c->dnd_selection, c->uri_list, v[2], &n) : NULL;
        if (files) desk_drop(s, p ? 2 : 0, c->dnd_x, c->dnd_y, p, n);
        x11_send_to(s, v[0], c->dnd_finished, (uint32_t[5]){ s->xwin, p ? 1u : 0u, p ? c->dnd_copy : XCB_ATOM_NONE, 0u, 0u });
        free(p);
        c->files = false;
    } else return false;
    return true;
}
static void x11_clip_open(LinuxShell *s) {
    X11Clip *c = s->x11_clip = calloc(1, sizeof *c);
    if (!c) return;
    const struct { xcb_atom_t *to; const char *name; } v[] = {
        { &c->clipboard, "CLIPBOARD" }, { &c->targets, "TARGETS" }, { &c->prop, "BLOOD_UI_CLIPBOARD" }, { &c->incr, "INCR" }, { &c->utf8, "UTF8_STRING" },
        { &c->dnd_aware, "XdndAware" }, { &c->dnd_enter, "XdndEnter" }, { &c->dnd_position, "XdndPosition" }, { &c->dnd_status, "XdndStatus" },
        { &c->dnd_leave, "XdndLeave" }, { &c->dnd_drop, "XdndDrop" }, { &c->dnd_finished, "XdndFinished" }, { &c->dnd_selection, "XdndSelection" },
        { &c->dnd_types, "XdndTypeList" }, { &c->dnd_copy, "XdndActionCopy" }, { &c->uri_list, "text/uri-list" },
    };
    for (size_t i = 0; i < sizeof v / sizeof *v; i++) *v[i].to = intern(s->xcb, v[i].name);
    uint32_t version = 5;
    if (!s->ignores_mouse) xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, c->dnd_aware, XCB_ATOM_ATOM, 32u, 1u, &version);
}

static xcb_atom_t intern(xcb_connection_t *c, const char *name) {
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, (uint16_t)strlen(name), name), NULL);
    xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    free(r);
    return a;
}

static void x11_set_identity(LinuxShell *s) {
    // EWMH §5.13 requires WM_CLIENT_MACHINE (no trailing NUL) whenever _NET_WM_PID is published.
    char host[256];
    if (gethostname(host, sizeof(host) - 1u) == 0) {
        host[sizeof(host) - 1u] = '\0';
        size_t hlen = strlen(host);
        if (hlen > 0u) {
            xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin,
                                XCB_ATOM_WM_CLIENT_MACHINE, XCB_ATOM_STRING, 8u, (uint32_t)hlen, host);
            xcb_atom_t net_wm_pid = intern(s->xcb, "_NET_WM_PID");
            if (net_wm_pid != XCB_ATOM_NONE) {
                uint32_t pid = (uint32_t)getpid();
                xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin,
                                    net_wm_pid, XCB_ATOM_CARDINAL, 32u, 1u, &pid);
            }
        }
    }
    char exe_path[PATH_MAX];
    const char *inst = "blood";
    ssize_t n = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1u);
    if (n > 0) {
        exe_path[n] = '\0';
        const char *slash = strrchr(exe_path, '/');
        const char *base = slash ? slash + 1 : exe_path;
        if (base[0] != '\0') inst = base;
    }
    // ICCCM WM_CLASS: two consecutive NUL-terminated STRINGs (instance\0Class\0) derived from the
    // executable name so multiple windows of the same app share a stable class.
    char buf[512];
    size_t pos = x11_format_wm_class(inst, buf);
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8u, (uint32_t)pos, buf);
}

// Pure X11 core keyboard-mapping lookup (X11 protocol section 5 + negotiated XKB group bits in
// state[14:13]) and `_XKB_RULES_NAMES` parsing. Kept free of xcb types so linux_shell_tests runs
// them everywhere. Sets `*override_out = true` when the live row overrides XKB (including 0 for
// an explicitly cleared key or unshifted `[NoSymbol, sym]`), and `false` to keep `xkb_sym`.
enum { X11_LOCK_NONE = 0u, X11_LOCK_CAPS = 1u, X11_LOCK_SHIFT = 2u };

static inline uint8_t x11_effective_lock_mode(
    bool mods_valid, uint8_t lock_mode, bool has_xkb, bool lock_map_empty, bool shifted_caps_only
) {
    if (!mods_valid) return X11_LOCK_CAPS;
    if (lock_mode == X11_LOCK_NONE && has_xkb && lock_map_empty && shifted_caps_only) {
        return X11_LOCK_CAPS;
    }
    return lock_mode;
}

static inline bool x11_is_keypad_keysym(uint32_t sym) {
    return sym >= 0xFF80u && sym <= 0xFFBDu;
}

static inline uint32_t x11_effective_group(uint16_t state, bool has_xkb, uint8_t mode_switch_mask) {
    if (has_xkb) return (uint32_t)((state >> 13u) & 3u);
    return (mode_switch_mask != 0u && (state & (uint16_t)mode_switch_mask) != 0u) ? 1u : 0u;
}

// When `target` is outside `preserve_mask`, prefer `live & ~preserve_mask` if non-zero so a
// preserved Alt/Super bit alone never triggers a selector sharing that modifier bit.
static inline uint8_t x11_prefer_unpreserved(uint8_t live, uint8_t target, uint8_t preserve_mask) {
    uint8_t unpres = (uint8_t)(live & (uint8_t)(~preserve_mask));
    return ((target & preserve_mask) == 0u && unpres != 0u) ? unpres : live;
}

// Remap live Num_Lock, ISO_Level3_Shift, and ISO_Level5_Shift bits onto XKB's compiled modifier
// bits before updating `xkb_state`, using the live `preserve_mask` (Shift|Lock|Control plus
// Mod1..Mod5 bits still carrying Alt/Meta/Super/Hyper in Group 0).
static inline uint8_t x11_translate_xkb_mods(
    uint8_t state_mods, const uint8_t live[3], const uint8_t xkb[3], uint8_t preserve_mask, uint8_t lock_mode
) {
    uint8_t clear = 0u;
    uint8_t set = 0u;
    for (uint32_t i = 0u; i < 3u; i++) {
        if (xkb[i] == 0u) continue;
        uint8_t src = x11_prefer_unpreserved(live[i], xkb[i], preserve_mask);
        if (src != xkb[i]) clear |= (uint8_t)(src | xkb[i]);
        if ((state_mods & src) != 0u) set |= xkb[i];
    }
    uint8_t out = clear == 0u
        ? state_mods
        : (uint8_t)((state_mods & (uint8_t)(~(clear & (uint8_t)(~preserve_mask)))) | set);
    if ((out & 2u) != 0u) {
        if (lock_mode == X11_LOCK_SHIFT) out = (uint8_t)((out & (uint8_t)(~2u)) | 1u);
        else if (lock_mode == X11_LOCK_NONE) out = (uint8_t)(out & (uint8_t)(~2u));
    }
    return out;
}

static inline bool x11_rows_match(
    uint32_t s0, uint32_t s1, uint32_t xkb_l0, uint32_t xkb_l1, bool allow_dup_l1,
    uint32_t (*to_lower)(uint32_t), uint32_t (*to_upper)(uint32_t)
) {
    return (s0 == xkb_l0 && s1 == xkb_l1)
        || (xkb_l1 == 0u && s0 == xkb_l0 && (s1 == 0u || (allow_dup_l1 && s1 == xkb_l0)))
        || (s1 == 0u && s0 != 0u && to_lower(s0) == xkb_l0 && to_upper(s0) == xkb_l1);
}

static inline bool x11_no_high_cols(const uint32_t *syms, uint8_t per) {
    for (uint8_t col = 4u; col < per; col++) {
        if (syms[col] != 0u) return false;
    }
    return true;
}

// Whether `syms` is an unambiguous single 2-level remap (non-empty pair 0, pair 1 empty or equal
// to pair 0, columns 4+ all zero) whose pair 0 differs from compiled group 0 `(g0_l0, g0_l1)`.
// `has_g0` distinguishes a known empty compiled group-0 base (`[NoSymbol, NoSymbol, ...]`) from
// an unavailable or multi-keysym layout 0.
static inline bool x11_is_unambiguous_g0_remap(
    const uint32_t *syms, uint8_t per, bool has_g0, uint32_t g0_l0, uint32_t g0_l1, bool g0_one_level,
    uint32_t (*to_lower)(uint32_t), uint32_t (*to_upper)(uint32_t)
) {
    if (!syms || per == 0u || !has_g0 || !x11_no_high_cols(syms, per)) return false;
    uint32_t p0 = syms[0];
    uint32_t p1 = per > 1u ? syms[1] : 0u;
    if (p0 == 0u && p1 == 0u) return false;
    uint32_t p2 = per > 2u ? syms[2] : 0u;
    uint32_t p3 = per > 3u ? syms[3] : 0u;
    if (!((p2 == 0u && p3 == 0u) || (p2 == p0 && p3 == p1))) return false;
    return !x11_rows_match(p0, p1, g0_l0, g0_l1, g0_one_level, to_lower, to_upper);
}

static inline bool x11_clamp_keycode_range(
    uint8_t min_kc, uint8_t max_kc, uint8_t req_first, uint8_t req_count,
    uint8_t *first_out, uint8_t *count_out, uint8_t *total_out
) {
    if (min_kc < 8u || max_kc < min_kc || req_count == 0u || !first_out || !count_out || !total_out) return false;
    uint32_t min_u = (uint32_t)min_kc;
    uint32_t end_u = (uint32_t)max_kc + 1u;
    uint32_t lo_u = (uint32_t)req_first < min_u ? min_u : (uint32_t)req_first;
    uint32_t hi_u = (uint32_t)req_first + (uint32_t)req_count;
    if (hi_u > end_u) hi_u = end_u;
    if (hi_u <= lo_u) return false;
    *first_out = (uint8_t)lo_u;
    *count_out = (uint8_t)(hi_u - lo_u);
    *total_out = (uint8_t)(end_u - min_u);
    return true;
}

static inline bool x11_prop_reply_valid(
    uint32_t type, uint32_t want_type, uint8_t format, uint32_t bytes_after,
    int rlen, bool has_val, uint32_t reply_len_words
) {
    return type == want_type && format == 8u && bytes_after == 0u
        && has_val && rlen > 0 && rlen <= 1023
        && (uint64_t)rlen <= (uint64_t)reply_len_words * 4uLL;
}

static inline bool x11_keymap_reply_valid(
    uint8_t count, uint8_t per, int slen, bool has_syms, uint32_t reply_len_words
) {
    if (count == 0u || per == 0u || !has_syms || slen < 0) return false;
    uint64_t need = (uint64_t)count * (uint64_t)per;
    return (uint64_t)slen >= need && need * sizeof(uint32_t) <= (uint64_t)reply_len_words * 4uLL;
}

static inline bool x11_modmap_reply_valid(uint8_t kpm, int klen, bool has_kcs, uint32_t reply_len_words) {
    if (kpm == 0u) return true;
    return has_kcs && klen >= 8 * (int)kpm && (uint64_t)kpm * 8uLL <= (uint64_t)reply_len_words * 4uLL;
}

static inline uint32_t x11_core_keysym_pick(
    const uint32_t *syms, uint8_t per, uint16_t state,
    uint8_t num_lock_mask, uint8_t mode_switch_mask, uint8_t lock_mode,
    bool has_xkb, uint32_t xkb_sym,
    bool has_xkb_lay, bool has_xkb_base, uint32_t xkb_l0, uint32_t xkb_l1, bool xkb_one_level,
    bool has_g0, uint32_t g0_l0, uint32_t g0_l1, bool g0_one_level, uint8_t level3_mask,
    uint32_t (*to_lower)(uint32_t), uint32_t (*to_upper)(uint32_t),
    bool *override_out
) {
    if (override_out) *override_out = false;
    if (!syms || per == 0u || !to_lower || !to_upper) return 0u;
    // Check for an entirely zero row across all columns before the level-3/group-2 early returns so
    // an unbound key (e.g. `xmodmap`) suppresses stale XKB output even under AltGr or group 2/3,
    // while rows that still hold symbols in later columns keep their XKB resolution.
    bool all_zero = true;
    for (uint8_t col = 0u; col < per; col++) {
        if (syms[col] != 0u) { all_zero = false; break; }
    }
    if (all_zero) {
        if (override_out) *override_out = true;
        return 0u;
    }
    uint32_t raw_group = x11_effective_group(state, has_xkb, mode_switch_mask);
    bool xkb_lay_known = has_xkb_lay || has_xkb_base;
    bool keep_empty_pair = (has_xkb_lay && !has_xkb_base) || (has_xkb_base && xkb_l0 == 0u && xkb_l1 == 0u);
    bool g0_remap = (raw_group >= 1u)
        && x11_is_unambiguous_g0_remap(syms, per, has_g0, g0_l0, g0_l1, g0_one_level, to_lower, to_upper);
    // Level-3/5 shifts (e.g. AltGr) live in variable core columns under XKB; the caller sets
    // `level3_mask` only when XKB resolved level >= 2 for this key. Still override when the live
    // row is an unambiguous two-level remap differing from compiled group 0 (groups 1..3), or in
    // group 0/1 when columns 4+ are all zero and the active pair changed away from XKB (e.g.
    // remapping a 4-level key to `[é, É]` when Num_Lock shares Mod5). Otherwise, without
    // `libxkbcommon-x11` / `XkbGetMap`, single-key live AltGr remaps leaving `_XKB_RULES_NAMES`
    // unchanged stay on XKB until a rules-names reload.
    if (has_xkb && level3_mask != 0u && (state & (uint16_t)level3_mask) != 0u && xkb_sym != 0u) {
        bool changed_two_level = g0_remap;
        if (!changed_two_level && raw_group < 2u && x11_no_high_cols(syms, per)) {
            uint32_t b0 = raw_group * 2u;
            uint32_t c0 = (b0 < (uint32_t)per) ? syms[b0] : 0u;
            uint32_t c1 = (b0 + 1u < (uint32_t)per) ? syms[b0 + 1u] : 0u;
            if (c0 == 0u && c1 == 0u && b0 != 0u && !keep_empty_pair) {
                c0 = syms[0];
                c1 = per > 1u ? syms[1] : 0u;
            }
            if (has_xkb_base && !x11_rows_match(c0, c1, xkb_l0, xkb_l1, xkb_one_level, to_lower, to_upper)) {
                changed_two_level = true;
            }
        }
        if (!changed_two_level) return 0u;
    }
    uint32_t group = raw_group;
    // Under XKB core-compat, columns 0..3 hold groups 0 and 1 (unshifted/shifted), while columns 4+
    // can carry levels 3..4 of an earlier four-level layout (e.g. `de,us,ru`). Keep XKB for groups
    // 2+ whenever XKB resolved a symbol or defines the active layout (including an empty base),
    // unless the live row is an unambiguous single 2-level remap differing from compiled group 0.
    if (group >= 2u) {
        if ((xkb_sym != 0u || xkb_lay_known) && !g0_remap) return 0u;
        group = 0u;
    }
    uint32_t base = group * 2u;
    uint32_t s0 = (base < (uint32_t)per) ? syms[base] : 0u;
    uint32_t s1 = (base + 1u < (uint32_t)per) ? syms[base + 1u] : 0u;
    if (s0 == 0u && s1 == 0u) {
        if (!g0_remap && keep_empty_pair) return 0u;
        if (base != 0u) {
            s0 = syms[0];
            s1 = per > 1u ? syms[1] : 0u;
        }
    }
    if (s0 == 0u && s1 == 0u) {
        if (override_out) *override_out = true;
        return 0u;
    }
    // When the live core row matches compiled XKB levels 0..1 (and was not already confirmed as
    // an unambiguous group 1..3 remap against compiled group 0), keep XKB's resolved symbol (even
    // when `xkb_sym == 0`, e.g. Shift on an unchanged `[a, NoSymbol]`). Gate `s1 == xkb_l0` on
    // `xkb_one_level` so `[a, a]` matches `[a, NoSymbol]` only for genuine 1-level compiled keys.
    if (!g0_remap && has_xkb_base && x11_rows_match(s0, s1, xkb_l0, xkb_l1, xkb_one_level, to_lower, to_upper)) return 0u;
    if (s1 == 0u) {
        uint32_t lo = to_lower(s0);
        uint32_t hi = to_upper(s0);
        if (lo != hi) { s0 = lo; s1 = hi; } else { s1 = s0; }
    }
    if (override_out) *override_out = true;
    bool lock = (state & 2u) != 0u;
    bool shift_lock = lock && lock_mode == X11_LOCK_SHIFT;
    bool caps_lock = lock && lock_mode == X11_LOCK_CAPS;
    bool shift = ((state & 1u) != 0u) || shift_lock;
    bool num = num_lock_mask != 0u && (state & (uint16_t)num_lock_mask) != 0u;
    if (num && (x11_is_keypad_keysym(s0) || x11_is_keypad_keysym(s1))) {
        return shift ? s0 : s1;
    }
    if (shift) return caps_lock ? to_lower(s1) : s1;
    return caps_lock ? to_upper(s0) : s0;
}

static inline bool x11_parse_xkb_rules_names(
    const char *raw, size_t len, char *buf, size_t cap, const char *out[5]
) {
    if (!buf || cap == 0u || !out) return false;
    for (size_t i = 0u; i < 5u; i++) out[i] = NULL;
    if (!raw || len == 0u || len >= cap) { buf[0] = '\0'; return false; }
    memcpy(buf, raw, len);
    buf[len] = '\0';
    size_t pos = 0u;
    bool any = false;
    for (size_t idx = 0u; idx < 5u && pos < len; idx++) {
        size_t flen = strlen(buf + pos);
        if (flen > 0u) { out[idx] = buf + pos; any = true; }
        else if (idx == 4u) { out[idx] = buf + pos; }
        pos += flen + 1u;
    }
    if (!any) out[4] = NULL;
    return any;
}

// --- X11 keyboard mapping (xcb) ---
_Static_assert(sizeof(xcb_keysym_t) == sizeof(uint32_t) && sizeof(xkb_keysym_t) == sizeof(uint32_t), "keysym must be 32-bit");

// XKB 1.0 wire events (NewKeyboardNotify=0, MapNotify=1), using only core libxcb (no xcb-xkb dep).
typedef struct {
    uint8_t  response_type, xkb_type;
    uint16_t sequence;
    uint32_t time;
    uint8_t  device_id, old_device_id, min_key_code, max_key_code, old_min_key, old_max_key, req_major, req_minor;
    uint16_t changed;
} XkbNewKbdNotifyWire;

typedef struct {
    uint8_t  response_type, xkb_type;
    uint16_t sequence;
    uint32_t time;
    uint8_t  device_id, ptr_btn_acts;
    uint16_t changed;
    uint8_t  min_key_code, max_key_code, first_type, n_types, first_key_sym, n_key_syms;
} XkbMapNotifyWire;

_Static_assert(sizeof(XkbNewKbdNotifyWire) <= 32u && sizeof(XkbMapNotifyWire) <= 32u, "xkb event fits 32B");
enum {
    X11_XKB_KEY_SYMS_MASK = 0x0002u,
    X11_XKB_MOD_MAP_MASK = 0x0004u,
    X11_XKB_NKN_KEYCODES_MASK = 0x0001u,
    X11_XKB_NKN_DEVICE_ID_MASK = 0x0004u,
};

// Negotiate XKB 1.0 on this connection so KeyPress.state carries real group bits [14:13] instead
// of core compatibility modifiers, then select NewKeyboardNotify + MapNotify (KeySyms | ModMap)
// because Xorg suppresses core MappingNotify for layout changes on XKB-aware clients.
static void x11_init_xkb_ext(LinuxShell *s) {
    static xcb_extension_t xkb_ext = { "XKEYBOARD", 0 };
    if (!s || !s->xcb) return;
    const xcb_query_extension_reply_t *qr = xcb_get_extension_data(s->xcb, &xkb_ext);
    if (!qr || !qr->present) return;
    struct { uint8_t major, minor; uint16_t len, want_maj, want_min; } use_req = { qr->major_opcode, 0u, 2u, 1u, 0u };
    _Static_assert(sizeof(use_req) == 8u, "XkbUseExtension size");
    const xcb_protocol_request_t umeta = { .count = 1u, .ext = &xkb_ext, .opcode = 0u, .isvoid = 0u };
    struct iovec up[3] = { { 0 }, { 0 }, { &use_req, sizeof(use_req) } };
    unsigned int useq = xcb_send_request(s->xcb, XCB_REQUEST_CHECKED, &up[2], &umeta);
    xcb_generic_error_t *uerr = NULL;
    uint8_t *urep = (uint8_t *)xcb_wait_for_reply(s->xcb, useq, &uerr);
    bool ok = (!uerr && urep && urep[0] == 1u && urep[1] != 0u);
    free(urep);
    free(uerr);
    if (!ok) return;
    s->x11_has_xkb = true;
    if (s->no_key) return;
    struct { uint8_t major, minor; uint16_t len, dev, pad; } st_req = { qr->major_opcode, 4u, 2u, 0x0100u, 0u };
    _Static_assert(sizeof(st_req) == 8u, "XkbGetState size");
    const xcb_protocol_request_t stmeta = { .count = 1u, .ext = &xkb_ext, .opcode = 4u, .isvoid = 0u };
    struct iovec stp[3] = { { 0 }, { 0 }, { &st_req, sizeof(st_req) } };
    xcb_generic_error_t *sterr = NULL;
    uint8_t *strep = (uint8_t *)xcb_wait_for_reply(s->xcb, xcb_send_request(s->xcb, XCB_REQUEST_CHECKED, &stp[2], &stmeta), &sterr);
    if (!sterr && strep && strep[0] == 1u) s->x11_xkb_core_dev = strep[1];
    free(strep);
    free(sterr);
    // affectWhich: NewKeyboard(1<<0) | MapNotify(1<<1); affectMap/map: KeySyms(1<<1) | ModifierMap(1<<2).
    uint16_t map_mask = (uint16_t)(X11_XKB_KEY_SYMS_MASK | X11_XKB_MOD_MAP_MASK);
    struct { uint8_t major, minor; uint16_t len, dev, affect_which, clear, select_all, affect_map, map; } sel_req = {
        qr->major_opcode, 1u, 4u, 0x0100u, 3u, 0u, 1u, map_mask, map_mask
    };
    _Static_assert(sizeof(sel_req) == 16u, "XkbSelectEvents size");
    const xcb_protocol_request_t smeta = { .count = 1u, .ext = &xkb_ext, .opcode = 1u, .isvoid = 1u };
    struct iovec sp[3] = { { 0 }, { 0 }, { &sel_req, sizeof(sel_req) } };
    xcb_void_cookie_t sc = { xcb_send_request(s->xcb, XCB_REQUEST_CHECKED, &sp[2], &smeta) };
    xcb_generic_error_t *serr = xcb_request_check(s->xcb, sc);
    if (!serr && !xcb_connection_has_error(s->xcb) && qr->first_event >= 64u && qr->first_event < 128u) s->x11_xkb_ev = qr->first_event;
    free(serr);
}

static uint8_t x11_xkb_mod_bit(struct xkb_keymap *map, const char *name) {
    if (!map) return 0u;
    xkb_mod_index_t idx = xkb_keymap_mod_get_index(map, name);
    return (idx != XKB_MOD_INVALID && idx < 8u) ? (uint8_t)(1u << idx) : 0u;
}

static void x11_install_xkb_map(LinuxShell *s, struct xkb_keymap *map, struct xkb_state *nst) {
    if (s->xkb_st) xkb_state_unref(s->xkb_st);
    if (s->xkb_map) xkb_keymap_unref(s->xkb_map);
    s->xkb_map = map;
    s->xkb_st = nst;
    uint8_t m_num = x11_xkb_mod_bit(map, XKB_MOD_NAME_NUM);
    uint8_t m_l3 = 0u, m_l5 = 0u;
    bool has_base_caps = false, has_shifted_caps = false, has_num_lock = false;
    struct xkb_state *probe = xkb_state_new(map);
    xkb_keycode_t lo = xkb_keymap_min_keycode(map);
    xkb_keycode_t hi = xkb_keymap_max_keycode(map);
    if (hi > 255u) hi = 255u;
    if (lo <= hi) {
        for (xkb_keycode_t kc = lo; kc <= hi; kc++) {
            xkb_layout_index_t nl = xkb_keymap_num_layouts_for_key(map, kc);
            for (xkb_layout_index_t lay = 0u; lay < nl; lay++) {
                xkb_level_index_t nv = xkb_keymap_num_levels_for_key(map, kc, lay);
                for (xkb_level_index_t lvl = 0u; lvl < nv; lvl++) {
                    const xkb_keysym_t *ls = NULL;
                    if (xkb_keymap_key_get_syms_by_level(map, kc, lay, lvl, &ls) != 1 || !ls) continue;
                    xkb_keysym_t sym = ls[0];
                    if (lay == 0u && sym == XKB_KEY_Num_Lock) has_num_lock = true;
                    else if (sym == XKB_KEY_Caps_Lock) {
                        if (lay == 0u && lvl == 0u) has_base_caps = true;
                        else if (lvl >= 1u) has_shifted_caps = true;
                    } else if (lvl == 0u && probe && (sym == XKB_KEY_ISO_Level3_Shift || sym == XKB_KEY_ISO_Level5_Shift)) {
                        xkb_state_update_mask(probe, 0u, 0u, 0u, 0u, 0u, lay);
                        (void)xkb_state_update_key(probe, kc, XKB_KEY_DOWN);
                        uint8_t bits = (uint8_t)(xkb_state_serialize_mods(probe, XKB_STATE_MODS_EFFECTIVE) & 0xF8u);
                        (void)xkb_state_update_key(probe, kc, XKB_KEY_UP);
                        if (sym == XKB_KEY_ISO_Level3_Shift) m_l3 |= bits;
                        else m_l5 |= bits;
                    }
                }
            }
        }
    }
    if (probe) xkb_state_unref(probe);
    s->x11_xkb_mod_num = has_num_lock ? m_num : 0u;
    s->x11_xkb_mod_level3 = m_l3;
    s->x11_xkb_mod_level5 = m_l5;
    s->x11_xkb_shifted_caps_only = has_shifted_caps && !has_base_caps;
}

static void x11_load_xkb_keymap(LinuxShell *s, bool initial) {
    if (!s || !s->xkb_ctx) return;
    if (s->xcb && s->xroot != XCB_WINDOW_NONE && s->xkb_rules_names != XCB_ATOM_NONE) {
        xcb_get_property_reply_t *r = xcb_get_property_reply(
            s->xcb, xcb_get_property(s->xcb, 0, s->xroot, s->xkb_rules_names, XCB_ATOM_STRING, 0u, 256u), NULL);
        if (r) {
            int rlen = xcb_get_property_value_length(r);
            const char *val = (const char *)xcb_get_property_value(r);
            if (x11_prop_reply_valid(r->type, XCB_ATOM_STRING, r->format, r->bytes_after, rlen, val != NULL, r->length)) {
                size_t ulen = (size_t)rlen;
                bool same = !initial && s->x11_xkb_names && (size_t)s->x11_xkb_names_len == ulen
                    && memcmp(s->x11_xkb_names, val, ulen) == 0;
                if (!same) {
                    char scratch[1024];
                    const char *parts[5];
                    if (x11_parse_xkb_rules_names(val, ulen, scratch, sizeof(scratch), parts)) {
                        struct xkb_rule_names rn = {
                            .rules = parts[0], .model = parts[1], .layout = parts[2],
                            .variant = parts[3], .options = parts[4],
                        };
                        struct xkb_keymap *map = xkb_keymap_new_from_names(s->xkb_ctx, &rn, XKB_KEYMAP_COMPILE_NO_FLAGS);
                        struct xkb_state *nst = map ? xkb_state_new(map) : NULL;
                        if (map && nst) {
                            x11_install_xkb_map(s, map, nst);
                            char *copy = (char *)malloc(ulen);
                            free(s->x11_xkb_names);
                            if (copy) {
                                memcpy(copy, val, ulen);
                                s->x11_xkb_names = copy;
                                s->x11_xkb_names_len = (uint16_t)ulen;
                            } else {
                                s->x11_xkb_names = NULL;
                                s->x11_xkb_names_len = 0u;
                            }
                        } else if (map) {
                            xkb_keymap_unref(map);
                        }
                    }
                }
            }
            free(r);
        }
    }
    if (initial && !s->xkb_st) {
        struct xkb_keymap *map = xkb_keymap_new_from_names(s->xkb_ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (map) {
            struct xkb_state *nst = xkb_state_new(map);
            if (nst) {
                x11_install_xkb_map(s, map, nst);
            } else {
                xkb_keymap_unref(map);
            }
        }
    }
}

static void x11_keymap_refresh(LinuxShell *s, uint8_t req_first, uint8_t req_count, bool allow_full_retry) {
    uint8_t first = 0u, count = 0u, total = 0u;
    if (!s || !s->xcb || !x11_clamp_keycode_range(s->x11_min_kc, s->x11_max_kc, req_first, req_count, &first, &count, &total)) return;
    xcb_get_keyboard_mapping_reply_t *r = xcb_get_keyboard_mapping_reply(
        s->xcb, xcb_get_keyboard_mapping(s->xcb, first, count), NULL);
    if (!r) return;
    uint8_t per = r->keysyms_per_keycode;
    int slen = xcb_get_keyboard_mapping_keysyms_length(r);
    const xcb_keysym_t *syms = xcb_get_keyboard_mapping_keysyms(r);
    if (!x11_keymap_reply_valid(count, per, slen, syms != NULL, r->length)) {
        free(r);
        return;
    }
    if (!s->x11_syms || s->x11_syms_per_kc != per) {
        if (first != s->x11_min_kc || count != total) {
            free(r);
            if (allow_full_retry) x11_keymap_refresh(s, s->x11_min_kc, total, false);
            return;
        }
        xcb_keysym_t *next = (xcb_keysym_t *)calloc((size_t)total * (size_t)per, sizeof(xcb_keysym_t));
        if (!next) { free(r); return; }
        free(s->x11_syms);
        s->x11_syms = next;
        s->x11_syms_per_kc = per;
    }
    memcpy(s->x11_syms + (size_t)(first - s->x11_min_kc) * (size_t)per,
           syms, (size_t)count * (size_t)per * sizeof(xcb_keysym_t));
    free(r);
}

static xkb_keysym_t x11_row_base_sym(const xcb_keysym_t *row, uint8_t per) {
    if (row[0] != 0u) return row[0];
    return per > 1u ? row[1] : 0u;
}

static void x11_keymap_refresh_mods(LinuxShell *s) {
    if (!s) return;
    if (!s->xcb || !s->x11_syms || s->x11_syms_per_kc == 0u) {
        s->x11_mods_valid = false;
        s->x11_mods_dirty = false;
        s->x11_mod_num_lock = 0u;
        s->x11_mod_mode_switch = 0u;
        s->x11_mod_level3 = 0u;
        s->x11_mod_level5 = 0u;
        s->x11_mod_preserve = (uint8_t)(XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_LOCK | XCB_MOD_MASK_CONTROL);
        s->x11_lock_mode = X11_LOCK_CAPS;
        s->x11_lock_map_empty = false;
        memset(s->x11_mod_kc_bits, 0, sizeof(s->x11_mod_kc_bits));
        return;
    }
    xcb_get_modifier_mapping_reply_t *mr = xcb_get_modifier_mapping_reply(
        s->xcb, xcb_get_modifier_mapping(s->xcb), NULL);
    if (!mr) { s->x11_mods_dirty = true; return; }
    uint8_t kpm = mr->keycodes_per_modifier;
    const xcb_keycode_t *kcs = xcb_get_modifier_mapping_keycodes(mr);
    int klen = xcb_get_modifier_mapping_keycodes_length(mr);
    if (!x11_modmap_reply_valid(kpm, klen, kcs != NULL, mr->length)) {
        s->x11_mods_dirty = true;
        free(mr);
        return;
    }
    uint8_t num_mask = 0u, mode_mask = 0u, lvl3_mask = 0u, lvl5_mask = 0u;
    uint8_t preserve = (uint8_t)(XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_LOCK | XCB_MOD_MASK_CONTROL);
    uint8_t lock_mode = X11_LOCK_NONE;
    bool lock_has_kc = false;
    uint64_t mod_bits[4] = { 0uLL, 0uLL, 0uLL, 0uLL };
    if (kpm > 0u) {
        // Inspect Lock (mod=1) and Mod1..Mod5 (mod=3..7) using only Group 0's base symbol so
        // later-group symbols (e.g. `<RALT>` holding `ISO_Level3_Shift` in Group 2 of `us,de`)
        // cannot claim a keycode's global core modifier bit.
        for (uint32_t mod = 1u; mod < 8u; mod++) {
            if (mod == 2u) continue;
            uint8_t bit = (uint8_t)(1u << mod);
            for (uint32_t slot = 0u; slot < (uint32_t)kpm; slot++) {
                xcb_keycode_t kc = kcs[mod * (uint32_t)kpm + slot];
                if (kc < s->x11_min_kc || kc > s->x11_max_kc) continue;
                mod_bits[(uint32_t)kc >> 6u] |= 1uLL << ((uint32_t)kc & 63u);
                const xcb_keysym_t *row = s->x11_syms + (size_t)(kc - s->x11_min_kc) * (size_t)s->x11_syms_per_kc;
                if (mod == 1u) {
                    lock_has_kc = true;
                    uint32_t g0_cols = s->x11_syms_per_kc > 1u ? 2u : 1u;
                    for (uint32_t gcol = 0u; gcol < g0_cols; gcol++) {
                        xkb_keysym_t lsym = row[gcol];
                        if (lsym == XKB_KEY_Caps_Lock) lock_mode = X11_LOCK_CAPS;
                        else if (lsym == XKB_KEY_Shift_Lock && lock_mode == X11_LOCK_NONE) lock_mode = X11_LOCK_SHIFT;
                    }
                } else {
                    xkb_keysym_t sym = x11_row_base_sym(row, s->x11_syms_per_kc);
                    if (sym == XKB_KEY_Num_Lock) num_mask |= bit;
                    else if (sym == XKB_KEY_Mode_switch) mode_mask |= bit;
                    else if (sym == XKB_KEY_ISO_Level3_Shift) lvl3_mask |= bit;
                    else if (sym == XKB_KEY_ISO_Level5_Shift) lvl5_mask |= bit;
                    else if (sym == XKB_KEY_Alt_L || sym == XKB_KEY_Alt_R
                             || sym == XKB_KEY_Meta_L || sym == XKB_KEY_Meta_R
                             || sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R
                             || sym == XKB_KEY_Hyper_L || sym == XKB_KEY_Hyper_R) {
                        preserve |= bit;
                    }
                }
            }
        }
    }
    free(mr);
    s->x11_mods_valid = true;
    s->x11_mods_dirty = false;
    s->x11_mod_num_lock = num_mask;
    s->x11_mod_mode_switch = mode_mask;
    s->x11_mod_level3 = lvl3_mask;
    s->x11_mod_level5 = lvl5_mask;
    s->x11_mod_preserve = preserve;
    s->x11_lock_mode = lock_mode;
    s->x11_lock_map_empty = !lock_has_kc;
    memcpy(s->x11_mod_kc_bits, mod_bits, sizeof(s->x11_mod_kc_bits));
}

static bool x11_handle_keysym_change(LinuxShell *s, uint8_t first, uint8_t count) {
    if (!s || s->no_key || count == 0u) return false;
    bool was_empty = (s->x11_syms == NULL);
    x11_keymap_refresh(s, first, count, true);
    bool touches_mod = was_empty || !s->x11_mods_valid || s->x11_mods_dirty || count > 1u
        || (s->x11_mod_kc_bits[(uint32_t)first >> 6u] & (1uLL << ((uint32_t)first & 63u))) != 0uLL;
    if (touches_mod) x11_keymap_refresh_mods(s);
    if (count > 1u && s->xkb_ctx) x11_load_xkb_keymap(s, false);
    return touches_mod;
}

static bool x11_xkb_layout_base(
    struct xkb_keymap *map, xkb_keycode_t kc, xkb_layout_index_t lay,
    xkb_keysym_t *l0_out, xkb_keysym_t *l1_out, bool *one_level_out
) {
    *one_level_out = xkb_keymap_num_levels_for_key(map, kc, lay) <= 1u;
    const xkb_keysym_t *ls = NULL;
    int n0 = xkb_keymap_key_get_syms_by_level(map, kc, lay, 0u, &ls);
    if (n0 == 1 && ls) *l0_out = ls[0];
    ls = NULL;
    int n1 = xkb_keymap_key_get_syms_by_level(map, kc, lay, 1u, &ls);
    if (n1 == 1 && ls) *l1_out = ls[0];
    return (n0 == 0 || n0 == 1) && (n1 == 0 || n1 == 1);
}

static xkb_keysym_t x11_lookup_core_keysym(const LinuxShell *s, xcb_keycode_t detail, uint16_t state, xkb_keysym_t xkb_sym, bool *override_out) {
    if (override_out) *override_out = false;
    if (!s || !s->x11_syms || s->x11_syms_per_kc == 0u || detail < s->x11_min_kc || detail > s->x11_max_kc) {
        return XKB_KEY_NoSymbol;
    }
    xkb_keysym_t xkb_l0 = XKB_KEY_NoSymbol, xkb_l1 = XKB_KEY_NoSymbol;
    xkb_keysym_t g0_l0 = XKB_KEY_NoSymbol, g0_l1 = XKB_KEY_NoSymbol;
    bool has_xkb_lay = false, has_xkb_base = false, xkb_one_level = false;
    bool has_g0 = false, g0_one_level = false;
    uint8_t lvl3_mask = 0u;
    if (s->xkb_map && s->xkb_st) {
        xkb_layout_index_t lay = xkb_state_key_get_layout(s->xkb_st, detail);
        has_xkb_lay = (lay != XKB_LAYOUT_INVALID);
        if (has_xkb_lay) {
            has_xkb_base = x11_xkb_layout_base(s->xkb_map, detail, lay, &xkb_l0, &xkb_l1, &xkb_one_level);
            xkb_level_index_t lvl = xkb_state_key_get_level(s->xkb_st, detail, lay);
            if (lvl != XKB_LEVEL_INVALID && lvl >= 2u) {
                lvl3_mask = (uint8_t)(s->x11_mod_level3 | s->x11_mod_level5);
            }
        }
        if (lay == 0u) {
            has_g0 = has_xkb_base;
            g0_one_level = xkb_one_level;
            g0_l0 = xkb_l0;
            g0_l1 = xkb_l1;
        } else if (xkb_keymap_num_layouts_for_key(s->xkb_map, detail) > 0u) {
            has_g0 = x11_xkb_layout_base(s->xkb_map, detail, 0u, &g0_l0, &g0_l1, &g0_one_level);
        }
    }
    uint8_t eff_num = s->x11_mods_valid
        ? x11_prefer_unpreserved(s->x11_mod_num_lock, s->x11_xkb_mod_num, s->x11_mod_preserve)
        : s->x11_mod_num_lock;
    uint8_t lock_mode = x11_effective_lock_mode(s->x11_mods_valid, s->x11_lock_mode, s->x11_has_xkb, s->x11_lock_map_empty, s->x11_xkb_shifted_caps_only);
    const xcb_keysym_t *row = s->x11_syms + (size_t)(detail - s->x11_min_kc) * (size_t)s->x11_syms_per_kc;
    return x11_core_keysym_pick(row, s->x11_syms_per_kc, state,
                                eff_num, s->x11_mod_mode_switch, lock_mode,
                                s->x11_has_xkb, xkb_sym,
                                has_xkb_lay, has_xkb_base, xkb_l0, xkb_l1, xkb_one_level,
                                has_g0, g0_l0, g0_l1, g0_one_level, lvl3_mask,
                                xkb_keysym_to_lower, xkb_keysym_to_upper, override_out);
}

// The desktop's scale: Xft.dpi among the X resources, which GNOME, KDE and Xfce all set.
static float x11_scale(LinuxShell *s) {
    xcb_get_property_reply_t *r = xcb_get_property_reply(
        s->xcb, xcb_get_property(s->xcb, 0, s->xroot, XCB_ATOM_RESOURCE_MANAGER, XCB_ATOM_STRING, 0, 16384), NULL);
    int n = r ? xcb_get_property_value_length(r) : 0;
    char *v = n > 0 ? malloc((size_t)n + 1u) : NULL;
    float dpi = 96.0f;
    if (v) {
        memcpy(v, xcb_get_property_value(r), (size_t)n);
        v[n] = 0;
        const char *at = strncmp(v, "Xft.dpi:", 8) == 0 ? v : strstr(v, "\nXft.dpi:");
        if (at) dpi = (float)atoi(strchr(at, ':') + 1 + strspn(strchr(at, ':') + 1, " \t"));
    }
    free(v); free(r);
    return dpi >= 96.0f && dpi <= 480.0f ? dpi / 96.0f : 1.0f;
}

UI_LINUX_INTERNAL bool open_x11(LinuxShell *s) {
    int screen_num = 0;
    s->xcb = xcb_connect(NULL, &screen_num);
    if (!s->xcb || xcb_connection_has_error(s->xcb)) return false;
    s->scale = 1.0f;
    const xcb_setup_t *setup = xcb_get_setup(s->xcb);
    if (!setup) return false;
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(setup);
    for (int i = 0; i < screen_num && it.rem; i++) xcb_screen_next(&it);
    xcb_screen_t *scr = it.data;
    if (!scr) return false;
    s->xroot = scr->root;
    s->xscr_w = scr->width_in_pixels;
    s->xscr_h = scr->height_in_pixels;
    s->x11_min_kc = setup->min_keycode;
    s->x11_max_kc = setup->max_keycode;
    s->scale = x11_scale(s);
    x11_init_xkb_ext(s);
    s->xkb_rules_names = intern(s->xcb, "_XKB_RULES_NAMES");
    if (!s->no_key) {
        // Per-client mask: `setxkbmap` writes `_XKB_RULES_NAMES` after map notification fires.
        uint32_t root_mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_change_window_attributes(s->xcb, s->xroot, XCB_CW_EVENT_MASK, &root_mask);
    }
    if (s->xkb_ctx) x11_load_xkb_keymap(s, true);
    if (!s->no_key && s->x11_min_kc >= 8u && s->x11_max_kc >= s->x11_min_kc) {
        x11_keymap_refresh(s, s->x11_min_kc, (uint8_t)(s->x11_max_kc - s->x11_min_kc + 1u), false);
        x11_keymap_refresh_mods(s);
    }
    uint32_t ev_mask = XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE;
    if (!s->no_key) ev_mask |= XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_FOCUS_CHANGE;
    if (!s->ignores_mouse) {
        ev_mask |= XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION
                 | XCB_EVENT_MASK_ENTER_WINDOW | XCB_EVENT_MASK_LEAVE_WINDOW;
    }
    bool override_redirect = s->no_key || s->is_overlay;
    // XCB value list entries must match ascending numeric order of XCB_CW_* bitmasks:
    // BACK_PIXEL (1<<1) < OVERRIDE_REDIRECT (1<<9) < EVENT_MASK (1<<11).
    uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
    uint32_t vals[3];
    uint32_t vi = 0;
    vals[vi++] = scr->black_pixel;
    if (override_redirect) {
        mask |= XCB_CW_OVERRIDE_REDIRECT;
        vals[vi++] = 1u;
    }
    vals[vi++] = ev_mask;
    s->xwin = xcb_generate_id(s->xcb);
    xcb_create_window(s->xcb, XCB_COPY_FROM_PARENT, s->xwin, scr->root, 0, 0,
                      (uint16_t)lroundf((float)s->w_pt * s->scale), (uint16_t)lroundf((float)s->h_pt * s->scale), 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, scr->root_visual, mask, vals);
    uint32_t tlen = (uint32_t)strlen(s->title);
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, tlen, s->title);
    xcb_atom_t net_wm_name = intern(s->xcb, "_NET_WM_NAME");
    xcb_atom_t utf8_str = intern(s->xcb, "UTF8_STRING");
    if (net_wm_name != XCB_ATOM_NONE && utf8_str != XCB_ATOM_NONE) {
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, net_wm_name, utf8_str, 8, tlen, s->title);
    }
    s->wm_protocols = intern(s->xcb, "WM_PROTOCOLS");
    s->wm_delete = intern(s->xcb, "WM_DELETE_WINDOW");
    s->net_state = intern(s->xcb, "_NET_WM_STATE");
    s->net_full = intern(s->xcb, "_NET_WM_STATE_FULLSCREEN");
    s->net_above = intern(s->xcb, "_NET_WM_STATE_ABOVE");
    s->net_workarea = intern(s->xcb, "_NET_WORKAREA");
    s->net_max_v = intern(s->xcb, "_NET_WM_STATE_MAXIMIZED_VERT");
    s->net_max_h = intern(s->xcb, "_NET_WM_STATE_MAXIMIZED_HORZ");
    s->net_hidden = intern(s->xcb, "_NET_WM_STATE_HIDDEN");
    s->net_active = intern(s->xcb, "_NET_ACTIVE_WINDOW");
    s->net_extents = intern(s->xcb, "_NET_FRAME_EXTENTS");
    s->wm_change_state = intern(s->xcb, "WM_CHANGE_STATE");
    x11_clip_open(s);
    if (s->wm_protocols != XCB_ATOM_NONE && s->wm_delete != XCB_ATOM_NONE) {
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, s->wm_protocols, XCB_ATOM_ATOM, 32, 1, &s->wm_delete);
    }
    if (override_redirect || s->is_panel) {
        const char *type_name = override_redirect ? "_NET_WM_WINDOW_TYPE_NOTIFICATION"
                              : (!s->activating ? "_NET_WM_WINDOW_TYPE_UTILITY" : NULL);
        if (type_name) {
            xcb_atom_t wm_type = intern(s->xcb, "_NET_WM_WINDOW_TYPE");
            xcb_atom_t kind_atom = intern(s->xcb, type_name);
            if (wm_type != XCB_ATOM_NONE && kind_atom != XCB_ATOM_NONE) {
                xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, wm_type, XCB_ATOM_ATOM, 32, 1, &kind_atom);
            }
        }
        xcb_atom_t states[2] = { s->net_above, intern(s->xcb, "_NET_WM_STATE_STICKY") };
        uint32_t sn = 0;
        for (uint32_t i = 0; i < 2; i++) if (states[i] != XCB_ATOM_NONE) states[sn++] = states[i];
        if (s->net_state != XCB_ATOM_NONE && sn > 0) {
            xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, s->net_state, XCB_ATOM_ATOM, 32, sn, states);
        }
    }
    x11_set_identity(s);
    if (ui_shell_core_is_visible(&s->core)) xcb_map_window(s->xcb, s->xwin);
    xcb_flush(s->xcb);
    UiSurface sd = { .kind = UI_SURFACE_XCB, .display = s->xcb, .xcb_window = s->xwin };
    s->gpu = ui_gpu_create(&sd, s->w_pt, s->h_pt, s->scale);
    s->kind = UI_SURFACE_XCB;
    return s->gpu != NULL;
}

// X11's core modifier mask: Shift 1, Control 4, Mod1 (Alt) 8, Mod4 (Super) 64.
static uint32_t x11_mods(uint16_t state) {
    return ((state & 4u) ? MOD_PRIMARY : 0u) | ((state & 1u) ? MOD_SHIFT : 0u) | ((state & 8u) ? MOD_ALT : 0u) | ((state & 64u) ? MOD_SUPER : 0u);
}
static void x11_tell_mods(LinuxShell *s) {
    uint32_t m = xkb_mods(s->xkb_st);
    if (m == s->last_mods) return;
    s->last_mods = m;
    ui_linux_push(s, (HostEvent){ .kind = EV_MODS, .mods = m, .t_ns = mono_ns() });
}
static void x11_read_state(LinuxShell *s);
UI_LINUX_INTERNAL void pump_x11(LinuxShell *s) {
    X11Clip *cs = s->x11_clip;
    xcb_generic_event_t *ev;
    bool exposed = false;
    while ((ev = xcb_poll_for_event(s->xcb)) != NULL) {
        uint8_t type = ev->response_type & 0x7Fu;
        bool synthetic = (ev->response_type & 0x80u) != 0u;
        if (type == XCB_CLIENT_MESSAGE) {
            const xcb_client_message_event_t *cm = (const xcb_client_message_event_t *)ev;
            if (s->wm_protocols != XCB_ATOM_NONE && s->wm_delete != XCB_ATOM_NONE
                && cm->type == s->wm_protocols && cm->data.data32[0] == s->wm_delete) {
                ui_linux_push(s, (HostEvent){ .kind = EV_QUIT, .t_ns = mono_ns() });
            } else {
                (void)x11_dnd_message(s, cm);
            }
        } else if (type == XCB_CONFIGURE_NOTIFY) {
            const xcb_configure_notify_event_t *cn = (const xcb_configure_notify_event_t *)ev;
            uint32_t nw = 0u, nh = 0u;
            // Keep WM_NORMAL_HINTS PMinSize advisory: ConfigureNotify carries the real X11 drawable
            // size, so clamping up would diverge the swapchain on tiling WMs or small displays.
            if (x11_configure_size_pt(cn->width, cn->height, effective_scale(s), &nw, &nh)) {
                set_size(s, nw, nh);
            }
            s->moved = true;
        } else if (type == XCB_KEY_PRESS) {
            const xcb_key_press_event_t *kp = (const xcb_key_press_event_t *)ev;
            s->x11_time = kp->time;
            bool is_rep = x11_repeat_consume_press(
                &s->x11_has_rel, s->x11_last_rel_detail, s->x11_last_rel_time,
                synthetic, (uint8_t)kp->detail, (uint32_t)kp->time, (uint32_t)XCB_CURRENT_TIME);
            if (!s->no_key && s->xkb_st) {
                uint32_t eff_group = x11_effective_group(kp->state, s->x11_has_xkb, s->x11_mod_mode_switch);
                uint8_t xkb_in_mods = (uint8_t)(kp->state & 0xFFu);
                if (s->x11_mods_valid && s->xkb_map) {
                    const uint8_t live_m[3] = { s->x11_mod_num_lock, s->x11_mod_level3, s->x11_mod_level5 };
                    const uint8_t xkb_m[3] = { s->x11_xkb_mod_num, s->x11_xkb_mod_level3, s->x11_xkb_mod_level5 };
                    uint8_t eff_lock = x11_effective_lock_mode(s->x11_mods_valid, s->x11_lock_mode, s->x11_has_xkb, s->x11_lock_map_empty, s->x11_xkb_shifted_caps_only);
                    xkb_in_mods = x11_translate_xkb_mods(xkb_in_mods, live_m, xkb_m, s->x11_mod_preserve, eff_lock);
                }
                xkb_state_update_mask(s->xkb_st, xkb_in_mods, 0, 0, 0, 0, eff_group);
                xkb_keysym_t xkb_sym = xkb_state_key_get_one_sym(s->xkb_st, kp->detail);
                bool core_override = false;
                xkb_keysym_t core_sym = x11_lookup_core_keysym(s, kp->detail, kp->state, xkb_sym, &core_override);
                if (core_override) {
                    s->last_kc = 0; // the key was given another meaning than its layout has
                    if (core_sym != XKB_KEY_NoSymbol) {
                        key_down_sym_repeat(s, core_sym, xkb_keysym_to_utf32(core_sym), is_rep);
                    }
                } else {
                    key_down_repeat(s, kp->detail, is_rep);
                }
                (void)xkb_state_update_key(s->xkb_st, kp->detail, XKB_KEY_DOWN);
                x11_tell_mods(s);
            }
        } else if (type == XCB_KEY_RELEASE) {
            const xcb_key_release_event_t *kr = (const xcb_key_release_event_t *)ev;
            x11_repeat_record_release(
                &s->x11_has_rel, &s->x11_last_rel_detail, &s->x11_last_rel_time,
                s->no_key, synthetic, (uint8_t)kr->detail, (uint32_t)kr->time, (uint32_t)XCB_CURRENT_TIME);
            if (!s->no_key && s->xkb_st) { (void)xkb_state_update_key(s->xkb_st, kr->detail, XKB_KEY_UP); x11_tell_mods(s); }
        } else if (type == XCB_FOCUS_IN || type == XCB_FOCUS_OUT) {
            s->x11_has_rel = false;
            // A keyboard grab (a menu, a WM drag) or the pointer's own focus moves no window focus.
            const xcb_focus_in_event_t *fe = (const xcb_focus_in_event_t *)ev;
            if (!s->no_key && fe->mode == XCB_NOTIFY_MODE_NORMAL && fe->detail != XCB_NOTIFY_DETAIL_POINTER) {
                set_focus(s, type == XCB_FOCUS_IN);
            }
        } else if (type == XCB_MOTION_NOTIFY) {
            if (!s->ignores_mouse) {
                const xcb_motion_notify_event_t *mn = (const xcb_motion_notify_event_t *)ev;
                s->x11_time = mn->time;
                s->hovered = true;
                ui_linux_push(s, (HostEvent){ .kind = EV_MOVE, .mods = x11_mods(mn->state), .a = clamp_fp16(mn->event_x / (double)effective_scale(s)),
                                              .b = clamp_fp16(mn->event_y / (double)effective_scale(s)), .t_ns = mono_ns() });
            }
        } else if (type == XCB_ENTER_NOTIFY) {
            s->hovered = true;
        } else if (type == XCB_LEAVE_NOTIFY) {
            // A button held keeps the pointer ours, wherever it goes.
            if (((const xcb_leave_notify_event_t *)ev)->mode == XCB_NOTIFY_MODE_NORMAL && !s->btn_down) push_leave(s);
        } else if (type == XCB_BUTTON_PRESS || type == XCB_BUTTON_RELEASE) {
            if (!s->ignores_mouse) {
                const xcb_button_press_event_t *bp = (const xcb_button_press_event_t *)ev;
                bool down = type == XCB_BUTTON_PRESS;
                uint32_t mods = x11_mods(bp->state);
                s->x11_time = bp->time;
                if (bp->detail >= 4 && bp->detail <= 7) { // the wheel: up, down, left, right
                    if (down) push_scroll(s, bp->detail == 6 ? 24 : bp->detail == 7 ? -24 : 0, bp->detail == 4 ? 24 : bp->detail == 5 ? -24 : 0, mods);
                } else {
                    static const uint32_t as[10] = { 9u, 0u, 2u, 1u, 9u, 9u, 9u, 9u, 3u, 4u }; // 1 left, 2 middle, 3 right, 8 back, 9 forward
                    if (bp->detail < 10 && as[bp->detail] < 9u) push_button(s, down, as[bp->detail], mods, bp->event_x / (double)effective_scale(s), bp->event_y / (double)effective_scale(s));
                }
            }
        } else if (type == XCB_SELECTION_CLEAR) {
            const xcb_selection_clear_event_t *sc = (const xcb_selection_clear_event_t *)ev;
            if (cs && sc->selection == cs->clipboard) clip_lost();
        } else if (type == XCB_SELECTION_REQUEST) {
            x11_clip_handle_request(s, cs, (const xcb_selection_request_event_t *)ev);
        } else if (type == XCB_SELECTION_NOTIFY) {
            const xcb_selection_notify_event_t *sn = (const xcb_selection_notify_event_t *)ev;
            if (cs && cs->reading && sn->selection == cs->sel && sn->requestor == s->xwin && sn->target == cs->target) {
                if (sn->property == XCB_ATOM_NONE) cs->done = true; else x11_clip_read_prop(s, cs, sn->property);
            }
        } else if (type == XCB_PROPERTY_NOTIFY) {
            const xcb_property_notify_event_t *pn = (const xcb_property_notify_event_t *)ev;
            if (cs && cs->reading && cs->in_parts && pn->window == s->xwin && pn->atom == cs->prop && pn->state == XCB_PROPERTY_NEW_VALUE) {
                x11_clip_read_prop(s, cs, cs->prop);
            } else if (pn->window == s->xwin && pn->atom == s->net_state && s->net_state != XCB_ATOM_NONE) {
                x11_read_state(s);
            } else if (pn->window == s->xroot && pn->atom == XCB_ATOM_RESOURCE_MANAGER) {
                float k = x11_scale(s);
                if (k != s->scale) {
                    s->scale = k;
                    sync_x11_min_size(s);
                    configure_x11_window_size(s); // as big in points as it was
                    resize_gpu_for_shell(s);
                    desk_tell(s, UI_LINUX_PLACED, s->maximized, s->minimized, 1, NULL, 0);
                    exposed = true;
                }
            } else if (!s->no_key && s->xkb_ctx && s->xkb_rules_names != XCB_ATOM_NONE
                       && pn->window == s->xroot && pn->atom == s->xkb_rules_names
                       && pn->state == XCB_PROPERTY_NEW_VALUE) {
                x11_load_xkb_keymap(s, false);
            }
        } else if (type == XCB_EXPOSE) {
            const xcb_expose_event_t *ex = (const xcb_expose_event_t *)ev;
            if (ex->window == s->xwin && ex->count == 0u) exposed = true;
        } else if (type == XCB_MAP_NOTIFY) {
            const xcb_map_notify_event_t *mn = (const xcb_map_notify_event_t *)ev;
            if (mn->window == s->xwin) exposed = true;
        } else if (s->x11_xkb_ev != 0u && type == s->x11_xkb_ev && !s->no_key) {
            // XKB MapNotify/NewKeyboardNotify carry only the changed range, not the keysym payload
            // at send time: refresh immediately so persistent remaps, layout switches, and delayed
            // synthetic typing see the update (a remap restored before drain cannot be recovered).
            uint8_t sub = ((const uint8_t *)ev)[1];
            if (sub == 0u) {
                XkbNewKbdNotifyWire nk;
                memcpy(&nk, ev, sizeof(nk));
                if (s->x11_xkb_core_dev == 0u || nk.device_id == s->x11_xkb_core_dev || nk.old_device_id == s->x11_xkb_core_dev) {
                    if ((nk.changed & X11_XKB_NKN_DEVICE_ID_MASK) != 0u && nk.device_id != 0u) s->x11_xkb_core_dev = nk.device_id;
                    if ((nk.changed & (X11_XKB_NKN_KEYCODES_MASK | X11_XKB_NKN_DEVICE_ID_MASK)) != 0u) {
                        if (nk.min_key_code >= 8u && nk.max_key_code >= nk.min_key_code
                            && (nk.min_key_code != s->x11_min_kc || nk.max_key_code != s->x11_max_kc)) {
                            free(s->x11_syms);
                            s->x11_syms = NULL;
                            s->x11_syms_per_kc = 0u;
                            s->x11_min_kc = nk.min_key_code;
                            s->x11_max_kc = nk.max_key_code;
                        }
                        if (s->x11_min_kc >= 8u && s->x11_max_kc >= s->x11_min_kc) {
                            x11_keymap_refresh(s, s->x11_min_kc, (uint8_t)(s->x11_max_kc - s->x11_min_kc + 1u), false);
                            x11_keymap_refresh_mods(s);
                            if (s->xkb_ctx) x11_load_xkb_keymap(s, false);
                        }
                    }
                }
            } else if (sub == 1u) {
                XkbMapNotifyWire xm;
                memcpy(&xm, ev, sizeof(xm));
                if (s->x11_xkb_core_dev == 0u || xm.device_id == s->x11_xkb_core_dev) {
                    bool refreshed_mods = false;
                    if ((xm.changed & X11_XKB_KEY_SYMS_MASK) != 0u && xm.n_key_syms > 0u) {
                        refreshed_mods = x11_handle_keysym_change(s, xm.first_key_sym, xm.n_key_syms);
                    }
                    if (!refreshed_mods && (xm.changed & X11_XKB_MOD_MAP_MASK) != 0u) {
                        x11_keymap_refresh_mods(s);
                    }
                }
            }
        } else if (type == XCB_MAPPING_NOTIFY && !s->no_key) {
            const xcb_mapping_notify_event_t *mp = (const xcb_mapping_notify_event_t *)ev;
            if (mp->request == XCB_MAPPING_KEYBOARD && s->x11_xkb_ev == 0u) {
                (void)x11_handle_keysym_change(s, mp->first_keycode, mp->count);
            } else if (mp->request == XCB_MAPPING_MODIFIER) {
                x11_keymap_refresh_mods(s);
            }
        }
        free(ev);
    }
    if (exposed) ui_linux_request_repaint(s);
    if (s->moved) { s->moved = false; desk_tell(s, UI_LINUX_PLACED, s->maximized, s->minimized, 0, NULL, 0); }
}

UI_LINUX_INTERNAL void x11_root_message(LinuxShell *s, xcb_atom_t type, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    if (!s->xcb || type == XCB_ATOM_NONE) return;
    xcb_client_message_event_t m;
    memset(&m, 0, sizeof m);
    m.response_type = XCB_CLIENT_MESSAGE; m.format = 32; m.window = s->xwin; m.type = type;
    m.data.data32[0] = a; m.data.data32[1] = b; m.data.data32[2] = c; m.data.data32[3] = d;
    xcb_send_event(s->xcb, 0, s->xroot, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (const char *)&m);
    xcb_flush(s->xcb);
}
// Whether the window is maximized, fullscreen or minimized, as the window manager has it.
static void x11_read_state(LinuxShell *s) {
    xcb_get_property_reply_t *r = xcb_get_property_reply(s->xcb, xcb_get_property(s->xcb, 0, s->xwin, s->net_state, XCB_ATOM_ATOM, 0, 64), NULL);
    if (!r || !ui_shell_core_is_visible(&s->core)) { free(r); return; } // a hidden window has none, and is to come back as it was
    const xcb_atom_t *a = xcb_get_property_value(r);
    bool v = false, h = false, full = false, hidden = false;
    for (int i = 0; i < xcb_get_property_value_length(r) / 4; i++) {
        v |= a[i] == s->net_max_v; h |= a[i] == s->net_max_h; full |= a[i] == s->net_full; hidden |= a[i] == s->net_hidden;
    }
    free(r);
    if ((v && h) == s->maximized && full == s->fullscreen && hidden == s->minimized) return;
    if (s->minimized && !hidden) ui_linux_request_repaint(s);
    s->maximized = v && h; s->fullscreen = full; s->minimized = hidden;
    desk_tell(s, UI_LINUX_PLACED, s->maximized, s->minimized, 0, NULL, 0);
}
// Where the window's frame is, in points.
static void x11_position(LinuxShell *s, float *x, float *y) {
    xcb_translate_coordinates_reply_t *t = xcb_translate_coordinates_reply(s->xcb, xcb_translate_coordinates(s->xcb, s->xwin, s->xroot, 0, 0), NULL);
    xcb_get_property_reply_t *r = xcb_get_property_reply(s->xcb, xcb_get_property(s->xcb, 0, s->xwin, s->net_extents, XCB_ATOM_CARDINAL, 0, 4), NULL);
    const uint32_t *f = r && xcb_get_property_value_length(r) >= 16 ? xcb_get_property_value(r) : NULL; // left, right, top, bottom
    if (t && !s->maximized && !s->fullscreen) { s->win_x = t->dst_x - (f ? (int32_t)f[0] : 0); s->win_y = t->dst_y - (f ? (int32_t)f[2] : 0); }
    free(t); free(r);
    *x = (float)s->win_x / effective_scale(s); *y = (float)s->win_y / effective_scale(s);
}
// ponytail: a place no screen shows any more is told by the root window's bounds, not by each screen's.
static void x11_put(LinuxShell *s, float x, float y, float w) {
    float k = effective_scale(s);
    int32_t px = (int32_t)lroundf(x * k), py = (int32_t)lroundf(y * k);
    if (px + (int32_t)(w * k) < 80 || py < -40 || px > (int32_t)s->xscr_w - 80 || py > (int32_t)s->xscr_h - 60) return;
    s->put = true;
    s->win_x = px; s->win_y = py;
    const uint32_t v[2] = { (uint32_t)px, (uint32_t)py };
    xcb_configure_window(s->xcb, s->xwin, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, v);
    x11_apply_min_size(s);
}
// The user's cursors come from libXcursor, which every desktop has, over a connection of its own: a cursor may be
// used by any program once it is there. Without it, the server's plain ones.
UI_LINUX_INTERNAL void x11_set_cursor(LinuxShell *s) {
    static const char *const name[] = { "left_ptr", "hand2", "xterm", "sb_h_double_arrow", "sb_v_double_arrow", "hand1", "fleur", "", "bottom_right_corner", "bottom_left_corner" };
    static const uint16_t glyph[] = { 68, 60, 152, 108, 116, 58, 52, 0, 14, 12 };
    uint32_t i = s->cursor < 10u ? s->cursor : 0u;
    static void *dpy;
    static unsigned long (*load)(void *, const char *);
    static int (*sync_x)(void *, int);
    static bool tried;
    if (!tried) {
        tried = true;
        void *x = dlopen("libX11.so.6", RTLD_NOW), *c = dlopen("libXcursor.so.1", RTLD_NOW);
        void *(*open_display)(const char *) = x ? (void *(*)(const char *))dlsym(x, "XOpenDisplay") : NULL;
        sync_x = x ? (int (*)(void *, int))dlsym(x, "XSync") : NULL;
        load = c ? (unsigned long (*)(void *, const char *))dlsym(c, "XcursorLibraryLoadCursor") : NULL;
        dpy = open_display && sync_x && load ? open_display(NULL) : NULL;
    }
    if (i == UI_CURSOR_HIDDEN && !s->x11_cursor[i]) { // one empty dot
        xcb_pixmap_t dot = xcb_generate_id(s->xcb);
        xcb_gcontext_t gc = xcb_generate_id(s->xcb);
        s->x11_cursor[i] = xcb_generate_id(s->xcb);
        xcb_create_pixmap(s->xcb, 1, dot, s->xwin, 1, 1);
        xcb_create_gc(s->xcb, gc, dot, XCB_GC_FOREGROUND, &(uint32_t){ 0 });
        xcb_poly_fill_rectangle(s->xcb, dot, gc, 1, &(xcb_rectangle_t){ 0, 0, 1, 1 });
        xcb_create_cursor(s->xcb, s->x11_cursor[i], dot, dot, 0, 0, 0, 0, 0, 0, 0, 0);
        xcb_free_gc(s->xcb, gc);
        xcb_free_pixmap(s->xcb, dot);
    }
    if (!s->x11_cursor[i] && dpy) { s->x11_cursor[i] = (uint32_t)load(dpy, name[i]); sync_x(dpy, 0); }
    if (!s->x11_cursor[i]) {
        xcb_font_t font = xcb_generate_id(s->xcb);
        s->x11_cursor[i] = xcb_generate_id(s->xcb);
        xcb_open_font(s->xcb, font, 6, "cursor");
        xcb_create_glyph_cursor(s->xcb, s->x11_cursor[i], font, font, glyph[i], (uint16_t)(glyph[i] + 1u), 0, 0, 0, 0xFFFF, 0xFFFF, 0xFFFF);
        xcb_close_font(s->xcb, font);
    }
    xcb_change_window_attributes(s->xcb, s->xwin, XCB_CW_CURSOR, &s->x11_cursor[i]);
    xcb_flush(s->xcb);
}

UI_LINUX_INTERNAL void teardown_x11(LinuxShell *s) {
    free(s->x11_clip);
    s->x11_clip = NULL;
    free(s->x11_syms);
    s->x11_syms = NULL;
    s->x11_has_xkb = false;
    s->x11_mods_valid = false;
    s->x11_mods_dirty = false;
    s->x11_xkb_ev = 0u;
    s->x11_xkb_core_dev = 0u;
    s->xkb_rules_names = XCB_ATOM_NONE;
    s->x11_min_kc = 0u;
    s->x11_max_kc = 0u;
    s->x11_syms_per_kc = 0u;
    s->x11_mod_num_lock = 0u;
    s->x11_mod_mode_switch = 0u;
    s->x11_mod_level3 = 0u;
    s->x11_mod_level5 = 0u;
    s->x11_xkb_mod_num = 0u;
    s->x11_xkb_mod_level3 = 0u;
    s->x11_xkb_mod_level5 = 0u;
    s->x11_mod_preserve = 0u;
    s->x11_lock_mode = 0u;
    s->x11_lock_map_empty = false;
    s->x11_xkb_shifted_caps_only = false;
    memset(s->x11_mod_kc_bits, 0, sizeof(s->x11_mod_kc_bits));
    free(s->x11_xkb_names);
    s->x11_xkb_names = NULL;
    s->x11_xkb_names_len = 0u;
    if (s->xkb_st) { xkb_state_unref(s->xkb_st); s->xkb_st = NULL; }
    if (s->xkb_map) { xkb_keymap_unref(s->xkb_map); s->xkb_map = NULL; }
    if (s->xcb) {
        if (s->xwin) { xcb_destroy_window(s->xcb, s->xwin); s->xwin = 0; }
        xcb_disconnect(s->xcb);
        s->xcb = NULL;
    }
}

UI_LINUX_INTERNAL void x11_wait(LinuxShell *s, int timeout) {
    struct pollfd pfds[2] = {
        { .fd = xcb_get_file_descriptor(s->xcb), .events = POLLIN },
        { .fd = s->wake_fds[0], .events = POLLIN },
    };
    nfds_t nfds = s->wake_fds[0] >= 0 ? 2u : 1u;
    // A closed X server hangs its connection up and never sends another event.
    if (poll(pfds, nfds, timeout) > 0) {
        if (nfds == 2u && (pfds[1].revents & POLLIN)) drain_wake(s);
        if (pfds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) shell_die(s);
    }
}

UI_LINUX_INTERNAL void x11_set_visible(LinuxShell *s) {
    if (!ui_shell_core_is_visible(&s->core)) {
        float x, y;
        x11_position(s, &x, &y);
        xcb_unmap_window(s->xcb, s->xwin);
    } else {
        // The window manager forgets a hidden window: it is told again where and how it was.
        if (s->maximized) {
            const xcb_atom_t st[2] = { s->net_max_v, s->net_max_h };
            xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, s->net_state, XCB_ATOM_ATOM, 32, 2, st);
        }
        if (s->win_x || s->win_y) {
            const uint32_t v[2] = { (uint32_t)s->win_x, (uint32_t)s->win_y };
            s->put = true;
            x11_apply_min_size(s);
            xcb_configure_window(s->xcb, s->xwin, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, v);
        }
        xcb_map_window(s->xcb, s->xwin);
    }
    xcb_flush(s->xcb);
}

UI_LINUX_INTERNAL uint64_t x11_set_window_level(LinuxShell *s, uint64_t level) {
    if (!s->xcb || s->net_state == XCB_ATOM_NONE || s->net_above == XCB_ATOM_NONE) return 0u;
    xcb_client_message_event_t cm;
    memset(&cm, 0, sizeof(cm));
    cm.response_type = XCB_CLIENT_MESSAGE;
    cm.format = 32;
    cm.window = s->xwin;
    cm.type = s->net_state;
    cm.data.data32[0] = level >= UI_WINDOW_LEVEL_FLOATING ? 1u : 0u;
    cm.data.data32[1] = s->net_above;
    cm.data.data32[3] = 1u;
    xcb_send_event(s->xcb, 0, s->xroot,
                   XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                   (const char *)&cm);
    xcb_flush(s->xcb);
    return 1u;
}

UI_LINUX_INTERNAL void x11_set_title(LinuxShell *s) {
    if (!s || !s->xcb || !s->xwin) return;
    uint32_t tlen = (uint32_t)strlen(s->title);
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, tlen, s->title);
    xcb_atom_t net_wm_name = intern(s->xcb, "_NET_WM_NAME");
    xcb_atom_t utf8_str = intern(s->xcb, "UTF8_STRING");
    if (net_wm_name != XCB_ATOM_NONE && utf8_str != XCB_ATOM_NONE) {
        xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, net_wm_name, utf8_str, 8, tlen, s->title);
    }
    xcb_flush(s->xcb);
}

UI_LINUX_INTERNAL uint64_t x11_toggle_fullscreen(LinuxShell *s) {
    if (!s->xcb) return 0;
    // _NET_WM_STATE_TOGGLE (2) of the fullscreen state, sent to the root as the EWMH asks.
    xcb_client_message_event_t cm;
    memset(&cm, 0, sizeof(cm));
    cm.response_type = XCB_CLIENT_MESSAGE;
    cm.format = 32;
    cm.window = s->xwin;
    cm.type = s->net_state;
    cm.data.data32[0] = 2;
    cm.data.data32[1] = s->net_full;
    cm.data.data32[3] = 1;
    xcb_send_event(s->xcb, 0, s->xroot,
                   XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                   (const char *)&cm);
    xcb_flush(s->xcb);
    return 1; // `x11_read_state` hears of it
}

UI_LINUX_INTERNAL uint64_t fill_x11_display(LinuxShell *s, bool at_pointer, UiDisplayMetrics *out) {
    if (!s->xcb || xcb_connection_has_error(s->xcb) || s->xscr_w == 0 || s->xscr_h == 0) return 0u;
    int32_t px = 0;
    int32_t py = 0;
    if (at_pointer) {
        xcb_query_pointer_reply_t *qp = xcb_query_pointer_reply(s->xcb, xcb_query_pointer(s->xcb, s->xroot), NULL);
        if (qp) {
            px = qp->root_x;
            py = qp->root_y;
            free(qp);
        }
    }
    if (!at_pointer && s->xwin) {
        xcb_get_geometry_reply_t *gr = xcb_get_geometry_reply(s->xcb, xcb_get_geometry(s->xcb, s->xwin), NULL);
        if (gr) {
            int16_t cx = (int16_t)(gr->width / 2u);
            int16_t cy = (int16_t)(gr->height / 2u);
            free(gr);
            xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(
                s->xcb, xcb_translate_coordinates(s->xcb, s->xwin, s->xroot, cx, cy), NULL);
            if (tr) {
                px = tr->dst_x;
                py = tr->dst_y;
                free(tr);
            }
        }
    }
    int32_t fx = 0, fy = 0;
    int32_t fw = (int32_t)s->xscr_w, fh = (int32_t)s->xscr_h;
    bool primary = true;
    (void)px; (void)py;
#if UI_LINUX_HAS_XRANDR
    xcb_randr_get_screen_resources_current_reply_t *sr = xcb_randr_get_screen_resources_current_reply(
        s->xcb, xcb_randr_get_screen_resources_current(s->xcb, s->xroot), NULL);
    if (sr) {
        xcb_randr_output_t prim_out = 0;
        xcb_randr_get_output_primary_reply_t *pr = xcb_randr_get_output_primary_reply(
            s->xcb, xcb_randr_get_output_primary(s->xcb, s->xroot), NULL);
        if (pr) { prim_out = pr->output; free(pr); }
        xcb_randr_crtc_t *crtcs = xcb_randr_get_screen_resources_current_crtcs(sr);
        int nc = xcb_randr_get_screen_resources_current_crtcs_length(sr);
        bool matched = false;
        for (int i = 0; i < nc; i++) {
            xcb_randr_get_crtc_info_reply_t *ci = xcb_randr_get_crtc_info_reply(
                s->xcb, xcb_randr_get_crtc_info(s->xcb, crtcs[i], sr->config_timestamp), NULL);
            if (!ci) continue;
            if (ci->width > 0 && ci->height > 0 &&
                px >= ci->x && px < (int32_t)ci->x + (int32_t)ci->width &&
                py >= ci->y && py < (int32_t)ci->y + (int32_t)ci->height) {
                fx = ci->x;
                fy = ci->y;
                fw = (int32_t)ci->width;
                fh = (int32_t)ci->height;
                primary = false;
                xcb_randr_output_t *outs = xcb_randr_get_crtc_info_outputs(ci);
                int no = xcb_randr_get_crtc_info_outputs_length(ci);
                for (int j = 0; j < no; j++) {
                    if (prim_out != 0 && outs[j] == prim_out) { primary = true; break; }
                }
                if (prim_out == 0 && i == 0) primary = true;
                matched = true;
            }
            free(ci);
            if (matched) break;
        }
        free(sr);
    }
#endif
    int32_t vx = fx, vy = fy, vw = fw, vh = fh;
    if (s->net_workarea != XCB_ATOM_NONE) {
        xcb_get_property_reply_t *wr = xcb_get_property_reply(
            s->xcb, xcb_get_property(s->xcb, 0, s->xroot, s->net_workarea, XCB_ATOM_CARDINAL, 0, 4), NULL);
        if (wr && xcb_get_property_value_length(wr) >= 16) {
            const uint32_t *wa = (const uint32_t *)xcb_get_property_value(wr);
            int64_t wx0 = (int64_t)wa[0], wy0 = (int64_t)wa[1];
            int64_t wx1 = wx0 + (int64_t)wa[2], wy1 = wy0 + (int64_t)wa[3];
            int64_t fx0 = (int64_t)fx, fy0 = (int64_t)fy;
            int64_t fx1 = fx0 + (int64_t)fw, fy1 = fy0 + (int64_t)fh;
            int64_t ix0 = wx0 > fx0 ? wx0 : fx0;
            int64_t iy0 = wy0 > fy0 ? wy0 : fy0;
            int64_t ix1 = wx1 < fx1 ? wx1 : fx1;
            int64_t iy1 = wy1 < fy1 ? wy1 : fy1;
            if (ix1 > ix0 && iy1 > iy0) {
                vx = (int32_t)ix0; vy = (int32_t)iy0; vw = (int32_t)(ix1 - ix0); vh = (int32_t)(iy1 - iy0);
            }
        }
        free(wr);
    }
    float sc = s->scale > 0.0f ? s->scale : 1.0f;
    memset(out, 0, sizeof(*out));
    out->frame = (blood_f32x4){ (float)fx / sc, (float)fy / sc, (float)fw / sc, (float)fh / sc };
    out->visible = (blood_f32x4){ (float)vx / sc, (float)vy / sc, (float)vw / sc, (float)vh / sc };
    out->safe_insets = (blood_f32x4){ 0.0f, 0.0f, 0.0f, 0.0f };
    out->scale = sc;
    out->flags = UI_DISPLAY_TOP_LEFT_ORIGIN | (primary ? UI_DISPLAY_IS_PRIMARY : 0u);
    return 1u;
}

// The screen saver extension's QueryInfo, spelled out: its own library is not on every system.
UI_LINUX_INTERNAL int64_t x11_idle_ms(LinuxShell *s) {
    static xcb_extension_t ext = { "MIT-SCREEN-SAVER", 0 };
    static const xcb_protocol_request_t query = { .count = 2, .ext = &ext, .opcode = 1, .isvoid = 0 };
    const xcb_query_extension_reply_t *have = xcb_get_extension_data(s->xcb, &ext);
    if (!have || !have->present) return -1;
    struct { uint8_t major, minor; uint16_t length; uint32_t drawable; } ask = { 0, 0, 0, s->xroot };
    struct { uint8_t type, state; uint16_t seq; uint32_t length, window, until, since, events; } *r;
    struct iovec part[4] = { [2] = { &ask, sizeof ask } };
    xcb_generic_error_t *e = NULL;
    r = xcb_wait_for_reply(s->xcb, xcb_send_request(s->xcb, XCB_REQUEST_CHECKED, part + 2, &query), &e);
    int64_t ms = r ? (int64_t)r->since : -1;
    free(r); free(e);
    return ms;
}

#else
typedef int ui_linux_x11_stub_t;
#endif
