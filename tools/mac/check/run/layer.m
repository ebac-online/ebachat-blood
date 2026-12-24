// The Mac's system layer tried without a window to be seen: net.c, then what only a Mac does. tools/mac/build.sh starts it out of a
// bundle of its own; pictures of what was drawn go to $EB_SHOTS. It asks for no permission and leaves the clipboard and the
// user's words alone.
#import "eb.h"
#import <UserNotifications/UserNotifications.h>
#import <WebKit/WebKit.h>
#define main net_main
#include "../../../linux-check/net.c"
#undef main

bool eb_svg_draw(const uint8_t *, size_t, uint32_t, uint32_t, uint8_t *); bool eb_svg_size(const uint8_t *, size_t, float *, float *);
void eb_pdf_open(int64_t, const uint8_t *, size_t); void eb_pdf_page(int64_t, uint32_t, uint32_t, uint32_t); void eb_pdf_close(int64_t);
int32_t eb_spell_ok(const uint8_t *, size_t); int64_t eb_spell_suggest(const uint8_t *, size_t, uint8_t *, size_t);
void eb_web_window(int64_t, uint64_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t); void eb_web_close(int64_t);
int32_t eb_dark_system(void); int32_t eb_animations(void); int64_t eb_idle_ms(void); int32_t eb_shell_identity(int32_t);
static const char *g_to;
static void png(const char *name, const uint8_t *p, uint32_t w, uint32_t h) { char path[1024]; snprintf(path, sizeof path, "%s/%s.png", g_to, name); eb_png_write(S(path), p, (size_t)w * h * 4, w, h); }
static void turn(double s) { CFRunLoopRunInMode(kCFRunLoopDefaultMode, s, false); }
static void lay(uint8_t *to, uint32_t W, uint32_t x, uint32_t y, const uint8_t *p, uint32_t w, uint32_t h) { // straight colours over white
    for (uint32_t j = 0; j < h; j++) for (uint32_t i = 0; i < w; i++) { const uint8_t *s = p + (j * w + i) * 4; uint8_t *d8 = to + ((size_t)(y + j) * W + x + i) * 4; for (int c = 0; c < 3; c++) d8[c] = (uint8_t)((d8[c] * (255 - s[3]) + s[c] * s[3]) / 255); }
}

static void icons(const char *list) {
    Buf names = { 0 }; enum { ONE = 64, ROW = 24 }; if (!file_get(list, &names)) { ok(false, "the list of icons"); return; }
    NSArray<NSString *> *all = [[[NSString alloc] initWithBytes:names.p length:names.len encoding:NSUTF8StringEncoding] componentsSeparatedByString:@"\n"];
    uint32_t W = ONE * ROW, H = (uint32_t)(all.count / ROW + 1) * ONE; uint8_t *sheet = malloc((size_t)W * H * 4), *one = malloc(ONE * ONE * 4); memset(sheet, 255, (size_t)W * H * 4); int none = 0; uint32_t at = 0; double t0 = CACurrentMediaTime();
    for (NSString *f in all) {
        Buf svg = { 0 }; float w = 0, h = 0; int seen = 0;
        if (!f.length) continue;
        memset(one, 0, ONE * ONE * 4);
        bool y = asset_get(f.UTF8String, &svg) && eb_svg_size(svg.p, svg.len, &w, &h) && eb_svg_draw(svg.p, svg.len, ONE, ONE, one);
        for (int i = 3; i < ONE * ONE * 4; i += 4) seen += one[i] > 40;
        if (!y || seen < 10 || w <= 0 || h <= 0) { none++; printf("     not drawn: %s (%.0fx%.0f, %d pixels)\n", f.UTF8String, w, h, seen); }
        if ([f isEqualToString:@"icons/globe-circle-solid.svg"]) ok(one[(ONE / 2 * ONE + 3) * 4 + 3] < 90, "a pale colour of an icon stays pale");
        lay(sheet, W, at % ROW * ONE, at / ROW * ONE, one, ONE, ONE); at++; free(svg.p);
    }
    ok(!none && at > 100, "every icon is drawn"); printf("     %d of them in %.0f ms\n", (int)at, (CACurrentMediaTime() - t0) * 1000); png("icons", sheet, W, H); free(sheet); free(one); free(names.p);
}
static void emoji(void) {
    static const char *const e[] = { "😀", "👨‍👩‍👧", "🇧🇷", "👍🏽", "❤️", "🏳️‍🌈", "1️⃣", "✅", "⌘", "中" }; enum { N = 10, Z = 96 }; uint8_t *sheet = malloc(N * Z * Z * 4), *one = malloc(Z * Z * 4); memset(sheet, 255, N * Z * Z * 4); bool y = true;
    for (uint32_t i = 0; i < N; i++) { memset(one, 0, Z * Z * 4); y = eb_emoji_draw(S(e[i]), 72, Z, Z, 75, 0xff203040, one, Z * Z * 4) && y; lay(sheet, N * Z, i * Z, 0, one, Z, Z); }
    ok(y, "emoji of several parts"); png("emoji", sheet, N * Z, Z); free(sheet); free(one);
}
static void pdf(void) {
    eb_pdf_open(61, S(T "/a.pdf")); ok(want(EB_PDF, 61, 5000) && v[2] == 1 && v[3] == 2 && dn == 16 && ((float *)(void *)d)[0] == 200 && ((float *)(void *)d)[3] == 50, "a PDF's pages");
    eb_pdf_page(61, 0, 400, 200); ok(want(EB_PDF, 61, 5000) && v[2] == 2 && dn == 400 * 200 * 4, "a page is drawn"); if (dn == 400 * 200 * 4) { const uint8_t *l = d + (100 * 400 + 100) * 4, *r = l + 200 * 4; png("pdf", d, 400, 200); ok(l[0] > 200 && l[2] < 60 && r[2] == 255, "red is red"); printf("     %d %d %d, %d %d %d\n", l[0], l[1], l[2], r[0], r[1], r[2]); }
    eb_pdf_close(61); eb_pdf_open(62, S(T "/junk.pdf")); ok(want(EB_PDF, 62, 5000) && v[2] == 1 && v[3] == 0, "junk is no PDF"); eb_pdf_close(62);
}
static void spelling(void) {
    printf("     languages: %s\n     preferred: %s\n", [NSSpellChecker.sharedSpellChecker.availableLanguages componentsJoinedByString:@" "].UTF8String, [NSLocale.preferredLanguages componentsJoinedByString:@" "].UTF8String);
    static const char *const words[] = { "hello", "helo", "привет", "превет", "obrigado", "obrigdao", "não" }; uint8_t t[4096];
    for (int i = 0; i < 7; i++) { double t0 = CACurrentMediaTime(); int y = eb_spell_ok(S(words[i])); int64_t n = eb_spell_suggest(S(words[i]), t, sizeof t); for (int64_t k = 0; k < n; k++) if (t[k] == '\n') t[k] = ' '; printf("     %s: %d, %.*s(%.1f ms)\n", words[i], y, (int)n, t, (CACurrentMediaTime() - t0) * 1000); }
    ok(eb_spell_ok(S("hello")) == 1 && eb_spell_ok(S("heloqx")) == 0, "spelling");
}
static void console(void) {
    static const char cookies[] = "127.0.0.1\n/\n0\nMMAUTHTOKEN=s3cret\nMMUSERID=me";
    eb_web_window(90, 0, S(B "/cookie"), S(B), S("Console"), S(cookies), S("window.addEventListener('DOMContentLoaded', () => { document.getElementById('j').textContent = 'scripts see: ' + document.cookie; window.chrome.webview.postMessage('ready'); })"), S(""));
    bool y = false; while (!y && want(EB_WEB, 90, 9000)) y = v[2] == 2 && !strcmp((char *)d, "ready");
    ok(y, "a page of the server in its own window"); if (!y) { eb_web_close(90); return; }
    __block int left = 2; WKWebView *view = nil; for (NSWindow *w in NSApp.windows) if ([w.contentView isKindOfClass:[WKWebView class]]) view = (WKWebView *)w.contentView;
    [view evaluateJavaScript:@"document.body.innerText" completionHandler:^(NSString *s, NSError *e) { (void)e; ok([s containsString:@"MMAUTHTOKEN=s3cret"] && [s containsString:@"scripts see: MMUSERID=me"], "signed in, and no script sees the token"); printf("     %s\n", [s stringByReplacingOccurrencesOfString:@"\n" withString:@" | "].UTF8String); left--; }];
    [view takeSnapshotWithConfiguration:nil completionHandler:^(NSImage *i, NSError *e) { (void)e; NSBitmapImageRep *b = i ? [NSBitmapImageRep imageRepWithData:i.TIFFRepresentation] : nil; ok([[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[@(g_to) stringByAppendingString:@"/console.png"] atomically:YES], "its picture"); left--; }];
    for (int i = 0; i < 100 && left; i++) turn(0.05);
    eb_web_close(90);
}
static void the_rest(void) {
    __block bool told = false; Buf mp3 = { 0 };
    ok(asset_get("sounds/bing.mp3", &mp3) && [[NSSound alloc] initWithData:[NSData dataWithBytes:mp3.p length:mp3.len]].duration > 0.3, "a notification's sound opens"); free(mp3.p);
    [UNUserNotificationCenter.currentNotificationCenter getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *s) { printf("     notifications: %ld (0 not asked, 1 denied, 2 allowed)\n", (long)s.authorizationStatus); told = true; }];
    for (int i = 0; i < 60 && !told; i++) turn(0.05);
    ok(told, "the notification centre answers");
    printf("     bundle %s, dark %d, animations %d, idle %lld ms, screens %d\n", NSBundle.mainBundle.bundleIdentifier.UTF8String, eb_dark_system(), eb_animations(), (long long)eb_idle_ms(), (int)NSScreen.screens.count);
}
int main(int n, char **a) {
    setvbuf(stdout, NULL, _IOLBF, 0); g_to = getenv("EB_SHOTS"); if (n < 2 || !g_to) return 2;
    @autoreleasepool {
        [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory]; (void)eb_shell_identity(0);
        net_main(); icons(a[1]); emoji(); pdf(); spelling(); the_rest(); console();
    }
    printf("all: %d bad\n", bad); fflush(stdout); _exit(bad != 0);
}
