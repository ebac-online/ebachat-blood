#version 450
#include "common.glsl"
layout(set = 1, binding = 0) uniform sampler2D pic;
layout(location = 0) in vec2 uv;
layout(location = 1) flat in int id;
layout(location = 0) out vec4 ink;
void main() {
    Image m = images[id];
    ink = premul(textureLod(pic, uv, 0.0)) * half4(m.tint) * clip_of(m.flags, m.clip, gl_FragCoord.xy / fr.scale);
    if (ink.a <= 0.0005) discard;
}
