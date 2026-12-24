#!/usr/bin/env bash
# Checks the Linux system layer (app/native/linux and unix) in the image of tools/linux.Dockerfile, no windows, about a minute:
# `docker build -t ebachat-linux -f tools/linux.Dockerfile tools`, then `bash tools/linux-check/run.sh`.
if [ ! -d /p ]; then
    cd "$(dirname "$0")/../.." || exit 1
    MSYS_NO_PATHCONV=1 exec docker run --rm -v "$(pwd -W 2>/dev/null || pwd):/p:ro" ebachat-linux bash /p/tools/linux-check/run.sh
fi
set -u
mkdir -p /t /o /tmp/c /tmp/dl /tmp/x /tmp/cache; mkdir -m 700 /tmp/run; export XDG_RUNTIME_DIR=/tmp/run PATH=/tmp/x:$PATH
W="-std=gnu2x -g -O1 -Wall -Wextra -Wno-missing-field-initializers"
F="$(pkg-config --cflags --libs gio-unix-2.0 gdk-pixbuf-2.0 librsvg-2.0 cairo harfbuzz freetype2 fontconfig wayland-client wayland-cursor xcb xcb-randr xkbcommon) -lm -ldl -lpthread"
cd /p/vendor/ui/linux; for f in shell_linux protocols_linux vulkan_linux text_linux; do gcc $W -I. -Ithird_party -I../mac -c $f.c $F -o /o/$f.o & done
cd /p/app/native; for f in linux/*.c unix/*.c pack.c; do gcc $W -I. -Iunix -Ilinux -c $f $F -o /o/app_$(basename $f .c).o & done; wait
H=/p/tools/linux-check; for p in net desk more; do gcc $W -I/p/app/native -I/p/app/native/unix -I/p/app/native/linux $H/$p.c /o/*.o $F -o /tmp/x/$p 2>&1 | grep error & done; gcc $W $H/desktop.c $F -o /tmp/x/desktop 2>&1 | grep error; wait
cp -r /p/assets /tmp/x/; cp /p/assets/icon.png /tmp/cache/; echo hi > "/tmp/a b.txt"
printf '#!/bin/sh\necho "xdg-open $1" >> /tmp/opened\n' > /tmp/x/xdg-open; chmod +x /tmp/x/xdg-open

cd /t; head -c 30000000 /dev/urandom > big.bin; head -c 500 /dev/urandom > junk.png
convert -size 300x200 gradient:red-blue -fill white -draw 'circle 60,60 90,60' a.png; convert a.png a.webp; convert a.png BMP3:a.bmp; convert a.png a0.jpg
convert -delay 10 -size 60x40 xc:red xc:lime xc:blue -loop 0 a.gif; convert a.gif an.webp
echo '<svg xmlns="http://www.w3.org/2000/svg" width="100" height="50"><rect width="100" height="50" rx="10" fill="#c33"/></svg>' > a.svg
python3 -c "
import struct; j = open('a0.jpg', 'rb').read(); e = b'Exif\0\0MM\0*\0\0\0\x08\0\x01\x01\x12\0\x03\0\0\0\x01\0\x06\0\0\0\0\0\0' # lies on its side
open('o6.jpg', 'wb').write(j[:2] + b'\xff\xe1' + struct.pack('>H', len(e) + 2) + e + j[2:])"
# A video that is black at first (the original's), the same as a phone held upright writes it, and cut short.
cp $H/video.mp4 v.mp4; cp $H/talk.mp4 .; cp -r /p/assets/sounds .; head -c 5000 v.mp4 > cut.mp4
python3 -c "
import struct; d = bytearray(open('v.mp4', 'rb').read()); m = d.index(b'tkhd') + 4 + 40; d[m:m + 36] = struct.pack('>9i', 0, 65536, 0, -65536, 0, 0, 0, 0, 1 << 30); open('up.mp4', 'wb').write(d)"
python3 -c "
o = ['<</Type/Catalog/Pages 2 0 R>>', '<</Type/Pages/Kids[3 0 R 5 0 R]/Count 2>>', '<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R>>', '<</Length 29>>stream\n1 0 0 rg 0 0 100 100 re f     \nendstream', '<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 50]>>']
s, at = '%PDF-1.4\n', []
for i, x in enumerate(o): at.append(len(s)); s += '%d 0 obj%s endobj\n' % (i + 1, x)
open('a.pdf', 'w').write(s + 'xref\n0 6\n0000000000 65535 f \n' + ''.join('%010d 00000 n \n' % a for a in at) + 'trailer<</Size 6/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF' % len(s))"; cp junk.png /tmp/x/junk.pdf
printf 'pcm_type.null { }\npcm_type.file { }\npcm.default { type file\n slave.pcm { type null }\n file "/tmp/sound.raw"\n format raw }\n' > /tmp/alsa.conf; export ALSA_CONFIG_PATH=/tmp/alsa.conf
export UP=$( (printf '<pre>'; cat big.bin; printf '<suf>') | md5sum | cut -d' ' -f1)
python3 $H/srv.py 2>/dev/null & sleep 0.7
bad=0; cd /tmp/x; timeout 60 ./net || bad=1
timeout 30 ./more || bad=1
timeout 30 dbus-run-session -- sh -c 'printf pw | gnome-keyring-daemon --unlock --components=secrets > /dev/null; ./more keyring' || bad=1
# A sound server whose output goes nowhere, but takes its time; what is played is written down.
pulseaudio -n --exit-idle-time=-1 -L 'module-null-sink sink_name=n' -L module-native-protocol-unix 2> /dev/null & sleep 0.7
parec -d n.monitor --format=s16le --rate=48000 --channels=1 > /tmp/heard.raw & rec=$!; sleep 3 # the server loses the first moments after it wakes up
timeout 60 ./more player || bad=1; kill $rec
python3 -c "
import array; a = array.array('h', open('/tmp/heard.raw', 'rb').read()); n = 480; loud = [max(map(abs, a[i:i + n])) > 500 for i in range(0, len(a) - n, n)]
f = loud.index(True); run = loud[f:f + 395]; w = a[(f + 100) * n:(f + 300) * n]; hz = sum(x < 0 <= y for x, y in zip(w, w[1:])) / 2
print('ok  ' if all(run) and 438 < hz < 442 else 'FAIL', 'the sound has no holes'); print('     %d quiet of %d, %.0f Hz' % (run.count(False), len(run), hz)); exit(not all(run))" || bad=1
off=$(convert jpeg:/tmp/c/62 -rotate 90 miff:- | compare -metric MAE - jpeg:/tmp/c/63 null: 2>&1 | cut -d. -f1) # of 65535
if [ "${off:-65535}" -lt 1500 ]; then echo "ok   a phone's video stands upright"; else echo "FAIL a phone's video stands upright ($off)"; bad=1; fi

timeout 40 dbus-run-session -- bash -c 'desktop & sleep 0.3; desk; sleep 1.5' > /tmp/log 2>&1; cat /tmp/opened >> /tmp/log
desk crash 2>/dev/null; desk trap 2>/dev/null; timeout 1 dbus-run-session -- desk second >/dev/null 2>&1; cat /tmp/cache/last-panic.txt >> /tmp/log
while read -r l; do what=${l%%|*} words=${l#*|}; if grep -a -q -e "$words" /tmp/log; then echo "ok   $what"; else echo "FAIL $what"; bad=1; fi; done < $H/desk.txt
[ $bad = 0 ] || cat /tmp/log
exit $bad
