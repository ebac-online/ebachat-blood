#!/usr/bin/env bash
# Builds the Linux client on Windows: Blood and clang cross-compile, the headers and libraries of Debian 12
# come from the image of tools/linux.Dockerfile, copied to .blood/linux-sysroot at the first run. `tools/build-linux.sh [--dev] [entry] [-o out]`.
set -euo pipefail
cd "$(dirname "$0")/.."
. tools/env.sh
[ -d .blood/linux-sysroot ] || bash tools/linux-sysroot.sh
[ .blood/clang-linux.exe -nt tools/clang-linux.c ] || clang -O2 tools/clang-linux.c -o .blood/clang-linux.exe
BLOOD_CC="$(cygpath -w "$PWD/.blood/clang-linux.exe")"; export BLOOD_CC
exec blood build --target x86_64-linux-gnu "$@"
