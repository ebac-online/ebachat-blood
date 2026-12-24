#!/usr/bin/env bash
# Makes a folder of built clients a release: `tools/sign.sh <folder> <version>` signs the APK there and writes latest.txt, the
# signed list the clients look for updates in (app/chat/updates.blood). The keys: EBACHAT_UPDATE_KEY (Ed25519, PEM), EBACHAT_KEYSTORE
# and its password in EBACHAT_KEYSTORE_PASS; without them those of ~/.ebachat-keys. GitHub runs it for a release, .github/workflows/build.yml.
set -euo pipefail
cd "$1"; version=$2; keys=~/.ebachat-keys
key=${EBACHAT_UPDATE_KEY:-$keys/update.pem}; store=${EBACHAT_KEYSTORE:-$keys/android.p12}
export EBACHAT_KEYSTORE_PASS="${EBACHAT_KEYSTORE_PASS:-$(cat $keys/android.pass)}"
if [ -f ebachat-blood-android.apk ]; then
    tools=$(ls -d "${ANDROID_HOME:?where the Android SDK is}"/build-tools/* | sort -V | tail -1)
    java=java; [ -z "${JAVA_HOME:-}" ] || java=$JAVA_HOME/bin/java
    "$java" -jar "$tools/lib/apksigner.jar" sign --ks "$store" --ks-pass env:EBACHAT_KEYSTORE_PASS ebachat-blood-android.apk
    rm -f ./*.idsig
fi
{
    printf 'ebachat-blood %s\n' "$version"
    for f in windows:.exe linux: mac:.zip android:.apk; do
        name=ebachat-blood-${f%%:*}${f#*:}
        [ ! -f "$name" ] || printf '%s %s %s %s\n' "${f%%:*}" "$name" "$(wc -c < "$name" | tr -d ' ')" "$(sha256sum < "$name" | cut -d' ' -f1)"
    done
} > list.tmp
openssl pkeyutl -sign -rawin -inkey "$key" -in list.tmp -out sum.tmp
{ od -An -v -tx1 sum.tmp | tr -d ' \n'; echo; cat list.tmp; } > latest.txt
rm -f list.tmp sum.tmp; cat latest.txt
