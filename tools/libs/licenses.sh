#!/usr/bin/env bash
# assets/licenses.txt: whose work the program carries and on what terms, for `ebachat-blood --licenses`. tools/libs.sh runs it.
set -euo pipefail
cd "$(dirname "$0")/../.."
src=.blood/src
part() { printf '\n\n%s\n%s\n\n' "$1" "$(printf '%s' "$1" | sed 's/./=/g')"; }
{
    cat <<'T'
EBAChat carries the work of others. What it is, where it comes from and its terms:

  FFmpeg 7.1.1, https://ffmpeg.org: videos and sound. LGPL 2.1 or later; built without its GPL parts and without changes.
  PDFium (chromium/8125, github.com/bblanchon/pdfium-binaries): PDF on Linux. BSD and the licences of its parts.
  Hunspell 1.7.2, https://hunspell.github.io: spelling on Linux. MPL 1.1, GPL 2 or LGPL 2.1; built with a file reader of our own.
  Dictionaries of LibreOffice (github.com/LibreOffice/dictionaries): Russian, English, Portuguese, Spanish, unchanged. Terms below.
  minimp3, https://github.com/lieff/minimp3: notifications' sounds. CC0.
  Open Sans and Metropolis: fonts. Lucide and Material Design Icons (pictogrammers.com, Apache 2.0): icons.

The source of the LGPL and MPL parts is at the addresses above; tools/libs.sh of the project's repository builds them, and the
program can be linked again with a changed FFmpeg from the same repository.
T
    part 'FFmpeg: GNU Lesser General Public License 2.1'; tar -xOf $src/ffmpeg-7.1.1.tar.xz ffmpeg-7.1.1/COPYING.LGPLv2.1
    part 'Hunspell'; tar -xOf $src/hunspell-1.7.2.tar.gz hunspell-1.7.2/license.hunspell hunspell-1.7.2/license.myspell
    part 'Hunspell and the Portuguese and Spanish dictionaries: Mozilla Public License 1.1'; tar -xOf $src/hunspell-1.7.2.tar.gz hunspell-1.7.2/COPYING.MPL
    part 'The Russian dictionary'; cat $src/dic/ru_RU_README_ru_RU.txt
    part 'The English dictionary'; cat $src/dic/en_README_en_US.txt
    part 'The Portuguese dictionary'; cat $src/dic/pt_BR_README_en.txt
    part 'The Spanish dictionary'; cat $src/dic/es_LICENSE.md
    for f in $(tar -tzf $src/pdfium-8125.tgz licenses | grep '\.' | sort); do part "PDFium: $(basename "${f%.*}")"; tar -xzOf $src/pdfium-8125.tgz "$f"; done
    part 'Open Sans'; cat assets/fonts/LICENSE-OpenSans.txt
    part 'Metropolis'; cat assets/fonts/LICENSE-Metropolis.txt
    part 'Lucide'; cat assets/lucide/LICENSE
} | tr -d '\r\f' > assets/licenses.txt
