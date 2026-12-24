#version 450
#include "common.glsl"
layout(location = 0) out vec2 uv;
layout(location = 1) flat out int id;
void main() {
    Image m = images[gl_InstanceIndex];
    vec2 o = corner(gl_VertexIndex);
    gl_Position = ndc((m.rect.xy + o * m.rect.zw) * fr.scale);
    uv = mix(m.uv.xy, m.uv.zw, o);
    id = gl_InstanceIndex;
}
