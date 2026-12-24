#version 450
#include "common.glsl"
layout(set = 1, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec2 uv;
layout(location = 1) flat in int id;
layout(location = 0) out vec4 ink;
// GPUI's contrast and gamma for text of one coverage a pixel (Windows Terminal's dwrite.hlsl, MIT, Microsoft).
void main() {
    Glyph g = glyphs[id];
    float a = textureLod(atlas, uv, 0.0).r;
    vec4 col = half4(g.color); // straight sRGB
    float cov = g.clip_ix < fr.clip_count ? covered(clips[g.clip_ix].rect, clips[g.clip_ix].radii, gl_FragCoord.xy / fr.scale) : 1.0;
    if (a <= 0.002 || cov <= 0.0) discard;
    float light = dot(col.rgb, vec3(0.30, 0.59, 0.11));
    float k = fr.contrast * clamp(4.0 * (0.75 - light), 0.0, 1.0);
    a = a * (k + 1.0) / (a * k + 1.0);
    a += a * (1.0 - a) * ((fr.gamma.x * light + fr.gamma.y) * a + (fr.gamma.z * light + fr.gamma.w));
    ink = premul(vec4(col.rgb, col.a * clamp(a, 0.0, 1.0) * cov));
}
