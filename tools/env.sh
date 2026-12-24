# Sourced by the other scripts: puts Blood and Visual Studio's clang on PATH.
for d in "/c/Program Files/Microsoft Visual Studio"/*/*/VC/Tools/Llvm/x64/bin "$(cygpath "${LOCALAPPDATA:-}" 2> /dev/null || true)/Programs/Blood/bin"; do [ ! -d "$d" ] || PATH="$d:$PATH"; done
export PATH
