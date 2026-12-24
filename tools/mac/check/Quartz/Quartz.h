// By hand: the few names of PDFKit the app uses; no crate describes it.
#pragma once
#include <AppKit/AppKit.h>
typedef NSInteger PDFDisplayBox;
enum : NSInteger { kPDFDisplayBoxMediaBox, kPDFDisplayBoxCropBox };
@interface PDFPage : NSObject
@property (nonatomic) NSInteger rotation;
- (NSRect)boundsForBox:(PDFDisplayBox)b; - (void)drawWithBox:(PDFDisplayBox)b toContext:(CGContextRef)c;
@end
@interface PDFDocument : NSObject
- (instancetype)initWithURL:(NSURL *)u; - (PDFPage *)pageAtIndex:(NSUInteger)i;
@property (nonatomic, readonly) NSUInteger pageCount; @property (nonatomic, readonly) BOOL isLocked;
@end
