#version 450
#include "common.glsl"
layout(location = 0) out vec2 uv;
layout(location = 1) flat out int id;
void main() {
    Glyph g = glyphs[gl_InstanceIndex];
    vec2 o = corner(gl_VertexIndex);
    gl_Position = ndc(g.pos + o * unpackHalf2x16(g.size));
    uv = unpackHalf2x16(g.uv_pos) + o * unpackHalf2x16(g.uv_size);
    id = gl_InstanceIndex;
}
