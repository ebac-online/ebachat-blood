#!/usr/bin/env bash
# The pictures and files of the Mac's checks, the same as tools/linux-check/run.sh makes for itself, by the Linux image's tools:
# .blood/mac/fixtures. tools/build-mac.sh runs it when they are not there.
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p .blood/mac/fixtures; root=$(pwd -W 2>/dev/null || pwd)
make=$(sed -n '/^cd \/t; head/,/junk.pdf$/p' tools/linux-check/run.sh | sed 's,head -c 30000000 [^;]*; ,,; s,^cp \$H/,cp /p/tools/linux-check/,; s,cp \$H/,cp /p/tools/linux-check/,g; s,/tmp/x/junk.pdf,junk.pdf,')
MSYS_NO_PATHCONV=1 docker run --rm -v "$root:/p:ro" -v "$root/.blood/mac/fixtures:/t" ebachat-linux bash -c "$make"
