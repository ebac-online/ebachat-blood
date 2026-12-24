#version 450
#define VERT
#include "common.glsl"
UV
ID
void main() {
    Image m = IMAGE;
    vec2 o = corner(VERTEX);
    gl_Position = ndc((m.rect.xy + o * m.rect.zw) * fr.scale);
    uv = mix(m.uv.xy, m.uv.zw, o);
    SEND
}
