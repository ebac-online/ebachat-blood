// What the app draws, in GLSL: GPUI's quad and shadow, a gradient, pictures and glyphs. The same maths as
// `win/shaders.hlsl` (from gpui's shaders, Apache-2.0, Zed Industries), on straight sRGB colours in device pixels.
// With ES it is for `../../android/gles_android.c`, OpenGL ES 3.0: no buffers there that a shader may read, so a thing comes as
// attributes, goes on to its pixels whole, and the clips are rows of a picture.
#ifndef ES
#extension GL_GOOGLE_include_directive : require
#endif
struct Quad { vec4 rect; vec4 clip; uint kind; uint flags; uvec2 radii; uvec2 border; uvec2 fill; uvec2 second; uvec2 shadow; };
struct Image { vec4 rect; vec4 clip; vec4 uv; uvec2 tint; uint image; uint flags; };
struct Glyph { vec2 pos; uvec2 color; uint size; uint uv_pos; uint uv_size; uint clip_ix; };
struct Clip { vec4 rect; vec4 radii; };
#ifdef ES
struct Frame { vec4 gamma; vec2 viewport; float scale; float contrast; uint clip_count; };
uniform Frame fr;
uniform highp sampler2D clip_rows;
Clip clip_at(uint i) { ivec2 at = ivec2(int(i % 512u) * 2, int(i / 512u)); return Clip(texelFetch(clip_rows, at, 0), texelFetch(clip_rows, at + ivec2(1, 0), 0)); }
#define CLIP(i) clip_at(i)
#define VERTEX gl_VertexID
#define PIXEL vec2(gl_FragCoord.x, fr.viewport.y - gl_FragCoord.y)
#define PIC uniform sampler2D
#ifdef VERT
#define PASS flat out
#define UV out vec2 uv;
#else
#define PASS flat in
#define UV in vec2 uv;
#endif
PASS vec4 p0; PASS vec4 p1; PASS vec4 p2; PASS uvec4 p3; PASS uvec4 p4; PASS uvec4 p5;
#ifdef VERT
layout(location = 0) in vec4 a0; layout(location = 1) in vec4 a1; layout(location = 2) in vec4 a2;
layout(location = 3) in uvec4 a3; layout(location = 4) in uvec4 a4; layout(location = 5) in uvec4 a5;
#define ID
#define SEND p0 = a0; p1 = a1; p2 = a2; p3 = a3; p4 = a4; p5 = a5;
#define QUAD Quad(a0, a1, a3.x, a3.y, a3.zw, a4.xy, a4.zw, a5.xy, a5.zw)
#define IMAGE Image(a0, a1, a2, a3.xy, a3.z, a3.w)
#define GLYPH Glyph(a0.xy, a3.xy, a3.z, a3.w, a4.x, a4.y)
#else
#define ID
#define QUAD Quad(p0, p1, p3.x, p3.y, p3.zw, p4.xy, p4.zw, p5.xy, p5.zw)
#define IMAGE Image(p0, p1, p2, p3.xy, p3.z, p3.w)
#define GLYPH Glyph(p0.xy, p3.xy, p3.z, p3.w, p4.x, p4.y)
#endif
#else
layout(push_constant) uniform Frame { vec4 gamma; vec2 viewport; float scale; float contrast; uint clip_count; } fr;
layout(std430, set = 0, binding = 0) readonly buffer Quads { Quad quads[]; };
layout(std430, set = 0, binding = 1) readonly buffer Images { Image images[]; };
layout(std430, set = 0, binding = 2) readonly buffer Glyphs { Glyph glyphs[]; };
layout(std430, set = 0, binding = 3) readonly buffer Clips { Clip clips[]; };
#define CLIP(i) clips[i]
#define VERTEX gl_VertexIndex
#define PIXEL gl_FragCoord.xy
#define PIC layout(set = 1, binding = 0) uniform sampler2D
#ifdef VERT
#define UV layout(location = 0) out vec2 uv;
#define ID layout(location = 1) flat out int id;
#define SEND id = gl_InstanceIndex;
#define QUAD quads[gl_InstanceIndex]
#define IMAGE images[gl_InstanceIndex]
#define GLYPH glyphs[gl_InstanceIndex]
#else
#define UV layout(location = 0) in vec2 uv;
#define ID layout(location = 1) flat in int id;
#define QUAD quads[id]
#define IMAGE images[id]
#define GLYPH glyphs[id]
#endif
#endif

vec4 half4(uvec2 v) { return vec4(unpackHalf2x16(v.x), unpackHalf2x16(v.y)); }
#ifdef ES
vec4 ndc(vec2 px) { return vec4(px.x / fr.viewport.x * 2.0 - 1.0, 1.0 - px.y / fr.viewport.y * 2.0, 0.0, 1.0); }
#else
vec4 ndc(vec2 px) { return vec4(px / fr.viewport * 2.0 - 1.0, 0.0, 1.0); }
#endif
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
    return i < fr.clip_count ? covered(CLIP(i).rect, CLIP(i).radii, pt) : 0.0;
}
