#pragma once

// .inc sources are also dependencies of Blood's native object cache.
static const char ui_shaders_msl[] = {
// ebachat patch: Xcode's compiler may be older than #embed: tools/build-mac.sh writes the bytes out.
#ifdef EB_SHADER_TEXT
#include "shaders_text.h"
#else
#embed "ui_types.metal.inc" suffix(,)
#embed "shaders.metal.inc" suffix(,)
#endif
    0
};
