// Shared by the Linux layer's files.
#pragma once
#include "unix.h"

uint8_t *icon_argb(const Buf *png, int side, bool dot); // side × side, as a tray's icon goes over D-Bus

typedef struct { void *h; bool pulse; int hz, channels; } SoundOut; // pairs of 16-bit samples go in
bool sound_open(SoundOut *o, int hz, int channels, double ahead);
bool sound_write(SoundOut *o, const int16_t *p, size_t n, double *left);
void sound_rest(SoundOut *o);
void sound_close(SoundOut *o);

const char *app_id(void);         // this program's file name: what its window, .desktop file and icon go by
void *own_lib(const char *name);          // a library of ours, for good; NULL: it can't be loaded
void desk_init(void);
void desk_window(uint64_t host); // its icon
void desk_flash(bool on);
int64_t desk_idle_ms(void); // -1: nobody tells

// The window toolkit's side (vendor/ui/linux/ui_linux.h).
typedef void (*UiLinuxNews)(int32_t what, int64_t a, int64_t b, int64_t c, const uint8_t *data, size_t n);
typedef struct { const char *mime; const uint8_t *p; size_t n; } UiLinuxClip;
extern void ui_linux_on_news(UiLinuxNews fn);
extern void ui_linux_wake(uint64_t host);
extern void ui_linux_token(const char *token);
extern bool ui_linux_new_token(uint64_t host, char *out, size_t cap);
extern int64_t ui_linux_win(uint64_t host, int32_t cmd, int64_t a);
extern bool ui_linux_place(uint64_t host, float out[5]);
extern bool ui_linux_put(uint64_t host, float x, float y, float w, float h, bool maximized);
extern void ui_linux_clip_set(uint64_t host, const UiLinuxClip *items, size_t count);
extern uint8_t *ui_linux_clip_get(uint64_t host, const char *const *mimes, size_t *n);
extern uint32_t ui_linux_key_of(uint64_t host, uint32_t ch, bool *shift);
extern int64_t ui_linux_idle_ms(uint64_t host);
extern int64_t ui_linux_quiet_ms(uint64_t host);
extern void ui_linux_icon(uint64_t host, const uint8_t *argb, int side);
