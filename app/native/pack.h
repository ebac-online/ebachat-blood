// The files inside the program (pack.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool pack_there(void);
// The size of the file (its bytes too, when they fit in out); -1 when there is none.
int64_t pack_get(const char *name, size_t n, uint8_t *out, size_t cap);
// The fonts for the window toolkit ("assets/fonts/…"), unpacked once and kept: they are read as long as the program runs. NULL
// when nothing is packed. From the window's thread.
const uint8_t *pack_font(const char *name, size_t *n);
extern const uint8_t *(*ebac_ui_file)(const char *name, size_t *n); // vendor/ui, text_win.c and text_linux.c
#ifdef __cplusplus
}
#endif
