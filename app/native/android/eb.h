// Shared by the Android layer's files. Java's side is java/app/ebac/ebachat/blood; Host.java answers what C asks, by the numbers here.
#pragma once
#include <jni.h>
#include "unix.h"

JNIEnv *ui_android_env(void); // this thread's, which stays with Java until it ends
extern jclass j_host, j_net, j_pics;
bool j_threw(JNIEnv *e); // says it in the log and forgets it; what came back with it is no answer

enum { ASK_OPEN = 1, ASK_ZONE, ASK_ZONE_NAME, ASK_COPY, ASK_PASTE, ASK_PASTE_HTML, ASK_PASTE_FILES, ASK_COPY_PICTURE, ASK_NOTIFY, ASK_NOTIFY_CLEAR, ASK_SILENCED, ASK_PICK, ASK_SAVED,
       ASK_ANIMATIONS, ASK_OS, ASK_FIELD, ASK_BARS, ASK_PLAY, ASK_ONLINE, ASK_LEAVE, ASK_QUIT, ASK_DRAWN, ASK_SHA1, ASK_INSTALL, ASK_INSTALLED };
typedef struct { const void *p; size_t n; } Part;
#define NONE ((Part){ 0 })
int64_t ask(int what, int64_t a, int64_t b, Part x, Part y, Part z, Buf *out); // out: the bytes that came back, NULL when nobody wants them
jbyteArray j_bytes(JNIEnv *e, const void *p, size_t n);
bool j_take(JNIEnv *e, jbyteArray a, Buf *out); // onto its end; false when there is none

#define PHONE_FILES 3 // a result's id, with app/native.blood and Host.java
#define EB_PHONE 22
#define EB_W_SCALE 15
#define EB_W_PHONE 17
