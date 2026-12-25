// Shared by the Windows layer's files; eb.native (app/native.blood) mirrors the constants.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { EB_HTTP = 1, EB_PROGRESS, EB_WS_OPEN, EB_WS_TEXT, EB_WS_CLOSED, EB_PIC, EB_PIC_FAILED, EB_SVG,
       EB_DROP, EB_ACTIVE, EB_PLACED, EB_CLOCK, EB_TRAY, EB_TOAST, EB_WEB, EB_PDF, EB_FRAME, EB_FILES, EB_CACHE, EB_FILM, EB_SPELL, EB_UPDATE = 23, EB_TOOLS };
enum { EB_W_MINIMIZE = 1, EB_W_TOGGLE_MAX, EB_W_CLOSE, EB_W_DRAG, EB_W_SHOW, EB_W_IS_MAX, EB_W_IS_FRONT, EB_W_IS_VISIBLE, EB_W_FLASH, EB_W_DPI, EB_W_HWND, EB_W_HOVERED, EB_W_IS_FULL, EB_W_MENU = 16 };

wchar_t *eb_wide(const uint8_t *s, size_t n);
char *eb_utf8(const wchar_t *s, int n, size_t *len);
void eb_push(int64_t kind, int64_t id, int64_t a, int64_t b, int64_t c, uint8_t *data, size_t len);
void eb_push_text(int64_t kind, int64_t id, int64_t a, const char *text);
bool eb_run(int pool, void (*run)(void *), void *arg);
#define EB_TELL 0x45424143 // WM_COPYDATA between the app's own processes
int32_t eb_is_main_copy(void);
int32_t eb_dark_system(void);
int64_t eb_file_age(const wchar_t *path, bool touch); // hours; touch: marks it as used now
int32_t eb_speaks(void);   // this copy may make sounds, toasts and an icon by the clock
void eb_badge_again(void);
bool eb_svg_draw(const uint8_t *svg, size_t n, uint32_t w, uint32_t h, uint8_t *out);
bool eb_svg_size(const uint8_t *svg, size_t n, float *w, float *h);
void eb_cancel(int64_t id);
int eb_part(int64_t id, const wchar_t *url, const wchar_t *headers, uint64_t from, uint64_t n, int32_t timeout_ms, uint8_t **out, size_t *len, uint64_t *total);
void eb_pic_made(int64_t id, const wchar_t *cache, uint8_t *p, size_t n);
#ifdef __cplusplus
}
#endif
