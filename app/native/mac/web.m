// The system's web view (WebKit) over the window: the preview's player and HTML pages; and in a window of its own: the
// server's System Console and Integrations. The same protocol as ../web.cpp. Everything here runs on the main thread; only
// the player's file is read on the pool.
#import "eb.h"
#import <WebKit/WebKit.h>
#include "rules.h"

enum { SAID_FAILED = 1, SAID_MESSAGE, SAID_LINK, SAID_DOWNLOAD, SAID_CLOSED };
#define HOME "ebac://localhost/"
#define CHUNK (2ull << 20) // the most one answer carries; the page asks again from where it ended. Mostly it asks for far less,
                           // over and over while it plays: that is why the file is read ahead

@interface EbWeb : NSObject <WKNavigationDelegate, WKUIDelegate, WKScriptMessageHandler, WKURLSchemeHandler, WKDownloadDelegate, NSWindowDelegate> {
@public
    int64_t ident; bool player, console, opened;
    NSString *page;             // the player's own page, or the HTML shown as it is; the console's server
    NSString *url, *headers;    // the player's file and how to ask for it; the page never sees either
    Ahead *film;                // the player's file, read ahead
    NSString *mime, *at;        // at: the address of the HTML page, once it is known; the server's as the browser writes it
    WKWebView *view; NSWindow *window; // window: the console's own
    NSMutableSet<id<WKURLSchemeTask>> *asks; // WebKit stops hearing about the others
    NSMutableDictionary<NSValue *, NSString *> *files;
}
@end
static NSMutableArray<EbWeb *> *g_webs;
int eb_asks; // how many parts of a file the player asked for: tools/mac/check tells it
static EbWeb *find(int64_t ident) { for (EbWeb *w in g_webs) if (w->ident == ident) return w; return nil; }
static void say(int64_t ident, int what, NSString *text) { eb_push_text(EB_WEB, ident, what, text.UTF8String ?: ""); }

// ---- The player's file, a part at a time ----

typedef struct { CFTypeRef task; int64_t web; Ahead *file; uint64_t from, n, total; int status; uint8_t *data; size_t len; } Part;
static void answer(EbWeb *w, id<WKURLSchemeTask> t, int status, NSDictionary<NSString *, NSString *> *headers, NSData *body) {
    if (![w->asks containsObject:t]) return; // stopped meanwhile: it must not be told anything
    [w->asks removeObject:t];
    @try { // any of these may end it
        [t didReceiveResponse:[[NSHTTPURLResponse alloc] initWithURL:t.request.URL statusCode:status HTTPVersion:@"HTTP/1.1" headerFields:headers]];
        if (body.length) [t didReceiveData:body];
        [t didFinish];
    } @catch (NSException *e) { fprintf(stderr, "player: %s\n", e.reason.UTF8String); }
}
static void part_came(Part *p) {
    EbWeb *w = find(p->web); id<WKURLSchemeTask> t = CFBridgingRelease(p->task);
    if (w && p->status == 206 && p->len) {
        NSString *total = p->total ? [NSString stringWithFormat:@"%llu", (unsigned long long)p->total] : @"*";
        answer(w, t, 206, @{
            @"Content-Type" : plain_media(w->mime.UTF8String) ? w->mime : @"application/octet-stream", @"Accept-Ranges" : @"bytes", @"Cache-Control" : @"no-store",
            @"Content-Range" : [NSString stringWithFormat:@"bytes %llu-%llu/%@", (unsigned long long)p->from, (unsigned long long)(p->from + p->len - 1), total], @"Content-Length" : [NSString stringWithFormat:@"%zu", p->len],
        }, [NSData dataWithBytesNoCopy:p->data length:p->len]);
        p->data = NULL;
    } else if (w) answer(w, t, p->from > 0 || p->status == 206 ? 416 : 502, @{}, nil); // past the end, or the server is gone
    ahead_drop(p->file); free(p->data); free(p);
}
static void part_job(void *a) {
    Part *p = a; int k = -1;
    p->data = malloc(p->n);
    while (p->data && p->len < p->n && (k = ahead_read(p->file, (int64_t)(p->from + p->len), p->data + p->len, (int)(p->n - p->len))) > 0) p->len += (size_t)k;
    p->total = (uint64_t)ahead_size(p->file); p->status = p->len || k == 0 ? 206 : 0;
    dispatch_async(dispatch_get_main_queue(), ^{ part_came(p); });
}

@implementation EbWeb
- (void)webView:(WKWebView *)v startURLSchemeTask:(id<WKURLSchemeTask>)t {
    NSString *path = t.request.URL.path; uint64_t from, to;
    [asks addObject:t];
    if (![t.request.URL.host isEqualToString:@"localhost"]) answer(self, t, 404, @{}, nil);
    else if (!path.length || [path isEqualToString:@"/"]) answer(self, t, 200, @{ @"Content-Type" : @"text/html; charset=utf-8" }, [page dataUsingEncoding:NSUTF8StringEncoding]);
    else if (![path isEqualToString:@"/media"] || !film) answer(self, t, 404, @{}, nil);
    else if (!asked_range([t.request valueForHTTPHeaderField:@"Range"].UTF8String, &from, &to) || from > INT64_MAX - CHUNK) answer(self, t, 416, @{}, nil);
    else {
        Part *p = calloc(1, sizeof(Part));
        if (!p) { answer(self, t, 502, @{}, nil); return; }
        *p = (Part){ .task = CFBridgingRetain(t), .web = ident, .file = film, .from = from, .n = to - from < CHUNK - 1 ? to - from + 1 : CHUNK };
        ahead_hold(film); eb_asks++;
        if (!eb_run(0, part_job, p)) part_came(p);
    }
}
- (void)webView:(WKWebView *)v stopURLSchemeTask:(id<WKURLSchemeTask>)t { [asks removeObject:t]; }

// ---- What the page may do ----

- (void)userContentController:(WKUserContentController *)c didReceiveScriptMessage:(WKScriptMessage *)m { NSString *s = m.body; if ([s isKindOfClass:[NSString class]] && s.length < 100) say(ident, SAID_MESSAGE, s); }
- (void)webView:(WKWebView *)v decidePolicyForNavigationAction:(WKNavigationAction *)a decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    NSString *to = a.request.URL.absoluteString ?: @""; bool go = false;
    if (a.shouldPerformDownload) { if (player) say(ident, SAID_DOWNLOAD, nil); decide(console ? WKNavigationActionPolicyDownload : WKNavigationActionPolicyCancel); return; }
    if (player) go = [to hasPrefix:@HOME];
    else if (!a.targetFrame) go = true; // a new window: asked for below
    else if (!a.targetFrame.mainFrame) go = true;
    else if (!at) {
        // The console's ends with the page asked for: what stands before it is the server.
        NSUInteger tail = console ? url.length - page.length : 0;
        at = tail < to.length ? [to substringToIndex:to.length - tail] : to; go = true;
    } else if (console) go = on_server(to.UTF8String, at.UTF8String);
    else go = stays(to.UTF8String, at.UTF8String);
    if (!go && !player) say(ident, SAID_LINK, to);
    decide(go ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}
- (void)webView:(WKWebView *)v decidePolicyForNavigationResponse:(WKNavigationResponse *)r decisionHandler:(void (^)(WKNavigationResponsePolicy))decide {
    NSHTTPURLResponse *h = (NSHTTPURLResponse *)r.response;
    bool file = !r.canShowMIMEType || ([h isKindOfClass:[NSHTTPURLResponse class]] && [[h valueForHTTPHeaderField:@"Content-Disposition"].lowercaseString hasPrefix:@"attachment"]);
    decide(!file ? WKNavigationResponsePolicyAllow : console ? WKNavigationResponsePolicyDownload : WKNavigationResponsePolicyCancel);
}
- (WKWebView *)webView:(WKWebView *)v createWebViewWithConfiguration:(WKWebViewConfiguration *)c forNavigationAction:(WKNavigationAction *)a windowFeatures:(WKWindowFeatures *)f {
    if (!player && a.request.URL) say(ident, SAID_LINK, a.request.URL.absoluteString);
    return nil;
}
- (void)webView:(WKWebView *)v didFailProvisionalNavigation:(WKNavigation *)n withError:(NSError *)e {
    if ([e.domain isEqualToString:NSURLErrorDomain] && e.code == NSURLErrorCancelled) return;
    if ([e.domain isEqualToString:@"WebKitErrorDomain"]) return; // it became a download, or was refused above
    if (!console) { say(ident, SAID_FAILED, nil); return; }
    NSString *why = [[e.localizedDescription stringByReplacingOccurrencesOfString:@"&" withString:@"&amp;"] stringByReplacingOccurrencesOfString:@"<" withString:@"&lt;"];
    [v loadHTMLString:[NSString stringWithFormat:@"<meta charset=utf-8><meta name=color-scheme content='light dark'><body style='font:15px system-ui;display:flex;height:90vh;align-items:center;justify-content:center'>%@", why] baseURL:nil];
}
- (void)webViewWebContentProcessDidTerminate:(WKWebView *)v { if (console) [v reload]; else say(ident, SAID_FAILED, nil); }

// ---- The console's dialogs and downloads ----

- (void)ask:(NSString *)text cancel:(bool)cancel then:(void (^)(BOOL))done {
    NSAlert *a = [NSAlert new];
    if (!console || !eb_speaks()) { done(NO); return; }
    a.messageText = window.title; a.informativeText = text ?: @"";
    [a addButtonWithTitle:[[NSBundle bundleForClass:[NSApplication class]] localizedStringForKey:@"OK" value:@"OK" table:@"Common"]];
    if (cancel) [a addButtonWithTitle:[[NSBundle bundleForClass:[NSApplication class]] localizedStringForKey:@"Cancel" value:@"Cancel" table:@"Common"]];
    [a beginSheetModalForWindow:window completionHandler:^(NSModalResponse r) { done(r == NSAlertFirstButtonReturn); }];
}
- (void)webView:(WKWebView *)v runJavaScriptAlertPanelWithMessage:(NSString *)m initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(void))done { [self ask:m cancel:false then:^(BOOL ok) { (void)ok; done(); }]; }
- (void)webView:(WKWebView *)v runJavaScriptConfirmPanelWithMessage:(NSString *)m initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(BOOL))done { [self ask:m cancel:true then:done]; }
- (void)webView:(WKWebView *)v runOpenPanelWithParameters:(WKOpenPanelParameters *)p initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(NSArray<NSURL *> *))done {
    if (!console || !eb_speaks()) { done(nil); return; }
    NSOpenPanel *o = [NSOpenPanel openPanel];
    o.allowsMultipleSelection = p.allowsMultipleSelection; o.canChooseDirectories = p.allowsDirectories;
    [o beginSheetModalForWindow:window completionHandler:^(NSModalResponse r) { done(r == NSModalResponseOK ? o.URLs : nil); }];
}
- (void)webView:(WKWebView *)v navigationAction:(WKNavigationAction *)a didBecomeDownload:(WKDownload *)d { d.delegate = self; }
- (void)webView:(WKWebView *)v navigationResponse:(WKNavigationResponse *)r didBecomeDownload:(WKDownload *)d { d.delegate = self; }
- (void)download:(WKDownload *)d decideDestinationUsingResponse:(NSURLResponse *)r suggestedFilename:(NSString *)name completionHandler:(void (^)(NSURL *))done {
    uint8_t dir[PATH_MAX]; int64_t n = eb_folder(2, dir, sizeof dir); NSString *to = nil;
    name = [name stringByReplacingOccurrencesOfString:@"/" withString:@"_"];
    for (int i = 0; n > 0 && i < 10000; i++) {
        to = [ns(dir, (size_t)n) stringByAppendingPathComponent:i ? [NSString stringWithFormat:@"(%d) %@", i, name] : name];
        if (![NSFileManager.defaultManager fileExistsAtPath:to]) break;
    }
    if (to) files[[NSValue valueWithNonretainedObject:d]] = to;
    done(to ? [NSURL fileURLWithPath:to] : nil);
}
- (void)downloadDidFinish:(WKDownload *)d {
    NSValue *k = [NSValue valueWithNonretainedObject:d]; NSString *to = files[k];
    [files removeObjectForKey:k];
    if (!to) return;
    downloaded(to);
    if (eb_speaks()) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:to] ]]; // nothing else says it is there
}
- (void)download:(WKDownload *)d didFailWithError:(NSError *)e resumeData:(NSData *)r { [files removeObjectForKey:[NSValue valueWithNonretainedObject:d]]; [self ask:e.localizedDescription cancel:false then:^(BOOL ok) { (void)ok; }]; }
- (BOOL)windowShouldClose:(NSWindow *)w { say(ident, SAID_CLOSED, nil); return NO; } // the app closes it
@end

// ---- The view ----

static NSString *posting(NSString *s) { return [s stringByReplacingOccurrencesOfString:@"window.chrome.webview.postMessage" withString:@"window.webkit.messageHandlers.eb.postMessage"]; }
static void make_view(EbWeb *w, NSRect at, NSString *script) {
    WKWebViewConfiguration *c = [WKWebViewConfiguration new];
    c.websiteDataStore = WKWebsiteDataStore.nonPersistentDataStore; // nothing of it stays
    c.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;
    c.preferences.javaScriptCanOpenWindowsAutomatically = NO; c.preferences.elementFullscreenEnabled = YES;
    if (w->player) [c setURLSchemeHandler:w forURLScheme:@"ebac"];
    [c.userContentController addScriptMessageHandler:w name:@"eb"];
    if (script.length) [c.userContentController addUserScript:[[WKUserScript alloc] initWithSource:posting(script) injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:NO]];
    w->asks = [NSMutableSet set]; w->files = [NSMutableDictionary dictionary];
    w->view = [[WKWebView alloc] initWithFrame:at configuration:c];
    w->view.navigationDelegate = w; w->view.UIDelegate = w; w->view.allowsLinkPreview = NO;
}
static NSView *metal_view(NSWindow *w) { for (NSView *v in w.contentView.subviews) if ([v isKindOfClass:NSClassFromString(@"UiMetalView")]) return v; return nil; }

// Opens a web view over the window, a pixel in its corner until it is placed. With a url: the player's page, which plays that
// file as ebac://localhost/media. Without: page is HTML to show, and headers a script to run in it.
void eb_web_open(int64_t id, uint64_t host, const uint8_t *page, size_t pn, const uint8_t *url, size_t un, const uint8_t *headers, size_t hn, const uint8_t *mime, size_t mn,
    const uint8_t *dir, size_t dn, uint32_t bg) {
    NSWindow *win = win_of(host); EbWeb *w = [EbWeb new];
    (void)dir; (void)dn; // WebKit keeps its things where the system says, and these leave nothing
    if (!win) { say(id, SAID_FAILED, nil); return; }
    if (!g_webs) g_webs = [NSMutableArray array];
    w->ident = id; w->player = un != 0; w->page = posting(ns(page, pn)); w->url = ns(url, un); w->headers = ns(headers, hn); w->mime = ns(mime, mn);
    if (w->player) w->film = ahead_open(id, w->url.UTF8String, w->headers.UTF8String);
    make_view(w, NSMakeRect(0, 0, 1, 1), w->player ? nil : w->headers);
    w->view.underPageBackgroundColor = [NSColor colorWithSRGBRed:(bg & 255) / 255.0 green:(bg >> 8 & 255) / 255.0 blue:(bg >> 16 & 255) / 255.0 alpha:1];
    [g_webs addObject:w];
    [win.contentView addSubview:w->view];
    if (w->player) [w->view loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:@HOME]]]; else [w->view loadHTMLString:w->page baseURL:nil];
    [win makeFirstResponder:w->view];
}

static void go(EbWeb *w) { NSURL *u = [NSURL URLWithString:w->url]; if (u) [w->view loadRequest:[NSURLRequest requestWithURL:u]]; else say(w->ident, SAID_FAILED, nil); }
// Signs the page in and opens it: `cookies` is the host, the folder, 1 for https, then name=value, a line each. The first one
// is the token, which no script may read.
static void sign_in(EbWeb *w, NSString *cookies) {
    NSArray<NSString *> *l = [cookies componentsSeparatedByString:@"\n"]; NSMutableArray<NSHTTPCookie *> *all = [NSMutableArray array]; int64_t id = w->ident;
    for (NSUInteger i = 3; i < l.count; i++) {
        NSRange eq = [l[i] rangeOfString:@"="];
        if (eq.location == NSNotFound) continue;
        NSMutableDictionary *d = [@{ NSHTTPCookieDomain : l[0], NSHTTPCookiePath : l[1], NSHTTPCookieName : [l[i] substringToIndex:eq.location], NSHTTPCookieValue : [l[i] substringFromIndex:eq.location + 1] } mutableCopy];
        if ([l[2] isEqualToString:@"1"]) d[NSHTTPCookieSecure] = @"TRUE";
        if (i == 3) d[@"HttpOnly"] = @"TRUE";
        NSHTTPCookie *c = [NSHTTPCookie cookieWithProperties:d];
        if (c) [all addObject:c];
    }
    if (!all.count || all.count + 3 != l.count) { say(id, SAID_FAILED, nil); return; }
    __block NSUInteger left = all.count;
    for (NSHTTPCookie *c in all) [w->view.configuration.websiteDataStore.httpCookieStore setCookie:c completionHandler:^{
        EbWeb *it = find(id);
        if (--left || !it) return;
        it->opened = true; go(it);
    }];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{ EbWeb *it = find(id); if (it && !it->opened) say(id, SAID_FAILED, nil); });
}
static void show(NSWindow *w) {
    if (!eb_speaks()) { w.alphaValue = 0; w.ignoresMouseEvents = YES; [w orderFrontRegardless]; return; } // a test run's is not seen
    if ([w isMiniaturized]) [w deminiaturize:nil];
    [w makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
}
// A page of the server in a window of its own, 1280 by 860 in the middle of the app's screen. `base` is where the server is,
// `cookies` as `sign_in` reads them, `script` runs in every page. With an id that is open: that window goes to the page.
void eb_web_window(int64_t id, uint64_t host, const uint8_t *url, size_t un, const uint8_t *base, size_t bn, const uint8_t *title, size_t tn, const uint8_t *cookies, size_t cn,
    const uint8_t *script, size_t sn, const uint8_t *dir, size_t dn) {
    EbWeb *w = find(id); (void)dir; (void)dn;
    if (w) {
        w->url = ns(url, un); w->window.title = ns(title, tn);
        if (w->opened) go(w);
        show(w->window);
        return;
    }
    if (!g_webs) g_webs = [NSMutableArray array];
    w = [EbWeb new];
    w->ident = id; w->console = true; w->url = ns(url, un); w->page = ns(base, bn);
    [g_webs addObject:w];
    if (w->url.length < w->page.length) { say(id, SAID_FAILED, nil); return; }
    NSRect s = (win_of(host).screen ?: NSScreen.mainScreen).visibleFrame; NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    NSSize f = [NSWindow frameRectForContentRect:NSMakeRect(0, 0, 1280, 860) styleMask:mask].size;
    f = NSMakeSize(MIN(f.width, s.size.width), MIN(f.height, s.size.height));
    w->window = [[NSWindow alloc] initWithContentRect:[NSWindow contentRectForFrameRect:NSMakeRect(round(NSMidX(s) - f.width / 2), round(NSMidY(s) - f.height / 2), f.width, f.height) styleMask:mask] styleMask:mask backing:NSBackingStoreBuffered defer:NO];
    w->window.releasedWhenClosed = NO; w->window.title = ns(title, tn); w->window.delegate = w; w->window.minSize = NSMakeSize(400, 300);
    make_view(w, NSMakeRect(0, 0, 100, 100), ns(script, sn));
    w->window.contentView = w->view;
    show(w->window);
    [w->window makeFirstResponder:w->view];
    sign_in(w, ns(cookies, cn));
}

// Puts it over a part of the window, in its pixels. While a video fills the screen the view is in a window of WebKit's.
void eb_web_place(int64_t id, int32_t x, int32_t y, int32_t w, int32_t h) {
    EbWeb *v = find(id); NSView *over = v->view.superview;
    if (!v || v->console || !over || v->view.fullscreenState != WKFullscreenStateNotInFullscreen) return;
    CGFloat k = over.window.backingScaleFactor, all = over.bounds.size.height; NSRect r = NSMakeRect(x / k, y / k, MAX(w, 1) / k, MAX(h, 1) / k);
    if (!over.flipped) r.origin.y = all - NSMaxY(r);
    if (!NSEqualRects(r, v->view.frame)) v->view.frame = r;
}
void eb_web_script(int64_t id, const uint8_t *js, size_t n) { [find(id)->view evaluateJavaScript:posting(ns(js, n)) completionHandler:nil]; }

// Let go: out of sight at once, gone a moment later, as the original did.
void eb_web_close(int64_t id) {
    EbWeb *w = find(id);
    if (!w) return;
    [g_webs removeObject:w];
    ahead_close(w->film); eb_cancel(id); ahead_drop(w->film); w->film = NULL;
    [w->asks removeAllObjects];
    NSWindow *over = w->view.window; bool full = w->view.fullscreenState != WKFullscreenStateNotInFullscreen;
    [w->view pauseAllMediaPlaybackWithCompletionHandler:nil];
    if (full) [w->view closeAllMediaPresentationsWithCompletionHandler:nil];
    if (w->console) { if (w->window.attachedSheet) [w->window endSheet:w->window.attachedSheet]; [w->window orderOut:nil]; }
    else {
        NSResponder *f = over.firstResponder;
        if (!full && [f isKindOfClass:[NSView class]] && [(NSView *)f isDescendantOf:w->view]) [over makeFirstResponder:metal_view(over)];
        w->view.hidden = YES;
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (full ? 1500 : 500) * (int64_t)NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        WKUserContentController *c = w->view.configuration.userContentController;
        [c removeScriptMessageHandlerForName:@"eb"]; [c removeAllUserScripts];
        w->view.navigationDelegate = nil; w->view.UIDelegate = nil; w->window.delegate = nil;
        [w->view stopLoading]; [w->view removeFromSuperview];
        [w->window close];
        w->view = nil; w->window = nil;
    });
}
