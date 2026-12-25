// The Android layer under the shared WindowHost ABI (../ui_host_abi.h), written for the app: a window is the activity's surface,
// drawn by OpenGL ES 3.0 (gles_android.c), its text is the system's (text_android.c), its events come from Java (shell_android.c).
// The app's own native layer calls the ui_android_* functions.
#pragma once
#include <android/native_window.h>
#include <jni.h>
#include "../ui_host_abi.h"

#define UI_FACE_MONO  4u
#define UI_FACE_USER  16u
#define UI_FACE_SLOTS 256u
#define UI_ATLAS_DIM  2048u
#define UI_NO_CLIP    0xFFFFFFFFu
#define UI_FLAG_OVERLAY 4u
#define UI_RUN_OVERLAY  0x80u
#ifndef UI_RUN_ON_LIGHT
#define UI_RUN_ON_LIGHT 0x10u
#define UI_RUN_ON_DARK  0x20u
#endif

// The program's Java side: this thread's environment, and the class whose static methods are called from here.
JNIEnv *ui_android_env(void);
extern jclass ui_android_text; // Text.java

// Any thread.
void ui_android_event(uint32_t kind, uint32_t mods, float x, float y); // in pixels
void ui_android_key(uint32_t kind, uint32_t mods, int32_t a, int32_t b);
void ui_android_wake(void);
void ui_android_size(int width, int height, float scale); // until there is a surface
void ui_android_surface(ANativeWindow *w, int width, int height, float scale); // NULL: it is gone; comes back once nothing draws to it
bool ui_android_visible(void);
float ui_android_scale(void);
float ui_android_caret(void); // the middle of the caret, in pixels from the top; -1: there has been none
extern void (*ui_android_drawn)(void); // the first frame on a new surface is there
extern void (*ui_android_copy)(const uint8_t *s, size_t n);
extern uint8_t *(*ui_android_paste)(size_t *n); // free() it

// Text (text_android.c): an R8 atlas in four quarter-pixel bins.
typedef struct UiText UiText;
UiText        *ui_text_create(float scale);
void           ui_text_set_scale(UiText *t, float scale);
bool           ui_text_full(const UiText *t);
void           ui_text_begin_frame(UiText *t);
bool           ui_text_register_face(UiText *t, uint32_t face, const uint8_t *spec, uint64_t spec_len, uint32_t weight);
void           ui_text_run(UiText *t, const TextRun *tr, const uint8_t *text, uint64_t text_len, GlyphInst *out, uint32_t *n, uint32_t cap,
                           ClipRect *clips, uint32_t *clip_n, uint32_t clip_cap, uint32_t own);
bool           ui_text_take_dirty(UiText *t, uint32_t *y0, uint32_t *y1);
void           ui_text_mark_dirty(UiText *t, uint32_t y0, uint32_t y1);
const uint8_t *ui_text_atlas(const UiText *t);
float          ui_text_measure(UiText *t, const uint8_t *text, uint64_t text_len, float size_pt, uint32_t face);
uint64_t       ui_text_field_offsets(UiText *t, const uint8_t *text, uint64_t len, float size_pt, uint32_t face, const uint64_t *bytes, uint64_t count, float *out);
bool           ui_text_font_metrics(UiText *t, float size_pt, uint32_t face, float out[4]);

// Drawing (gles_android.c), on the program's own thread.
bool     ui_gl_open(void);
bool     ui_gl_window(ANativeWindow *w); // NULL: none
bool     ui_gl_render(UiText *t, uint32_t w, uint32_t h, float scale, const QuadInst *quads, uint32_t quad_n, const ImageInst *images, uint32_t image_n,
                      const TextRun *runs, uint32_t run_n, const uint8_t *text, uint64_t text_len, const ClipRect *clips, uint32_t clip_n);
uint32_t ui_gl_image(uint32_t image, const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h);
void     ui_gl_release(uint32_t image);
