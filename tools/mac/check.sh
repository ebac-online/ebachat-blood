#!/usr/bin/env bash
# Type-checks the Mac's Objective-C on Windows: tools/mac/check.sh [file.m..], for Apple's names see headers.py.
set -euo pipefail
cd "$(dirname "$0")/../.."
. tools/env.sh
sdk=.blood/mac/sdk
[ "$sdk/apple.h" -nt tools/mac/headers.py ] || python tools/mac/headers.py "$sdk"
bad=0
if [ $# = 0 ]; then clang -std=gnu2x -Wall -Wextra tools/mac/check/rules.c -o .blood/mac/rules.exe && .blood/mac/rules.exe || bad=1; fi
[ $# -gt 0 ] || set -- vendor/ui/mac/{shell,metal,a11y}_mac.m $(ls app/native/mac/*.m app/native/mac/*.c app/native/unix/*.c app/native/pack.c 2>/dev/null)
inc=.blood/linux-sysroot/usr/include
for f in "$@"; do
    clang -x objective-c --target=x86_64-apple-macos13.0 -march=x86-64-v3 -std=gnu2x -fobjc-arc -fsyntax-only -ferror-limit=0 -Wall -Wextra -Wno-unused-parameter \
        -D__GNU_LIBRARY__=6 -D_GNU_SOURCE -Dst_mtimespec=st_mtim -DEB_SHADER_TEXT -Wno-format -U__nonnull -Xclang -nostdsysteminc -isystem "$sdk" -isystem tools/mac/check -isystem $inc/x86_64-linux-gnu -isystem $inc \
        -I.blood/mac -Ivendor/ui -Ivendor/ui/mac -Iapp/native/mac -Iapp/native/unix -Iapp/native "$f" || bad=1
done
exit $bad
