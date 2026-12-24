#!/usr/bin/env bash
# The client as one file with everything in it: `tools/release.sh windows` makes dist/ebachat-blood.exe, `tools/release.sh linux`
# dist/ebachat-blood, `tools/release.sh android` dist/ebachat-blood.apk; the first two without a word. Python 3 packs, app/native/pack.c unpacks.
set -euo pipefail
cd "$(dirname "$0")/.."
. tools/env.sh
mkdir -p dist
for system in ${1:-windows linux}; do
    if [ "$system" = windows ]; then
        blood build eb.main -o .blood/win-rel.exe; python tools/pack.py windows .blood/win-rel.exe dist/ebachat-blood.exe
    elif [ "$system" = android ]; then bash tools/build-android.sh
    else
        bash tools/build-linux.sh eb.main -o .blood/linux/rel; python tools/pack.py linux .blood/linux/rel dist/ebachat-blood
    fi
done
ls -l dist
