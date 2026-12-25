// Sounds, spelling, the token, a video's poster.
#import "eb.h"
#import <objc/runtime.h>

// ---------------------------------------------------------------- a notification's sound

void eb_sound(const uint8_t *name, size_t n) {
    static NSSound *playing; // the next one cuts it
    char *s = eb_speaks() ? dup8(name, n) : NULL; Buf f = { 0 };
    if (s && asset_get(s, &f)) { [playing stop]; playing = [[NSSound alloc] initWithData:[NSData dataWithBytes:f.p length:f.len]]; [playing play]; }
    free(f.p); free(s);
}

// ---------------------------------------------------------------- a video's poster

// The Mac's own player shows videos in the web view; only the poster is FFmpeg's, as everywhere. EB_NO_FILM: it could not be built.
#ifdef EB_NO_FILM
FilmLib FILM;
#else
FilmLib FILM = { .poster = film_poster, .free = film_free, .ok = true };
#endif
bool film_ready(void) { return FILM.ok; }
void eb_film_open(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, int32_t w, int32_t h) { (void)id; (void)u; (void)un; (void)hd; (void)hn; (void)w; (void)h; }
void eb_film_do(int64_t id, int32_t what, double a) { (void)id; (void)what; (void)a; }
void eb_film_box(int64_t id, int32_t w, int32_t h) { (void)id; (void)w; (void)h; }
void eb_film_close(int64_t id) { (void)id; }

// ---------------------------------------------------------------- spelling

// The system's checker in the languages the user has set up, with the words they taught it; its own process answers, on the
// main thread at once.
static NSString *clean(const uint8_t *word, size_t n) { return [ns(word, n) stringByReplacingOccurrencesOfString:@"\n" withString:@" "]; }
int32_t eb_spell_ok(const uint8_t *word, size_t n) {
    NSString *w = clean(word, n);
    return ![NSSpellChecker.sharedSpellChecker checkString:w range:NSMakeRange(0, w.length) types:NSTextCheckingTypeSpelling options:nil inSpellDocumentWithTag:0 orthography:NULL wordCount:NULL].count;
}
// What the user's languages have words for, English after them.
static NSArray<NSString *> *languages(void) {
    NSArray<NSString *> *there = NSSpellChecker.sharedSpellChecker.availableLanguages; NSMutableArray<NSString *> *out = [NSMutableArray array];
    for (NSString *tag in [NSLocale.preferredLanguages arrayByAddingObject:@"en"]) {
        NSString *full = [tag stringByReplacingOccurrencesOfString:@"-" withString:@"_"], *base = [full componentsSeparatedByString:@"_"].firstObject, *l = [there containsObject:full] ? full : base; // "pt-BR" is "pt_BR" to it, "en-US" just "en"
        if (out.count < 6 && [there containsObject:l] && ![out containsObject:l]) [out addObject:l];
    }
    return out;
}
static bool cyrillic(NSString *s) { return [s rangeOfCharacterFromSet:[NSCharacterSet characterSetWithRange:NSMakeRange(0x400, 0x100)]].location != NSNotFound; }
int64_t eb_spell_suggest(const uint8_t *word, size_t n, uint8_t *out, size_t cap) {
    NSString *w = clean(word, n); NSMutableOrderedSet<NSString *> *all = [NSMutableOrderedSet orderedSet]; size_t at = 0;
    // The Russian dictionary offers Russian words for an English typo: only the word's own alphabet is a fix for it.
    for (NSString *l in languages()) for (NSString *g in [NSSpellChecker.sharedSpellChecker guessesForWordRange:NSMakeRange(0, w.length) inString:w language:l inSpellDocumentWithTag:0]) if (![g isEqualToString:w] && cyrillic(g) == cyrillic(w)) [all addObject:g];
    for (NSString *g in all) { const char *s = g.UTF8String; size_t k = strlen(s); if (at + k + 1 > cap) break; memcpy(out + at, s, k); out[at + k] = '\n'; at += k + 1; }
    return (int64_t)at;
}
void eb_spell_add(const uint8_t *word, size_t n) { NSString *w = clean(word, n); if (w.length) [NSSpellChecker.sharedSpellChecker learnWord:w]; }

// ---------------------------------------------------------------- Writing Tools

// From macOS 15.2, with Apple Intelligence on. What Xcode's headers may not have yet is told here and looked for by name.
@protocol EbNew
+ (NSArray<NSMenuItem *> *)writingToolsItems;
+ (BOOL)isWritingToolsAvailable;
- (id)initWithDelegate:(id)d;
- (id)initWithAttributedString:(NSAttributedString *)s range:(NSRange)r;
@property NSInteger preferredBehavior;
@property NSUInteger preferredResultOptions;
@property (strong) id writingToolsCoordinator;
@end
// The menu's title, then a line "tag\ttitle" for each tool and an empty one between groups, in the system's language.
int64_t eb_tools_list(uint8_t *out, size_t cap) {
    if (![NSMenuItem respondsToSelector:@selector(writingToolsItems)]) return 0;
    NSMenuItem *top = [(Class<EbNew>)NSMenuItem.class writingToolsItems].firstObject; NSMutableString *s = [NSMutableString string]; bool gap = false, any = false;
    for (NSMenuItem *i in top.submenu.itemArray) {
        if (i.separatorItem) { gap = any; continue; }
        [s appendFormat:@"%@\n%ld\t%@", gap ? @"\n" : @"", (long)i.tag, i.title]; gap = false; any = true;
    }
    const char *all = any ? [top.title stringByAppendingString:s].UTF8String : ""; size_t n = strlen(all);
    if (n > cap) return 0;
    memcpy(out, all, n); return (int64_t)n;
}
// A message box's text while a tool works on it. The limited behaviour is the system's own panel: of the delegate it needs the
// text and to be told what to write, the rest is for the animations of the other one.
@interface EbTools : NSObject { @public NSMutableString *text; NSRange range; int64_t box; }
@end
@implementation EbTools
- (void)writingToolsCoordinator:(id)c requestsContextsForScope:(NSInteger)scope completion:(void (^)(NSArray *))done {
    id one = [(id<EbNew>)[NSClassFromString(@"NSWritingToolsCoordinatorContext") alloc] initWithAttributedString:[[NSAttributedString alloc] initWithString:text] range:range];
    done(one ? @[one] : @[]);
}
- (void)writingToolsCoordinator:(id)c replaceRange:(NSRange)r inContext:(id)x proposedText:(NSAttributedString *)s reason:(NSInteger)why animationParameters:(id)a completion:(void (^)(NSAttributedString *))done {
    if (!s || r.location > text.length || r.length > text.length - r.location) { done(nil); return; }
    size_t from = [[text substringToIndex:r.location] lengthOfBytesUsingEncoding:NSUTF8StringEncoding], n = [[text substringWithRange:r] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    [text replaceCharactersInRange:r withString:s.string];
    const char *u = s.string.UTF8String; size_t len = strlen(u); uint8_t *copy = malloc(len + 1);
    if (copy) { memcpy(copy, u, len + 1); eb_push(EB_TOOLS, box, (int64_t)from, (int64_t)(from + n), 0, copy, len); }
    done(s);
}
- (void)writingToolsCoordinator:(id)c selectRanges:(NSArray *)r inContext:(id)x completion:(void (^)(void))done { done(); }
- (void)writingToolsCoordinator:(id)c requestsBoundingBezierPathsForRange:(NSRange)r inContext:(id)x completion:(void (^)(NSArray *))done { done(@[]); }
- (void)writingToolsCoordinator:(id)c requestsUnderlinePathsForRange:(NSRange)r inContext:(id)x completion:(void (^)(NSArray *))done { done(@[]); }
- (void)writingToolsCoordinator:(id)c prepareForTextAnimation:(NSInteger)a forRange:(NSRange)r inContext:(id)x completion:(void (^)(void))done { done(); }
- (void)writingToolsCoordinator:(id)c finishTextAnimation:(NSInteger)a forRange:(NSRange)r inContext:(id)x completion:(void (^)(void))done { done(); }
- (void)writingToolsCoordinator:(id)c requestsPreviewForTextAnimation:(NSInteger)a ofRange:(NSRange)r inContext:(id)x completion:(void (^)(NSArray *))done { done(nil); }
- (void)writingToolsCoordinator:(id)c requestsPreviewForRect:(NSRect)r inContext:(id)x completion:(void (^)(id))done { done(nil); }
@end
// Opens tool `tag` for the text of input `box`, on its bytes a..b.
void eb_tools_open(int64_t tag, int64_t box, const uint8_t *s, size_t n, int64_t a, int64_t b) {
    static EbTools *tools; Class kind = NSClassFromString(@"NSWritingToolsCoordinator"); NSView *view = (NSView *)NSApp.keyWindow.firstResponder;
    if (!kind || ![(Class<EbNew>)kind isWritingToolsAvailable] || ![view isKindOfClass:NSClassFromString(@"UiMetalView")] || a < 0 || b < a || (size_t)b > n) return;
    if (!tools) {
        tools = [EbTools new];
        Protocol *p = objc_getProtocol("NSWritingToolsCoordinatorDelegate");
        if (p) class_addProtocol(EbTools.class, p);
    }
    tools->text = [ns(s, n) mutableCopy]; tools->box = box;
    size_t from = ns(s, (size_t)a).length; tools->range = NSMakeRange(from, ns(s, (size_t)b).length - from);
    id<EbNew> host = (id<EbNew>)view;
    if (!host.writingToolsCoordinator) {
        id<EbNew> c = [(id<EbNew>)[kind alloc] initWithDelegate:tools];
        c.preferredBehavior = 2; // limited
        c.preferredResultOptions = 1; // plain text
        host.writingToolsCoordinator = c;
    }
    NSMenuItem *from_menu = [NSMenuItem new]; from_menu.tag = tag; // the tool is read off the sender
    [NSApp sendAction:@selector(showWritingTools:) to:nil from:from_menu];
}

// ---------------------------------------------------------------- the token

// It stays in the session's file, as in the Rust client: the Keychain ties an entry to the program's signature, and one
// that is signed anew with every build would be asked for the password each time.
int64_t eb_cred_get(const uint8_t *acc, size_t an, uint8_t *out, size_t n) { (void)acc; (void)an; (void)out; (void)n; return 0; }
int32_t eb_cred_put(const uint8_t *acc, size_t an, const uint8_t *s, size_t n) { (void)acc; (void)an; (void)s; (void)n; return 0; }
