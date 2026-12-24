#version 450
#define VERT
#include "common.glsl"
UV
ID
void main() {
    Glyph g = GLYPH;
    vec2 o = corner(VERTEX);
    gl_Position = ndc(g.pos + o * unpackHalf2x16(g.size));
    uv = unpackHalf2x16(g.uv_pos) + o * unpackHalf2x16(g.uv_size);
    SEND
}
