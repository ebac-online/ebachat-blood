#!/bin/bash
# Builds EBAChat.app for both kinds of Mac out of what tools/build-mac.sh packed on Windows, tries it without showing a window and
# puts everything that happened into one file. On the Mac: bash build.sh. It needs Xcode's command line tools and nothing else;
# macOS's own bash is 3.2. What it makes stays in this folder: EBAChat.app, ebachat-report.zip and build/ (kept for the next time).
cd "$(dirname "$0")" || exit 1
TRY=tools/mac/check/run MIN=13.0 ID=br.com.ebaconline.messenger.blood
FRAMEWORKS="-framework AppKit -framework Metal -framework QuartzCore -framework CoreText -framework CoreGraphics -framework ImageIO -framework UniformTypeIdentifiers -framework Carbon -framework CoreVideo -framework IOSurface -framework WebKit -framework UserNotifications -framework Quartz -framework CoreServices -framework CFNetwork -framework Security -framework Foundation"
CPU_arm64=-mcpu=apple-m1 CPU_x86_64=-march=x86-64-v3

# One source for one processor: `build.sh --cc arm64 file`, for xargs. Its words go to a file of their own.
if [ "$1" = --cc ]; then
    a=$2 f=$3 name=$(basename "$3"); name=${name%.*}; cpu=CPU_$a; out=build/obj/$a/$name; film=; [ -f "build/ffmpeg-$a/done" ] && film=1
    [ "$name" = film ] && [ -z "$film" ] && exit 0
    set -- -arch "$a" "${!cpu}" -mmacosx-version-min=$MIN -O2 -g -Wall -Wextra -Wno-unused-parameter -Wunguarded-availability -Wno-deprecated-declarations -ferror-limit=0 -Ivendor/ui -Ivendor/ui/mac -Iapp/native/mac -Iapp/native/unix -Iapp/native -I.
    case $f in
        vendor/*) set -- "$@" -O3 -std=c2x -fobjc-arc -DEB_SHADER_TEXT ;;
        */film.c) set -- "$@" -Os -DFILM_POSTERS_ONLY "-Ibuild/ffmpeg-$a" ;;
        *.m) set -- "$@" -std=gnu2x -fobjc-arc ;;
        *) set -- "$@" -std=gnu2x ;;
    esac
    [ -n "$film" ] || set -- "$@" -DEB_NO_FILM
    [ "$name" = layer ] && set -- "$@" "-DT=\"$PWD/build/try/files\"" "-DO=\"$PWD/build/try/out\""
    rm -f "$out.o"; clang "$@" -c "$f" -o "$out.o" > "$out.txt" 2>&1
    exit 0
fi

R=build/report; rm -rf $R build/obj build/try; mkdir -p $R build/obj/arm64 build/obj/x86_64 build/try/files build/try/out/c build/try/out/dl
T0=$(date +%s); BAD=0
say() { echo "$*"; echo "[$(($(date +%s) - T0)) s] $*" >> $R/log.txt; }
bad() { BAD=$((BAD + 1)); say "ERROR: $*"; }
finish() {
    say "$1"; [ $BAD = 0 ] || sleep 4 # the system writes about a crash a little later
    for a in arm64 x86_64; do for f in build/obj/$a/*.txt; do [ -s "$f" ] && { echo "=== $a $f"; cat "$f"; }; done; done > $R/compiler.txt 2> /dev/null
    find ~/Library/Logs/DiagnosticReports -maxdepth 1 -newer build/started \( -name 'ebachat*' -o -name 'layer*' \) -exec cp {} $R/ \; 2> /dev/null
    rm -f ebachat-report.zip; ditto -c -k --keepParent $R ebachat-report.zip
    echo; echo "Done in $(($(date +%s) - T0)) s. The report to send: $PWD/ebachat-report.zip"
    exit "$2"
}
touch build/started; exec 2>> $R/script.txt # what the script itself stumbles over

SDKROOT=$(xcrun --sdk macosx --show-sdk-path 2> /dev/null); export SDKROOT
if [ -z "$SDKROOT" ] || ! clang --version > /dev/null 2>&1; then
    echo 'There are no build tools. Run  xcode-select --install , wait until it is done and start this script again.'; exit 1
fi
NATIVE=$(uname -m); [ "$(sysctl -n sysctl.proc_translated 2> /dev/null)" = 1 ] && NATIVE=arm64
N=$(sysctl -n hw.ncpu)
{ sw_vers; uname -a; sysctl -n machdep.cpu.brand_string hw.model hw.memsize hw.ncpu; clang --version; echo "SDK $SDKROOT $(xcrun --sdk macosx --show-sdk-version)"; python3 --version; system_profiler SPDisplaysDataType 2> /dev/null; cat version.txt; } > $R/system.txt 2>&1

# ---------------------------------------------------------------- FFmpeg, the first frame of a video; once

film() {
    local d=build/ffmpeg-$1 cpu=CPU_$1
    [ "$(cat "$d/done" 2> /dev/null)" = "$(cat film-flags.txt)" ] && return
    rm -rf "$d"; mkdir -p "$d"; tar xf ffmpeg-*.tar.xz -C "$d" --strip-components 1 || return
    (
        cd "$d" || exit
        # shellcheck disable=SC2046
        ./configure $(cat ../../film-flags.txt) --disable-swresample --disable-x86asm --enable-cross-compile --target-os=darwin --arch="$1" --cc="clang -arch $1" --host-cc=clang \
            --extra-cflags="${!cpu} -mmacosx-version-min=$MIN" --extra-ldflags="-mmacosx-version-min=$MIN" && make -j"$N" libavformat/libavformat.a libavcodec/libavcodec.a libavutil/libavutil.a libswscale/libswscale.a
    ) > "$R/ffmpeg-$1.txt" 2>&1 && cp film-flags.txt "$d/done"
    if [ -f "$d/done" ]; then rm -f "$R/ffmpeg-$1.txt"; else tail -40 "$d/ffbuild/config.log" >> "$R/ffmpeg-$1.txt" 2> /dev/null; fi
}
say "Building FFmpeg (a couple of minutes the first time)"
film arm64 & film x86_64 & wait
for a in arm64 x86_64; do [ -f build/ffmpeg-$a/done ] || bad "FFmpeg for $a was not built: videos will have no covers"; done

# ---------------------------------------------------------------- the program

say "Building the client"
OURS=$(ls vendor/ui/mac/*_mac.m app/native/mac/*.m app/native/unix/*.c app/native/pack.c app/native/film.c)
for f in $OURS $TRY/drive.m $TRY/layer.m; do printf '%s\n' "arm64 $f" "x86_64 $f"; done | xargs -P "$N" -L 1 bash ./build.sh --cc
link() { # arch, name, what else
    local a=$1 name=$2 o; shift 2; o=$(for f in $OURS; do n=$(basename "$f"); echo "build/obj/$a/${n%.*}.o"; done | while read -r x; do [ -f "$x" ] && echo "$x"; done)
    [ -f build/ffmpeg-$a/done ] && set -- "$@" build/ffmpeg-$a/libavformat/libavformat.a build/ffmpeg-$a/libavcodec/libavcodec.a build/ffmpeg-$a/libswscale/libswscale.a build/ffmpeg-$a/libavutil/libavutil.a
    # shellcheck disable=SC2086
    clang -arch $a -mmacosx-version-min=$MIN $o "$@" -Wl,-dead_strip $FRAMEWORKS -o "build/obj/$a/$name" > "build/obj/$a/link-$name.txt" 2>&1
}
for a in arm64 x86_64; do (link $a ebachat $a.a; link $a ebachat-check $a.a build/obj/$a/drive.o; link $a layer build/obj/$a/layer.o) & done; wait
for a in arm64 x86_64; do
    for f in $OURS; do n=$(basename "$f"); grep -q 'error:' "build/obj/$a/${n%.*}.txt" 2> /dev/null && bad "$a: $f does not compile ($(grep -c 'error:' "build/obj/$a/${n%.*}.txt"))"; done
    for p in ebachat ebachat-check layer; do [ -f build/obj/$a/$p ] || bad "$a: $p was not built"; done
done

plist() { # program, name, id
    cat << XML
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>$2</string>
  <key>CFBundleDisplayName</key><string>$2</string>
  <key>CFBundleIdentifier</key><string>$3</string>
  <key>CFBundleExecutable</key><string>$1</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleShortVersionString</key><string>$(sed -n 1p version.txt)</string>
  <key>CFBundleVersion</key><string>$(sed -n 1p version.txt)</string>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleAllowMixedLocalizations</key><true/>
  <key>CFBundleLocalizations</key><array><string>en</string><string>ru</string><string>pt-BR</string><string>es</string></array>
  <key>LSMinimumSystemVersion</key><string>$MIN</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.social-networking</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSSupportsAutomaticGraphicsSwitching</key><true/>
  <key>NSAppTransportSecurity</key><dict><key>NSAllowsArbitraryLoads</key><true/></dict>
</dict></plist>
XML
}
icon() {
    local s i=build/AppIcon.iconset; rm -rf $i; mkdir -p $i
    for s in 16 32 128 256 512; do sips -z $s $s icon.png --out $i/icon_${s}x$s.png > /dev/null; sips -z $((s * 2)) $((s * 2)) icon.png --out "$i/icon_${s}x$s@2x.png" > /dev/null; done
    iconutil -c icns $i -o build/AppIcon.icns
}
bundle() { # where, program, name, id
    local c=$1/Contents b=""; rm -rf "$1"; mkdir -p "$c/MacOS" "$c/Resources"
    for a in arm64 x86_64; do [ -f build/obj/$a/"$2" ] && b="$b build/obj/$a/$2"; done
    [ -n "$b" ] || return 1
    # shellcheck disable=SC2086
    lipo -create $b -output "$c/MacOS/$2" && { [ "$2" != ebachat ] || strip -x "$c/MacOS/$2"; }
    plist "$2" "$3" "$4" > "$c/Info.plist"; cp assets.pack build/AppIcon.icns "$c/Resources/"
    codesign --force --deep -s - "$1" && codesign --verify --deep --strict "$1"
}
icon > $R/bundle.txt 2>&1 || bad "the icon was not built"
bundle EBAChat.app ebachat EBAChat $ID >> $R/bundle.txt 2>&1 || bad "EBAChat.app was not built"
bundle build/try/Check.app ebachat-check "EBAChat check" $ID.check >> $R/bundle.txt 2>&1 || bad "the build for checks was not built"
bundle build/try/Layer.app layer "EBAChat layer" $ID.layer >> $R/bundle.txt 2>&1 || bad "the layer check was not built"
{ lipo -info EBAChat.app/Contents/MacOS/ebachat; otool -L EBAChat.app/Contents/MacOS/ebachat; ls -lR EBAChat.app; codesign -dv EBAChat.app; plutil -lint EBAChat.app/Contents/Info.plist; } >> $R/bundle.txt 2>&1

# ---------------------------------------------------------------- the checks, nothing of them is seen or heard

run() { # seconds, name, command..: its words to a file; one that hangs is looked into and stopped
    local left=$1 name=$2 pid code; shift 2
    "$@" > "$R/$name.txt" 2>&1 & pid=$!
    while kill -0 $pid 2> /dev/null; do
        if [ "$left" -le 0 ]; then sample $pid 2 -file "$R/$name-sample.txt" > /dev/null 2>&1; echo "FAIL hangs" >> "$R/$name.txt"; kill -9 $pid; fi
        sleep 1; left=$((left - 1))
    done
    wait $pid 2> /dev/null; code=$?
    [ $code = 0 ] || echo "FAIL ended with $code" >> "$R/$name.txt"
    if [ $code = 0 ] && ! grep -q '^FAIL' "$R/$name.txt"; then say "  $name: all ok ($(grep -c '^ok' "$R/$name.txt"))"; else bad "$name: $(grep -c '^FAIL' "$R/$name.txt") failed"; grep '^FAIL' "$R/$name.txt" | head -20; fi
}
say "Checking (no window appears, about a minute)"
F=build/try/files; cp -r $TRY/files/. $F/; head -c 30000000 /dev/urandom > $F/big.bin
UP=$( (printf '<pre>'; cat $F/big.bin; printf '<suf>') | md5 -q); export UP
EB_T=$PWD/$F python3 tools/linux-check/srv.py 2> $R/srv.txt & S1=$!
cp -r $TRY/data build/try/data; python3 $TRY/replay.py build/try/data 8098 2> $R/replay.txt & S2=$!
trap 'kill $S1 $S2 2> /dev/null' EXIT
sleep 1.5
export EB_HIDDEN=1
app() { # arch, steps, session
    local d=$PWD/build/try/$1-$2; mkdir -p "$d" "$R/$1"; [ -z "$3" ] || cp "$3" "$d/session.json"
    run 60 "$1-$2" env EB_DRIVE="$PWD/$TRY/$2.txt" EB_SHOTS="$PWD/$R/$1" EBACHAT_SESSION="$d/session.json" LOCALAPPDATA="$d" arch -"$1" build/try/Check.app/Contents/MacOS/ebachat-check
    cp "$d/ebachat-blood/last-panic.txt" "$R/$1-$2-panic.txt" 2> /dev/null
}
for a in $NATIVE $([ "$NATIVE" = arm64 ] && echo x86_64); do
    # Rosetta knows this program's Intel instructions (AVX2) since macOS 15.
    if [ $a != "$NATIVE" ] && { [ "$(sw_vers -productVersion | cut -d. -f1)" -lt 15 ] || ! arch -x86_64 /usr/bin/true 2> /dev/null; }; then say "  $a: cannot run here, only built"; continue; fi
    mkdir -p $R/$a; rm -rf build/try/out; mkdir -p build/try/out/c build/try/out/dl
    [ -f build/obj/$a/layer ] && run 90 $a-layer env EB_SHOTS="$PWD/$R/$a" arch -$a build/try/Layer.app/Contents/MacOS/layer icons.txt
    [ -f build/obj/$a/ebachat-check ] && { app $a login ""; app $a steps $TRY/session.json; }
done
cp build/try/data/{missed,asks}.txt $R/ 2> /dev/null

if [ $BAD = 0 ]; then finish "Everything was built and passed the checks. The client: $PWD/EBAChat.app" 0; else finish "Errors: $BAD" 1; fi
