#!/usr/bin/env bash
# Does a release update itself? `tools/update-check.sh <folder of a signed release>` (tools/sign.sh) starts this system's client
# out of sight, tells it that it is version 0.0.1 and that the folder is GitHub, and waits for it to put the new one in its own place.
# On Linux it needs a screen: xvfb-run.
set -euo pipefail
dir=$(cd "$1" && pwd); t=$(mktemp -d); version=$(sed -n '2s/^ebachat-blood //p' "$dir/latest.txt"); port=8123
mkdir -p "$t/www/latest/download" "$t/www/download" "$t/app"
cp "$dir/latest.txt" "$t/www/latest/download/"; cp -r "$dir" "$t/www/download/v$version"
win() { cygpath -w "$1" 2>/dev/null || echo "$1"; }
case $(uname -s) in
    Darwin) ditto -x -k "$dir/ebachat-blood-mac.zip" "$t/app"; app=$t/app/EBAChat.app; run=$app/Contents/MacOS/ebachat ;;
    Linux) app=$t/app/ebachat-blood-linux; run=$app; cp "$dir/ebachat-blood-linux" "$app"; chmod +x "$app" ;;
    *) app=$t/app/ebachat-blood-windows.exe; run=$app; cp "$dir/ebachat-blood-windows.exe" "$app" ;;
esac
of() { ls -di "$app" | cut -d' ' -f1; } # another file has another number
before=$(of)
"$(command -v python3 || command -v python)" -m http.server $port --bind 127.0.0.1 -d "$(win "$t/www")" 2> "$t/asked.txt" & server=$!
sleep 1
EB_HIDDEN=1 EBACHAT_UPDATE="0.0.1 http://127.0.0.1:$port" EBACHAT_SESSION="$(win "$t/session.json")" LOCALAPPDATA="$(win "$t")" XDG_CACHE_HOME="$t/cache" "$run" > "$t/said.txt" 2>&1 & client=$!
trap 'kill $client $server 2> /dev/null || true' EXIT
for i in $(seq 90); do
    sleep 1
    if [ "$(of 2> /dev/null || echo "$before")" != "$before" ]; then
        sleep 1; kill -0 $client || { echo "it put $version in place and ended"; exit 1; }
        if [ -d "$app" ]; then codesign --verify --deep --strict "$app"; else cmp "$app" "$dir/$(basename "$app")"; fi
        echo "ok: version $version is in place after $i s, and the old one still runs"; exit 0
    fi
done
echo "no update within 90 s; it asked for:"; cat "$t/asked.txt" "$t/said.txt"; exit 1
