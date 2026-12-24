// By hand, after the types: inline functions, ImageIO, Carbon's hotkeys.
static inline NSRect NSMakeRect(CGFloat x, CGFloat y, CGFloat w, CGFloat h) { return (NSRect){ { x, y }, { w, h } }; }
static inline NSPoint NSMakePoint(CGFloat x, CGFloat y) { return (NSPoint){ x, y }; }
static inline NSSize NSMakeSize(CGFloat w, CGFloat h) { return (NSSize){ w, h }; }
static inline NSRange NSMakeRange(NSUInteger l, NSUInteger n) { return (NSRange){ l, n }; }
static inline NSUInteger NSMaxRange(NSRange r) { return r.location + r.length; }
static inline CGRect CGRectMake(CGFloat x, CGFloat y, CGFloat w, CGFloat h) { return (CGRect){ { x, y }, { w, h } }; }
static inline CGPoint CGPointMake(CGFloat x, CGFloat y) { return (CGPoint){ x, y }; }
static inline CGSize CGSizeMake(CGFloat w, CGFloat h) { return (CGSize){ w, h }; }
static inline CFRange CFRangeMake(CFIndex a, CFIndex b) { return (CFRange){ a, b }; }
CGAffineTransform CGAffineTransformMake(CGFloat, CGFloat, CGFloat, CGFloat, CGFloat, CGFloat); CGAffineTransform CGAffineTransformMakeScale(CGFloat, CGFloat);
CGAffineTransform CGAffineTransformMakeTranslation(CGFloat, CGFloat); CGAffineTransform CGAffineTransformConcat(CGAffineTransform, CGAffineTransform);
CGFloat NSMinX(NSRect); CGFloat NSMinY(NSRect); CGFloat NSMaxX(NSRect); CGFloat NSMaxY(NSRect); CGFloat NSMidX(NSRect); CGFloat NSMidY(NSRect); CGFloat NSWidth(NSRect); CGFloat NSHeight(NSRect);
CGFloat CGRectGetWidth(CGRect); CGFloat CGRectGetHeight(CGRect); CGFloat CGRectGetMinX(CGRect); CGFloat CGRectGetMinY(CGRect); CGFloat CGRectGetMaxX(CGRect); CGFloat CGRectGetMaxY(CGRect);
bool CGRectIsNull(CGRect); bool CGRectIsEmpty(CGRect); bool CGRectIsInfinite(CGRect); CGRect CGRectIntegral(CGRect); CGRect CGRectInset(CGRect, CGFloat, CGFloat); CGRect CGRectOffset(CGRect, CGFloat, CGFloat);
bool CGRectEqualToRect(CGRect, CGRect); bool CGSizeEqualToSize(CGSize, CGSize); bool CGRectContainsPoint(CGRect, CGPoint); CGRect CGRectIntersection(CGRect, CGRect); CGRect CGRectUnion(CGRect, CGRect);
BOOL NSEqualRects(NSRect, NSRect); BOOL NSEqualSizes(NSSize, NSSize); BOOL NSEqualPoints(NSPoint, NSPoint); BOOL NSPointInRect(NSPoint, NSRect); BOOL NSMouseInRect(NSPoint, NSRect, BOOL);
BOOL NSIsEmptyRect(NSRect); BOOL NSIntersectsRect(NSRect, NSRect); BOOL NSContainsRect(NSRect, NSRect); NSRect NSIntersectionRect(NSRect, NSRect); NSRect NSInsetRect(NSRect, CGFloat, CGFloat); NSRange NSIntersectionRange(NSRange, NSRange);
extern const NSRect NSZeroRect; extern const NSPoint NSZeroPoint; extern const NSSize NSZeroSize; extern const CGRect CGRectZero, CGRectNull, CGRectInfinite; extern const CGPoint CGPointZero; extern const CGSize CGSizeZero;
extern const CGAffineTransform CGAffineTransformIdentity;
#define NSAppKitVersionNumber10_0 577
void NSLog(NSString *, ...); NSString *NSStringFromClass(Class); NSString *NSStringFromSelector(SEL); SEL NSSelectorFromString(NSString *); Class NSClassFromString(NSString *);
NSString *NSStringFromRect(NSRect); NSRect NSRectFromString(NSString *);
#define CFSTR(s) ((__bridge CFStringRef)@s)
typedef struct __CGImageSource *CGImageSourceRef; typedef struct __CGImageDestination *CGImageDestinationRef;
CGImageSourceRef CGImageSourceCreateWithData(CFDataRef, CFDictionaryRef) CF_RETURNS_RETAINED; CGImageSourceRef CGImageSourceCreateWithURL(CFURLRef, CFDictionaryRef); size_t CGImageSourceGetCount(CGImageSourceRef);
CGImageRef CGImageSourceCreateImageAtIndex(CGImageSourceRef, size_t, CFDictionaryRef); CGImageRef CGImageSourceCreateThumbnailAtIndex(CGImageSourceRef, size_t, CFDictionaryRef);
CFDictionaryRef CGImageSourceCopyPropertiesAtIndex(CGImageSourceRef, size_t, CFDictionaryRef); CFDictionaryRef CGImageSourceCopyProperties(CGImageSourceRef, CFDictionaryRef); CFStringRef CGImageSourceGetType(CGImageSourceRef);
CGImageDestinationRef CGImageDestinationCreateWithURL(CFURLRef, CFStringRef, size_t, CFDictionaryRef); CGImageDestinationRef CGImageDestinationCreateWithData(CFMutableDataRef, CFStringRef, size_t, CFDictionaryRef);
void CGImageDestinationAddImage(CGImageDestinationRef, CGImageRef, CFDictionaryRef); bool CGImageDestinationFinalize(CGImageDestinationRef);
extern const CFStringRef kCGImagePropertyPNGDictionary, kCGImagePropertyPNGCompressionFilter, kCGImagePropertyWebPDictionary, kCGImagePropertyWebPUnclampedDelayTime, kCGImagePropertyWebPDelayTime, kCGImagePropertyWebPLoopCount,
    kCGImagePropertyPixelWidth, kCGImagePropertyPixelHeight, kCGImagePropertyOrientation, kCGImageDestinationLossyCompressionQuality, kCGImageSourceShouldCache, kCGImageSourceShouldCacheImmediately,
    kCGImageSourceCreateThumbnailFromImageAlways, kCGImageSourceCreateThumbnailWithTransform, kCGImageSourceThumbnailMaxPixelSize;
typedef struct OpaqueEventHandlerRef *EventHandlerRef; typedef struct OpaqueEventRef *EventRef; typedef struct OpaqueEventHotKeyRef *EventHotKeyRef; typedef struct OpaqueEventHandlerCallRef *EventHandlerCallRef;
typedef struct OpaqueEventTargetRef *EventTargetRef; typedef struct { OSType signature; UInt32 id; } EventHotKeyID; typedef struct { OSType eventClass; UInt32 eventKind; } EventTypeSpec;
typedef OSStatus (*EventHandlerUPP)(EventHandlerCallRef, EventRef, void *); typedef EventHandlerUPP EventHandlerProcPtr;
enum { kEventClassKeyboard = 'keyb', kEventHotKeyPressed = 5, typeEventHotKeyID = 'hkid', kEventParamDirectObject = '----', cmdKey = 256, shiftKey = 512, optionKey = 2048, controlKey = 4096, eventNotHandledErr = -9874, kAEQuitReason = 'why?', keyDirectObject = '----' };
EventTargetRef GetApplicationEventTarget(void); OSStatus InstallApplicationEventHandler(EventHandlerUPP, ItemCount, const EventTypeSpec *, void *, EventHandlerRef *); OSStatus RemoveEventHandler(EventHandlerRef);
OSStatus RegisterEventHotKey(UInt32, UInt32, EventHotKeyID, EventTargetRef, OptionBits, EventHotKeyRef *); OSStatus UnregisterEventHotKey(EventHotKeyRef);
OSStatus GetEventParameter(EventRef, OSType, OSType, OSType *, ByteCount, ByteCount *, void *);
CFDictionaryRef CFNetworkCopySystemProxySettings(void) CF_RETURNS_RETAINED; CFArrayRef CFNetworkCopyProxiesForURL(CFURLRef, CFDictionaryRef) CF_RETURNS_RETAINED; CFArrayRef CFNetworkCopyProxiesForAutoConfigurationScript(CFStringRef, CFURLRef, CFErrorRef *) CF_RETURNS_RETAINED;
extern const CFStringRef kCFProxyTypeKey, kCFProxyTypeNone, kCFProxyTypeHTTP, kCFProxyTypeHTTPS, kCFProxyTypeSOCKS, kCFProxyTypeAutoConfigurationURL, kCFProxyTypeAutoConfigurationJavaScript, kCFProxyHostNameKey, kCFProxyPortNumberKey, kCFProxyAutoConfigurationURLKey;
@protocol NSObject
- (BOOL)isEqual:(id)o; - (NSUInteger)hash; - (Class)superclass; - (Class)class; - (instancetype)self; - (id)performSelector:(SEL)s; - (id)performSelector:(SEL)s withObject:(id)o;
- (BOOL)isKindOfClass:(Class)c; - (BOOL)isMemberOfClass:(Class)c; - (BOOL)conformsToProtocol:(Protocol *)p; - (BOOL)respondsToSelector:(SEL)s; - (NSString *)description; - (NSString *)debugDescription;
@end
@interface NSObject <NSObject> { Class isa; }
+ (void)load; + (void)initialize; + (instancetype)new; + (instancetype)alloc; + (Class)class; + (Class)superclass; - (instancetype)init; - (void)dealloc; - (id)copy; - (id)mutableCopy;
+ (BOOL)instancesRespondToSelector:(SEL)s; + (BOOL)conformsToProtocol:(Protocol *)p; + (NSString *)description; - (NSMethodSignature *)methodSignatureForSelector:(SEL)s; - (void)forwardInvocation:(NSInvocation *)i;
+ (BOOL)isSubclassOfClass:(Class)c;
- (IMP)methodForSelector:(SEL)s;
@end
@interface Protocol : NSObject
@end
void CGColorRelease(CGColorRef); CGColorRef CGColorRetain(CGColorRef);
void CGColorSpaceRelease(CGColorSpaceRef); CGColorSpaceRef CGColorSpaceRetain(CGColorSpaceRef);
void CGImageRelease(CGImageRef); CGImageRef CGImageRetain(CGImageRef);
void CGPathRelease(CGPathRef); CGPathRef CGPathRetain(CGPathRef);
void CGLayerRelease(CGLayerRef); CGLayerRef CGLayerRetain(CGLayerRef);
void CGDataProviderRelease(CGDataProviderRef); CGDataProviderRef CGDataProviderRetain(CGDataProviderRef);
void CGDataConsumerRelease(CGDataConsumerRef); CGDataConsumerRef CGDataConsumerRetain(CGDataConsumerRef);
void CGFontRelease(CGFontRef); CGFontRef CGFontRetain(CGFontRef);
void CGFunctionRelease(CGFunctionRef); CGFunctionRef CGFunctionRetain(CGFunctionRef);
void CGShadingRelease(CGShadingRef); CGShadingRef CGShadingRetain(CGShadingRef);
void CGGradientRelease(CGGradientRef); CGGradientRef CGGradientRetain(CGGradientRef);
void CGPatternRelease(CGPatternRef); CGPatternRef CGPatternRetain(CGPatternRef);
void CGPDFDocumentRelease(CGPDFDocumentRef); CGPDFDocumentRef CGPDFDocumentRetain(CGPDFDocumentRef);
void CGPDFPageRelease(CGPDFPageRef); CGPDFPageRef CGPDFPageRetain(CGPDFPageRef);
void CGContextRelease(CGContextRef); CGContextRef CGContextRetain(CGContextRef);
CFTypeRef CFAutorelease(CFTypeRef); CFTypeRef CFRetain(CFTypeRef); void CFRelease(CFTypeRef); Boolean CFEqual(CFTypeRef, CFTypeRef);
enum { kVK_F1 = 122, kVK_F2 = 120, kVK_F3 = 99, kVK_F4 = 118, kVK_F5 = 96, kVK_F6 = 97, kVK_F7 = 98, kVK_F8 = 100, kVK_F9 = 101, kVK_F10 = 109, kVK_F11 = 103, kVK_F12 = 111 };
typedef CVBufferRef CVPixelBufferRef, CVImageBufferRef; CVPixelBufferRef CVPixelBufferRetain(CVPixelBufferRef); void CVPixelBufferRelease(CVPixelBufferRef);
CGContextRef CGBitmapContextCreate(void *, size_t, size_t, size_t, size_t, CGColorSpaceRef, uint32_t) CF_RETURNS_RETAINED; void *CGBitmapContextGetData(CGContextRef); size_t CGBitmapContextGetBytesPerRow(CGContextRef);
static inline MTLRegion MTLRegionMake2D(NSUInteger x, NSUInteger y, NSUInteger w, NSUInteger h) { return (MTLRegion){ { x, y, 0 }, { w, h, 1 } }; }
static inline MTLClearColor MTLClearColorMake(double r, double g, double b, double a) { return (MTLClearColor){ r, g, b, a }; }
static inline MTLOrigin MTLOriginMake(NSUInteger x, NSUInteger y, NSUInteger z) { return (MTLOrigin){ x, y, z }; }
static inline MTLSize MTLSizeMake(NSUInteger x, NSUInteger y, NSUInteger z) { return (MTLSize){ x, y, z }; }
#define IMAGEIO_PNG_FILTER_NONE 8
