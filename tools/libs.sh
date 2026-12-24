#!/usr/bin/env bash
# Builds what the client carries of others' work, out of their own releases: FFmpeg (videos and sound) as app/native/film.lib for
# Windows and assets/linux/libfilm.so for Linux, Hunspell as assets/linux/libspell.so, PDFium as it is published, the
# dictionaries of assets/spell. Everything is kept in the repository: run it after a change of app/native/film.c or tools/libs,
# or for a newer version (the archive's name and sum below). `tools/libs.sh [linux|windows]`, both without a word; `ffmpeg` only
# fetches its source, for tools/build-mac.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
. tools/env.sh
root=$(cygpath -m "$PWD" 2> /dev/null || pwd); src=.blood/src; mkdir -p $src .blood/libs assets/linux assets/spell
get() { # name sum address
    [ -f "$src/$1" ] || { curl -fsSL --retry 3 -o "$src/$1.part" "$3"; mv "$src/$1.part" "$src/$1"; }
    echo "$2 *$src/$1" | sha256sum -c --quiet -
}
get ffmpeg-7.1.1.tar.xz 733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1 https://ffmpeg.org/releases/ffmpeg-7.1.1.tar.xz
[ "${1:-}" != ffmpeg ] || exit 0
# Only what a chat's videos are made of; LGPL parts alone.
common='--disable-everything --disable-programs --disable-doc --disable-avdevice --disable-avfilter --disable-postproc --disable-network --disable-autodetect --disable-debug --disable-iamf --enable-small
    --enable-demuxer=mov,matroska --enable-decoder=h264,hevc,vp8,vp9 --enable-parser=h264,hevc,vp8,vp9'

if [ "${1:-linux}" = linux ]; then
    get hunspell-1.7.2.tar.gz 11ddfa39afe28c28539fe65fc4f1592d410c1e9b6dd7d8a91ca25d85e9ec65b8 https://github.com/hunspell/hunspell/releases/download/v1.7.2/hunspell-1.7.2.tar.gz
    get pdfium-8125.tgz e1c3ce6e270cb5e0c20816b379ad9f2c1309972697c505f508de92bf5e7d6659 https://github.com/bblanchon/pdfium-binaries/releases/download/chromium%2F8125/pdfium-linux-x64.tgz
    tar -xzf $src/pdfium-8125.tgz -O lib/libpdfium.so > assets/linux/libpdfium.so
    dictionaries=https://raw.githubusercontent.com/LibreOffice/dictionaries/79195b017e6d70151337856c59e7d13d311d6630
    for d in ru_RU/ru_RU en/en_US pt_BR/pt_BR es/es_MX; do for e in aff dic; do
        f=assets/spell/$(basename $d).$e; [ -f "$f" ] || curl -fsSL --retry 3 -o "$f" "$dictionaries/$d.$e"
    done; done
    mkdir -p $src/dic
    for d in ru_RU/README_ru_RU.txt en/README_en_US.txt pt_BR/README_en.txt es/LICENSE.md; do f=$src/dic/${d/\//_}; [ -f "$f" ] || curl -fsSL --retry 3 -o "$f" "$dictionaries/$d"; done
    bash tools/libs/licenses.sh
    docker image inspect ebachat-linux > /dev/null 2>&1 || docker build -t ebachat-linux -f tools/linux.Dockerfile tools
    MSYS_NO_PATHCONV=1 docker run --rm -v "$root/$src:/src:ro" -v "$root/.blood/libs:/out" -v "$root/app/native:/app:ro" -v "$root/tools/libs:/t:ro" -v "$root/assets/linux:/lib-out" ebachat-linux sh /t/linux.sh "$common"
fi

if [ "${1:-windows}" = windows ]; then
    d=.blood/libs/ffmpeg-7.1.1
    if [ ! -f $d/objects.txt ]; then
        tar xf $src/ffmpeg-7.1.1.tar.xz -C .blood/libs; mkdir -p .blood/libs/tmp
        # There is no make here: the container's names the commands, this machine's clang runs them.
        (cd $d; TMPDIR=../tmp ./configure $common --target-os=win64 --arch=x86_64 --enable-cross-compile --cc=clang --ar=llvm-ar --nm=llvm-nm --ranlib=: --host-cc=clang --disable-swresample --disable-x86asm --enable-w32threads > ../configure-windows.txt 2>&1) \
            || { tail -5 .blood/libs/configure-windows.txt; exit 1; }
        MSYS_NO_PATHCONV=1 docker run --rm -v "$root/$d:/w" ebachat-linux sh -c 'cd /w && make -n V=1 libavformat/libavformat.a libavcodec/libavcodec.a libavutil/libavutil.a libswscale/libswscale.a' > .blood/libs/make-windows.txt 2>&1
        (cd $d; for l in avutil swscale avcodec avformat; do bash ffbuild/libversion.sh $l lib$l/version.h lib$l/version_major.h > lib$l/lib$l.version; done
            grep '^clang.* -c ' ../make-windows.txt | tr '\n' '\0' | xargs -0 -P 16 -n 1 bash -c > ../cc-windows.txt 2>&1 || { grep -m5 'error:' ../cc-windows.txt; exit 1; }
            find . -name '*.o' > objects.txt)
    fi
    (cd $d; clang -DFILM_POSTERS_ONLY -D_CRT_SECURE_NO_WARNINGS -D_USE_MATH_DEFINES -DWIN32_LEAN_AND_MEAN -Oz -ffunction-sections -fdata-sections -Wall -Wextra -Wno-deprecated-declarations -I. -I "$root/app/native" -c "$root/app/native/film.c" -o film.obj
        llvm-lib -nologo -out:"$root/app/native/film.lib" film.obj @objects.txt)
fi
ls -l app/native/film.lib assets/linux
