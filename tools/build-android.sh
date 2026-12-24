#!/usr/bin/env bash
# The client for Android phones as one package: dist/ebachat-blood.apk (arm64, Android 8 and later). On Windows, with the Android SDK
# (ANDROID_HOME: a platform, build tools, an NDK) and Android Studio's Java, or another in JAVA_HOME. Everything comes from them:
# no Gradle, no libraries. Signed with the debug key, unless EBACHAT_KEYSTORE names another one, whose password
# is then in EBACHAT_KEYSTORE_PASS (and the key's own in EBACHAT_KEY_PASS).
set -euo pipefail
cd "$(dirname "$0")/.."
. tools/env.sh
newest() { ls -d "$1"/* | sort -V | tail -1; }
SDK="$(cygpath -m "${ANDROID_HOME:?where the Android SDK is}")"; NDK="$(newest "$SDK/ndk")/toolchains/llvm/prebuilt/windows-x86_64/bin"; TOOLS="$(newest "$SDK/build-tools")"; JAR="$(newest "$SDK/platforms")/android.jar"
JAVA="$(cygpath -m "${JAVA_HOME:-C:/Program Files/Android/Android Studio/jbr}")/bin"
O=.blood/android; S=app/native/android; mkdir -p $O/obj dist
rm -rf $O/stage; mkdir -p $O/stage/{res/mipmap-xxxhdpi,gen,classes,dex,apk/lib/arm64-v8a}

# The part in C, a file each at a time; then Blood's, which clang-android.c puts together with it.
CC=("$NDK/clang.exe" --target=aarch64-linux-android26 -D_GNU_SOURCE -std=gnu2x -O2 -g1 -fPIC -Wall -Wextra -Wno-gnu-statement-expression -I$S -Iapp/native/unix -Iapp/native)
OBJ=(); JOBS=()
VERSION="$(sed -n 's/^pub const VERSION: str = "\(.*\)"/\1/p' app/chat/diag.blood)"; IFS=. read -r major minor patch <<< "$VERSION" # the phone goes by a number: 1.2.3 is 1002003
for f in $S/{jni,sys,draw,curl}.c app/native/unix/{base,copies,net,pics,pdf}.c vendor/ui/android/{shell,gles,text}_android.c; do
    o=$O/obj/$(basename "$f" .c).o; OBJ+=("$o"); "${CC[@]}" -c "$f" -o "$o" & JOBS+=($!)
done
[ $O/cc.exe -nt tools/clang-android.c ] || clang -O2 tools/clang-android.c -o $O/cc.exe
for j in "${JOBS[@]}"; do wait "$j"; done
echo "-shared -Wl,-soname,libebachat.so -Wl,-Bsymbolic -Wl,-z,defs -Wl,-z,max-page-size=16384 ${OBJ[*]} -lEGL -lGLESv3 -landroid -ljnigraphics -llog -lm -ldl" > $O/with.rsp
BLOOD_CPU=generic BLOOD_CC="$(pwd -W)/$O/cc.exe" EB_NDK_CLANG="$NDK/clang.exe" EB_ANDROID_WITH="@$O/with.rsp" blood build eb.main --target android-arm64 -o $O/libebachat.so &
BLOOD=$!

# Java, the pictures, the app's files. The notification's icon and the texts for the system are in res, everything else is assets.
cp -r $S/res $O/stage/; cp assets/icon.png $O/stage/res/mipmap-xxxhdpi/ic_launcher.png
"$TOOLS/aapt2.exe" compile --dir $O/stage/res -o $O/stage/res.zip
"$TOOLS/aapt2.exe" link -o $O/stage/res.apk -I "$JAR" --manifest $S/AndroidManifest.xml --java $O/stage/gen \
    --version-code $((major * 1000000 + minor * 1000 + patch)) --version-name "$VERSION" $O/stage/res.zip
"$JAVA/javac.exe" -encoding UTF-8 -source 11 -target 11 -Xlint:all,-options,-serial -cp "$JAR" -d $O/stage/classes $S/java/app/ebac/ebachat/blood/*.java $O/stage/gen/app/ebac/ebachat/blood/R.java
"$JAVA/java.exe" -cp "$TOOLS/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 26 --lib "$JAR" --output $O/stage/dex $O/stage/classes/app/ebac/ebachat/blood/*.class
wait $BLOOD
cp -r assets $O/stage/apk/; rm -rf $O/stage/apk/assets/{linux,spell,icon-src,icon.ico,icon-unread.ico}; mv $O/stage/dex/classes.dex $O/stage/apk/
"$NDK/llvm-strip.exe" --strip-unneeded -o $O/stage/apk/lib/arm64-v8a/libebachat.so $O/libebachat.so
python - $O/stage <<'PY'
import os, sys, zipfile
s = sys.argv[1]
zipfile.ZipFile(s + "/res.apk").extractall(s + "/apk")
with zipfile.ZipFile(s + "/raw.apk", "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for d, dirs, files in os.walk(s + "/apk"):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(d, f)
            z.write(p, os.path.relpath(p, s + "/apk").replace(os.sep, "/"), zipfile.ZIP_STORED if f == "resources.arsc" else None) # the system maps it
PY
"$TOOLS/zipalign.exe" -f -p 4 $O/stage/raw.apk $O/stage/aligned.apk
DEBUG="$(cygpath -m ~/.android/debug.keystore)"; KEY=(--ks "$DEBUG" --ks-pass pass:android)
[ -f "$DEBUG" ] || { mkdir -p ~/.android; "$JAVA/keytool.exe" -genkeypair -keystore "$DEBUG" -storepass android -keypass android -alias androiddebugkey -keyalg RSA -validity 10000 -dname "CN=Android Debug"; }
[ -z "${EBACHAT_KEYSTORE:-}" ] || KEY=(--ks "$EBACHAT_KEYSTORE" --ks-pass env:EBACHAT_KEYSTORE_PASS --key-pass env:"${EBACHAT_KEY_PASS:+EBACHAT_KEY_PASS}${EBACHAT_KEY_PASS:-EBACHAT_KEYSTORE_PASS}")
"$JAVA/java.exe" -jar "$TOOLS/lib/apksigner.jar" sign "${KEY[@]}" --out dist/ebachat-blood.apk $O/stage/aligned.apk
rm -f dist/ebachat-blood.apk.idsig
ls -l dist/ebachat-blood.apk
