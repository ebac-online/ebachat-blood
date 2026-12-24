// EBAChat's Mac layer, on top of ../unix: the window, the clipboard, the system's folders and names.
#import "eb.h"
#include "pack.h"
#import <CommonCrypto/CommonDigest.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/sysctl.h>

NSString *ns(const uint8_t *s, size_t n) { return (n ? [[NSString alloc] initWithBytes:s length:n encoding:NSUTF8StringEncoding] : nil) ?: @""; }
// The Mac's own programs take letters apart in file names ("и" and its breve): elsewhere such a name looks broken.
void path_add(Buf *b, NSString *path) {
    NSString *whole = path.precomposedStringWithCanonicalMapping;
    const char *s = ([NSFileManager.defaultManager fileExistsAtPath:whole] ? whole : path).UTF8String;
    if (s && s[0]) { buf_add(b, s, strlen(s)); buf_add(b, "\n", 1); }
}

// ---------------------------------------------------------------- the window

void os_wake(uint64_t host) { (void)host; blood_mac_wake(); }
NSWindow *win_of(uint64_t host) { return (__bridge NSWindow *)blood_mac_nswindow(host); }
void files_dragged(uint64_t host, int32_t what, int32_t x, int32_t y, const uint8_t *paths, size_t n) {
    Buf b = { 0 }; (void)host;
    for (NSString *p in [ns(paths, n) componentsSeparatedByString:@"\n"]) if (p.length) path_add(&b, p);
    eb_push(EB_DROP, 0, what == 2 && !b.len ? 0 : what, x, y, b.p, b.len);
}
void eb_init(void) {
    static id awake; // hidden behind others the app still gets its messages on time; the computer may sleep
    signal(SIGPIPE, SIG_IGN); ebac_ui_file = pack_font;
    awake = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep reason:@"messages"];
    (void)awake;
}

static NSRect g_normal;      // its place when it isn't zoomed
static bool g_full;          // full screen, or on its way there or back
static bool g_covered;       // nothing of it is to be seen
static bool g_hide_after;    // to be hidden once it has left the full screen
static void placed(NSWindow *w, bool scale) {
    if (![w isZoomed] && ![w isMiniaturized] && !g_full) g_normal = w.frame;
    eb_push(EB_PLACED, 0, [w isZoomed], [w isMiniaturized], scale, NULL, 0);
}
// A window opened: main 1 for the app's first one, whose thread the results wake.
void eb_window(uint64_t host, int32_t main) {
    NSWindow *w = win_of(host);
    if (!main || !w) return;
    host_set(host);
    if (getenv("EB_HIDDEN")) { w.alphaValue = 0; w.ignoresMouseEvents = YES; } // a test run's is not seen
    __weak NSWindow *weak = w;
    void (^on)(NSString *, void (^)(NSWindow *)) = ^(NSString *name, void (^what)(NSWindow *)) {
        [NSNotificationCenter.defaultCenter addObserverForName:name object:w queue:nil usingBlock:^(NSNotification *n) { (void)n; NSWindow *it = weak; if (it) what(it); }];
    };
    for (NSString *name in @[ NSWindowDidMoveNotification, NSWindowDidResizeNotification, NSWindowDidMiniaturizeNotification, NSWindowDidDeminiaturizeNotification ]) on(name, ^(NSWindow *it) { placed(it, false); });
    on(NSWindowDidChangeBackingPropertiesNotification, ^(NSWindow *it) { placed(it, true); });
    on(NSWindowDidChangeOcclusionStateNotification, ^(NSWindow *it) { g_covered = !(it.occlusionState & NSWindowOcclusionStateVisible); placed(it, false); });
    on(NSWindowDidBecomeKeyNotification, ^(NSWindow *it) { (void)it; eb_push(EB_ACTIVE, 0, 1, 0, 0, NULL, 0); });
    on(NSWindowDidResignKeyNotification, ^(NSWindow *it) { (void)it; eb_push(EB_ACTIVE, 0, 0, 0, 0, NULL, 0); });
    void (^left)(NSWindow *) = ^(NSWindow *it) { g_full = false; if (g_hide_after) { g_hide_after = false; blood_ui_set_visible(host, 0); } placed(it, false); };
    on(NSWindowWillEnterFullScreenNotification, ^(NSWindow *it) { (void)it; g_full = true; });
    on(NSWindowDidEnterFullScreenNotification, ^(NSWindow *it) { placed(it, false); });
    on(NSWindowDidExitFullScreenNotification, left);
    on(@"BloodUiWindowDidFailToEnterFullScreenNotification", left);
    on(@"BloodUiWindowDidFailToExitFullScreenNotification", ^(NSWindow *it) { g_hide_after = false; placed(it, false); });
}
void eb_max_button(int32_t x, int32_t y, int32_t w, int32_t h) { (void)x; (void)y; (void)w; (void)h; }

int64_t eb_phone(int32_t what, int64_t a, int64_t b, const uint8_t *x, size_t xn, const uint8_t *y, size_t yn, const uint8_t *z, size_t zn) { (void)what; (void)a; (void)b; (void)x; (void)xn; (void)y; (void)yn; (void)z; (void)zn; return 0; } // native/android
int64_t eb_win(uint64_t host, int32_t cmd, int64_t a) {
    NSWindow *w = win_of(host);
    if (!w) return 0;
    bool full = g_full || (w.styleMask & NSWindowStyleMaskFullScreen);
    switch (cmd) {
        case EB_W_MINIMIZE: [w miniaturize:nil]; return 1;
        case EB_W_TOGGLE_MAX: [w zoom:nil]; return 1;
        case EB_W_CLOSE: [w performClose:nil]; return 1;
        case EB_W_DRAG: blood_mac_drag(host); return 1;
        case EB_W_SHOW:
            if (!a) {
                // Hidden as it is, a full screen would leave a black one behind.
                if (full) { g_hide_after = true; if (w.styleMask & NSWindowStyleMaskFullScreen) [w toggleFullScreen:nil]; } else [w orderOut:nil];
                return 1;
            }
            g_hide_after = false;
            if ([w isMiniaturized]) [w deminiaturize:nil];
            if (!eb_speaks()) { [w orderFrontRegardless]; return 1; } // a test run takes nobody's keyboard
            [NSApp unhide:nil]; [w makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
            return 1;
        case EB_W_IS_MAX: return [w isZoomed];
        case EB_W_IS_FRONT: return [NSApp isActive] && [w isKeyWindow];
        case EB_W_IS_VISIBLE: return [w isVisible] && ![w isMiniaturized] && (!g_covered || w.alphaValue == 0);
        case EB_W_FLASH: desk_flash(a != 0); return 1;
        case EB_W_DPI: return lround(w.backingScaleFactor * 96);
        case EB_W_HWND: return w.windowNumber;
        case EB_W_HOVERED: return [NSWindow windowNumberAtPoint:NSEvent.mouseLocation belowWindowWithWindowNumber:0] == w.windowNumber;
        case EB_W_IS_FULL: return full;
    }
    return 0;
}

// The window's place as the session keeps it: from the first screen's upper left corner, down; the size is what is inside the frame.
static CGFloat screen_top(void) { return NSMaxY(NSScreen.screens.firstObject.frame); }
int32_t eb_win_place(uint64_t host, float *out, size_t n) {
    NSWindow *w = win_of(host);
    if (!w || n < 5) return 0;
    NSRect f = [w isZoomed] && g_normal.size.width > 0 ? g_normal : w.frame; NSSize in = [w contentRectForFrameRect:f].size;
    out[0] = (float)f.origin.x; out[1] = (float)(screen_top() - NSMaxY(f)); out[2] = (float)in.width; out[3] = (float)in.height; out[4] = [w isZoomed];
    return 1;
}
void eb_win_center(uint64_t host, float width, float height) {
    NSWindow *w = win_of(host); NSRect s = (NSScreen.mainScreen ?: NSScreen.screens.firstObject).visibleFrame; NSSize f = [w frameRectForContentRect:NSMakeRect(0, 0, width, height)].size;
    if (!w || s.size.width <= 0) return;
    f = NSMakeSize(MIN(f.width, s.size.width), MIN(f.height, s.size.height));
    [w setFrame:NSMakeRect(round(NSMidX(s) - f.width / 2), round(NSMidY(s) - f.height / 2), f.width, f.height) display:NO];
}
void eb_win_put(uint64_t host, float x, float y, float width, float height, int32_t maximized) {
    NSWindow *w = win_of(host);
    if (!w) return;
    NSSize f = [w frameRectForContentRect:NSMakeRect(0, 0, MAX(width, 640), MAX(height, 400))].size; NSRect at = NSMakeRect(x, screen_top() - y - f.height, f.width, f.height);
    if (width > 0) for (NSScreen *s in NSScreen.screens) {
        NSRect seen = NSIntersectionRect(s.visibleFrame, NSMakeRect(at.origin.x, NSMaxY(at) - 30, at.size.width, 30)); // its title bar: what it is moved by
        if (seen.size.width < 100 || seen.size.height < 10) continue;
        [w setFrame:[w constrainFrameRect:at toScreen:s] display:NO];
        g_normal = w.frame;
        if (maximized && ![w isZoomed]) [w zoom:nil];
        return;
    }
    eb_win_center(host, 1280, 820);
}
void eb_win_move(uint64_t host, int32_t x, int32_t y) { (void)host; (void)x; (void)y; } // only the tray's menu on Windows asks

// The key that typed `ch`, letters as the small Latin ones of their place; bit 16: Shift is down.
int64_t eb_key_of(int64_t ch) { bool shift = false; uint32_t k = blood_mac_last_letter(&shift); return ((k ? k : (uint32_t)ch) & 0xFFFF) | (shift ? 0x10000 : 0); }
int64_t eb_idle_ms(void) { return (int64_t)(CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, (CGEventType)~0u) * 1000); } // ~0: any of them

// ---------------------------------------------------------------- clipboard

// As Windows hands it over: a header that says where the document lies in what follows.
int64_t eb_clip_html(uint8_t *out, size_t cap) {
    const char *p = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeHTML].UTF8String; size_t n = p ? strlen(p) : 0; char head[128];
    if (!n) return 0;
    int h = snprintf(head, sizeof head, "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010zu\r\n", 0, (size_t)0);
    snprintf(head, sizeof head, "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010zu\r\n", h, (size_t)h + n);
    if ((size_t)h + n > cap) return 0;
    memcpy(out, head, (size_t)h); memcpy(out + h, p, n);
    return (int64_t)((size_t)h + n);
}
// The copied files' paths, one a line; how long they are, written when they fit.
int64_t eb_clip_files(uint8_t *out, size_t cap) {
    Buf b = { 0 };
    for (NSURL *u in [NSPasteboard.generalPasteboard readObjectsForClasses:@[ [NSURL class] ] options:@{ NSPasteboardURLReadingFileURLsOnlyKey : @YES }]) { NSString *p = (u.filePathURL ?: u).path; if (p) path_add(&b, p); }
    if (b.len && b.len <= cap) memcpy(out, b.p, b.len);
    free(b.p);
    return (int64_t)b.len;
}
// A copied picture (a screenshot), written as a PNG at path. 1 when there was one.
int32_t eb_clip_picture(const uint8_t *path, size_t pn) {
    NSPasteboard *b = NSPasteboard.generalPasteboard; NSData *d = [b dataForType:NSPasteboardTypePNG]; Buf png = { 0 };
    if (d.length) buf_add(&png, d.bytes, d.length);
    else if ((d = [b dataForType:NSPasteboardTypeTIFF] ?: [b dataForType:@"public.jpeg"]).length) pic_to_png(d.bytes, d.length, &png);
    char *to = dup8(path, pn);
    bool ok = png.len && to && file_put(to, png.p, png.len);
    free(to); free(png.p);
    return ok;
}
static void clip_put(NSData *png) { NSPasteboard *b = NSPasteboard.generalPasteboard; [b clearContents]; [b setData:png forType:NSPasteboardTypePNG]; }
int32_t eb_clip_put_picture(const uint8_t *rgba, size_t n, uint32_t w, uint32_t h, const uint8_t *png, size_t png_n) {
    (void)rgba; (void)n; (void)w; (void)h;
    if (png_n) clip_put([NSData dataWithBytes:png length:png_n]);
    return png_n != 0;
}
// The picture file at path onto the clipboard, as PNG at its own size. On a pool thread: big ones take a while.
static void clip_file_job(void *a) {
    char *path = a; Buf b = { 0 }, png = { 0 };
    if (file_get(path, &b)) {
        if (b.len > 4 && !memcmp(b.p, "\x89PNG", 4)) { png = b; b.p = NULL; } else pic_to_png(b.p, b.len, &png);
        unlink(path);
    }
    if (png.len) { NSData *d = [NSData dataWithBytes:png.p length:png.len]; dispatch_async(dispatch_get_main_queue(), ^{ clip_put(d); }); }
    free(b.p); free(png.p); free(path);
}
void eb_clip_put_file(const uint8_t *path, size_t pn) { char *p = dup8(path, pn); if (p && !eb_run(0, clip_file_job, p)) free(p); }

// ---------------------------------------------------------------- time

// INT32_MIN: there is no such zone.
int32_t eb_zone_offset(const uint8_t *zone, size_t n, int64_t ms) {
    static NSString *had; static NSTimeZone *tz; // the UI thread's; a list asks for the same few again and again
    if (!n) return eb_utc_offset(ms);
    NSString *z = ns(zone, n);
    if (![z isEqualToString:had]) { had = z; tz = [NSTimeZone.knownTimeZoneNames containsObject:z] || [z isEqualToString:@"UTC"] ? [NSTimeZone timeZoneWithName:z] : nil; if (!tz && [z containsString:@"/"]) tz = [NSTimeZone timeZoneWithName:z]; }
    return tz ? (int32_t)[tz secondsFromGMTForDate:[NSDate dateWithTimeIntervalSince1970:(double)ms / 1000]] : INT32_MIN;
}
int64_t eb_zone_name(uint8_t *out, size_t n) { return give(NSTimeZone.systemTimeZone.name.UTF8String, out, n); }

// ---------------------------------------------------------------- files

const char *exe_path(void) {
    static char p[PATH_MAX]; // the first call is the UI thread's, before any other thread
    if (!p[0]) { char raw[PATH_MAX]; uint32_t n = sizeof raw; if (_NSGetExecutablePath(raw, &n) || !realpath(raw, p)) p[0] = 0; }
    return p;
}
int64_t eb_folder(int32_t which, uint8_t *out, size_t n) {
    NSFileManager *f = NSFileManager.defaultManager;
    switch (which) {
        case 0: return give(NSHomeDirectory().fileSystemRepresentation, out, n);
        case 1: return give([f URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject.fileSystemRepresentation, out, n);
        case 2: {
            NSURL *d = [f URLsForDirectory:NSDownloadsDirectory inDomains:NSUserDomainMask].firstObject;
            [f createDirectoryAtURL:d withIntermediateDirectories:YES attributes:nil error:nil];
            return give(d.fileSystemRepresentation, out, n); }
        case 3: return give(exe_path(), out, n);
    }
    return 0;
}
// The bundle this program runs in, nil when it is in none.
static NSString *own_app(void) { NSString *p = NSBundle.mainBundle.bundlePath; return [p.pathExtension isEqual:@"app"] ? p : nil; }
// 1: the bundle can be replaced by a newer one, 0: it is closed to us, -1: a development build, never updated.
int32_t eb_update_ready(void) {
    NSString *app = own_app();
    if (!app || !pack_there()) return -1;
    // What was just downloaded runs from a copy that can't be written, until it is moved by hand.
    return ![app containsString:@"/AppTranslocation/"] && !access(app.fileSystemRepresentation, W_OK) && !access(app.stringByDeletingLastPathComponent.fileSystemRepresentation, W_OK);
}
static bool tool(NSString *name, NSArray<NSString *> *args) {
    NSTask *t = [NSTask new]; t.executableURL = [NSURL fileURLWithPath:name]; t.arguments = args;
    t.standardOutput = t.standardError = NSFileHandle.fileHandleWithNullDevice;
    if (![t launchAndReturnError:nil]) return false;
    [t waitUntilExit];
    return t.terminationStatus == 0;
}
// A zip with the new bundle. It is unpacked next to the old one: only within one disk do they change places at once.
bool update_put(const uint8_t *p, size_t n, bool asked) {
    (void)asked;
    @autoreleasepool {
        NSFileManager *f = NSFileManager.defaultManager; NSString *app = own_app(), *fresh = nil;
        if (!app) return false;
        NSString *dir = [app.stringByDeletingLastPathComponent stringByAppendingPathComponent:@".ebachat-update"], *zip = [dir stringByAppendingPathComponent:@"new.zip"];
        [f removeItemAtPath:dir error:nil];
        bool ok = file_put(zip.fileSystemRepresentation, p, n) && tool(@"/usr/bin/ditto", @[ @"-x", @"-k", zip, dir ]);
        for (NSString *x in [f contentsOfDirectoryAtPath:dir error:nil]) if ([x.pathExtension isEqual:@"app"]) fresh = [dir stringByAppendingPathComponent:x];
        ok = ok && fresh && tool(@"/usr/bin/codesign", @[ @"--verify", @"--deep", @"--strict", fresh ])
            && [f replaceItemAtURL:[NSURL fileURLWithPath:app] withItemAtURL:[NSURL fileURLWithPath:fresh] backupItemName:nil options:NSFileManagerItemReplacementUsingNewMetadataOnly resultingItemURL:nil error:nil];
        [f removeItemAtPath:dir error:nil];
        return ok;
    }
}
// From the internet: the system asks before a program in it runs, as with a browser's downloads.
void downloaded(NSString *path) {
    [[NSURL fileURLWithPath:path] setResourceValue:@{ @"LSQuarantineAgentName" : @"EBAChat", @"LSQuarantineType" : @"LSQuarantineTypeWebDownload" } forKey:NSURLQuarantinePropertiesKey error:nil];
    [NSDistributedNotificationCenter.defaultCenter postNotificationName:@"com.apple.DownloadFileFinished" object:path];
}
void eb_mark_downloaded(const uint8_t *path, size_t n) { downloaded(ns(path, n)); }

// ---------------------------------------------------------------- the system by name

static const char *sys_word(const char *name, char *out, size_t n) { if (sysctlbyname(name, out, &n, NULL, 0)) out[0] = 0; return out; }
// "macOS Version 14.5 (Build 23F79) (Apple M1, Mac14,2)" for the report.
int64_t eb_os_name(uint8_t *out, size_t n) {
    char all[512], chip[128], model[128]; int turned = 0; size_t k = sizeof turned;
    if (sysctlbyname("sysctl.proc_translated", &turned, &k, NULL, 0)) turned = 0;
    snprintf(all, sizeof all, "macOS %s (%s, %s%s)", NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String, sys_word("machdep.cpu.brand_string", chip, sizeof chip), sys_word("hw.model", model, sizeof model), turned ? ", Rosetta" : "");
    return give(all, out, n);
}
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
void sha1(const void *p, size_t n, uint8_t out[20]) { CC_SHA1(p, (CC_LONG)n, out); } // a WebSocket's handshake asks for it by name
#pragma clang diagnostic pop
// ponytail: a proxy written as a script (PAC) is not asked; CFNetworkExecuteProxyAutoConfigurationURL would run one.
bool proxy_of(const char *url, char *out, size_t cap) {
    @autoreleasepool {
        NSString *s = [NSString stringWithUTF8String:url]; NSDictionary *set = CFBridgingRelease(CFNetworkCopySystemProxySettings());
        if ([s hasPrefix:@"ws"]) s = [@"http" stringByAppendingString:[s substringFromIndex:2]];
        NSURL *u = s ? [NSURL URLWithString:s] : nil;
        NSArray *all = u && set ? CFBridgingRelease(CFNetworkCopyProxiesForURL((__bridge CFURLRef)u, (__bridge CFDictionaryRef)set)) : nil;
        NSDictionary *p = all.firstObject; NSString *type = p[(__bridge NSString *)kCFProxyTypeKey], *host = p[(__bridge NSString *)kCFProxyHostNameKey]; NSNumber *port = p[(__bridge NSString *)kCFProxyPortNumberKey];
        const char *how = [type isEqual:(__bridge NSString *)kCFProxyTypeHTTP] || [type isEqual:(__bridge NSString *)kCFProxyTypeHTTPS] ? "http" : [type isEqual:(__bridge NSString *)kCFProxyTypeSOCKS] ? "socks5h" : NULL;
        return how && host.length && snprintf(out, cap, "%s://%s:%d", how, host.UTF8String, port.intValue) < (int)cap;
    }
}
