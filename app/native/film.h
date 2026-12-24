// Videos and sound out of files, the same on every system: FFmpeg behind a few calls. film.c is built together with the parts
// of FFmpeg it needs by tools/libs.sh: film.lib for Windows, assets/linux/libfilm.so for Linux.
#pragma once
#include <stdint.h>
#ifndef FILM_API
#define FILM_API
#endif
#ifdef __cplusplus
extern "C" {
#endif

// Where the bytes come from. read: how many it gave, 0 at the end, below 0 when it can't.
typedef struct { void *ctx; int64_t size; int (*read)(void *ctx, int64_t at, uint8_t *to, int n); } FilmFile;
typedef struct Film Film;
#define FILM_HZ 48000 // sound comes in pairs of 16-bit samples at this rate

FILM_API Film *film_open(const FilmFile *f); // NULL: nothing in it can be played
FILM_API void film_close(Film *f);
FILM_API void film_about(Film *f, int *w, int *h, int *sound, double *secs); // as it is shown, turned upright; w 0: no picture; secs 0: not known
FILM_API int film_next(Film *f, double *at); // 1 a picture, 2 sound, both good until the next call; 0 the end, -1 it can't go on
// The picture cut to fill w×h, 4 bytes a pixel: red, green, blue, 255, or blue first.
FILM_API int film_draw(Film *f, uint8_t *to, int w, int h, int blue_first);
FILM_API int film_sound(Film *f, const int16_t **p); // how many pairs
FILM_API int film_seek(Film *f, double secs); // to the key picture at or before it
// One picture that says what is in the video, like film_draw; NULL when there is none. free() with film_free.
FILM_API uint8_t *film_poster(const FilmFile *f, int w, int h, int blue_first, double *secs);
FILM_API void film_free(void *p);

#ifdef __cplusplus
}
#endif
