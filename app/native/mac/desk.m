// The app among the Mac's things: its menus, notifications, the count on the Dock's icon, other programs, file dialogs,
// windows of their own processes, starting with the system.
#import "eb.h"
#import <UserNotifications/UserNotifications.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <crt_externs.h>

#define NAME @"EBAChat" // what people read

NSString *app_id(void) { return NSBundle.mainBundle.bundleIdentifier ?: @"br.com.ebaconline.messenger.blood"; }
const char *run_dir(void) {
    static char d[PATH_MAX]; // the user's own, on this computer alone
    if (!d[0]) { size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, d, sizeof d); if (!n || n > sizeof d) strcpy(d, "/tmp"); for (n = strlen(d); n > 1 && d[n - 1] == '/';) d[--n] = 0; }
    return d;
}

// ---------------------------------------------------------------- what the system calls

@interface EbDesk : NSObject <UNUserNotificationCenterDelegate>
@end
static EbDesk *g_desk; static atomic_int g_blocked;
static UNUserNotificationCenter *notes(void) { return NSBundle.mainBundle.bundleIdentifier ? UNUserNotificationCenter.currentNotificationCenter : nil; } // a program outside a bundle has none
static EbDesk *desk(void) { if (!g_desk) { g_desk = [EbDesk new]; notes().delegate = g_desk; } return g_desk; }
@implementation EbDesk
- (void)userNotificationCenter:(UNUserNotificationCenter *)c didReceiveNotificationResponse:(UNNotificationResponse *)r withCompletionHandler:(void (^)(void))done {
    NSString *post = r.notification.request.content.userInfo[@"id"];
    if ([r.actionIdentifier isEqualToString:UNNotificationDefaultActionIdentifier]) eb_push_text(EB_TOAST, 0, 1, post.UTF8String ?: "");
    done();
}
// The app says itself when a message needs no notification: one it did send is shown over its window too.
- (void)userNotificationCenter:(UNUserNotificationCenter *)c willPresentNotification:(UNNotification *)n withCompletionHandler:(void (^)(UNNotificationPresentationOptions))done { done(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList); }
- (void)observeValueForKeyPath:(NSString *)k ofObject:(id)o change:(NSDictionary<NSKeyValueChangeKey, id> *)c context:(void *)x { eb_push(EB_CLOCK, 0, 2, 0, 0, NULL, 0); }
- (void)settings:(id)sender { (void)sender; eb_push(EB_TRAY, 0, 4, 0, 0, NULL, 0); }
@end

// What a second start says to the first; whoever starts a program brings it to the front here.
char *copy_words(void) {
    blood_mac_setup(files_dragged, g_popout || !eb_speaks());
    if (!g_popout && eb_speaks()) (void)desk(); // the click that started the app comes as soon as the window toolkit does
    return strdup("show:");
}

// ---------------------------------------------------------------- menus

// The words in the user's language, in the order of `mac_menu` in app/chat/desktop.blood.
enum { M_SETTINGS, M_SERVICES, M_HIDE, M_OTHERS, M_ALL, M_QUIT, M_EDIT, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_SELECT, M_WINDOW, M_MINIMIZE, M_ZOOM, M_FULL, M_CLOSE, M_WORDS };
static NSMenuItem *entry(NSMenu *m, NSString *title, SEL what, NSString *key, NSEventModifierFlags more) {
    NSMenuItem *i = [m addItemWithTitle:title action:what keyEquivalent:key];
    if (key.length) i.keyEquivalentModifierMask = NSEventModifierFlagCommand | more;
    return i;
}
static NSMenu *top(NSMenu *bar, NSString *title) { NSMenu *m = [[NSMenu alloc] initWithTitle:title]; [bar addItemWithTitle:title action:NULL keyEquivalent:@""].submenu = m; return m; }
void eb_tray_menu(const uint8_t *s, size_t n) {
    static NSString *had; NSString *all = ns(s, n); NSArray<NSString *> *w = [all componentsSeparatedByString:@"\n"];
    if (!NSApp || w.count < M_WORDS || [all isEqualToString:had]) return;
    had = all;
    NSMenu *bar = [NSMenu new], *app = top(bar, NAME), *edit = top(bar, w[M_EDIT]), *win = top(bar, w[M_WINDOW]), *services = [NSMenu new];
    if (!g_popout) { entry(app, [w[M_SETTINGS] stringByAppendingString:@"…"], @selector(settings:), @",", 0).target = desk(); [app addItem:NSMenuItem.separatorItem]; }
    entry(app, w[M_SERVICES], NULL, @"", 0).submenu = services;
    [app addItem:NSMenuItem.separatorItem];
    entry(app, w[M_HIDE], @selector(hide:), @"h", 0);
    entry(app, w[M_OTHERS], @selector(hideOtherApplications:), @"h", NSEventModifierFlagOption);
    entry(app, w[M_ALL], @selector(unhideAllApplications:), @"", 0);
    [app addItem:NSMenuItem.separatorItem];
    entry(app, w[M_QUIT], @selector(terminate:), @"q", 0);
    entry(edit, w[M_UNDO], @selector(undo:), @"z", 0);
    entry(edit, w[M_REDO], @selector(redo:), @"z", NSEventModifierFlagShift);
    [edit addItem:NSMenuItem.separatorItem];
    entry(edit, w[M_CUT], @selector(cut:), @"x", 0);
    entry(edit, w[M_COPY], @selector(copy:), @"c", 0);
    entry(edit, w[M_PASTE], @selector(paste:), @"v", 0);
    entry(edit, w[M_SELECT], @selector(selectAll:), @"a", 0);
    entry(win, w[M_MINIMIZE], @selector(performMiniaturize:), @"m", 0);
    entry(win, w[M_ZOOM], @selector(performZoom:), @"", 0);
    entry(win, w[M_FULL], @selector(toggleFullScreen:), @"f", NSEventModifierFlagControl);
    [win addItem:NSMenuItem.separatorItem];
    entry(win, w[M_CLOSE], @selector(performClose:), @"w", 0);
    NSApp.mainMenu = bar; NSApp.servicesMenu = services; NSApp.windowsMenu = win;
    blood_mac_edit_menu((__bridge void *)edit);
}

// ---------------------------------------------------------------- notifications, the Dock

static void ask_blocked(void) { [notes() getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *s) { g_blocked = s.authorizationStatus == UNAuthorizationStatusDenied; }]; }
void eb_toast(const uint8_t *id, size_t in, const uint8_t *group, size_t gn, const uint8_t *title, size_t tn, const uint8_t *body, size_t bn) {
    if (!eb_speaks()) return;
    UNMutableNotificationContent *c = [UNMutableNotificationContent new]; NSString *post = ns(id, in);
    (void)desk();
    c.title = ns(title, tn); c.body = ns(body, bn); c.threadIdentifier = ns(group, gn); c.userInfo = @{ @"id" : post }; // no sound: the app plays its own
    [notes() addNotificationRequest:[UNNotificationRequest requestWithIdentifier:post.length ? post : NSUUID.UUID.UUIDString content:c trigger:nil] withCompletionHandler:^(NSError *e) {
        if (e) fprintf(stderr, "notification: %s\n", e.localizedDescription.UTF8String);
    }];
}
void eb_toast_clear(const uint8_t *group, size_t n) {
    NSString *g = ns(group, n); UNUserNotificationCenter *c = eb_speaks() ? notes() : nil;
    [c getDeliveredNotificationsWithCompletionHandler:^(NSArray<UNNotification *> *all) {
        NSMutableArray<NSString *> *gone = [NSMutableArray array];
        for (UNNotification *x in all) if ([x.request.content.threadIdentifier isEqualToString:g]) [gone addObject:x.request.identifier];
        if (gone.count) [c removeDeliveredNotificationsWithIdentifiers:gone];
    }];
}
int32_t eb_toasts_blocked(void) { return g_blocked; }

void eb_badge(const uint8_t *label, size_t ln, const uint8_t *tip, size_t tn, int32_t state, int32_t pop) {
    (void)tip; (void)tn; (void)state; (void)pop;
    if (eb_speaks() && !g_popout) NSApp.dockTile.badgeLabel = ln ? ns(label, ln) : nil;
}
void eb_badge_again(void) {}
int32_t eb_tray_up(void) { return !g_popout; } // the Dock's icon brings a hidden window back
void desk_flash(bool on) {
    static NSInteger asked;
    if (asked) { [NSApp cancelUserAttentionRequest:asked]; asked = 0; }
    if (on && eb_speaks()) asked = [NSApp requestUserAttention:NSInformationalRequest]; // jumps once
}

// ---------------------------------------------------------------- starting with the system

static NSString *agent_path(void) { return [NSHomeDirectory() stringByAppendingFormat:@"/Library/LaunchAgents/%@.plist", app_id()]; }
static int agent_put(void) {
    NSString *exe = @(exe_path()), *p = agent_path(); NSError *e = nil;
    if (!exe.length || [exe containsString:@"/AppTranslocation/"]) return EACCES; // run from where it was downloaded, it has a new place each time
    NSData *d = [NSPropertyListSerialization dataWithPropertyList:@{ @"Label" : app_id(), @"ProgramArguments" : @[ exe, @"--autostart" ], @"RunAtLoad" : @YES, @"LimitLoadToSessionType" : @"Aqua", @"ProcessType" : @"Interactive" } format:NSPropertyListXMLFormat_v1_0 options:0 error:&e];
    if ([d isEqual:[NSData dataWithContentsOfFile:p]]) return 0;
    return d && file_put(p.fileSystemRepresentation, d.bytes, d.length) ? 0 : errno ? errno : EIO;
}
// -1 asks, 0 turns off, 1 turns on. Answers 1 on, 0 off, or minus the system's error.
int32_t eb_autostart(int32_t set) {
    const char *p = agent_path().fileSystemRepresentation;
    if (set < 0) return !access(p, F_OK);
    if (!eb_is_main_copy()) return -EACCES;
    errno = 0;
    if (set) { int e = agent_put(); return e ? -e : 1; }
    return !unlink(p) || errno == ENOENT ? 0 : -errno;
}
int32_t eb_shortcut(int32_t on) { (void)on; return 0; }

// ---------------------------------------------------------------- what else the system tells

int32_t eb_dark_system(void) { return [[NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]] isEqualToString:NSAppearanceNameDarkAqua]; }
int32_t eb_click_ms(void) { return (int32_t)(NSEvent.doubleClickInterval * 1000.0); }
int32_t eb_animations(void) { return !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion; }

static NSMutableArray *g_watches; // kept: a source let go stops
static void watch(dispatch_source_type_t type, uintptr_t what, unsigned long mask, void (^fn)(dispatch_source_t s)) {
    dispatch_source_t s = dispatch_source_create(type, what, mask, dispatch_get_main_queue()); __weak dispatch_source_t weak = s;
    if (!s) return;
    if (!g_watches) g_watches = [NSMutableArray array];
    [g_watches addObject:s];
    dispatch_source_set_event_handler(s, ^{ dispatch_source_t me = weak; if (me) fn(me); });
    dispatch_resume(s);
}
static void watch_end(dispatch_source_t s) { dispatch_source_cancel(s); [g_watches removeObject:s]; }
static void watch_inbox(int fd) {
    watch(DISPATCH_SOURCE_TYPE_READ, (uintptr_t)fd, 0, ^(dispatch_source_t s) {
        char b[8192]; (void)s;
        while (inbox_read(fd, b, sizeof b)) { if (!strncmp(b, "show:", 5)) eb_push(EB_TRAY, 0, 1, 0, 0, NULL, 0); else eb_push_text(EB_TRAY, 0, 3, b); }
    });
}
void eb_shell_start(const uint8_t *pic, size_t n) {
    (void)pic; (void)n;
    if (eb_is_main_copy() && !g_popout && eb_speaks()) {
        if (eb_autostart(-1) == 1) eb_autostart(1); // the app may have been moved
        [notes() requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionSound | UNAuthorizationOptionBadge completionHandler:^(BOOL ok, NSError *e) {
            (void)ok; if (e) fprintf(stderr, "notifications: %s\n", e.localizedDescription.UTF8String);
            ask_blocked();
        }];
    }
    [NSApp addObserver:desk() forKeyPath:@"effectiveAppearance" options:0 context:NULL];
    void (^on)(NSNotificationCenter *, NSNotificationName, void (^)(void)) = ^(NSNotificationCenter *c, NSNotificationName name, void (^what)(void)) { [c addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *x) { (void)x; what(); }]; };
    void (^clock)(void) = ^{ [NSTimeZone resetSystemTimeZone]; tzset(); eb_push(EB_CLOCK, 0, 0, 0, 0, NULL, 0); };
    NSNotificationCenter *here = NSNotificationCenter.defaultCenter, *work = NSWorkspace.sharedWorkspace.notificationCenter;
    on(here, NSSystemClockDidChangeNotification, clock);
    on(here, NSSystemTimeZoneDidChangeNotification, clock);
    on(here, NSApplicationDidBecomeActiveNotification, ^{ if (eb_speaks()) ask_blocked(); });
    on(work, NSWorkspaceDidWakeNotification, ^{ eb_push(EB_CLOCK, 0, 1, 0, 0, NULL, 0); });
    on(work, NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification, ^{ eb_push(EB_CLOCK, 0, 2, 0, 0, NULL, 0); });
    copies_watch(watch_inbox);
}
void eb_shell_stop(void) { copies_stop(); } // the notifications stay: a click on one starts the app

// ---------------------------------------------------------------- other programs

// Opens an address or a file the system's way, or shows the file in its folder.
int32_t eb_open(const uint8_t *what, size_t n, int32_t reveal) {
    // A hidden test run opens nothing on the user's screen: it says what it would open.
    if (getenv("EB_HIDDEN")) { fprintf(stderr, "open: %.*s\n", (int)n, (const char *)what); return 1; }
    NSString *s = ns(what, n); NSWorkspace *w = NSWorkspace.sharedWorkspace;
    if ([s hasPrefix:@"/"]) {
        NSURL *u = [NSURL fileURLWithPath:s];
        if (!reveal) return [w openURL:u];
        [w activateFileViewerSelectingURLs:@[ u ]];
        return 1;
    }
    NSURL *u = [NSURL URLWithString:s];
    if (!u) {
        NSMutableCharacterSet *plain = [NSCharacterSet.URLQueryAllowedCharacterSet mutableCopy];
        [plain addCharactersInString:@"#%"];
        NSString *e = [s stringByAddingPercentEncodingWithAllowedCharacters:plain];
        u = e ? [NSURL URLWithString:e] : nil;
    }
    return u && [w openURL:u];
}
// Another copy of this program with these arguments; answers its process, 0 when it did not start.
int64_t eb_spawn(const uint8_t *args, size_t n) {
    char *all = dup8(args, n), *v[64], *save = NULL; int k = 0; pid_t pid = 0;
    if (!all) return 0;
    v[k++] = (char *)exe_path();
    for (char *a = strtok_r(all, " ", &save); a && k < 63; a = strtok_r(NULL, " ", &save)) v[k++] = a;
    v[k] = NULL;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 140000
    if (@available(macOS 14.0, *)) [NSApp yieldActivationToApplicationWithBundleIdentifier:app_id()]; // its window may come to the front
#endif
    int e = posix_spawn(&pid, v[0], NULL, NULL, v, *_NSGetEnviron());
    free(all);
    if (e) { fprintf(stderr, "%s: %s\n", exe_path(), strerror(e)); return 0; }
    watch(DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)pid, DISPATCH_PROC_EXIT, ^(dispatch_source_t s) { waitpid(pid, NULL, WNOHANG); watch_end(s); });
    return pid;
}
// Closes this window once that process is gone.
int32_t eb_close_after(int64_t pid) {
    if (pid <= 0) return 0;
    watch(DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)pid, DISPATCH_PROC_EXIT, ^(dispatch_source_t s) { watch_end(s); eb_push_text(EB_TRAY, 0, 3, "quit"); });
    return !kill((pid_t)pid, 0) || errno == EPERM;
}

// ---------------------------------------------------------------- the file dialogs

// The answer is a request's: its "headers" are the paths, one a line.
static void pick(int64_t id, uint64_t host, NSSavePanel *p) {
    void (^done)(NSModalResponse) = ^(NSModalResponse r) {
        Buf b = { 0 };
        if (r == NSModalResponseOK) for (NSURL *u in [p isKindOfClass:[NSOpenPanel class]] ? ((NSOpenPanel *)p).URLs : p.URL ? @[ p.URL ] : @[]) if (u.path) path_add(&b, u.path);
        eb_push(EB_HTTP, id, 200, 0, (int64_t)b.len, b.p, b.len);
    };
    NSWindow *w = win_of(host);
    if (!eb_speaks()) done(NSModalResponseCancel); // nobody sees a test run's dialog
    else if ([w isVisible] && !w.attachedSheet) [p beginSheetModalForWindow:w completionHandler:done];
    else [p beginWithCompletionHandler:done];
}
void eb_pick_files(int64_t id, uint64_t host, int32_t many) { NSOpenPanel *p = [NSOpenPanel openPanel]; p.allowsMultipleSelection = many != 0; pick(id, host, p); }
void eb_save_as(int64_t id, uint64_t host, const uint8_t *dir, size_t dn, const uint8_t *name, size_t nn) {
    NSSavePanel *p = [NSSavePanel savePanel]; NSString *f = ns(name, nn);
    p.nameFieldStringValue = f.length > 250 ? [f substringToIndex:250] : f; p.canCreateDirectories = YES;
    if (dn) p.directoryURL = [NSURL fileURLWithPath:ns(dir, dn) isDirectory:YES];
    pick(id, host, p);
}
void eb_no_window(void) {
    NSAlert *a = [NSAlert new];
    a.messageText = NAME; a.informativeText = @"The window could not be opened: this Mac's graphics do not support Metal.";
    fprintf(stderr, "%s\n", a.informativeText.UTF8String);
    if (eb_speaks()) { [NSApp activateIgnoringOtherApps:YES]; [a runModal]; }
}
