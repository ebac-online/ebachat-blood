#!/usr/bin/env bash
# A new release: `tools/publish.sh 0.3.0` writes the version down, commits, tags and pushes. GitHub does the rest in about half an hour:
# .github/workflows/build.yml. What is new must be in CHANGELOG.md and committed by then.
set -euo pipefail
cd "$(dirname "$0")/.."
no() { echo "$*"; exit 1; }
version=${1:-}; last=$(git tag -l 'v*' | sort -V | tail -1)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || no "tools/publish.sh <version like 0.3.0>; the last one is ${last:-none}"
[ "$(printf '%s\n' "$last" "v$version" | sort -V | tail -1)" = "v$version" ] && [ "$last" != "v$version" ] || no "$last is out already"
grep -qx "## $version" CHANGELOG.md || no "CHANGELOG.md says nothing about $version"
[ "$(git branch --show-current)" = main ] || no "releases are made of main"
[ -z "$(git status --porcelain)" ] || no "there are changes not committed"
git fetch -q origin main; git merge-base --is-ancestor origin/main main || no "origin/main has commits main has not"
sed -i "s/^pub const VERSION: str = .*/pub const VERSION: str = \"$version\"/" app/chat/diag.blood
sed -i "s/^    version: \".*\"/    version: \"$version\"/" app/package.blood
git diff --quiet || git commit -qam "Version $version"
git tag -a "v$version" -m "EBAChat $version"
git push --atomic origin main "v$version"
echo "https://github.com/ebac-online/ebachat-blood/actions"
