// Shared by the files of the Linux and the Mac layer: what ../unix has for both, and what each of them does its own way.
// The results' kinds and the window commands are those of ../ebwin.h, which app/native.blood mirrors.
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
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include "ebwin.h"

#define EB_CANCELLED 12017 // how net.blood knows a request that was given up
#define MAX_BODY ((size_t)128 << 20)

typedef struct { uint8_t *p; size_t len, cap; } Buf;
bool buf_add(Buf *b, const void *p, size_t n);
char *dup8(const uint8_t *s, size_t n);
int64_t mono_ms(void);
int32_t eb_utc_offset(int64_t ms);
int64_t give(const char *s, uint8_t *out, size_t n); // s into out, its length; 0 when it doesn't fit
uint64_t eb_host(void);
void host_set(uint64_t host); // the window whose thread the results wake

bool file_get(const char *path, Buf *b);
bool file_put(const char *path, const uint8_t *p, size_t n); // whole or not at all, its folder made
void make_parent(const char *path);
int64_t file_age(const char *path, bool touch); // hours; touch: marks it as used now
bool asset_get(const char *name, Buf *b); // a file of the app's own, with a 0 after it; free(b->p)

typedef struct { int status, err; Buf headers, body; } Resp;
void resp_free(Resp *r);
typedef struct Req Req;
Req *req_new(int64_t id, const char *method, const uint8_t *url, size_t un, const uint8_t *headers, size_t hn, int32_t timeout_ms);
void req_outside(Req *r);
void req_free(Req *r);
int64_t req_id(const Req *r);
char *req_url(Req *r); // may be changed in place, to a shorter one
void http_run(Req *r, Resp *out);
// A file read ahead (ahead.c). read: waits until something is there from `at` on, then how many bytes of it, 0 past the end,
// -1 when the server is gone or it was closed. Opened with one hold on it; whoever reads on another thread takes one more.
typedef struct Ahead Ahead;
Ahead *ahead_open(int64_t id, const char *url, const char *headers); // NULL: no memory
int ahead_read(Ahead *a, int64_t at, uint8_t *to, int n);
int64_t ahead_size(Ahead *a);  // 0 until the first block is here
void ahead_again(Ahead *a);    // the network may be back
void ahead_close(Ahead *a);
void ahead_hold(Ahead *a);
void ahead_drop(Ahead *a);     // NULL is fine
int http_part(int64_t id, const char *url, const char *headers, uint64_t from, uint64_t n, int32_t timeout_ms, uint8_t **out, size_t *len, uint64_t *total);

bool pic_to_png(const uint8_t *p, size_t n, Buf *png);
void pic_made(int64_t id, const char *cache, uint8_t *p, size_t n); // a poster is there, NULL: there will be none; p is taken

#include "../film.h"
typedef struct { typeof(film_open) *open; typeof(film_close) *close; typeof(film_about) *about; typeof(film_next) *next; typeof(film_draw) *draw; typeof(film_sound) *sound; typeof(film_seek) *seek; typeof(film_poster) *poster; typeof(film_free) *free; bool ok; } FilmLib;
extern FilmLib FILM;
bool film_ready(void); // loads it, once

// ---------------------------------------------------------------- the system's part, in ../linux and ../mac

void os_wake(uint64_t host);              // any thread: the window looks at its results
const char *exe_path(void);
const char *run_dir(void);                // the user's own folder for what lives as long as the session
char *copy_words(void);                   // what a second start says to the first ("show:" and what lets it come to the front); free() it
void sha1(const void *p, size_t n, uint8_t out[20]);
bool update_put(const uint8_t *p, size_t n, bool asked); // the new program in place of this one
bool proxy_of(const char *url, char *out, size_t cap); // the system's, where curl doesn't look for itself

typedef struct { double bw, bh; bool cover, jpeg; uint32_t W, H, w, h; } Fit; // the box is the picture's as it lies in the file
bool fit(Fit *f);                         // W×H is known: w×h
#define MAX_SIDE 16384u
#define MAX_PIXELS 120000000ull           // of a picture that has to be unpacked whole before it is made smaller
bool still(const uint8_t *p, size_t n, Fit *f, uint8_t **out); // four bytes left free, then w×h of straight RGBA
bool resize(const uint8_t *src, uint32_t W, uint32_t H, uint8_t *dst, uint32_t w, uint32_t h);
typedef struct Webp Webp;
bool webp_there(void);                    // else still() is asked for them
Webp *webp_open(const uint8_t *p, size_t n, uint32_t *W, uint32_t *H, uint32_t *frames); // p stays where it is
uint32_t webp_delay(Webp *w, uint32_t frame);
bool webp_next(Webp *w, uint8_t **px);    // the whole picture, straight RGBA, there until the next one
void webp_rewind(Webp *w);
void webp_close(Webp *w);
bool png_make(const uint8_t *rgba, uint32_t w, uint32_t h, Buf *png);
bool jpeg_make(uint8_t *rgba, int w, int h, Buf *jpeg); // rgba may be written over

// A PDF; one call at a time, whatever the document.
void *doc_open(const char *path, int *pages); // NULL: it can't be read
bool doc_there(void);                     // false: nothing here reads PDFs, the file is not to blame
bool doc_size(void *doc, int page, float wh[2]);
bool doc_draw(void *doc, int page, int w, int h, uint8_t *rgba); // onto white
void doc_close(void *doc);

// ---------------------------------------------------------------- copies of the program (copies.c)

extern bool g_popout;                     // this one is a window of another copy
void copies_watch(void (*watch)(int fd)); // the sockets to read when something comes: inbox_read
bool inbox_read(int fd, char *b, size_t cap); // one message
void copies_stop(void);
