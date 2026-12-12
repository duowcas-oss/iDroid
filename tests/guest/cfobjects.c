// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the public CoreFoundation object lifecycle against the installed guest framework.
// The freestanding build uses the public 64-bit C ABI for the small set of APIs below.
#ifdef CFPROBE_FREESTANDING
typedef const struct __CFAllocator *CFAllocatorRef;
typedef const struct __CFString *CFStringRef;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef const struct __CFRunLoop *CFRunLoopRef;
typedef unsigned char Boolean;
typedef long CFIndex;
typedef unsigned int CFStringEncoding;
typedef struct _opaque_pthread_t *pthread_t;
typedef struct CFProbePthreadAttr pthread_attr_t;
typedef struct CFProbeDictKeyCallbacks CFDictionaryKeyCallBacks;
typedef struct CFProbeDictValueCallbacks CFDictionaryValueCallBacks;
extern const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks;
extern const CFDictionaryValueCallBacks kCFTypeDictionaryValueCallBacks;
extern const CFStringRef kCFRunLoopDefaultMode;
extern CFStringRef CFStringCreateWithCString(CFAllocatorRef, const char *, CFStringEncoding);
extern CFIndex CFStringGetLength(CFStringRef);
extern Boolean CFStringGetCString(CFStringRef, char *, CFIndex, CFStringEncoding);
extern CFDictionaryRef CFDictionaryCreate(CFAllocatorRef, const void **, const void **,
                                          CFIndex, const CFDictionaryKeyCallBacks *,
                                          const CFDictionaryValueCallBacks *);
extern const void *CFDictionaryGetValue(CFDictionaryRef, const void *);
extern const void *CFRetain(const void *);
extern void CFRelease(const void *);
extern CFRunLoopRef CFRunLoopGetCurrent(void);
extern int CFRunLoopRunInMode(CFStringRef, double, Boolean);
extern int pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
extern int pthread_join(pthread_t, void **);
extern long write(int, const void *, unsigned long);
extern int memcmp(const void *, const void *, unsigned long);
#define kCFStringEncodingUTF8 0x08000100u
#define kCFRunLoopRunFinished 1
#define kCFRunLoopRunHandledSource 4
#else
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>
#endif

#define MARK(message) ((void)write(1, message "\n", sizeof(message)))

// Long, independently created strings exercise object allocation and dictionary ownership.
static const char key_text[] = "CoreFoundation lookup key for the panel object lifecycle test";
static const char value_text[] = "An immutable dictionary keeps this independent string alive "
                                 "after the original owner releases it.";

static int check_dictionary(CFDictionaryRef dictionary) {
    CFStringRef lookup = CFStringCreateWithCString(0, key_text, kCFStringEncodingUTF8);
    if (!lookup) return 0;
    CFStringRef value = CFDictionaryGetValue(dictionary, lookup);
    char result[sizeof(value_text)];
    int ok = value && CFStringGetLength(value) == (CFIndex)sizeof(value_text) - 1 &&
             CFStringGetCString(value, result, sizeof(result), kCFStringEncodingUTF8) &&
             memcmp(result, value_text, sizeof(result)) == 0;
    CFRelease(lookup);
    return ok;
}

struct work {
    CFDictionaryRef dictionary;
    int ok;
};

static int repeat_lookup(CFDictionaryRef dictionary) {
    for (int n = 0; n < 64; ++n)
        if (!check_dictionary(dictionary)) return 0;
    return 1;
}

static void *check_from_thread(void *arg) {
    struct work *work = arg;
    CFRetain(work->dictionary);
    work->ok = repeat_lookup(work->dictionary);
    CFRelease(work->dictionary);
    return 0;
}

int main(void) {
    MARK("CFPROBE START");
    CFStringRef key = CFStringCreateWithCString(0, key_text, kCFStringEncodingUTF8);
    CFStringRef value = CFStringCreateWithCString(0, value_text, kCFStringEncodingUTF8);
    if (!key || !value) return 1;
    MARK("CFPROBE STRINGS");
    const void *keys[] = {key}, *values[] = {value};
    CFDictionaryRef dictionary = CFDictionaryCreate(0, keys, values, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(key);
    CFRelease(value);
    if (!dictionary || !check_dictionary(dictionary)) return 2;
    MARK("CFPROBE DICTIONARY");
    struct work work = {dictionary, 0};
    pthread_t thread;
    if (pthread_create(&thread, 0, check_from_thread, &work) != 0) return 3;
    int local_ok = repeat_lookup(dictionary);
    if (pthread_join(thread, 0) != 0 || !local_ok || !work.ok) return 4;
    CFRelease(dictionary);
    MARK("CFPROBE THREAD");
    if (!CFRunLoopGetCurrent()) return 5;
    int result = CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, 1);
    if (result < kCFRunLoopRunFinished || result > kCFRunLoopRunHandledSource) return 6;
#ifdef CFPROBE_WITH_BUNDLES
    extern int cfbundles_main(void);
    MARK("CFPROBE BUNDLES");
    int bundle_status = cfbundles_main();
    if (bundle_status) return 10 + bundle_status;
#endif
    MARK("CFPROBE PASS");
    return 0;
}
