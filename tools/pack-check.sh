#!/usr/bin/env bash
# Packs `assets` into a small program and reads every file back.
set -euo pipefail
cd "$(dirname "$0")/.."
. tools/env.sh
clang -O2 -Wall -Wextra -Wno-deprecated-declarations tools/pack-check.c -o .blood/pack-check.exe
python tools/pack.py "${1:-windows}" .blood/pack-check.exe
(cd assets && find . -type f | sed 's,^\./,,' | grep -vE "^(icon-src/|icon\.ico|icon-unread\.ico)" | { [ "${1:-windows}" = linux ] && cat || grep -vE "^(linux/|spell/)"; }) | .blood/pack-check.exe assets
