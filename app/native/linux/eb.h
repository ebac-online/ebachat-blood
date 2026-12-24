// Shared by the Linux layer's files. The results' kinds and the window commands are those of ../ebwin.h, which
// app/native.blood mirrors.
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "ebwin.h"

#define EB_CANCELLED 12017 // how net.blood knows a request that was given up
#define MAX_BODY ((size_t)128 << 20)

typedef struct { uint8_t *p; size_t len, cap; } Buf;
bool buf_add(Buf *b, const void *p, size_t n);
char *dup8(const uint8_t *s, size_t n);
int64_t mono_ms(void);
int64_t give(const char *s, uint8_t *out, size_t n); // s into out, its length; 0 when it doesn't fit

bool file_get(const char *path, Buf *b);
bool file_put(const char *path, const uint8_t *p, size_t n); // whole or not at all, its folder made
void make_parent(const char *path);
int64_t file_age(const char *path, bool touch); // hours; touch: marks it as used now

typedef struct { int status, err; Buf headers, body; } Resp;
void resp_free(Resp *r);
typedef struct Req Req;
Req *req_new(int64_t id, const char *method, const uint8_t *url, size_t un, const uint8_t *headers, size_t hn, int32_t timeout_ms);
void req_outside(Req *r);
void req_free(Req *r);
int64_t req_id(const Req *r);
char *req_url(Req *r); // may be changed in place, to a shorter one
void http_run(Req *r, Resp *out);
int http_part(int64_t id, const char *url, const char *headers, uint64_t from, uint64_t n, int32_t timeout_ms, uint8_t **out, size_t *len, uint64_t *total);

bool pic_to_png(const uint8_t *p, size_t n, Buf *png);
void pic_made(int64_t id, const char *cache, uint8_t *p, size_t n); // a poster is there, NULL: there will be none; p is taken
uint8_t *icon_argb(const Buf *png, int side, bool dot); // side × side, as a tray's icon goes over D-Bus

#include "../film.h"
typedef struct { typeof(film_open) *open; typeof(film_close) *close; typeof(film_about) *about; typeof(film_next) *next; typeof(film_draw) *draw; typeof(film_sound) *sound; typeof(film_seek) *seek; typeof(film_poster) *poster; typeof(film_free) *free; bool ok; } FilmLib;
extern FilmLib FILM;
bool film_ready(void); // loads it, once

typedef struct { void *h; bool pulse; int hz, channels; } SoundOut; // pairs of 16-bit samples go in
bool sound_open(SoundOut *o, int hz, int channels, double ahead);
bool sound_write(SoundOut *o, const int16_t *p, size_t n, double *left);
void sound_rest(SoundOut *o);
void sound_close(SoundOut *o);

const char *app_id(void);         // this program's file name: what its window, .desktop file and icon go by
const char *exe_path(void);
bool asset_get(const char *name, Buf *b); // a file of the app's own, with a 0 after it; free(b->p)
void *own_lib(const char *name);          // a library of ours, for good; NULL: it can't be loaded
uint64_t eb_host(void);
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
