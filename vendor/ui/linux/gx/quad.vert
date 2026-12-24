#version 450
#include "common.glsl"
layout(location = 0) flat out int id;
void main() {
    Quad q = quads[gl_InstanceIndex];
    float pad = q.kind == 9u ? 3.0 * half4(q.shadow).x + 1.0 : 1.5;
    vec2 px = mix(q.rect.xy - pad, q.rect.xy + q.rect.zw + pad, corner(gl_VertexIndex)) * fr.scale;
    gl_Position = ndc(px);
    id = gl_InstanceIndex;
}
