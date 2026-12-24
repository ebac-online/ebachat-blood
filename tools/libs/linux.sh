# Runs in the container of tools/linux.Dockerfile: /src the archives, /out what stays between runs, /app app/native, /t this folder, /lib-out where to.
set -e
mkdir /w && cd /w && tar xf /src/ffmpeg-7.1.1.tar.xz && cd ffmpeg-7.1.1
if [ ! -f /out/ffmpeg-linux.tar ]; then
    ./configure $1 --enable-pic --enable-demuxer=mp3,ogg,wav,flac,aac --enable-decoder=aac,mp3float,opus,vorbis,flac,pcm_s16le,pcm_s24le,pcm_f32le,pcm_u8 --enable-parser=aac,mpegaudio,opus,vorbis,flac \
        --extra-cflags='-fvisibility=hidden -ffunction-sections -fdata-sections' > /out/configure-linux.txt 2>&1 || { tail -5 /out/configure-linux.txt; exit 1; }
    make -j"$(nproc)" > /out/make-linux.txt 2>&1 || { tail -20 /out/make-linux.txt; exit 1; }
    tar cf /out/ffmpeg-linux.tar $(find . -name '*.a') libavutil/avconfig.h
else tar xf /out/ffmpeg-linux.tar; fi
link='-Wl,--gc-sections -Wl,-Bsymbolic -Wl,--exclude-libs,ALL -Wl,-s -Wl,-z,defs -Wl,--version-script=/t/exports.map'
gcc -shared -fPIC -Os -Wall -Wextra -fvisibility=hidden -ffunction-sections -fdata-sections -I. -I/app /app/film.c -o /lib-out/libfilm.so $link \
    libavformat/libavformat.a libavcodec/libavcodec.a libswscale/libswscale.a libswresample/libswresample.a libavutil/libavutil.a -lm -lpthread

cd /w && tar xzf /src/hunspell-1.7.2.tar.gz && cd hunspell-1.7.2/src/hunspell && rm filemgr.cxx hunzip.cxx hunzip.hxx && cp /t/filemgr.hxx /t/spell.cpp .
# Its only use of the C++ library's streams, which weigh more than itself.
sed -i 's/^  std::stringstream ss(text);/  SpellText ss = { text.data(), text.data() + text.size() };/; s/^  while(std::getline(ss, tok, breakchar))/  while(spell_part(ss, tok, breakchar))/; /^void myopen/,/^}/d; s/#include <sstream>/#include "filemgr.hxx"/' csutil.cxx
g++ -std=c++17 -shared -fPIC -Os -DNDEBUG -DHUNSPELL_STATIC -fvisibility=hidden -fvisibility-inlines-hidden -ffunction-sections -fdata-sections -I. ./*.cxx spell.cpp -o /lib-out/libspell.so -static-libstdc++ -static-libgcc $link
chmod 644 /lib-out/*.so
