// By hand, after the classes: what takes any number of values, literals, and indexing.
@interface NSString (By)
+ (instancetype)stringWithFormat:(NSString *)f, ... __attribute__((format(__NSString__, 1, 2))); - (instancetype)initWithFormat:(NSString *)f, ... __attribute__((format(__NSString__, 1, 2)));
- (NSString *)stringByAppendingFormat:(NSString *)f, ... __attribute__((format(__NSString__, 1, 2))); + (instancetype)stringWithUTF8String:(const char *)s; - (instancetype)initWithUTF8String:(const char *)s;
@property (readonly) const char *UTF8String; @property (readonly) NSUInteger length;
- (NSUInteger)lengthOfBytesUsingEncoding:(NSStringEncoding)e; - (NSUInteger)maximumLengthOfBytesUsingEncoding:(NSStringEncoding)e;
@end
@interface NSMutableString (By)
- (void)appendFormat:(NSString *)f, ... __attribute__((format(__NSString__, 1, 2)));
@end
@interface NSArray<ObjectType> (By)
+ (instancetype)arrayWithObjects:(const ObjectType __unsafe_unretained [])o count:(NSUInteger)n; + (instancetype)arrayWithObjects:(ObjectType)a, ...; - (ObjectType)objectAtIndexedSubscript:(NSUInteger)i;
- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)s objects:(id __unsafe_unretained *)b count:(NSUInteger)n;
@end
@interface NSMutableArray<ObjectType> (By)
- (void)setObject:(ObjectType)o atIndexedSubscript:(NSUInteger)i;
@end
@interface NSDictionary<KeyType, ObjectType> (By)
+ (instancetype)dictionaryWithObjects:(const ObjectType __unsafe_unretained [])o forKeys:(const id<NSCopying> __unsafe_unretained [])k count:(NSUInteger)n; - (ObjectType)objectForKeyedSubscript:(KeyType)k;
- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)s objects:(id __unsafe_unretained *)b count:(NSUInteger)n;
@end
@interface NSMutableDictionary<KeyType, ObjectType> (By)
- (void)setObject:(ObjectType)o forKeyedSubscript:(KeyType<NSCopying>)k;
@end
@interface NSSet<ObjectType> (By)
- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)s objects:(id __unsafe_unretained *)b count:(NSUInteger)n; + (instancetype)setWithObjects:(ObjectType)a, ...;
@end
@interface NSEnumerator<ObjectType> (By)
- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)s objects:(id __unsafe_unretained *)b count:(NSUInteger)n;
@end
@interface NSNumber (By)
+ (NSNumber *)numberWithChar:(char)v; + (NSNumber *)numberWithUnsignedChar:(unsigned char)v; + (NSNumber *)numberWithShort:(short)v; + (NSNumber *)numberWithUnsignedShort:(unsigned short)v; + (NSNumber *)numberWithInt:(int)v;
+ (NSNumber *)numberWithUnsignedInt:(unsigned)v; + (NSNumber *)numberWithLong:(long)v; + (NSNumber *)numberWithUnsignedLong:(unsigned long)v; + (NSNumber *)numberWithLongLong:(long long)v;
+ (NSNumber *)numberWithUnsignedLongLong:(unsigned long long)v; + (NSNumber *)numberWithFloat:(float)v; + (NSNumber *)numberWithDouble:(double)v; + (NSNumber *)numberWithBool:(BOOL)v; + (NSNumber *)numberWithInteger:(NSInteger)v; + (NSNumber *)numberWithUnsignedInteger:(NSUInteger)v;
@property (readonly) int intValue; @property (readonly) unsigned unsignedIntValue; @property (readonly) long longValue; @property (readonly) long long longLongValue; @property (readonly) unsigned long long unsignedLongLongValue;
@property (readonly) float floatValue; @property (readonly) double doubleValue; @property (readonly) BOOL boolValue; @property (readonly) NSInteger integerValue; @property (readonly) NSUInteger unsignedIntegerValue;
@end
@interface NSValue (By)
+ (NSValue *)valueWithRect:(NSRect)r; + (NSValue *)valueWithSize:(NSSize)s; @property (readonly) NSRect rectValue; @property (readonly) NSSize sizeValue;
@end
@interface NSData (By)
@property (readonly) const void *bytes; @property (readonly) NSUInteger length; + (instancetype)dataWithBytes:(const void *)b length:(NSUInteger)n; + (instancetype)dataWithBytesNoCopy:(void *)b length:(NSUInteger)n freeWhenDone:(BOOL)f; + (instancetype)dataWithBytesNoCopy:(void *)b length:(NSUInteger)n;
- (instancetype)initWithBytesNoCopy:(void *)b length:(NSUInteger)n deallocator:(void (^)(void *, NSUInteger))d;
@end
@interface NSMutableData (By)
@property (readonly) void *mutableBytes; @property NSUInteger length; - (void)appendBytes:(const void *)b length:(NSUInteger)n;
@end
@interface NSCoder (By)
- (BOOL)decodeBoolForKey:(NSString *)k;
@end
extern NSApplication *NSApp;
#define NSLocalizedString(k, c) (k)
