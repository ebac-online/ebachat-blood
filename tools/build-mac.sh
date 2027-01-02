#!/usr/bin/env bash
# The Mac client's first half, on Windows: Blood's part compiled into one archive of objects per processor, and with everything
# the Mac needs packed as dist/ebachat-mac.zip. The Mac compiles app/native/mac and vendor/ui/mac against Apple's headers, links,
# makes the bundle and tries it: tools/mac/build.sh. `tools/build-mac.sh [--dev]`
# On a Mac with Blood it does both halves, without the archive: .blood/mac/ebachat-mac/EBAChat.app.
set -euo pipefail
cd "$(dirname "$0")/.."
. tools/env.sh
mkdir -p .blood/mac
if [ "$(uname)" = Darwin ]; then
    BLOOD_CC=$PWD/tools/mac/cc.py store="--db $PWD/.blood/mac/store" # its empty objects are not for other builds
    printf '#!/bin/sh\nexec "%s" --ld "$@"\n' "$BLOOD_CC" > .blood/mac/ld; chmod +x .blood/mac/ld
    python() { python3 "$@"; }
    cygpath() { echo "$2"; }
else
    [ .blood/mac/clang-mac.exe -nt tools/clang-mac.c ] || clang -O2 -Wall -Wextra tools/clang-mac.c -o .blood/mac/clang-mac.exe
    BLOOD_CC="$(cygpath -m "$PWD/.blood/mac/clang-mac.exe")" store=
fi
export BLOOD_CC
for arch in arm64 x86_64; do
    out=.blood/mac/$arch.a; rm -f "$out"
    EB_MAC_OUT="$PWD/$out"; EB_MAC_OUT=$(cygpath -m "$EB_MAC_OUT"); export EB_MAC_OUT
    # shellcheck disable=SC2086
    blood $store build eb.main "$@" --target "${arch/arm64/aarch64}-apple-darwin" -o .blood/mac/unsigned > .blood/mac/$arch.txt 2>&1 || true # it can't sign here
    [ -s "$out" ] || { cat .blood/mac/$arch.txt; exit 1; }
done
python - vendor/ui/mac/ui_types.metal.inc vendor/ui/mac/shaders.metal.inc > .blood/mac/shaders_text.h <<'EOF'
import sys
sys.stdout.reconfigure(newline="\n")
b = b"".join(open(f, "rb").read() for f in sys.argv[1:])
print("\n".join(",".join(map(str, b[i:i + 40])) + "," for i in range(0, len(b), 40)))
EOF

# ---------------------------------------------------------------- the folder for the Mac, and its archive

P=.blood/mac/ebachat-mac run=tools/mac/check/run
[ -f .blood/mac/fixtures/a.pdf ] || bash tools/mac/fixtures.sh
bash tools/libs.sh ffmpeg
mkdir -p "$P"; find "$P" -mindepth 1 -maxdepth 1 ! -name build -exec rm -rf {} + # build/ is the Mac's: FFmpeg, once
mkdir -p "$P/tools/linux-check" "$P/$run"
for f in app/native/mac/* app/native/unix/* app/native/*.h app/native/{pack,film}.c vendor/ui/*.h vendor/ui/mac/*; do case $f in */smoke_*) ;; *) mkdir -p "$P/${f%/*}"; cp "$f" "$P/$f" ;; esac; done
cp tools/linux-check/{net.c,srv.py} "$P/tools/linux-check/"; cp -r $run/. "$P/$run/"; cp -r .blood/mac/fixtures "$P/$run/files"
cp tools/mac/build.sh tools/mac/README.txt .blood/mac/{arm64.a,x86_64.a,shaders_text.h} .blood/src/ffmpeg-7.1.1.tar.xz assets/icon.png "$P/"
python tools/pack.py mac "$P/assets.pack"
(cd assets; find . -name '*.svg' -not -path './icon-src/*' | sed 's,^\./,,' | sort) > "$P/icons.txt"
sed -n "/^common='/,/'\$/p" tools/libs.sh | sed "s/^common='//; s/'\$//" | tr -s ' \n' ' ' > "$P/film-flags.txt"
printf '%s\n%s\n' "$(sed -n 's/^pub const VERSION: str = "\(.*\)"/\1/p' app/chat/diag.blood)" "$(git describe --always --dirty), $(date '+%F %T')" > "$P/version.txt"
if [ "$(uname)" = Darwin ]; then bash "$P/build.sh"; exit; fi
python tools/mac/zip.py "$P" dist/ebachat-mac.zip
ls -l .blood/mac/*.a dist/ebachat-mac.zip
