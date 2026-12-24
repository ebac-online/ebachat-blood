// Plays a person in the client that tools/mac/build.sh tries: does what the lines of the file $EB_DRIVE say, one after another.
// Only the program of the check has this in it, never the one that is given out.
#import "eb.h"
#import <WebKit/WebKit.h>

extern int eb_asks;
extern uint64_t blood_ui_screenshot(uint64_t host, const uint8_t *path, uint64_t n);
static NSArray<NSString *> *g_lines; static NSUInteger g_at; static NSString *g_to;
static NSWindow *win(void) { return eb_host() ? win_of(eb_host()) : nil; }
static NSView *web(NSView *v) { if ([v isKindOfClass:[WKWebView class]]) return v; for (NSView *k in v.subviews) { NSView *f = web(k); if (f) return f; } return nil; }
static void note(NSString *s) { printf("%s\n", s.UTF8String); fflush(stdout); }
static void save(NSImage *i, NSString *name) {
    NSBitmapImageRep *b = i.TIFFRepresentation ? [NSBitmapImageRep imageRepWithData:i.TIFFRepresentation] : nil;
    note([NSString stringWithFormat:@"%@ web %@: %.0fx%.0f", [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[g_to stringByAppendingFormat:@"/%@.png", name] atomically:YES] ? @"ok  " : @"FAIL", name, i.size.width, i.size.height]);
}
static void menu(NSMenu *m, int deep) { for (NSMenuItem *i in m.itemArray) { if (![i isSeparatorItem]) note([NSString stringWithFormat:@"     menu %*s%@  %@", deep * 2, "", i.title, i.keyEquivalent]); if (i.submenu) menu(i.submenu, deep + 1); } }
static void key(NSWindow *w, unsigned short code, NSString *mods, NSString *text) {
    NSEventModifierFlags f = 0;
    if ([mods containsString:@"c"]) f |= NSEventModifierFlagCommand;
    if ([mods containsString:@"s"]) f |= NSEventModifierFlagShift;
    if ([mods containsString:@"o"]) f |= NSEventModifierFlagOption;
    if ([mods containsString:@"t"]) f |= NSEventModifierFlagControl;
    for (int up = 0; up < 2; up++) [NSApp postEvent:[NSEvent keyEventWithType:up ? NSEventTypeKeyUp : NSEventTypeKeyDown location:NSZeroPoint modifierFlags:f timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:w.windowNumber context:nil
        characters:text charactersIgnoringModifiers:text isARepeat:NO keyCode:code] atStart:NO];
}
static void mouse(NSWindow *w, NSEventType t, double x, double y) {
    [NSApp postEvent:[NSEvent mouseEventWithType:t location:NSMakePoint(x, y < 0 ? -y : w.contentView.bounds.size.height - y) modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:w.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1] atStart:NO];
}
// Plays the video that is open, without its sound, and tells later how it went; and whether the window's thread was held up.
static int64_t g_beat, g_held; static bool g_beats;
static void beat(void) {
    int64_t t = mono_ms(); if (g_beat && t - g_beat - 10 > g_held) g_held = t - g_beat - 10;
    g_beat = t; if (g_beats) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * (int64_t)NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ beat(); });
}
static NSString *const PLAY = @"(()=>{const v=document.querySelector('video'),p=window.eb_p={idle:0,n:0};if(!v)return 'no video';v.muted=true;const t=()=>performance.now();p.t=t();"
    "v.addEventListener('waiting',()=>{p.n++;p.since=t()});v.addEventListener('playing',()=>{if(!p.first)p.first=t();if(p.since)p.idle+=t()-p.since;p.since=0});"
    "v.addEventListener('ended',()=>{p.end=t()});v.play().catch(e=>{p.error=String(e)});return 'plays'})()";
static NSString *const PLAYED = @"(()=>{const v=document.querySelector('video'),p=window.eb_p;if(!v||!p)return 'FAIL no video';const q=v.getVideoPlaybackQuality?v.getVideoPlaybackQuality():{},r=Math.round,took=(p.end||performance.now())-(p.first||p.t);"
    "return `${p.first&&p.end&&took<v.duration*1000+1500?'ok  ':'FAIL'} a video from far away plays: began after ${r((p.first||0)-p.t)} ms, ${v.currentTime.toFixed(2)} of ${v.duration.toFixed(2)} s in ${r(took)} ms, stood still ${p.n} times for ${r(p.idle)} ms, "
    "${q.droppedVideoFrames} of ${q.totalVideoFrames} pictures lost, paused ${v.paused}, state ${v.readyState}/${v.networkState} ${p.error||''}`})()";
static void next(void) {
    if (g_at >= g_lines.count) return;
    NSString *l = g_lines[g_at++]; NSArray<NSString *> *a = [l componentsSeparatedByString:@" "]; NSString *what = a[0], *one = a.count > 1 ? a[1] : @"", *two = a.count > 2 ? a[2] : @""; NSWindow *w = win(); int64_t ms = 60;
    if ([what isEqualToString:@"wait"]) ms = one.integerValue;
    else if (!what.length) ms = 0;
    else if (!w) note([@"FAIL no window for: " stringByAppendingString:l]);
    else if ([what isEqualToString:@"shot"]) {
        const char *p = [g_to stringByAppendingFormat:@"/%@.png", one].UTF8String; uint64_t ok = blood_ui_screenshot(eb_host(), (const uint8_t *)p, strlen(p));
        note([NSString stringWithFormat:@"%@ shot %@: window %.0fx%.0f, scale %.1f", ok ? @"ok  " : @"FAIL", one, w.contentView.bounds.size.width, w.contentView.bounds.size.height, w.backingScaleFactor]);
    } else if ([what isEqualToString:@"web"]) {
        WKWebView *v = (WKWebView *)web(w.contentView);
        if (!v) note([@"FAIL no web view for " stringByAppendingString:one]);
        else {
            note([NSString stringWithFormat:@"     web view at %@ hidden %d", NSStringFromRect(v.frame), v.hidden]);
            [v takeSnapshotWithConfiguration:nil completionHandler:^(NSImage *i, NSError *e) { if (i) save(i, one); else note([NSString stringWithFormat:@"FAIL web %@: %@", one, e.localizedDescription]); }];
            [v evaluateJavaScript:@"(()=>{const v=document.querySelector('video');return v?`video ${v.videoWidth}x${v.videoHeight} at ${v.currentTime.toFixed(2)} of ${v.duration.toFixed(2)} paused ${v.paused} error ${v.error&&v.error.message}`:document.body.innerText.slice(0,200)})()" completionHandler:^(id r, NSError *e) { note([NSString stringWithFormat:@"     page says: %@ %@", r, e.localizedDescription ?: @""]); }];
        }
    } else if ([what isEqualToString:@"play"] || [what isEqualToString:@"played"]) {
        bool over = what.length > 4; WKWebView *v = (WKWebView *)web(w.contentView); int asks = eb_asks; int64_t held = g_held;
        if (!v) note([@"FAIL no web view to " stringByAppendingString:what]);
        [v evaluateJavaScript:over ? PLAYED : PLAY completionHandler:^(id r, NSError *e) { note([NSString stringWithFormat:over ? @"%@ %@" : @"     page says: %@ %@", r, e.localizedDescription ?: @""]); if (over) note([NSString stringWithFormat:@"     %d parts asked for, the window's thread held up for %lld ms at most", asks, (long long)held]); }];
        g_beats = !over; g_beat = g_held = 0; if (!over) beat();
    } else if ([what isEqualToString:@"view"]) { // open, hidden or gone: the web view over the window
        NSView *v = web(w.contentView); NSString *is = !v ? @"gone" : v.hidden ? @"hidden" : @"open";
        note([NSString stringWithFormat:@"%@ the web view is %@ %@", [is isEqualToString:one] ? @"ok  " : @"FAIL", is, v ? NSStringFromRect(v.frame) : @""]);
    } else if ([what isEqualToString:@"js"]) { // what is true on its page
        WKWebView *v = (WKWebView *)web(w.contentView); NSString *js = [l substringFromIndex:3];
        if (!v) note([@"FAIL no web view for " stringByAppendingString:js]);
        [v evaluateJavaScript:js completionHandler:^(id r, NSError *e) { note([NSString stringWithFormat:@"%@ %@ %@", [r isKindOfClass:[NSNumber class]] && [r boolValue] ? @"ok  " : @"FAIL", js, e.localizedDescription ?: @""]); }];
    } else if ([what isEqualToString:@"key"]) key(w, (unsigned short)one.integerValue, two, a.count > 3 ? a[3] : @"");
    else if ([what isEqualToString:@"type"]) { NSString *t = [l substringFromIndex:5]; [t enumerateSubstringsInRange:NSMakeRange(0, t.length) options:NSStringEnumerationByComposedCharacterSequences usingBlock:^(NSString *c, NSRange r, NSRange e, BOOL *stop) { (void)r; (void)e; (void)stop; key(w, [c isEqualToString:@" "] ? 49 : 200, @"", c); }]; }
    else if ([what isEqualToString:@"move"]) mouse(w, NSEventTypeMouseMoved, one.doubleValue, two.doubleValue);
    else if ([what isEqualToString:@"click"]) { mouse(w, NSEventTypeMouseMoved, one.doubleValue, two.doubleValue); mouse(w, NSEventTypeLeftMouseDown, one.doubleValue, two.doubleValue); mouse(w, NSEventTypeLeftMouseUp, one.doubleValue, two.doubleValue); }
    else if ([what isEqualToString:@"size"]) [w setContentSize:NSMakeSize(one.doubleValue, two.doubleValue)];
    else if ([what isEqualToString:@"menu"]) menu(NSApp.mainMenu, 0);
    else if ([what isEqualToString:@"close"]) { [w performClose:nil]; ms = 700; }
    else if ([what isEqualToString:@"seen"]) note([NSString stringWithFormat:@"%@ the window is %@", w.isVisible == (one.integerValue != 0) ? @"ok  " : @"FAIL", w.isVisible ? @"open" : @"hidden"]);
    else if ([what isEqualToString:@"reopen"]) (void)[NSApp.delegate applicationShouldHandleReopen:NSApp hasVisibleWindows:NO];
    else if ([what isEqualToString:@"quit"]) { note(@"     quit"); [NSApp terminate:nil]; }
    else note([@"FAIL what is: " stringByAppendingString:l]);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ms * (int64_t)NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ next(); });
}
__attribute__((constructor)) static void drive(void) {
    const char *f = getenv("EB_DRIVE"), *to = getenv("EB_SHOTS");
    if (!f || !to) return;
    f = strdup(f); unsetenv("EB_DRIVE"); // not for a window it opens
    g_to = @(to); g_lines = [[NSString stringWithContentsOfFile:@(f) encoding:NSUTF8StringEncoding error:nil] componentsSeparatedByString:@"\n"];
    dispatch_async(dispatch_get_main_queue(), ^{ next(); });
}
