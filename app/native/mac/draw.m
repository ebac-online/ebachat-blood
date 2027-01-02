// Pictures, SVG, PDF pages and emoji by the Mac's own means: ImageIO, AppKit, PDFKit, CoreText. Everything is drawn into plain
// memory, on any thread; what these can't make sense of gives no picture.
#import "eb.h"
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>
#import <Quartz/Quartz.h>

#define KEY(k) (__bridge NSString *)(k)
static CGColorSpaceRef srgb(void) { static CGColorSpaceRef c; static dispatch_once_t once; dispatch_once(&once, ^{ c = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); }); return c; }
// Draws over w×h RGBA at px; its colours are multiplied by their alpha until `straight`.
static CGContextRef over(uint8_t *px, uint32_t w, uint32_t h) CF_RETURNS_RETAINED;
static CGContextRef over(uint8_t *px, uint32_t w, uint32_t h) {
    memset(px, 0, (size_t)w * h * 4);
    CGContextRef c = CGBitmapContextCreate(px, w, h, 8, (size_t)w * 4, srgb(), (uint32_t)kCGImageAlphaPremultipliedLast | (uint32_t)kCGBitmapByteOrder32Big);
    if (c) CGContextSetInterpolationQuality(c, kCGInterpolationHigh);
    return c;
}
static void straight(uint8_t *p, size_t n) {
    for (; n--; p += 4) { uint32_t a = p[3]; if (a && a < 255) for (int i = 0; i < 3; i++) { uint32_t v = (p[i] * 255u + a / 2) / a; p[i] = (uint8_t)(v < 255 ? v : 255); } }
}
static bool draw(CGImageRef i, uint8_t *px, uint32_t w, uint32_t h) {
    CGContextRef c = i ? over(px, w, h) : NULL;
    if (!c) return false;
    CGContextDrawImage(c, CGRectMake(0, 0, w, h), i);
    CGContextRelease(c); straight(px, (size_t)w * h);
    return true;
}
static CGImageRef image(const uint8_t *rgba, uint32_t w, uint32_t h, bool alpha) CF_RETURNS_RETAINED;
static CGImageRef image(const uint8_t *rgba, uint32_t w, uint32_t h, bool alpha) { // the pixels stay the caller's
    CGDataProviderRef d = CGDataProviderCreateWithData(NULL, rgba, (size_t)w * h * 4, NULL);
    CGImageRef i = d ? CGImageCreate(w, h, 8, 32, (size_t)w * 4, srgb(), (uint32_t)(alpha ? kCGImageAlphaLast : kCGImageAlphaNoneSkipLast) | (uint32_t)kCGBitmapByteOrder32Big, d, NULL, true, kCGRenderingIntentDefault) : NULL;
    CGDataProviderRelease(d);
    return i;
}
bool resize(const uint8_t *src, uint32_t W, uint32_t H, uint8_t *dst, uint32_t w, uint32_t h) {
    if (W == w && H == h) { memcpy(dst, src, (size_t)w * h * 4); return true; }
    CGImageRef i = image(src, W, H, true); bool ok = draw(i, dst, w, h);
    CGImageRelease(i);
    return ok;
}

// ---------------------------------------------------------------- pictures

static CGImageSourceRef source(const uint8_t *p, size_t n) CF_RETURNS_RETAINED;
static CGImageSourceRef source(const uint8_t *p, size_t n) { return CGImageSourceCreateWithData((__bridge CFDataRef)[NSData dataWithBytesNoCopy:(void *)p length:n freeWhenDone:NO], NULL); }
static uint32_t number(NSDictionary *d, CFStringRef k) { return [d[KEY(k)] unsignedIntValue]; }
bool still(const uint8_t *p, size_t n, Fit *f, uint8_t **out) {
    @autoreleasepool {
        CGImageSourceRef s = source(p, n); CGImageRef i = NULL; bool ok = false;
        NSDictionary *about = s ? CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(s, 0, NULL)) : nil;
        // The caller turns a JPEG itself; the others (a phone's HEIC) are turned here.
        uint32_t turn = f->jpeg ? 1 : number(about, kCGImagePropertyOrientation), W = number(about, kCGImagePropertyPixelWidth), H = number(about, kCGImagePropertyPixelHeight);
        f->W = turn > 4 ? H : W; f->H = turn > 4 ? W : H;
        if (W && H && W <= MAX_SIDE * 4 && H <= MAX_SIDE * 4 && (f->jpeg || (W <= MAX_SIDE && H <= MAX_SIDE && (uint64_t)W * H <= MAX_PIXELS)) && fit(f)) {
            // Twice as big as it is wanted, by the reader itself, which skips what it can; the last step is the smooth one.
            uint32_t big = 2 * (f->w > f->h ? f->w : f->h), whole = W > H ? W : H;
            i = CGImageSourceCreateThumbnailAtIndex(s, 0, (__bridge CFDictionaryRef)@{ KEY(kCGImageSourceCreateThumbnailFromImageAlways) : @YES, KEY(kCGImageSourceCreateThumbnailWithTransform) : @(turn > 1), KEY(kCGImageSourceThumbnailMaxPixelSize) : @(big < whole ? big : whole), KEY(kCGImageSourceShouldCache) : @NO });
            uint8_t *px = i ? malloc(4 + (size_t)f->w * f->h * 4) : NULL;
            if (px && (ok = draw(i, px + 4, f->w, f->h))) *out = px; else free(px);
        }
        CGImageRelease(i);
        if (s) CFRelease(s);
        return ok;
    }
}

struct Webp { CGImageSourceRef s; uint32_t W, H, frames, at; uint8_t *px; };
bool webp_there(void) { return true; }
Webp *webp_open(const uint8_t *p, size_t n, uint32_t *W, uint32_t *H, uint32_t *frames) {
    Webp *w = calloc(1, sizeof(Webp));
    if (!w) return NULL;
    @autoreleasepool {
        w->s = source(p, n);
        size_t k = w->s ? CGImageSourceGetCount(w->s) : 0; NSDictionary *about = k ? CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(w->s, 0, NULL)) : nil;
        w->frames = (uint32_t)(k < UINT32_MAX ? k : UINT32_MAX); w->W = number(about, kCGImagePropertyPixelWidth); w->H = number(about, kCGImagePropertyPixelHeight);
    }
    if (!w->frames || !w->W || !w->H) { webp_close(w); return NULL; }
    *W = w->W; *H = w->H; *frames = w->frames;
    return w;
}
uint32_t webp_delay(Webp *w, uint32_t frame) {
    @autoreleasepool {
        NSDictionary *about = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(w->s, frame, NULL)), *d = about[KEY(kCGImagePropertyWebPDictionary)];
        return (uint32_t)([d[KEY(kCGImagePropertyWebPUnclampedDelayTime)] ?: d[KEY(kCGImagePropertyWebPDelayTime)] doubleValue] * 1000 + 0.5);
    }
}
bool webp_next(Webp *w, uint8_t **px) {
    if (w->at >= w->frames || (!w->px && !(w->px = malloc((size_t)w->W * w->H * 4)))) return false;
    @autoreleasepool {
        CGImageRef i = CGImageSourceCreateImageAtIndex(w->s, w->at, (__bridge CFDictionaryRef)@{ KEY(kCGImageSourceShouldCache) : @NO }); bool ok = draw(i, w->px, w->W, w->H);
        CGImageRelease(i);
        if (!ok) return false;
    }
    w->at++; *px = w->px;
    return true;
}
void webp_rewind(Webp *w) { w->at = 0; }
void webp_close(Webp *w) { if (w->s) CFRelease(w->s); free(w->px); free(w); }

static bool make(const uint8_t *rgba, uint32_t w, uint32_t h, bool jpeg, Buf *to) {
    @autoreleasepool {
        CGImageRef i = image(rgba, w, h, !jpeg); NSMutableData *d = [NSMutableData data];
        CGImageDestinationRef o = i ? CGImageDestinationCreateWithData((__bridge CFMutableDataRef)d, jpeg ? CFSTR("public.jpeg") : CFSTR("public.png"), 1, NULL) : NULL;
        if (o) CGImageDestinationAddImage(o, i, jpeg ? (__bridge CFDictionaryRef)@{ KEY(kCGImageDestinationLossyCompressionQuality) : @0.8 } : NULL);
        bool ok = o && CGImageDestinationFinalize(o) && buf_add(to, d.bytes, d.length);
        if (o) CFRelease(o);
        CGImageRelease(i);
        return ok;
    }
}
bool png_make(const uint8_t *rgba, uint32_t w, uint32_t h, Buf *png) { return make(rgba, w, h, false, png); }
bool jpeg_make(uint8_t *rgba, int w, int h, Buf *jpeg) { return make(rgba, (uint32_t)w, (uint32_t)h, true, jpeg); }

// ---------------------------------------------------------------- SVG

static NSImage *svg_open(const uint8_t *p, size_t n) {
    if (n > (2u << 20)) return nil;
    NSMutableData *d = [NSMutableData dataWithBytes:p length:n]; char *s = d.mutableBytes; bool svg = false;
    // Pictures inside a drawing are never read, embedded ones either: a small file could unpack into gigabytes.
    // The system takes the tag in capitals too (macOS 27), so it gets another name.
    for (size_t i = 1; i + 5 < n; i++) {
        if (!strncasecmp(s + i, "image", 5) && strchr("<:/", s[i - 1])) s[i] = 'x';
        svg = svg || (s[i - 1] == '<' && !memcmp(s + i, "svg", 3));
        // The system doesn't know "currentColor" (macOS 13): such a line is not drawn at all. Black, as it is where nobody sets a colour.
        // ponytail: a drawing with a `color` of its own gets black too; read that attribute if one turns up.
        if (i + 12 < n && !strncasecmp(s + i, "currentColor", 12)) {
            char q = s[i + 12];
            memcpy(s + i, "#000000     ", 12);
            if (q == '"' || q == '\'') { s[i + 7] = q; s[i + 12] = ' '; }
        }
    }
    NSImage *i = svg ? [[NSImage alloc] initWithData:d] : nil;
    i.cacheMode = NSImageCacheNever;
    return i.representations.count ? i : nil;
}
// The document's own size: its width and height, else its viewBox, else 300×150.
bool eb_svg_size(const uint8_t *svg, size_t n, float *w, float *h) {
    @autoreleasepool {
        NSImage *i = svg_open(svg, n); NSSize s = i.size;
        *w = 300; *h = 150;
        if (s.width > 0 && s.height > 0) { *w = (float)s.width; *h = (float)s.height; }
        return i != nil;
    }
}
// Draws the document fitted into w×h, straight RGBA. False when it isn't an SVG that can be drawn.
bool eb_svg_draw(const uint8_t *svg, size_t n, uint32_t w, uint32_t h, uint8_t *out) {
    if (!w || !h || w > 8192 || h > 8192) return false;
    @autoreleasepool {
        NSImage *i = svg_open(svg, n); NSSize s = i.size; CGContextRef c = i ? over(out, w, h) : NULL;
        if (!c) return false;
        if (s.width <= 0 || s.height <= 0) s = NSMakeSize(w, h);
        CGFloat k = MIN(w / s.width, h / s.height); NSSize to = NSMakeSize(s.width * k, s.height * k);
        NSGraphicsContext *was = NSGraphicsContext.currentContext;
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:c flipped:NO];
        [i drawInRect:NSMakeRect((w - to.width) / 2, (h - to.height) / 2, to.width, to.height) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1];
        NSGraphicsContext.currentContext = was;
        CGContextRelease(c); straight(out, (size_t)w * h);
        return true;
    }
}

// ---------------------------------------------------------------- PDF

void *doc_open(const char *path, int *pages) {
    @autoreleasepool {
        PDFDocument *d = [[PDFDocument alloc] initWithURL:[NSURL fileURLWithPath:@(path)]];
        *pages = d && !d.isLocked ? (int)MIN(d.pageCount, 1000000u) : 0;
        return *pages ? (void *)CFBridgingRetain(d) : NULL;
    }
}
bool doc_there(void) { return true; }
static CGSize page_size(PDFPage *p) { CGSize s = [p boundsForBox:kPDFDisplayBoxCropBox].size; return p.rotation % 180 ? CGSizeMake(s.height, s.width) : s; }
bool doc_size(void *doc, int page, float wh[2]) {
    @autoreleasepool {
        PDFPage *p = [(__bridge PDFDocument *)doc pageAtIndex:(NSUInteger)page]; CGSize s = p ? page_size(p) : CGSizeZero;
        wh[0] = (float)s.width; wh[1] = (float)s.height;
        return p != nil;
    }
}
bool doc_draw(void *doc, int page, int w, int h, uint8_t *rgba) {
    @autoreleasepool {
        PDFPage *p = [(__bridge PDFDocument *)doc pageAtIndex:(NSUInteger)page]; CGSize s = p ? page_size(p) : CGSizeZero; CGContextRef c = p ? over(rgba, (uint32_t)w, (uint32_t)h) : NULL;
        if (!c) return false;
        CGContextSetRGBFillColor(c, 1, 1, 1, 1); CGContextFillRect(c, CGRectMake(0, 0, w, h));
        if (s.width > 0 && s.height > 0) CGContextScaleCTM(c, w / s.width, h / s.height);
        [p drawWithBox:kPDFDisplayBoxCropBox toContext:c]; // turned as the page says, its notes and filled forms too
        CGContextRelease(c);
        return true;
    }
}
void doc_close(void *doc) { @autoreleasepool { (void)CFBridgingRelease(doc); } }

// ---------------------------------------------------------------- emoji by the system's font

static CTFontRef emoji(float em) CF_RETURNS_RETAINED;
static CTFontRef emoji(float em) { return CTFontCreateWithName(CFSTR("AppleColorEmoji"), em, NULL); }
// Where the ink of an emoji lies, in whole pixels from the left of its cell and from the baseline: left, top, width, height.
// The picture takes the middle of it. 0 when the font has no such character.
int32_t eb_emoji_box(uint32_t cp, float em, float *out, size_t n) {
    UniChar u[2] = { (UniChar)cp }; CGGlyph g[2] = { 0 }; CFIndex k = 1;
    if (n < 4 || em <= 0) return 0;
    if (cp > 0xFFFF) { u[0] = (UniChar)(0xD800 + ((cp - 0x10000) >> 10)); u[1] = (UniChar)(0xDC00 + ((cp - 0x10000) & 0x3FF)); k = 2; }
    CTFontRef f = emoji(em); CGRect r = CGRectZero;
    if (f && CTFontGetGlyphsForCharacters(f, u, g, k) && g[0]) r = CTFontGetBoundingRectsForGlyphs(f, kCTFontOrientationHorizontal, g, NULL, 1);
    if (f) CFRelease(f);
    float l = floorf((float)CGRectGetMinX(r)), e = ceilf((float)CGRectGetMaxX(r)), t = -ceilf((float)CGRectGetMaxY(r)), b = -floorf((float)CGRectGetMinY(r));
    out[0] = l; out[1] = t; out[2] = e - l; out[3] = b - t;
    return e > l && b > t;
}
// An emoji as the system's font colours it, from the left edge of w×h with its baseline at `base`; `ink` (0xRRGGBB) for what has no colours.
int32_t eb_emoji_draw(const uint8_t *s, size_t n, float em, uint32_t w, uint32_t h, float base, uint32_t ink, uint8_t *out, size_t size) {
    if (!n || !w || !h || w > 1024 || h > 1024 || size < (size_t)w * h * 4) return 0;
    @autoreleasepool {
        CTFontRef f = emoji(em); CGContextRef c = f ? over(out, w, h) : NULL;
        if (c) {
            NSColor *color = [NSColor colorWithSRGBRed:(ink >> 16 & 255) / 255.0 green:(ink >> 8 & 255) / 255.0 blue:(ink & 255) / 255.0 alpha:1];
            NSAttributedString *t = [[NSAttributedString alloc] initWithString:ns(s, n < 192 ? n : 192) attributes:@{ KEY(kCTFontAttributeName) : (__bridge id)f, KEY(kCTForegroundColorAttributeName) : (__bridge id)color.CGColor }];
            CTLineRef l = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)t);
            double wide = l ? CTLineGetTypographicBounds(l, NULL, NULL, NULL) : 0, k = wide > w ? w / wide : 1; // the text had a narrower place for it: a font without this emoji measured it
            CGContextTranslateCTM(c, 0, h - base); CGContextScaleCTM(c, k, k);
            CGContextSetTextPosition(c, 0, 0);
            if (l) { CTLineDraw(l, c); CFRelease(l); }
            CGContextRelease(c); straight(out, (size_t)w * h);
        }
        if (f) CFRelease(f);
        return c != NULL;
    }
}
