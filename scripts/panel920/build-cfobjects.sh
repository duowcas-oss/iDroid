#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Link our iOS ARM64 guest using public interface names. The user's installed guest
# supplies the real CoreFoundation and libSystem at runtime.
set -eu
output=${1:-}
case "$output" in
    ""|/*) ;;
    *) output="$PWD/$output" ;;
esac
cd "$(dirname "$0")/../.."
: "${ANDROID_NDK:?set ANDROID_NDK to the Android NDK r29 directory}"
set -- "$ANDROID_NDK"/toolchains/llvm/prebuilt/*/bin
bin=$1
output=${output:-build/guest/cfobjects}
out=$(dirname "$output")
mkdir -p "$out"
work=$(mktemp -d "$out/.cfobjects.XXXXXX")
trap 'rm -rf "$work"' EXIT

# Text-based stub libraries record only the public symbols the test calls and their
# runtime install names. They contain no framework implementation or firmware data.
stub() {
    name=$1
    install_name=$2
    shift 2
    {
        echo '--- !tapi-tbd'
        echo 'tbd-version: 4'
        echo 'targets: [ arm64-ios ]'
        echo "install-name: '$install_name'"
        echo 'exports:'
        echo '  - targets: [ arm64-ios ]'
        echo '    symbols:'
        for symbol in "$@"; do echo "      - _$symbol"; done
        echo '...'
    } > "$work/$name.tbd"
}
stub libSystem /usr/lib/libSystem.B.dylib write memcmp pthread_create pthread_join __stack_chk_fail __stack_chk_guard
stub CoreFoundation /System/Library/Frameworks/CoreFoundation.framework/CoreFoundation \
    CFStringCreateWithCString CFStringGetLength CFStringGetCString CFDictionaryCreate \
    CFDictionaryGetValue kCFTypeDictionaryKeyCallBacks kCFTypeDictionaryValueCallBacks \
    CFRetain CFRelease CFRunLoopGetCurrent CFRunLoopRunInMode kCFRunLoopDefaultMode

"$bin/clang" -target arm64-apple-ios18.0 -std=c11 -ffreestanding -nostdinc -O2 \
    -Wall -Wextra -Werror -DCFPROBE_FREESTANDING -c tests/guest/cfobjects.c -o "$work/test.o"
"$bin/ld64.lld" -arch arm64 -platform_version ios 18.0 18.0 -e _main -fixup_chains \
    -fatal_warnings -o "$work/cfobjects" "$work/test.o" "$work/libSystem.tbd" "$work/CoreFoundation.tbd"
mv "$work/cfobjects" "$output"
