// Wayland backend for the Linux ui host (pkg/ui/linux/wayland_linux.c):
// registry binding, seat/keyboard/pointer listeners, wl_output geometry & buffer_scale,
// xdg-shell + xdg-decoration, and optional zwp_text_input_v3 IME.
#include "shell_linux.h"

#if UI_LINUX_HAS_SHELL
#ifndef UI_LINUX_SHELL_UNITY
UI_LINUX_DEP_LIB("wayland-client");
#endif

#include <signal.h>

// ---- Clipboard and dropped files ----------------------------------------------------------------

#define WL_CLIP_MAX (64u * 1024u * 1024u)

typedef struct { struct wl_data_offer *id; char mimes[2048]; } WlOffer; // its formats, each between line ends
typedef struct WlClip {
    LinuxShell                    *shell;
    struct wl_data_device_manager *mgr;
    uint32_t                       mgr_ver;
    struct wl_data_device         *dev;
    struct wl_data_source         *src;     // ours, while what we copied is on the clipboard
    WlOffer                        fresh[4], sel, dnd;
    bool                           files;
    double                         dnd_x, dnd_y;
    uint32_t                       serial;  // of the last press or key, which a copy has to name
} WlClip;

static bool offer_has(const WlOffer *o, const char *mime) {
    char want[130];
    int k = snprintf(want, sizeof want, "\n%s\n", mime);
    return o->id && k < (int)sizeof want && strstr(o->mimes, want);
}
static void offer_drop(WlOffer *o) {
    if (o->id) wl_data_offer_destroy(o->id);
    memset(o, 0, sizeof *o);
}
static WlOffer *offer_of(WlClip *c, struct wl_data_offer *id) {
    for (int i = 0; i < 4; i++) if (c->fresh[i].id == id) return &c->fresh[i];
    return NULL;
}
static void offer_mime(void *d, struct wl_data_offer *id, const char *mime) {
    WlOffer *o = offer_of(d, id);
    if (!o) return;
    size_t at = strlen(o->mimes);
    if (at + strlen(mime) + 3u < sizeof o->mimes) snprintf(o->mimes + at, sizeof o->mimes - at, at ? "%s\n" : "\n%s\n", mime);
}
static void offer_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_l = { .offer = offer_mime, .source_actions = offer_actions, .action = offer_actions };

// Everything the other side writes; NULL when it stops for a second.
static uint8_t *pipe_all(int fd, size_t *n) {
    uint8_t *p = NULL;
    size_t len = 0, cap = 0;
    bool ok = false;
    for (;;) {
        struct pollfd f = { .fd = fd, .events = POLLIN };
        int pr = poll(&f, 1, 1000);
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) break;
        if (cap - len < 65536u) {
            size_t want = cap ? cap * 2u : 65536u;
            uint8_t *q = want <= WL_CLIP_MAX * 2u ? realloc(p, want) : NULL;
            if (!q) break;
            p = q; cap = want;
        }
        ssize_t k = read(fd, p + len, cap - len);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) { ok = k == 0; break; }
        len += (size_t)k;
        if (len > WL_CLIP_MAX) break;
    }
    if (!ok || !len) { free(p); return NULL; }
    *n = len;
    return p;
}
static uint8_t *offer_read(LinuxShell *s, WlOffer *o, const char *mime, size_t *n) {
    int fds[2];
    if (!o->id || pipe(fds) != 0) return NULL;
    (void)fcntl(fds[0], F_SETFD, FD_CLOEXEC); (void)fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    wl_data_offer_receive(o->id, mime, fds[1]);
    close(fds[1]);
    if (wl_display_flush(s->wl_dpy) < 0 && errno != EAGAIN) { close(fds[0]); shell_die(s); return NULL; }
    uint8_t *p = pipe_all(fds[0], n);
    close(fds[0]);
    return p;
}

static void dev_offer(void *d, struct wl_data_device *dev, struct wl_data_offer *id) {
    (void)dev;
    WlClip *c = d;
    WlOffer *o = offer_of(c, NULL);
    if (!o) { offer_drop(&c->fresh[0]); o = &c->fresh[0]; }
    o->id = id;
    wl_data_offer_add_listener(id, &offer_l, c);
}
static void offer_take(WlClip *c, WlOffer *to, struct wl_data_offer *id) {
    offer_drop(to);
    WlOffer *o = id ? offer_of(c, id) : NULL;
    if (o) { *to = *o; memset(o, 0, sizeof *o); }
}
static void dev_enter(void *d, struct wl_data_device *dev, uint32_t ser, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *id) {
    (void)dev; (void)sf;
    WlClip *c = d;
    offer_take(c, &c->dnd, id);
    c->files = offer_has(&c->dnd, "text/uri-list");
    c->dnd_x = wl_fixed_to_double(x); c->dnd_y = wl_fixed_to_double(y);
    if (!c->dnd.id) return;
    wl_data_offer_accept(c->dnd.id, ser, c->files ? "text/uri-list" : NULL);
    if (c->mgr_ver >= 3u) {
        uint32_t act = c->files ? WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY : WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE;
        wl_data_offer_set_actions(c->dnd.id, act, act);
    }
    if (c->files) desk_drop(c->shell, 1, c->dnd_x, c->dnd_y, NULL, 0);
}
static void dev_leave(void *d, struct wl_data_device *dev) {
    (void)dev;
    WlClip *c = d;
    offer_drop(&c->dnd);
    if (c->files) desk_drop(c->shell, 0, 0, 0, NULL, 0);
    c->files = false;
}
static void dev_motion(void *d, struct wl_data_device *dev, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)dev; (void)t;
    WlClip *c = d;
    c->dnd_x = wl_fixed_to_double(x); c->dnd_y = wl_fixed_to_double(y);
    if (c->files) desk_drop(c->shell, 1, c->dnd_x, c->dnd_y, NULL, 0);
}
static void dev_drop(void *d, struct wl_data_device *dev) {
    (void)dev;
    WlClip *c = d;
    if (!c->files) return;
    size_t n = 0;
    uint8_t *p = offer_read(c->shell, &c->dnd, "text/uri-list", &n);
    if (p && c->mgr_ver >= 3u) wl_data_offer_finish(c->dnd.id);
    desk_drop(c->shell, p ? 2 : 0, c->dnd_x, c->dnd_y, p, n);
    free(p);
    offer_drop(&c->dnd);
    c->files = false;
}
static void dev_selection(void *d, struct wl_data_device *dev, struct wl_data_offer *id) { (void)dev; offer_take(d, &((WlClip *)d)->sel, id); }
static const struct wl_data_device_listener dev_l = {
    .data_offer = dev_offer, .enter = dev_enter, .leave = dev_leave, .motion = dev_motion, .drop = dev_drop, .selection = dev_selection,
};

// A big picture goes to its reader on a thread of its own, however slow that one is.
typedef struct { int fd; size_t n; uint8_t p[]; } PipeOut;
static void *pipe_out(void *a) {
    PipeOut *o = a;
    sigset_t pipe_sig;
    sigemptyset(&pipe_sig); sigaddset(&pipe_sig, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_sig, NULL);
    for (size_t at = 0; at < o->n;) {
        ssize_t k = write(o->fd, o->p + at, o->n - at);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        at += (size_t)k;
    }
    close(o->fd); free(o);
    return NULL;
}
static void src_target(void *d, struct wl_data_source *src, const char *mime) { (void)d; (void)src; (void)mime; }
static void src_send(void *d, struct wl_data_source *src, const char *mime, int32_t fd) {
    const ClipItem *it = ((WlClip *)d)->src == src ? clip_item(mime) : NULL;
    PipeOut *o = it ? malloc(sizeof *o + it->n) : NULL;
    pthread_t t;
    if (o) {
        o->fd = fd; o->n = it->n; memcpy(o->p, it->p, it->n);
        if (pthread_create(&t, NULL, pipe_out, o) == 0) { pthread_detach(t); return; }
        free(o);
    }
    close(fd);
}
static void src_cancelled(void *d, struct wl_data_source *src) {
    WlClip *c = d;
    if (c->src == src) { c->src = NULL; clip_lost(); }
    wl_data_source_destroy(src);
}
static void src_nothing(void *d, struct wl_data_source *src) { (void)d; (void)src; }
static void src_action(void *d, struct wl_data_source *src, uint32_t a) { (void)d; (void)src; (void)a; }
static const struct wl_data_source_listener src_l = {
    .target = src_target, .send = src_send, .cancelled = src_cancelled,
    .dnd_drop_performed = src_nothing, .dnd_finished = src_nothing, .action = src_action,
};

UI_LINUX_INTERNAL void wayland_offer_clip(LinuxShell *s) {
    WlClip *c = s->wl_clip;
    const ClipItem *v;
    uint32_t n = clip_items(&v);
    if (!c || !c->dev) return;
    struct wl_data_source *old = c->src;
    c->src = n ? wl_data_device_manager_create_data_source(c->mgr) : NULL;
    if (c->src) {
        wl_data_source_add_listener(c->src, &src_l, c);
        for (uint32_t i = 0; i < n; i++) wl_data_source_offer(c->src, v[i].mime);
        if (clip_item("text/plain")) { wl_data_source_offer(c->src, "UTF8_STRING"); wl_data_source_offer(c->src, "text/plain"); }
    }
    wl_data_device_set_selection(c->dev, c->src, c->serial);
    if (old) wl_data_source_destroy(old);
    if (wl_display_flush(s->wl_dpy) < 0 && errno != EAGAIN) shell_die(s);
}
static uint8_t *wayland_clip_get(LinuxShell *s, const char *const *mimes, size_t *n) {
    WlClip *c = s->wl_clip;
    if (!c) return NULL;
    if (wl_display_dispatch_pending(s->wl_dpy) < 0 || !wayland_wait(s, 0) || wl_display_dispatch_pending(s->wl_dpy) < 0) { shell_die(s); return NULL; }
    for (; *mimes; mimes++) {
        if (c->src) { // ours: asking ourselves over the pipe would never end
            const ClipItem *it = clip_item(*mimes);
            uint8_t *p = it ? malloc(it->n) : NULL;
            if (p) { memcpy(p, it->p, it->n); *n = it->n; return p; }
        } else if (offer_has(&c->sel, *mimes)) return offer_read(s, &c->sel, *mimes, n);
    }
    return NULL;
}
static void wl_clip_free(LinuxShell *s) {
    WlClip *c = s->wl_clip;
    if (!c) return;
    if (c->src) wl_data_source_destroy(c->src);
    for (int i = 0; i < 4; i++) offer_drop(&c->fresh[i]);
    offer_drop(&c->sel); offer_drop(&c->dnd);
    if (c->dev) { if (c->mgr_ver >= 2u) wl_data_device_release(c->dev); else wl_data_device_destroy(c->dev); }
    if (c->mgr) wl_data_device_manager_destroy(c->mgr);
    free(c);
    s->wl_clip = NULL;
}
static void wl_clip_set_serial(LinuxShell *s, uint32_t ser) { if (s->wl_clip) s->wl_clip->serial = ser; }

static void idle_idled(void *d, struct ext_idle_notification_v1 *n) { (void)n; ((LinuxShell *)d)->idle_since = mono_ns() - 5000000000uLL; }
static void idle_resumed(void *d, struct ext_idle_notification_v1 *n) { (void)n; ((LinuxShell *)d)->idle_since = 0; }
static const struct ext_idle_notification_v1_listener idle_l = { .idled = idle_idled, .resumed = idle_resumed };
// What needs both the seat and a global of its own, in whichever order they came.
static void wl_seat_ready(LinuxShell *s) {
    WlClip *c = s->wl_clip;
    if (!s->wl_seat) return;
    if (c && c->mgr && !c->dev) {
        c->dev = wl_data_device_manager_get_data_device(c->mgr, s->wl_seat);
        if (c->dev) wl_data_device_add_listener(c->dev, &dev_l, c);
    }
    if (s->idle_mgr && !s->idle_note) {
        s->idle_note = ext_idle_notifier_v1_get_idle_notification(s->idle_mgr, 5000u, s->wl_seat);
        if (s->idle_note) ext_idle_notification_v1_add_listener(s->idle_note, &idle_l, s);
    }
}

UI_LINUX_INTERNAL void sync_wayland_min_size(LinuxShell *s) {
    if (!s || s->kind != UI_SURFACE_WAYLAND || !s->xdg_top) return;
    float ui_sc = ui_scale_of(s);
    int32_t mw = s->min_w_pt > 0.0f ? (int32_t)lroundf(s->min_w_pt * ui_sc) : 0;
    int32_t mh = s->min_h_pt > 0.0f ? (int32_t)lroundf(s->min_h_pt * ui_sc) : 0;
    xdg_toplevel_set_min_size(s->xdg_top, mw, mh);
    if (s->wl_surf) wl_surface_commit(s->wl_surf);
    if (s->wl_dpy) (void)wl_display_flush(s->wl_dpy);
}

static void kbd_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size) {
    (void)k;
    LinuxShell *s = d;
    if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_NO_KEYMAP) {
        if (s->xkb_st) { xkb_state_unref(s->xkb_st); s->xkb_st = NULL; }
        if (s->xkb_map) { xkb_keymap_unref(s->xkb_map); s->xkb_map = NULL; }
        if (fd >= 0) close(fd);
        return;
    }
    if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && fd >= 0 && size > 0u && s->xkb_ctx) {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size >= (uint64_t)size) {
            char *str = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
            if (str != MAP_FAILED) {
                // A compositor's keymap fd is `size` bytes, not a string: xkb_keymap_new_from_string reads
                // to a NUL, so a layout with none inside the mapping is refused rather than read past it.
                struct xkb_keymap *map = NULL;
                if (memchr(str, '\0', (size_t)size) != NULL) {
                    map = xkb_keymap_new_from_string(s->xkb_ctx, str, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
                }
                munmap(str, size);
                if (map) {
                    struct xkb_state *nst = xkb_state_new(map);
                    if (nst) {
                        if (s->xkb_st) xkb_state_unref(s->xkb_st);
                        if (s->xkb_map) xkb_keymap_unref(s->xkb_map);
                        s->xkb_map = map;
                        s->xkb_st = nst;
                    } else {
                        xkb_keymap_unref(map);
                    }
                }
            }
        }
    }
    if (fd >= 0) close(fd);
}
static void kbd_enter(void *d, struct wl_keyboard *k, uint32_t ser, struct wl_surface *sf, struct wl_array *keys) {
    (void)k; (void)sf; (void)keys;
    LinuxShell *s = d;
    if (s->no_key) return;
    wl_clip_set_serial(s, ser);
    set_focus(s, true);
}
static void kbd_leave(void *d, struct wl_keyboard *k, uint32_t ser, struct wl_surface *sf) {
    (void)k; (void)ser; (void)sf;
    ((LinuxShell *)d)->rep_active = false;
    set_focus((LinuxShell *)d, false);
}
static void kbd_key(void *d, struct wl_keyboard *k, uint32_t ser, uint32_t t, uint32_t key, uint32_t state) {
    (void)k; (void)t;
    LinuxShell *s = d;
    if (s->no_key) return;
    uint32_t kc = key + 8u;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        wl_clip_set_serial(s, ser);
        key_down(s, kc);
        if (s->xkb_map && s->rep_rate > 0 && xkb_keymap_key_repeats(s->xkb_map, kc)) {
            s->rep_active = true;
            s->rep_key = kc;
            s->rep_next_ns = mono_ns() + (uint64_t)s->rep_delay_ms * 1000000uLL;
        }
    } else if (s->rep_active && s->rep_key == kc) {
        s->rep_active = false;
    }
}
static void kbd_mods(void *d, struct wl_keyboard *k, uint32_t ser, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
    (void)k; (void)ser;
    LinuxShell *s = d;
    if (s->no_key) return;
    if (s->xkb_st) {
        xkb_state_update_mask(s->xkb_st, dep, lat, lock, 0, 0, grp);
        s->last_mods = xkb_mods(s->xkb_st);
        ui_linux_push(s, (HostEvent){ .kind = EV_MODS, .mods = s->last_mods, .t_ns = mono_ns() });
    }
}
static void kbd_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)k;
    LinuxShell *s = d;
    if (rate <= 0) {
        s->rep_rate = 0;
        s->rep_active = false;
    } else {
        s->rep_rate = rate > 1000 ? 1000 : rate;
    }
    s->rep_delay_ms = delay > 0 ? delay : 400;
}
static const struct wl_keyboard_listener kbd_l = {
    .keymap = kbd_keymap, .enter = kbd_enter, .leave = kbd_leave,
    .key = kbd_key, .modifiers = kbd_mods, .repeat_info = kbd_repeat,
};

// The cursor: named to a compositor that draws it itself, else taken from the user's cursor theme.
UI_LINUX_INTERNAL void wayland_set_cursor(LinuxShell *s) {
    if (!s->wl_ptr || !s->hovered) return;
    static const uint32_t shape[] = {
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE,
    };
    static const char *const name[][2] = {
        { "default", "left_ptr" }, { "pointer", "hand2" }, { "text", "xterm" }, { "ew-resize", "sb_h_double_arrow" },
        { "ns-resize", "sb_v_double_arrow" }, { "grab", "hand1" }, { "grabbing", "fleur" }, { "default", "left_ptr" }, { "nwse-resize", "bottom_right_corner" }, { "nesw-resize", "bottom_left_corner" },
    };
    if (s->cursor == UI_CURSOR_HIDDEN) { wl_pointer_set_cursor(s->wl_ptr, s->enter_serial, NULL, 0, 0); return; }
    if (s->shape_mgr && !s->shape_dev) s->shape_dev = wp_cursor_shape_manager_v1_get_pointer(s->shape_mgr, s->wl_ptr);
    if (s->shape_dev) { wp_cursor_shape_device_v1_set_shape(s->shape_dev, s->enter_serial, shape[s->cursor]); return; }
    int32_t k = (int32_t)ceilf(s->scale);
    if (s->wl_shm && (!s->cur_theme || s->cur_scale != k)) {
        const char *size = getenv("XCURSOR_SIZE");
        int px = size ? atoi(size) : 0;
        if (s->cur_theme) wl_cursor_theme_destroy(s->cur_theme);
        s->cur_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"), (px > 0 && px <= 256 ? px : 24) * k, s->wl_shm);
        s->cur_scale = k;
    }
    struct wl_cursor *c = s->cur_theme ? wl_cursor_theme_get_cursor(s->cur_theme, name[s->cursor][0]) : NULL;
    if (!c && s->cur_theme) c = wl_cursor_theme_get_cursor(s->cur_theme, name[s->cursor][1]);
    struct wl_cursor_image *im = c ? c->images[0] : NULL;
    if (!im) return;
    if (!s->cur_surf) s->cur_surf = wl_compositor_create_surface(s->wl_comp);
    if (s->wl_comp_ver >= 3u) wl_surface_set_buffer_scale(s->cur_surf, k);
    wl_surface_attach(s->cur_surf, wl_cursor_image_get_buffer(im), 0, 0);
    wl_surface_damage(s->cur_surf, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(s->cur_surf);
    wl_pointer_set_cursor(s->wl_ptr, s->enter_serial, s->cur_surf, (int32_t)im->hotspot_x / k, (int32_t)im->hotspot_y / k);
}
// The edge or corner the pointer is on, as xdg_toplevel names it, when the app draws the window's frame: 5 points wide, corners 10.
static uint32_t edge_at(const LinuxShell *s, double x, double y) {
    if (!s->own_frame || s->maximized || s->fullscreen || s->btn_down) return 0u;
    double w = s->w_pt, h = s->h_pt;
    uint32_t e = 0;
    if ((x < 10 || x >= w - 10) && (y < 10 || y >= h - 10)) e = (y < 10 ? 1u : 2u) | (x < 10 ? 4u : 8u);
    else e = y < 5 ? 1u : y >= h - 5 ? 2u : x < 5 ? 4u : x >= w - 5 ? 8u : 0u;
    return e & ~s->tiled;
}
static uint32_t wl_mods(const LinuxShell *s) { return s->xkb_st ? xkb_mods(s->xkb_st) : 0u; }
static void ptr_at(LinuxShell *s, wl_fixed_t x, wl_fixed_t y) {
    double us = (double)ui_scale_of(s);
    s->ptr_x = wl_fixed_to_double(x) / us;
    s->ptr_y = wl_fixed_to_double(y) / us;
    if (s->drag_armed && (fabs(s->ptr_x - s->press_x) > 3 || fabs(s->ptr_y - s->press_y) > 3)) {
        s->drag_armed = false;
        xdg_toplevel_move(s->xdg_top, s->wl_seat, s->press_serial);
        return;
    }
    uint32_t e = edge_at(s, s->ptr_x, s->ptr_y), was = s->cursor;
    if (e) {
        s->cursor = e == 5u || e == 10u ? CUR_NWSE : e == 6u || e == 9u ? CUR_NESW : e >= 4u ? UI_CURSOR_RESIZE_EW : UI_CURSOR_RESIZE_NS;
        if (s->cursor != was || !s->on_edge) { wayland_set_cursor(s); push_leave(s); }
        s->on_edge = s->hovered = true;
        return;
    }
    if (s->on_edge) { s->on_edge = false; s->cursor = UI_CURSOR_DEFAULT; wayland_set_cursor(s); }
    ui_linux_push(s, (HostEvent){ .kind = EV_MOVE, .mods = wl_mods(s), .a = clamp_fp16(s->ptr_x), .b = clamp_fp16(s->ptr_y), .t_ns = mono_ns() });
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t ser, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
    (void)p; (void)sf;
    LinuxShell *s = d;
    s->enter_serial = ser;
    s->hovered = true;
    wayland_set_cursor(s);
    ptr_at(s, x, y);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t ser, struct wl_surface *sf) {
    (void)p; (void)ser; (void)sf;
    push_leave((LinuxShell *)d);
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)p; (void)t;
    ptr_at((LinuxShell *)d, x, y);
}
// A press and a release carry the point they happened at, so the host can tell a click from a drag.
static void ptr_button(void *d, struct wl_pointer *p, uint32_t ser, uint32_t t, uint32_t button, uint32_t state) {
    (void)p; (void)t;
    LinuxShell *s = d;
    static const uint32_t as[] = { 0u, 1u, 2u, 3u, 4u, 4u, 3u }; // left, right, middle, side, extra, forward, back
    bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (button < 0x110u || button > 0x116u) return;
    if (down) { wl_clip_set_serial(s, ser); s->press_serial = ser; }
    uint32_t e = down && button == 0x110u ? edge_at(s, s->ptr_x, s->ptr_y) : 0u;
    if (e) { xdg_toplevel_resize(s->xdg_top, s->wl_seat, ser, e); return; }
    push_button(s, down, as[button - 0x110u], wl_mods(s), s->ptr_x, s->ptr_y);
}
// Wayland scrolls down by positive points; the Mac's deltas run the other way, a wheel notch at 24. A touchpad's
// own points scroll as many of ours.
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
    (void)p; (void)t;
    LinuxShell *s = d;
    if (axis > 1u) return;
    int32_t notch = s->axis_notch[axis];
    s->axis_notch[axis] = 0;
    double k = notch ? -24.0 * notch : -wl_fixed_to_double(v) * (s->axis_fine ? 1.0 : 2.4);
    uint32_t mods = wl_mods(s) | (!notch && s->axis_fine ? UI_WHEEL_PRECISE : 0u);
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) push_scroll(s, 0, k, mods); else push_scroll(s, k, 0, mods);
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_source(void *d, struct wl_pointer *p, uint32_t source) {
    (void)p;
    ((LinuxShell *)d)->axis_fine = source == WL_POINTER_AXIS_SOURCE_FINGER || source == WL_POINTER_AXIS_SOURCE_CONTINUOUS;
}
static void ptr_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis) { (void)d; (void)p; (void)t; (void)axis; }
static void ptr_discrete(void *d, struct wl_pointer *p, uint32_t axis, int32_t v) { (void)p; if (axis < 2u) ((LinuxShell *)d)->axis_notch[axis] = v; }
static const struct wl_pointer_listener ptr_l = {
    .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button, .axis = ptr_axis,
    .frame = ptr_frame, .axis_source = ptr_source, .axis_stop = ptr_stop, .axis_discrete = ptr_discrete,
};

static void release_wl_keyboard(LinuxShell *s) {
    if (!s->wl_kbd) return;
    if (s->wl_seat_ver >= 3u) wl_keyboard_release(s->wl_kbd);
    else wl_keyboard_destroy(s->wl_kbd);
    s->wl_kbd = NULL;
    s->rep_active = false;
}

static void release_wl_pointer(LinuxShell *s) {
    if (s->shape_dev) { wp_cursor_shape_device_v1_destroy(s->shape_dev); s->shape_dev = NULL; }
    if (!s->wl_ptr) return;
    if (s->wl_seat_ver >= 3u) wl_pointer_release(s->wl_ptr);
    else wl_pointer_destroy(s->wl_ptr);
    s->wl_ptr = NULL;
}

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
    LinuxShell *s = d;
    if (!s->no_key && (caps & WL_SEAT_CAPABILITY_KEYBOARD)) {
        if (!s->wl_kbd) {
            s->wl_kbd = wl_seat_get_keyboard(seat);
            if (s->wl_kbd) wl_keyboard_add_listener(s->wl_kbd, &kbd_l, s);
        }
    } else if (s->wl_kbd) {
        release_wl_keyboard(s);
    }
    if (!s->ignores_mouse && (caps & WL_SEAT_CAPABILITY_POINTER)) {
        if (!s->wl_ptr) {
            s->wl_ptr = wl_seat_get_pointer(seat);
            if (s->wl_ptr) wl_pointer_add_listener(s->wl_ptr, &ptr_l, s);
        }
    } else if (s->wl_ptr) {
        release_wl_pointer(s);
    }
}
static void seat_name(void *d, struct wl_seat *seat, const char *name) { (void)d; (void)seat; (void)name; }
static const struct wl_seat_listener seat_l = { .capabilities = seat_caps, .name = seat_name };

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub, const char *make, const char *model, int32_t tr) {
    (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)tr;
    LinuxShell *s = d;
    for (uint32_t i = 0; i < s->out_n; i++) {
        if (s->wl_out[i] == o) {
            s->out_x[i] = x;
            s->out_y[i] = y;
        }
    }
}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
    (void)refresh;
    LinuxShell *s = d;
    for (uint32_t i = 0; i < s->out_n; i++) {
        if (s->wl_out[i] == o && ((flags & WL_OUTPUT_MODE_CURRENT) != 0u || s->out_w_px[i] == 0)) {
            s->out_w_px[i] = w;
            s->out_h_px[i] = h;
        }
    }
}
// The surface's scale changed: the picture is drawn again in as many pixels as it takes on the screen.
static void wl_take_scale(LinuxShell *s, float k) {
    if (!(k >= 0.5f && k <= 8.0f) || k == s->scale) return;
    s->scale = k;
    if (s->kind != UI_SURFACE_WAYLAND) return; // still opening
    resize_gpu_for_shell(s);
    wayland_set_cursor(s);
    desk_tell(s, UI_LINUX_PLACED, s->maximized, 0, 1, NULL, 0);
    ui_linux_request_repaint(s);
}
// Without fractional scales the window is drawn for the finest of the screens it lies on.
static void wl_scale_of_outputs(LinuxShell *s) {
    int32_t k = 1;
    if (s->frac || s->wl_comp_ver < 3u) return;
    for (uint32_t i = 0; i < s->out_n; i++) if ((!s->out_seen || (s->out_seen & (1u << i))) && s->out_scale[i] > k) k = s->out_scale[i];
    wl_take_scale(s, (float)(k > 4 ? 4 : k));
}
static void frac_scale(void *d, struct wp_fractional_scale_v1 *f, uint32_t k120) { (void)f; wl_take_scale((LinuxShell *)d, (float)k120 / 120.0f); }
static const struct wp_fractional_scale_v1_listener frac_l = { .preferred_scale = frac_scale };
static void out_done(void *d, struct wl_output *o) { (void)o; wl_scale_of_outputs((LinuxShell *)d); }
static void out_scale(void *d, struct wl_output *o, int32_t factor) {
    LinuxShell *s = d;
    for (uint32_t i = 0; i < s->out_n; i++) {
        if (s->wl_out[i] == o) s->out_scale[i] = factor;
    }
}
static const struct wl_output_listener out_l = { .geometry = out_geometry, .mode = out_mode, .done = out_done, .scale = out_scale };

static void wl_surf_enter(void *d, struct wl_surface *surf, struct wl_output *o) {
    (void)surf;
    LinuxShell *s = d;
    for (uint32_t i = 0; i < s->out_n; i++) {
        if (s->wl_out[i] == o) {
            s->active_out = i;
            s->has_active_out = true;
            s->out_seen |= 1u << i;
            wl_scale_of_outputs(s);
            break;
        }
    }
}
static void wl_surf_leave(void *d, struct wl_surface *surf, struct wl_output *o) {
    (void)surf;
    LinuxShell *s = d;
    if (s->has_active_out && s->active_out < s->out_n && s->wl_out[s->active_out] == o) {
        s->has_active_out = false;
    }
    for (uint32_t i = 0; i < s->out_n; i++) if (s->wl_out[i] == o) s->out_seen &= ~(1u << i);
    if (s->out_seen) wl_scale_of_outputs(s);
}
static const struct wl_surface_listener wl_surf_l = { .enter = wl_surf_enter, .leave = wl_surf_leave };

static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t ser) { (void)d; xdg_wm_base_pong(b, ser); }
static const struct xdg_wm_base_listener wm_l = { .ping = wm_ping };

// A configure names the size and states the compositor wants; they take effect when it is acked.
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {
    (void)t;
    LinuxShell *s = d;
    s->pending_w = w;
    s->pending_h = h;
    s->pending_full = s->pending_max = false;
    s->pending_tiled = 0;
    const uint32_t *st;
    wl_array_for_each(st, states) {
        if (*st == XDG_TOPLEVEL_STATE_FULLSCREEN) s->pending_full = true;
        if (*st == XDG_TOPLEVEL_STATE_MAXIMIZED) s->pending_max = true;
        if (*st == XDG_TOPLEVEL_STATE_TILED_LEFT) s->pending_tiled |= XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
        if (*st == XDG_TOPLEVEL_STATE_TILED_RIGHT) s->pending_tiled |= XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
        if (*st == XDG_TOPLEVEL_STATE_TILED_TOP) s->pending_tiled |= XDG_TOPLEVEL_RESIZE_EDGE_TOP;
        if (*st == XDG_TOPLEVEL_STATE_TILED_BOTTOM) s->pending_tiled |= XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    }
}
static void top_close(void *d, struct xdg_toplevel *t) {
    (void)t;
    ui_linux_push((LinuxShell *)d, (HostEvent){ .kind = EV_QUIT, .t_ns = mono_ns() });
}
static void top_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h) { (void)d; (void)t; (void)w; (void)h; }
static void top_can(void *d, struct xdg_toplevel *t, struct wl_array *caps) {
    (void)t;
    LinuxShell *s = d;
    s->cant = 3u;
    const uint32_t *c;
    wl_array_for_each(c, caps) {
        if (*c == XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE) s->cant &= ~1u;
        if (*c == XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE) s->cant &= ~2u;
    }
}
static const struct xdg_toplevel_listener top_l = { .configure = top_configure, .close = top_close, .configure_bounds = top_bounds, .wm_capabilities = top_can };

static void surf_configure(void *d, struct xdg_surface *xs, uint32_t ser) {
    LinuxShell *s = d;
    xdg_surface_ack_configure(xs, ser);
    bool news = s->fullscreen != s->pending_full || s->maximized != s->pending_max;
    s->fullscreen = s->pending_full;
    s->maximized = s->pending_max;
    s->tiled = s->pending_tiled;
    s->configured = true;
    // The size is the app's own to choose: the one it had before it filled the screen.
    if (s->pending_w <= 0 && s->pending_h <= 0 && news && !s->maximized && !s->fullscreen && s->rest_w && s->rest_h) set_size(s, s->rest_w, s->rest_h);
    if (s->pending_w > 0 && s->pending_h > 0) {
        float ui_sc = ui_scale_of(s);
        long rw = lroundf((float)s->pending_w / ui_sc);
        long rh = lroundf((float)s->pending_h / ui_sc);
        uint32_t w_pt = rw < 1L ? 1u : (rw > 16384L ? 16384u : (uint32_t)rw);
        uint32_t h_pt = rh < 1L ? 1u : (rh > 16384L ? 16384u : (uint32_t)rh);
        set_size(s, w_pt, h_pt);
    }
    if (news) {
        desk_tell(s, UI_LINUX_PLACED, s->maximized, 0, 0, NULL, 0);
        ui_linux_request_repaint(s);
    }
}
static const struct xdg_surface_listener surf_l = { .configure = surf_configure };

#if UI_LINUX_HAS_TEXT_INPUT
static void ti_copy_str(char *dst, uint32_t *len_out, const char *src) {
    if (!src) {
        dst[0] = '\0';
        *len_out = 0u;
        return;
    }
    size_t n = ui_utf8_clamp((const uint8_t *)src, strlen(src), UI_IME_BUF_CAP - 1u);
    if (n > 0u) memcpy(dst, src, n);
    dst[n] = '\0';
    *len_out = (uint32_t)n;
}

static void ti_enter(void *d, struct zwp_text_input_v3 *ti, struct wl_surface *surf) {
    (void)d; (void)ti; (void)surf;
}
static void ti_leave(void *d, struct zwp_text_input_v3 *ti, struct wl_surface *surf) {
    (void)ti; (void)surf;
    LinuxShell *s = d;
    s->ti_pending_preedit = false;
    s->ti_preedit_pend_len = 0u;
    s->ti_pending_commit = false;
    s->ti_commit_pend_len = 0u;
    pthread_mutex_lock(&s->mu);
    bool had = s->ime_preedit_len > 0u;
    s->ime_preedit_len = 0u;
    s->ime_preedit[0] = '\0';
    if (had) (void)ui_linux_push_locked(s, (HostEvent){ .kind = UI_EV_PREEDIT, .mods = 0u, .a = 0, .b = 0, .t_ns = mono_ns() });
    pthread_mutex_unlock(&s->mu);
}
static void ti_preedit(void *d, struct zwp_text_input_v3 *ti, const char *text, int32_t cb, int32_t ce) {
    (void)ti;
    LinuxShell *s = d;
    ti_copy_str(s->ti_preedit_pend, &s->ti_preedit_pend_len, text);
    s->ti_preedit_pend_begin = cb < 0 ? 0 : cb;
    s->ti_preedit_pend_end = ce < 0 ? s->ti_preedit_pend_begin : ce;
    s->ti_pending_preedit = true;
}
static void ti_commit(void *d, struct zwp_text_input_v3 *ti, const char *text) {
    (void)ti;
    LinuxShell *s = d;
    ti_copy_str(s->ti_commit_pend, &s->ti_commit_pend_len, text);
    s->ti_pending_commit = true;
}
static void ti_delete_surrounding(void *d, struct zwp_text_input_v3 *ti, uint32_t before, uint32_t after) {
    (void)d; (void)ti; (void)before; (void)after;
}
static void ti_done(void *d, struct zwp_text_input_v3 *ti, uint32_t serial) {
    (void)ti; (void)serial;
    LinuxShell *s = d;
    uint64_t ts = mono_ns();
    pthread_mutex_lock(&s->mu);
    if (s->ti_pending_commit) {
        if (s->ti_commit_pend_len > 0u) {
            ui_linux_ime_queue_commit_locked(s, (const uint8_t *)s->ti_commit_pend, s->ti_commit_pend_len, s->ime_preedit_len > 0u, ts);
        }
        if (!s->ti_pending_preedit && s->ime_preedit_len > 0u) {
            s->ime_preedit_len = 0u;
            s->ime_preedit[0] = '\0';
            (void)ui_linux_push_locked(s, (HostEvent){ .kind = UI_EV_PREEDIT, .mods = 0u, .a = 0, .b = 0, .t_ns = ts });
        }
        s->ti_pending_commit = false;
        s->ti_commit_pend_len = 0u;
    }
    if (s->ti_pending_preedit) {
        uint32_t plen = s->ti_preedit_pend_len;
        if (plen > 0u) memcpy(s->ime_preedit, s->ti_preedit_pend, plen);
        s->ime_preedit[plen] = '\0';
        s->ime_preedit_len = plen;
        size_t raw_cb = s->ti_preedit_pend_begin > 0 ? (size_t)s->ti_preedit_pend_begin : 0u;
        size_t raw_ce = s->ti_preedit_pend_end > 0 ? (size_t)s->ti_preedit_pend_end : 0u;
        int32_t cb = (int32_t)ui_utf8_clamp((const uint8_t *)s->ime_preedit, plen, raw_cb);
        int32_t ce = (int32_t)ui_utf8_clamp((const uint8_t *)s->ime_preedit, plen, raw_ce);
        if (cb > ce) { int32_t tmp = cb; cb = ce; ce = tmp; }
        (void)ui_linux_push_locked(s, (HostEvent){ .kind = UI_EV_PREEDIT, .mods = plen, .a = cb, .b = ce, .t_ns = ts });
        s->ti_pending_preedit = false;
    }
    pthread_mutex_unlock(&s->mu);
}
static const struct zwp_text_input_v3_listener ti_l = {
    .enter = ti_enter,
    .leave = ti_leave,
    .preedit_string = ti_preedit,
    .commit_string = ti_commit,
    .delete_surrounding_text = ti_delete_surrounding,
    .done = ti_done,
};
#endif

static void deco_configure(void *d, struct zxdg_toplevel_decoration_v1 *deco, uint32_t mode) {
    (void)deco;
    LinuxShell *s = d;
    bool own = mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
    if (own == s->own_frame) return;
    s->own_frame = own;
    desk_tell(s, UI_LINUX_PLACED, s->maximized, 0, 0, NULL, 0);
}
static const struct zxdg_toplevel_decoration_v1_listener deco_l = { .configure = deco_configure };

static void reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    LinuxShell *s = d;
    if (strcmp(iface, wl_compositor_interface.name) == 0 && !s->wl_comp) {
        uint32_t bind_ver = ver < 4u ? ver : 4u;
        s->wl_comp = wl_registry_bind(reg, name, &wl_compositor_interface, bind_ver);
        if (s->wl_comp) s->wl_comp_ver = bind_ver;
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0 && !s->xdg_base) {
        s->xdg_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, ver < 5u ? ver : 5u);
        if (s->xdg_base) xdg_wm_base_add_listener(s->xdg_base, &wm_l, s);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0 && !s->deco_mgr) {
        s->deco_mgr = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
#if UI_LINUX_HAS_TEXT_INPUT
    } else if (strcmp(iface, zwp_text_input_manager_v3_interface.name) == 0 && !s->ti_mgr) {
        s->ti_mgr = wl_registry_bind(reg, name, &zwp_text_input_manager_v3_interface, 1);
#endif
    } else if (strcmp(iface, wl_data_device_manager_interface.name) == 0) {
        WlClip *c = s->wl_clip;
        if (c && !c->mgr) {
            c->mgr_ver = ver < 3u ? ver : 3u;
            c->mgr = wl_registry_bind(reg, name, &wl_data_device_manager_interface, c->mgr_ver);
            wl_seat_ready(s);
        }
    } else if (strcmp(iface, wl_shm_interface.name) == 0 && !s->wl_shm) {
        s->wl_shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0 && !s->viewporter) {
        s->viewporter = wl_registry_bind(reg, name, &wp_viewporter_interface, 1);
    } else if (strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0 && !s->frac_mgr) {
        s->frac_mgr = wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (strcmp(iface, wp_cursor_shape_manager_v1_interface.name) == 0 && !s->shape_mgr) {
        s->shape_mgr = wl_registry_bind(reg, name, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (strcmp(iface, xdg_activation_v1_interface.name) == 0 && !s->activation) {
        s->activation = wl_registry_bind(reg, name, &xdg_activation_v1_interface, 1);
    } else if (strcmp(iface, ext_idle_notifier_v1_interface.name) == 0 && !s->idle_mgr) {
        s->idle_mgr = wl_registry_bind(reg, name, &ext_idle_notifier_v1_interface, 1);
        wl_seat_ready(s);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !s->wl_seat) {
        uint32_t bind_ver = ver < 5u ? ver : 5u;
        s->wl_seat = wl_registry_bind(reg, name, &wl_seat_interface, bind_ver);
        if (s->wl_seat) {
            s->wl_seat_ver = bind_ver;
            wl_seat_add_listener(s->wl_seat, &seat_l, s);
            wl_seat_ready(s);
        }
    } else if (strcmp(iface, wl_output_interface.name) == 0 && s->out_n < MAX_OUTPUTS && ver >= 2u) {
        struct wl_output *out = wl_registry_bind(reg, name, &wl_output_interface, 2);
        if (out) {
            uint32_t i = s->out_n++;
            s->out_scale[i] = 1;
            s->wl_out[i] = out;
            wl_output_add_listener(out, &out_l, s);
        }
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_l = { .global = reg_global, .global_remove = reg_remove };

// The name of the program's file, which its .desktop file goes by.
static void app_id_of(char *out, size_t cap) {
    ssize_t n = readlink("/proc/self/exe", out, cap - 1u);
    out[n > 0 ? n : 0] = 0;
    char *slash = strrchr(out, '/');
    if (slash) memmove(out, slash + 1, strlen(slash + 1) + 1u);
}
// Everything an xdg_toplevel forgets when its window is hidden.
UI_LINUX_INTERNAL void wayland_sync_attrs(LinuxShell *s) {
    char id[PATH_MAX];
    app_id_of(id, sizeof id);
    if (!s->xdg_top) return;
    xdg_toplevel_set_title(s->xdg_top, s->title);
    xdg_toplevel_set_app_id(s->xdg_top, id);
    xdg_toplevel_set_min_size(s->xdg_top, (int32_t)lroundf(s->min_w_pt * ui_scale_of(s)), (int32_t)lroundf(s->min_h_pt * ui_scale_of(s)));
    if (s->maximized) xdg_toplevel_set_maximized(s->xdg_top);
    if (s->fullscreen) xdg_toplevel_set_fullscreen(s->xdg_top, NULL);
}
UI_LINUX_INTERNAL void wayland_activate(LinuxShell *s, const char *token) {
    if (!s->activation || !s->wl_surf || !token[0]) return;
    xdg_activation_v1_activate(s->activation, token, s->wl_surf);
    (void)wl_display_flush(s->wl_dpy);
}

typedef struct { char *out; size_t cap; } NewToken;
static void token_done(void *d, struct xdg_activation_token_v1 *t, const char *token) { NewToken *n = d; (void)t; snprintf(n->out, n->cap, "%s", token); }
static const struct xdg_activation_token_v1_listener k_token_listener = { .done = token_done };
UI_LINUX_INTERNAL bool wayland_new_token(LinuxShell *s, char *out, size_t cap) {
    struct xdg_activation_token_v1 *t = s->activation ? xdg_activation_v1_get_activation_token(s->activation) : NULL;
    if (!t) return false;
    NewToken n = { out, cap };
    xdg_activation_token_v1_add_listener(t, &k_token_listener, &n);
    if (s->wl_seat && s->wl_clip && s->wl_clip->serial) xdg_activation_token_v1_set_serial(t, s->wl_clip->serial, s->wl_seat);
    if (s->wl_surf) xdg_activation_token_v1_set_surface(t, s->wl_surf);
    xdg_activation_token_v1_commit(t);
    (void)wl_display_roundtrip(s->wl_dpy);
    xdg_activation_token_v1_destroy(t);
    return out[0] != 0;
}

// The window on the screen. A hidden one has none: compositors differ in what they make of one without a picture.
static void drop_toplevel(LinuxShell *s) {
    if (s->deco) { zxdg_toplevel_decoration_v1_destroy(s->deco); s->deco = NULL; }
    if (s->xdg_top) { xdg_toplevel_destroy(s->xdg_top); s->xdg_top = NULL; }
    if (s->xdg_surf) { xdg_surface_destroy(s->xdg_surf); s->xdg_surf = NULL; }
    s->configured = false;
}
static bool make_toplevel(LinuxShell *s) {
    s->xdg_surf = xdg_wm_base_get_xdg_surface(s->xdg_base, s->wl_surf);
    if (!s->xdg_surf) return false;
    xdg_surface_add_listener(s->xdg_surf, &surf_l, s);
    s->xdg_top = xdg_surface_get_toplevel(s->xdg_surf);
    if (!s->xdg_top) return false;
    xdg_toplevel_add_listener(s->xdg_top, &top_l, s);
    wayland_sync_attrs(s);
    if (s->deco_mgr) {
        s->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(s->deco_mgr, s->xdg_top);
        if (s->deco) {
            zxdg_toplevel_decoration_v1_add_listener(s->deco, &deco_l, s);
            uint32_t mode = s->is_panel
                ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
                : ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
            zxdg_toplevel_decoration_v1_set_mode(s->deco, mode);
        }
    }
    return true;
}

UI_LINUX_INTERNAL void teardown_wayland(LinuxShell *s) {
    wl_clip_free(s);
    if (s->idle_note) { ext_idle_notification_v1_destroy(s->idle_note); s->idle_note = NULL; }
    if (s->idle_mgr) { ext_idle_notifier_v1_destroy(s->idle_mgr); s->idle_mgr = NULL; }
    if (s->frac) { wp_fractional_scale_v1_destroy(s->frac); s->frac = NULL; }
    if (s->frac_mgr) { wp_fractional_scale_manager_v1_destroy(s->frac_mgr); s->frac_mgr = NULL; }
    if (s->viewport) { wp_viewport_destroy(s->viewport); s->viewport = NULL; }
    if (s->viewporter) { wp_viewporter_destroy(s->viewporter); s->viewporter = NULL; }
    if (s->activation) { xdg_activation_v1_destroy(s->activation); s->activation = NULL; }
    if (s->cur_surf) { wl_surface_destroy(s->cur_surf); s->cur_surf = NULL; }
    if (s->cur_theme) { wl_cursor_theme_destroy(s->cur_theme); s->cur_theme = NULL; }
    if (s->wl_shm) { wl_shm_destroy(s->wl_shm); s->wl_shm = NULL; }
#if UI_LINUX_HAS_TEXT_INPUT
    if (s->ti) { zwp_text_input_v3_destroy(s->ti); s->ti = NULL; }
    if (s->ti_mgr) { zwp_text_input_manager_v3_destroy(s->ti_mgr); s->ti_mgr = NULL; }
#endif
    drop_toplevel(s);
    wayland_drop_frame(s);
    if (s->wl_surf) { wl_surface_destroy(s->wl_surf); s->wl_surf = NULL; }
    release_wl_keyboard(s);
    release_wl_pointer(s);
    if (s->shape_mgr) { wp_cursor_shape_manager_v1_destroy(s->shape_mgr); s->shape_mgr = NULL; }
    if (s->wl_seat) {
        if (s->wl_seat_ver >= 5u) wl_seat_release(s->wl_seat);
        else wl_seat_destroy(s->wl_seat);
        s->wl_seat = NULL;
    }
    s->wl_seat_ver = 0u;
    for (uint32_t i = 0; i < s->out_n; i++) {
        if (s->wl_out[i]) wl_output_destroy(s->wl_out[i]);
        s->wl_out[i] = NULL;
        s->out_x[i] = 0;
        s->out_y[i] = 0;
        s->out_w_px[i] = 0;
        s->out_h_px[i] = 0;
        s->out_scale[i] = 0;
    }
    s->out_n = 0;
    s->active_out = 0;
    s->has_active_out = false;
    if (s->deco_mgr) { zxdg_decoration_manager_v1_destroy(s->deco_mgr); s->deco_mgr = NULL; }
    if (s->xdg_base) { xdg_wm_base_destroy(s->xdg_base); s->xdg_base = NULL; }
    if (s->wl_comp) { wl_compositor_destroy(s->wl_comp); s->wl_comp = NULL; }
    s->wl_comp_ver = 0u;
    s->wl_buffer_scale = 0;
    if (s->wl_reg) { wl_registry_destroy(s->wl_reg); s->wl_reg = NULL; }
    if (s->wl_dpy) { wl_display_disconnect(s->wl_dpy); s->wl_dpy = NULL; }
    if (s->xkb_st) { xkb_state_unref(s->xkb_st); s->xkb_st = NULL; }
    if (s->xkb_map) { xkb_keymap_unref(s->xkb_map); s->xkb_map = NULL; }
    s->configured = false;
    s->rep_active = false;
}

UI_LINUX_INTERNAL bool open_wayland(LinuxShell *s) {
    uint32_t init_w = s->w_pt, init_h = s->h_pt;
    int32_t init_rate = s->rep_rate, init_delay = s->rep_delay_ms;
    s->wl_dpy = wl_display_connect(NULL);
    if (!s->wl_dpy) return false;
    s->wl_clip = calloc(1, sizeof(WlClip));
    if (s->wl_clip) s->wl_clip->shell = s;
    s->wl_reg = wl_display_get_registry(s->wl_dpy);
    if (!s->wl_reg) goto fail;
    wl_registry_add_listener(s->wl_reg, &reg_l, s);
    if (wl_display_roundtrip(s->wl_dpy) < 0 || wl_display_roundtrip(s->wl_dpy) < 0) goto fail;
    if (!s->wl_comp || !s->xdg_base) goto fail;
    int32_t sc = 1;
    if (s->wl_comp_ver >= 3u) {
        for (uint32_t i = 0; i < s->out_n; i++) if (s->out_scale[i] > sc) sc = s->out_scale[i];
        if (sc > 4) sc = 4;
    }
    s->scale = (float)sc;
    s->wl_buffer_scale = 1;

    s->wl_surf = wl_compositor_create_surface(s->wl_comp);
    if (!s->wl_surf) goto fail;
    wl_surface_add_listener(s->wl_surf, &wl_surf_l, s);
    if (s->wl_comp_ver >= 3u) {
        wl_surface_set_buffer_scale(s->wl_surf, sc);
        s->wl_buffer_scale = sc;
    }
    s->own_frame = !s->is_panel; // until the compositor says that it draws the frame
    if (!make_toplevel(s)) goto fail;
    if (s->viewporter && s->frac_mgr) {
        s->viewport = wp_viewporter_get_viewport(s->viewporter, s->wl_surf);
        s->frac = wp_fractional_scale_manager_v1_get_fractional_scale(s->frac_mgr, s->wl_surf);
        wp_fractional_scale_v1_add_listener(s->frac, &frac_l, s);
        wl_surface_set_buffer_scale(s->wl_surf, 1);
        s->wl_buffer_scale = 1;
    }
#if UI_LINUX_HAS_TEXT_INPUT
    if (!s->no_key && s->ti_mgr && s->wl_seat) {
        s->ti = zwp_text_input_manager_v3_get_text_input(s->ti_mgr, s->wl_seat);
        if (s->ti) zwp_text_input_v3_add_listener(s->ti, &ti_l, s);
    }
#endif
    if (s->ignores_mouse) {
        struct wl_region *empty = wl_compositor_create_region(s->wl_comp);
        if (empty) {
            wl_surface_set_input_region(s->wl_surf, empty);
            wl_region_destroy(empty);
        }
    }
    wl_surface_commit(s->wl_surf);
    for (int i = 0; i < 50 && !s->configured; i++) {
        if (wl_display_roundtrip(s->wl_dpy) < 0) goto fail;
    }
    if (!s->configured) goto fail;
    float es = effective_scale(s);
    uint32_t gw = s->w_pt, gh = s->h_pt;
    ui_linux_wayland_gpu_dims(s, es, &gw, &gh, &es);
    UiSurface sd = { .kind = UI_SURFACE_WAYLAND, .display = s->wl_dpy, .wl_surface = s->wl_surf };
    s->gpu = ui_gpu_create(&sd, gw, gh, es);
    if (!s->gpu) goto fail;
    s->kind = UI_SURFACE_WAYLAND;
    return true;
fail:
    teardown_wayland(s);
    s->w_pt = init_w;
    s->h_pt = init_h;
    s->fullscreen = false;
    s->focused = false;
    s->pending_w = 0;
    s->pending_h = 0;
    s->pending_full = false;
    s->rep_rate = init_rate;
    s->rep_delay_ms = init_delay;
    pthread_mutex_lock(&s->mu);
    s->head = 0u;
    s->tail = 0u;
    pthread_mutex_unlock(&s->mu);
    return false;
}

// Waits for compositor input; false when the connection is gone and will never answer again.
UI_LINUX_INTERNAL bool wayland_wait(LinuxShell *s, int timeout) {
    // Read through prepare_read so no other reader of this display can lose an event.
    int spins = 0;
    while (wl_display_prepare_read(s->wl_dpy) != 0) {
        if (wl_display_dispatch_pending(s->wl_dpy) < 0) return false;
        if (++spins > 32) return true;
    }
    short wl_events = POLLIN;
    if (wl_display_flush(s->wl_dpy) < 0) {
        if (errno != EAGAIN) {
            wl_display_cancel_read(s->wl_dpy);
            return false;
        }
        wl_events |= POLLOUT;
    }
    struct pollfd pfds[2] = {
        { .fd = wl_display_get_fd(s->wl_dpy), .events = wl_events },
        { .fd = s->wake_fds[0], .events = POLLIN },
    };
    nfds_t nfds = s->wake_fds[0] >= 0 ? 2u : 1u;
    int n = poll(pfds, nfds, timeout);
    if (n < 0) {
        wl_display_cancel_read(s->wl_dpy);
        return errno == EINTR;
    }
    if (nfds == 2u && (pfds[1].revents & POLLIN)) drain_wake(s);
    if (n > 0 && (pfds[0].revents & POLLIN)) return wl_display_read_events(s->wl_dpy) >= 0;
    wl_display_cancel_read(s->wl_dpy);
    // A hung-up display reports readable forever: the caller quits instead of polling it again.
    return n == 0 || !(pfds[0].revents & (POLLHUP | POLLERR | POLLNVAL));
}

UI_LINUX_INTERNAL void wayland_dispatch_pending(LinuxShell *s) {
    if (wl_display_dispatch_pending(s->wl_dpy) < 0 || wl_display_get_error(s->wl_dpy) != 0) shell_die(s);
    else if (wl_display_flush(s->wl_dpy) < 0 && errno != EAGAIN) shell_die(s);
}

static void frame_done(void *d, struct wl_callback *cb, uint32_t t) {
    (void)t;
    LinuxShell *s = d;
    wl_callback_destroy(cb);
    if (s->frame_cb == cb) s->frame_cb = NULL;
    if (!s->frame_skipped) return;
    s->frame_skipped = false;
    // The host counts a skipped frame as shown; only a resize makes it paint again.
    ui_linux_request_repaint(s);
}
static const struct wl_callback_listener frame_l = { .done = frame_done };

// Asks to be told when the compositor has shown the next commit.
UI_LINUX_INTERNAL void wayland_request_frame(LinuxShell *s) {
    s->frame_cb = wl_surface_frame(s->wl_surf);
    if (s->frame_cb) wl_callback_add_listener(s->frame_cb, &frame_l, s);
}

UI_LINUX_INTERNAL void wayland_drop_frame(LinuxShell *s) {
    if (s->frame_cb) wl_callback_destroy(s->frame_cb);
    s->frame_cb = NULL;
    s->frame_skipped = false;
}

// True once the compositor has shown the last frame. A visible window waits here for its next
// refresh. A hidden one is never shown, and acquiring a buffer for it would block without
// answering pings, so its frames are skipped until frame_done.
UI_LINUX_INTERNAL bool wayland_frame_ready(LinuxShell *s) {
    if (atomic_load_explicit(&s->dead, memory_order_acquire) || ui_shell_core_is_closing(&s->core)) return false;
    uint64_t deadline = mono_ns() + WL_FRAME_WAIT_NS;
    while (s->frame_cb && !s->frame_skipped) {
        uint64_t now = mono_ns();
        if (now >= deadline) {
            s->frame_skipped = true;
        } else if (!wayland_wait(s, (int)((deadline - now) / 1000000uLL) + 1)) {
            shell_die(s);
            return false;
        } else if (atomic_load_explicit(&s->dead, memory_order_acquire) || ui_shell_core_is_closing(&s->core)) {
            return false;
        } else {
            wayland_dispatch_pending(s);
            if (atomic_load_explicit(&s->dead, memory_order_acquire) || ui_shell_core_is_closing(&s->core)) return false;
        }
    }
    return !s->frame_cb && !atomic_load_explicit(&s->dead, memory_order_acquire) && !ui_shell_core_is_closing(&s->core);
}

UI_LINUX_INTERNAL uint64_t wayland_set_visible(LinuxShell *s) {
    if (!ui_shell_core_is_visible(&s->core)) {
        wayland_drop_frame(s);
        wl_surface_attach(s->wl_surf, NULL, 0, 0);
        wl_surface_commit(s->wl_surf);
        drop_toplevel(s);
        if (wl_display_flush(s->wl_dpy) < 0 && errno != EAGAIN) { shell_die(s); return 0; }
    } else if (!s->configured) {
        if (!make_toplevel(s)) { shell_die(s); return 0; }
        wl_surface_commit(s->wl_surf);
        for (int i = 0; i < 50 && !s->configured; i++) {
            if (wl_display_roundtrip(s->wl_dpy) < 0) { ui_shell_core_set_visible(&s->core, false); shell_die(s); return 0; }
        }
        if (!s->configured) { ui_shell_core_set_visible(&s->core, false); return 0; }
    }
    return 1;
}

UI_LINUX_INTERNAL void wayland_set_title(LinuxShell *s) {
    if (!s || !s->xdg_top) return;
    xdg_toplevel_set_title(s->xdg_top, s->title);
    if (s->wl_dpy && wl_display_flush(s->wl_dpy) < 0 && errno != EAGAIN) shell_die(s);
}

UI_LINUX_INTERNAL uint64_t wayland_toggle_fullscreen(LinuxShell *s) {
    if (!s->xdg_top) return 0;
    if (s->fullscreen) xdg_toplevel_unset_fullscreen(s->xdg_top);
    else xdg_toplevel_set_fullscreen(s->xdg_top, NULL);
    wl_display_flush(s->wl_dpy);
    return 1;
}

UI_LINUX_INTERNAL uint64_t fill_wayland_display(const LinuxShell *s, UiDisplayMetrics *out) {
    if (s->out_n == 0) return 0u;
    uint32_t idx = (s->has_active_out && s->active_out < s->out_n) ? s->active_out : 0u;
    if (s->out_w_px[idx] <= 0 || s->out_h_px[idx] <= 0) {
        bool found = false;
        for (uint32_t i = 0; i < s->out_n; i++) {
            if (s->out_w_px[i] > 0 && s->out_h_px[i] > 0) { idx = i; found = true; break; }
        }
        if (!found) return 0u;
    }
    float sc = s->out_scale[idx] > 0 ? (float)s->out_scale[idx] : 1.0f;
    float w_pt = (float)s->out_w_px[idx] / sc;
    float h_pt = (float)s->out_h_px[idx] / sc;
    memset(out, 0, sizeof(*out));
    blood_f32x4 fr = { (float)s->out_x[idx], (float)s->out_y[idx], w_pt, h_pt };
    out->frame = fr;
    out->visible = fr;
    out->safe_insets = (blood_f32x4){ 0.0f, 0.0f, 0.0f, 0.0f };
    out->scale = sc;
    out->flags = UI_DISPLAY_TOP_LEFT_ORIGIN | (idx == 0u ? UI_DISPLAY_IS_PRIMARY : 0u);
    return 1u;
}

#if UI_LINUX_HAS_TEXT_INPUT
UI_LINUX_INTERNAL uint64_t wayland_sync_ime_cursor(LinuxShell *s, UiImeCursor next) {
    if (!s->ti) return 0u;
    if (next.active != 0u) {
        float ui_sc = ui_scale_of(s);
        zwp_text_input_v3_enable(s->ti);
        float cx = isfinite(next.x) ? fminf(fmaxf(next.x * ui_sc, -1000000.0f), 1000000.0f) : 0.0f;
        float cy = isfinite(next.y) ? fminf(fmaxf(next.y * ui_sc, -1000000.0f), 1000000.0f) : 0.0f;
        float cw_in = (isfinite(next.w) && next.w > 0.0f) ? next.w : 1.0f;
        float ch_in = (isfinite(next.h) && next.h > 0.0f) ? next.h : 16.0f;
        float cw = fminf(fmaxf(cw_in * ui_sc, 1.0f), 1000000.0f);
        float ch = fminf(fmaxf(ch_in * ui_sc, 1.0f), 1000000.0f);
        zwp_text_input_v3_set_cursor_rectangle(
            s->ti,
            (int32_t)lroundf(cx), (int32_t)lroundf(cy), (int32_t)lroundf(cw), (int32_t)lroundf(ch)
        );
    } else {
        zwp_text_input_v3_disable(s->ti);
    }
    zwp_text_input_v3_commit(s->ti);
    if (s->wl_dpy) wl_display_flush(s->wl_dpy);
    return 1u;
}
#endif

#else
typedef int ui_linux_wayland_stub_t;
#endif
