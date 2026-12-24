// What the app draws, in GLSL: GPUI's quad and shadow, a gradient, pictures and glyphs. The same maths as
// `win/shaders.hlsl` (from gpui's shaders, Apache-2.0, Zed Industries), on straight sRGB colours in device pixels.
#extension GL_GOOGLE_include_directive : require
struct Quad { vec4 rect; vec4 clip; uint kind; uint flags; uvec2 radii; uvec2 border; uvec2 fill; uvec2 second; uvec2 shadow; };
struct Image { vec4 rect; vec4 clip; vec4 uv; uvec2 tint; uint image; uint flags; };
struct Glyph { vec2 pos; uvec2 color; uint size; uint uv_pos; uint uv_size; uint clip_ix; };
struct Clip { vec4 rect; vec4 radii; };
layout(push_constant) uniform Frame { vec4 gamma; vec2 viewport; float scale; float contrast; uint clip_count; } fr;
layout(std430, set = 0, binding = 0) readonly buffer Quads { Quad quads[]; };
layout(std430, set = 0, binding = 1) readonly buffer Images { Image images[]; };
layout(std430, set = 0, binding = 2) readonly buffer Glyphs { Glyph glyphs[]; };
layout(std430, set = 0, binding = 3) readonly buffer Clips { Clip clips[]; };

vec4 half4(uvec2 v) { return vec4(unpackHalf2x16(v.x), unpackHalf2x16(v.y)); }
vec4 ndc(vec2 px) { return vec4(px / fr.viewport * 2.0 - 1.0, 0.0, 1.0); }
vec2 corner(int v) { return vec2(float((0x1A >> v) & 1), float((0x34 >> v) & 1)); }

float sdf(vec2 ctp, float r) {
    if (r == 0.0) return max(ctp.x, ctp.y);
    return length(max(vec2(0.0), ctp)) + min(0.0, max(ctp.x, ctp.y)) - r;
}
float pick(vec2 p, vec4 r) { return p.x < 0.0 ? (p.y < 0.0 ? r.x : r.w) : (p.y < 0.0 ? r.y : r.z); }
vec4 premul(vec4 c) { return vec4(c.rgb * c.a, c.a); }

// How much of the clip `c` covers point `pt`; no radii: all or nothing. A clip of zeros clips nothing.
float covered(vec4 c, vec4 radii, vec2 pt) {
    if (c == vec4(0.0)) return 1.0;
    if (!(c.z > 0.0) || !(c.w > 0.0)) return 0.0;
    if (max(max(radii.x, radii.y), max(radii.z, radii.w)) <= 0.01)
        return pt.x < c.x || pt.x > c.x + c.z || pt.y < c.y || pt.y > c.y + c.w ? 0.0 : 1.0;
    vec2 h = c.zw * 0.5 * fr.scale;
    vec2 p = (pt - c.xy) * fr.scale - h;
    float r = pick(p, radii) * fr.scale;
    return clamp(0.5 - sdf(abs(p) - h + r, r), 0.0, 1.0);
}
float clip_of(uint flags, vec4 clip, vec2 pt) {
    if ((flags & 32u) == 0u) return covered(clip, vec4(0.0), pt);
    uint i = flags >> 16;
    return i < fr.clip_count ? covered(clips[i].rect, clips[i].radii, pt) : 0.0;
}
