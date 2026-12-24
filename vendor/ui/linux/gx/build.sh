#!/usr/bin/env bash
# Shaders to `spv.inc` (Vulkan) and `../../android/es.inc` (OpenGL ES, compiled on the phone); `glslc` is the Android NDK's or shaderc's own.
set -euo pipefail
cd "$(dirname "$0")"
GLSLC="${GLSLC:-$(ls "$LOCALAPPDATA"/Android/Sdk/ndk/*/shader-tools/windows-x86_64/glslc.exe | tail -1)}"
{
  echo "// Made by build.sh out of the .vert and .frag files here."
  for f in quad.vert quad.frag image.vert image.frag glyph.vert glyph.frag; do
    echo "static const uint32_t spv_${f/./_}[] = {"
    "$GLSLC" --target-env=vulkan1.0 -O -mfmt=num -o - "$f" | tr -d '\r'
    echo "};"
  done
} > spv.inc
wc -c spv.inc
{
  echo "// Made by ../linux/gx/build.sh out of the .vert and .frag files there."
  for f in common.glsl quad.vert quad.frag image.vert image.frag glyph.vert glyph.frag; do
    n="${f%.glsl}"
    echo "static const char es_${n/./_}[] ="
    # The heads are the C side's: they say the version, ES and which half this is.
    grep -v '^#version\|^#include\|^#define VERT$' "$f" | tr -d '\r' | sed 's/ *\/\/ .*//; s/^\/\/.*//; /^$/d; s/\\/\\\\/g; s/"/\\"/g; s/.*/  "&\\n"/'
    echo "  ;"
  done
} > ../../android/es.inc
wc -c ../../android/es.inc
