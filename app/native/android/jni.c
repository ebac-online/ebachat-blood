// The door between Java and C: the threads' environments, what C asks Java (`ask`), what Java tells, the program's own thread.
#include "eb.h"
#include <android/asset_manager_jni.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include "../../../vendor/ui/android/ui_android.h"

static JavaVM *g_vm; static pthread_key_t g_key;
jclass j_host, j_net, j_pics; static jmethodID g_ask; static jclass g_bytes;
AAssetManager *g_assets; atomic_bool g_front;

static void leave(void *e) { (void)e; (*g_vm)->DetachCurrentThread(g_vm); }
JNIEnv *ui_android_env(void) {
    JNIEnv *e = NULL;
    if ((*g_vm)->GetEnv(g_vm, (void **)&e, JNI_VERSION_1_6) == JNI_OK) return e;
    if ((*g_vm)->AttachCurrentThreadAsDaemon(g_vm, &e, NULL)) abort();
    pthread_setspecific(g_key, e); // let go when the thread ends
    return e;
}
bool j_threw(JNIEnv *e) {
    if (!(*e)->ExceptionCheck(e)) return false;
    (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e);
    return true;
}
static jclass keep(JNIEnv *e, const char *name) { jclass l = (*e)->FindClass(e, name), g = l ? (*e)->NewGlobalRef(e, l) : NULL; if (!g) abort(); (*e)->DeleteLocalRef(e, l); return g; }
JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *r) {
    (void)r; JNIEnv *e = NULL; g_vm = vm;
    if ((*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6) != JNI_OK) return -1;
    pthread_key_create(&g_key, leave);
#define OURS(n) keep(e, "app/ebac/ebachat/blood/" n)
    j_host = OURS("Host"); j_net = OURS("Net"); j_pics = OURS("Pics"); ui_android_text = OURS("Text"); g_bytes = keep(e, "[B");
    g_ask = (*e)->GetStaticMethodID(e, j_host, "ask", "(IJJ[B[B[B[[B)J");
    return g_ask ? JNI_VERSION_1_6 : -1;
}
jbyteArray j_bytes(JNIEnv *e, const void *p, size_t n) {
    jbyteArray a = n <= INT32_MAX ? (*e)->NewByteArray(e, (jsize)n) : NULL;
    if (a && n) (*e)->SetByteArrayRegion(e, a, 0, (jsize)n, p);
    return a;
}
bool j_take(JNIEnv *e, jbyteArray a, Buf *out) {
    if (!a) return false;
    jsize n = (*e)->GetArrayLength(e, a); size_t at = out->len; jbyte *p = (*e)->GetPrimitiveArrayCritical(e, a, NULL);
    bool ok = p && buf_add(out, p, (size_t)n);
    if (p) (*e)->ReleasePrimitiveArrayCritical(e, a, p, JNI_ABORT);
    return ok && out->len == at + (size_t)n;
}
int64_t ask(int what, int64_t a, int64_t b, Part x, Part y, Part z, Buf *out) {
    JNIEnv *e = ui_android_env();
    if ((*e)->PushLocalFrame(e, 16)) { j_threw(e); return 0; }
    jobjectArray back = (*e)->NewObjectArray(e, 1, g_bytes, NULL);
    jlong r = (*e)->CallStaticLongMethod(e, j_host, g_ask, (jint)what, (jlong)a, (jlong)b, x.p ? j_bytes(e, x.p, x.n) : NULL, y.p ? j_bytes(e, y.p, y.n) : NULL, z.p ? j_bytes(e, z.p, z.n) : NULL, back);
    if (j_threw(e)) r = 0; else if (out) j_take(e, (*e)->GetObjectArrayElement(e, back, 0), out);
    (*e)->PopLocalFrame(e, NULL);
    return r;
}

#define FN(name) JNICALL Java_app_ebac_ebachat_blood_##name
JNIEXPORT void FN(Host_event)(JNIEnv *e, jclass k, jlong kind, jlong id, jlong a, jlong b, jlong c, jbyteArray data) {
    (void)k; Buf d = { 0 };
    if (data) j_take(e, data, &d);
    eb_push(kind, id, a, b, c, d.p, d.len);
}
JNIEXPORT void FN(Host_front)(JNIEnv *e, jclass k, jboolean on) { (void)e; (void)k; if (atomic_exchange(&g_front, on) != (bool)on) eb_push(EB_ACTIVE, 0, on, 0, 0, NULL, 0); }
JNIEXPORT void FN(Screen_surface)(JNIEnv *e, jclass k, jobject s, jint w, jint h, jfloat scale) {
    (void)k; bool other = s && ui_android_scale() != scale;
    ui_android_surface(s ? ANativeWindow_fromSurface(e, s) : NULL, w, h, scale);
    if (other) eb_push(EB_PLACED, 0, 0, 0, 0, NULL, 0); // another screen, or the size of things was set anew
}
JNIEXPORT void FN(Screen_touch)(JNIEnv *e, jclass k, jint kind, jint mods, jfloat x, jfloat y) { (void)e; (void)k; ui_android_event((uint32_t)kind, (uint32_t)mods, x, y); }
JNIEXPORT jfloat FN(Screen_caret)(JNIEnv *e, jclass k) { (void)e; (void)k; return ui_android_caret(); }
JNIEXPORT void FN(Screen_key)(JNIEnv *e, jclass k, jint kind, jint mods, jint a, jint b) { (void)e; (void)k; ui_android_key((uint32_t)kind, (uint32_t)mods, a, b); }

int main(int argc, char **argv); // Blood's
static void *program(void *a) {
    (void)a;
    static char name[] = "ebachat"; char *argv[] = { name, NULL };
    int r = main(1, argv);
    __android_log_print(ANDROID_LOG_INFO, "EBAChat", "the program ended: %d", r);
    if (!ask(ASK_QUIT, 0, 0, NONE, NONE, NONE, NULL)) _exit(r); // the screen's end is the process' own (Main.onDestroy)
    return NULL;
}
JNIEXPORT void FN(Main_start)(JNIEnv *e, jclass k, jobject assets, jstring home, jstring cache, jstring lang, jint w, jint h, jfloat scale) {
    (void)k;
    ui_android_size(w, h, scale); // a guess for as long as there is no screen
    static const char *const names[] = { "HOME", "XDG_CACHE_HOME", "LANG" }; jstring v[] = { home, cache, lang };
    for (int i = 0; i < 3; i++) { const char *s = (*e)->GetStringUTFChars(e, v[i], NULL); setenv(names[i], s ? s : "", 1); if (s) (*e)->ReleaseStringUTFChars(e, v[i], s); }
    g_assets = AAssetManager_fromJava(e, (*e)->NewGlobalRef(e, assets));
    pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 16u << 20); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &at, program, NULL)) abort();
}
