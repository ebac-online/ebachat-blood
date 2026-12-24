#version 450
#define VERT
#include "common.glsl"
ID
void main() {
    Quad q = QUAD;
    float pad = q.kind == 9u ? 3.0 * half4(q.shadow).x + 1.0 : 1.5;
    vec2 px = mix(q.rect.xy - pad, q.rect.xy + q.rect.zw + pad, corner(VERTEX)) * fr.scale;
    gl_Position = ndc(px);
    SEND
}
