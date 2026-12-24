#version 450
#include "common.glsl"
PIC pic;
UV
ID
layout(location = 0) out vec4 ink;
void main() {
    Image m = IMAGE;
    ink = premul(textureLod(pic, uv, 0.0)) * half4(m.tint) * clip_of(m.flags, m.clip, PIXEL / fr.scale);
    if (ink.a <= 0.0005) discard;
}
