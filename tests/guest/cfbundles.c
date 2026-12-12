// SPDX-License-Identifier: GPL-3.0-or-later
// Read real guest bundle metadata on both sides of a pthread handoff. No executable is
// loaded from the bundles. These declarations mirror the public 64-bit iOS C interfaces.
#ifdef CFPROBE_FREESTANDING
typedef const struct __CFAllocator *CFAllocatorRef;
typedef struct __CFBundle *CFBundleRef;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef const struct __CFString *CFStringRef;
typedef const struct __CFURL *CFURLRef;
typedef unsigned char UInt8;
typedef unsigned char Boolean;
typedef long CFIndex;
typedef unsigned int CFStringEncoding;
typedef struct _opaque_pthread_t *pthread_t;
typedef struct CFProbePthreadAttr pthread_attr_t;
extern CFURLRef CFURLCreateFromFileSystemRepresentation(CFAllocatorRef, const UInt8 *, CFIndex, Boolean);
extern CFBundleRef CFBundleCreate(CFAllocatorRef, CFURLRef);
extern CFDictionaryRef CFBundleGetInfoDictionary(CFBundleRef);
extern CFStringRef CFBundleGetIdentifier(CFBundleRef);
extern CFStringRef CFStringCreateWithCString(CFAllocatorRef, const char *, CFStringEncoding);
extern const void *CFDictionaryGetValue(CFDictionaryRef, const void *);
extern Boolean CFEqual(const void *, const void *);
extern const void *CFRetain(const void *);
extern void CFRelease(const void *);
extern int pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
extern int pthread_join(pthread_t, void **);
extern long write(int, const void *, unsigned long);
extern _Noreturn void _exit(int);
#define kCFStringEncodingUTF8 0x08000100u
#else
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#include <unistd.h>
#endif

#define MARK(message) ((void)write(1, message "\n", sizeof(message)))

struct sample {
    const char *path;
    CFIndex path_length;
    const char *identifier;
    CFBundleRef bundle;
    CFDictionaryRef info;
};

#define SAMPLE(path, identifier) {path, sizeof(path) - 1, identifier, 0, 0}
static struct sample core = SAMPLE("/System/Library/Frameworks/CoreFoundation.framework",
                                   "com.apple.CoreFoundation");
static struct sample foundation = SAMPLE("/System/Library/Frameworks/Foundation.framework",
                                         "com.apple.Foundation");
static struct sample springboard = SAMPLE("/System/Library/CoreServices/SpringBoard.app",
                                          "com.apple.springboard");

// Validate both the retained dictionary and a fresh lookup. A cache may return the
// same object or a new one, so compare identifiers by value, never by address.
static int check(const struct sample *s) {
    CFStringRef key = CFStringCreateWithCString(0, "CFBundleIdentifier", kCFStringEncodingUTF8);
    CFStringRef expected = CFStringCreateWithCString(0, s->identifier, kCFStringEncodingUTF8);
    CFStringRef identifier = CFBundleGetIdentifier(s->bundle);
    CFDictionaryRef current = CFBundleGetInfoDictionary(s->bundle);
    const void *saved = key ? CFDictionaryGetValue(s->info, key) : 0;
    const void *fresh = key && current ? CFDictionaryGetValue(current, key) : 0;
    int ok = expected && identifier && saved && fresh && CFEqual(expected, identifier) &&
             CFEqual(expected, saved) && CFEqual(expected, fresh);
    if (expected) CFRelease(expected);
    if (key) CFRelease(key);
    return ok;
}

static int open_sample(struct sample *s) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(0, (const UInt8 *)s->path,
                                                           s->path_length, 1);
    if (!url) return 0;
    s->bundle = CFBundleCreate(0, url);
    CFRelease(url);
    if (!s->bundle) return 0;
    CFDictionaryRef info = CFBundleGetInfoDictionary(s->bundle);
    if (!info) return 0;
    s->info = CFRetain(info);
    return check(s);
}

static void close_sample(struct sample *s) {
    if (s->info) CFRelease(s->info);
    if (s->bundle) CFRelease(s->bundle);
}

static int read_sample(const struct sample *s) {
    for (int i = 0; i < 16; ++i)
        if (!check(s)) return 0;
    return 1;
}

// pthread_create publishes core to the worker. pthread_join publishes the worker's
// two samples back to main, even after its thread-local objects have been destroyed.
static void *worker(void *arg) {
    int *status = arg;
    MARK("CFBUNDLE READ CoreFoundation");
    if (!read_sample(&core)) { *status = 3; return 0; }
    MARK("CFBUNDLE CREATE Foundation");
    if (!open_sample(&foundation)) { *status = 4; return 0; }
    MARK("CFBUNDLE CREATE SpringBoard");
    if (!open_sample(&springboard)) { *status = 5; return 0; }
    *status = 0;
    return 0;
}

static int run(void) {
    MARK("CFBUNDLE CREATE CoreFoundation");
    if (!open_sample(&core)) return 1;
    pthread_t thread;
    int status = 6;
    if (pthread_create(&thread, 0, worker, &status) != 0) return 2;
    // On join failure the worker may still own references and the status pointer.
    if (pthread_join(thread, 0) != 0) _exit(6);
    if (status) return status;
    MARK("CFBUNDLE READ Foundation");
    if (!read_sample(&foundation)) return 7;
    MARK("CFBUNDLE READ SpringBoard");
    if (!read_sample(&springboard)) return 8;
    return 0;
}

int main(void) {
    MARK("CFBUNDLE START");
    int status = run();
    close_sample(&springboard);
    close_sample(&foundation);
    close_sample(&core);
    if (!status) MARK("CFBUNDLE PASS");
    return status;
}
