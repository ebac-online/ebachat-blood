// By hand: what the descriptions in the crates leave to their own libraries.
#pragma once
#include <float.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
typedef bool BOOL;
#define YES ((BOOL)1)
#define NO ((BOOL)0)
#define TARGET_OS_OSX 1
#define TARGET_OS_MAC 1
#define TARGET_OS_IPHONE 0
#define TARGET_OS_IOS 0
#define TARGET_OS_TV 0
#define TARGET_OS_SIMULATOR 0
#define TARGET_OS_VISION 0
#ifndef __MAC_OS_X_VERSION_MAX_ALLOWED
#define __MAC_OS_X_VERSION_MAX_ALLOWED 140000
#endif
#define API_AVAILABLE(...)
#define NS_ASSUME_NONNULL_BEGIN
#define NS_ASSUME_NONNULL_END
#define NS_UNAVAILABLE
#define NS_DESIGNATED_INITIALIZER
#define NS_REQUIRES_SUPER
#define IBAction void
#define FOUNDATION_EXPORT extern
#define CF_RETURNS_RETAINED __attribute__((cf_returns_retained))
typedef unsigned char Boolean; typedef uint8_t UInt8; typedef uint16_t UInt16; typedef uint32_t UInt32; typedef uint64_t UInt64;
typedef int8_t SInt8; typedef int16_t SInt16; typedef int32_t SInt32; typedef int64_t SInt64; typedef uint32_t FourCharCode, OSType; typedef int32_t OSStatus;
typedef int16_t OSErr; typedef uint32_t OptionBits; typedef unsigned long ByteCount, ItemCount; typedef uint16_t UniChar; typedef unsigned long UniCharCount;
typedef float Float32; typedef double Float64; typedef char *Ptr; typedef Ptr *Handle; typedef uint32_t Fixed;
typedef unsigned short unichar;
#define noErr 0
typedef double CGFloat; typedef struct CGPoint { CGFloat x, y; } CGPoint; typedef struct CGSize { CGFloat width, height; } CGSize; typedef struct CGRect { CGPoint origin; CGSize size; } CGRect;
#define CGFLOAT_MAX DBL_MAX
typedef signed long CFIndex; typedef unsigned long CFOptionFlags, CFTypeID, CFHashCode; typedef struct __IOSurface *IOSurfaceRef;
typedef long NSInteger; typedef unsigned long NSUInteger; typedef CGRect NSRect; typedef CGPoint NSPoint; typedef CGSize NSSize; typedef struct _NSRange { NSUInteger location, length; } NSRange, *NSRangePointer; typedef double NSTimeInterval;
enum : NSInteger { NSNotFound = 0x7fffffffffffffffL };
#define NSIntegerMax 0x7fffffffffffffffL
#define NSUIntegerMax (~0UL)
typedef NSInteger NSComparisonResult; enum : NSInteger { NSOrderedAscending = -1L, NSOrderedSame, NSOrderedDescending }; typedef NSUInteger NSRectEdge; typedef struct { int x; } NSDecimal;
enum : NSUInteger { NSMinXEdge, NSMinYEdge, NSMaxXEdge, NSMaxYEdge, NSRectEdgeMinX = 0, NSRectEdgeMinY, NSRectEdgeMaxX, NSRectEdgeMaxY };
typedef struct { unsigned long state; id __unsafe_unretained *itemsPtr; unsigned long *mutationsPtr; unsigned long extra[5]; } NSFastEnumerationState;
typedef uint32_t UTF32Char; typedef void *SRefCon; typedef const unsigned char *ConstStr255Param, *ConstStringPtr; typedef unsigned char *StringPtr; typedef int16_t RegionCode, LangCode; typedef int cpu_type_t;
#define nil ((void *)0)
#define Nil ((void *)0)
#define MIN(a, b) ({ __typeof__(a) a_ = (a); __typeof__(b) b_ = (b); a_ < b_ ? a_ : b_; })
#define MAX(a, b) ({ __typeof__(a) a_ = (a); __typeof__(b) b_ = (b); a_ < b_ ? b_ : a_; })
#define ABS(a) ({ __typeof__(a) a_ = (a); a_ < 0 ? -a_ : a_; })
static inline const void *CFBridgingRetain(id x) { return (__bridge_retained const void *)x; }
static inline id CFBridgingRelease(const void *x) { return (__bridge_transfer id)x; }
typedef UInt32 AEEventClass, AEEventID, AEKeyword, DescType;
#define KERN_SUCCESS 0
typedef int boolean_t, kern_return_t; typedef unsigned int mach_port_t; typedef struct uuid *xuuid;
@class NSString, NSError, NSMethodSignature, NSInvocation, NSObject, Protocol;
typedef struct _NSZone NSZone;
@protocol NSCopying - (id)copyWithZone:(NSZone *)z; @end
@protocol NSMutableCopying - (id)mutableCopyWithZone:(NSZone *)z; @end
typedef struct objc_method *Method; typedef struct objc_ivar *Ivar;
typedef id (*IMP)(id, SEL, ...);
void objc_setAssociatedObject(id, const void *, id, unsigned long); id objc_getAssociatedObject(id, const void *);
enum { OBJC_ASSOCIATION_ASSIGN = 0, OBJC_ASSOCIATION_RETAIN_NONATOMIC = 1, OBJC_ASSOCIATION_COPY_NONATOMIC = 3, OBJC_ASSOCIATION_RETAIN = 01401 };
Class objc_getClass(const char *); Class object_getClass(id); Method class_getInstanceMethod(Class, SEL); IMP method_setImplementation(Method, IMP);
Class objc_allocateClassPair(Class, const char *, size_t); void objc_registerClassPair(Class); BOOL class_addMethod(Class, SEL, IMP, const char *); SEL sel_registerName(const char *);
// dispatch
@protocol OS_dispatch_object @end
typedef id<OS_dispatch_object> dispatch_object_t, dispatch_queue_t, dispatch_source_t, dispatch_semaphore_t, dispatch_group_t, dispatch_queue_attr_t, dispatch_data_t;
typedef id<OS_dispatch_object> dispatch_queue_main_t, dispatch_queue_global_t;
typedef uint64_t dispatch_time_t; typedef long dispatch_once_t; typedef void (^dispatch_block_t)(void); typedef void (*dispatch_function_t)(void *);
typedef const struct dispatch_source_type_s *dispatch_source_type_t; typedef unsigned int dispatch_qos_class_t; typedef unsigned int qos_class_t;
extern const struct dispatch_source_type_s _dispatch_source_type_timer, _dispatch_source_type_read, _dispatch_source_type_write, _dispatch_source_type_proc, _dispatch_source_type_signal, _dispatch_source_type_vnode;
#define DISPATCH_SOURCE_TYPE_TIMER (&_dispatch_source_type_timer)
#define DISPATCH_SOURCE_TYPE_READ (&_dispatch_source_type_read)
#define DISPATCH_SOURCE_TYPE_PROC (&_dispatch_source_type_proc)
#define DISPATCH_SOURCE_TYPE_SIGNAL (&_dispatch_source_type_signal)
#define DISPATCH_PROC_EXIT 0x80000000u
#define DISPATCH_TIMER_STRICT 1u
#define DISPATCH_TIME_NOW 0ull
#define DISPATCH_TIME_FOREVER (~0ull)
#define DISPATCH_QUEUE_SERIAL ((dispatch_queue_attr_t)nil)
extern dispatch_queue_attr_t DISPATCH_QUEUE_CONCURRENT;
#define DISPATCH_QUEUE_PRIORITY_DEFAULT 0
#define DISPATCH_QUEUE_PRIORITY_LOW (-2)
#define NSEC_PER_SEC 1000000000ull
#define NSEC_PER_MSEC 1000000ull
#define USEC_PER_SEC 1000000ull
#define NSEC_PER_USEC 1000ull
enum { QOS_CLASS_USER_INTERACTIVE = 0x21, QOS_CLASS_USER_INITIATED = 0x19, QOS_CLASS_DEFAULT = 0x15, QOS_CLASS_UTILITY = 0x11, QOS_CLASS_BACKGROUND = 9 };
dispatch_queue_main_t dispatch_get_main_queue(void); dispatch_queue_t dispatch_get_global_queue(intptr_t, uintptr_t);
dispatch_queue_t dispatch_queue_create(const char *, dispatch_queue_attr_t); dispatch_queue_attr_t dispatch_queue_attr_make_with_qos_class(dispatch_queue_attr_t, dispatch_qos_class_t, int);
void dispatch_async(dispatch_queue_t, dispatch_block_t); void dispatch_sync(dispatch_queue_t, dispatch_block_t); void dispatch_after(dispatch_time_t, dispatch_queue_t, dispatch_block_t);
void dispatch_async_f(dispatch_queue_t, void *, dispatch_function_t); void dispatch_once(dispatch_once_t *, dispatch_block_t);
dispatch_time_t dispatch_time(dispatch_time_t, int64_t); dispatch_time_t dispatch_walltime(const struct timespec *, int64_t);
dispatch_semaphore_t dispatch_semaphore_create(intptr_t); intptr_t dispatch_semaphore_wait(dispatch_semaphore_t, dispatch_time_t); intptr_t dispatch_semaphore_signal(dispatch_semaphore_t);
dispatch_group_t dispatch_group_create(void); void dispatch_group_enter(dispatch_group_t); void dispatch_group_leave(dispatch_group_t); intptr_t dispatch_group_wait(dispatch_group_t, dispatch_time_t);
void dispatch_group_async(dispatch_group_t, dispatch_queue_t, dispatch_block_t);
dispatch_source_t dispatch_source_create(dispatch_source_type_t, uintptr_t, uintptr_t, dispatch_queue_t); void dispatch_source_set_event_handler(dispatch_source_t, dispatch_block_t);
void dispatch_source_set_cancel_handler(dispatch_source_t, dispatch_block_t); void dispatch_source_set_timer(dispatch_source_t, dispatch_time_t, uint64_t, uint64_t); void dispatch_source_cancel(dispatch_source_t);
uintptr_t dispatch_source_get_data(dispatch_source_t); void dispatch_resume(dispatch_object_t); void dispatch_suspend(dispatch_object_t); void dispatch_activate(dispatch_object_t);
void dispatch_release(dispatch_object_t); int pthread_main_np(void); int pthread_cond_timedwait_relative_np(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
// mach, os
typedef struct { uint32_t numer, denom; } mach_timebase_info_data_t; kern_return_t mach_timebase_info(mach_timebase_info_data_t *); uint64_t mach_absolute_time(void); uint64_t mach_continuous_time(void);
typedef struct { uint32_t v; } os_unfair_lock; typedef os_unfair_lock *os_unfair_lock_t;
#define OS_UNFAIR_LOCK_INIT ((os_unfair_lock){ 0 })
void os_unfair_lock_lock(os_unfair_lock_t); void os_unfair_lock_unlock(os_unfair_lock_t); bool os_unfair_lock_trylock(os_unfair_lock_t);
char ***_NSGetArgv(void); int *_NSGetArgc(void); char ***_NSGetEnviron(void); int _NSGetExecutablePath(char *, uint32_t *);
int proc_pidpath(int, void *, uint32_t); int sysctlbyname(const char *, void *, size_t *, void *, size_t);
size_t strlcpy(char *, const char *, size_t); size_t strlcat(char *, const char *, size_t); void arc4random_buf(void *, size_t); uint32_t arc4random_uniform(uint32_t);
int setxattr(const char *, const char *, const void *, size_t, uint32_t, int); ssize_t getxattr(const char *, const char *, void *, size_t, uint32_t, int);
struct kevent { uintptr_t ident; int16_t filter; uint16_t flags; uint32_t fflags; intptr_t data; void *udata; }; int kqueue(void); int kevent(int, const struct kevent *, int, struct kevent *, int, const struct timespec *);
#define EV_SET(k, a, b, c, d, e, f) (*(k) = (struct kevent){ a, b, c, d, e, f })
#define EVFILT_PROC (-5)
#define EV_ADD 1
#define EV_ONESHOT 0x10
#define NOTE_EXIT 0x80000000u
#define _CS_DARWIN_USER_TEMP_DIR 65537
// CommonCrypto
#define CC_SHA1_DIGEST_LENGTH 20
#define CC_SHA256_DIGEST_LENGTH 32
typedef uint32_t CC_LONG; unsigned char *CC_SHA1(const void *, CC_LONG, unsigned char *); unsigned char *CC_SHA256(const void *, CC_LONG, unsigned char *);
typedef struct { int x[32]; } CC_SHA256_CTX; int CC_SHA256_Init(CC_SHA256_CTX *); int CC_SHA256_Update(CC_SHA256_CTX *, const void *, CC_LONG); int CC_SHA256_Final(unsigned char *, CC_SHA256_CTX *);
