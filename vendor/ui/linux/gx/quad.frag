#version 450
#include "common.glsl"
layout(location = 0) flat in int id;
layout(location = 0) out vec4 ink;

vec2 erf2(vec2 x) {
    vec2 s = sign(x), a = abs(x);
    x = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a;
    x *= x;
    return s - s / (x * x);
}
float blur_x(float x, float y, float sigma, float r, vec2 h) {
    float d = min(h.y - r - abs(y), 0.0);
    float curved = h.x - r + sqrt(max(0.0, r * r - d * d));
    vec2 v = 0.5 + 0.5 * erf2((x + vec2(-curved, curved)) * (sqrt(0.5) / sigma));
    return v.y - v.x;
}
vec4 over(vec4 below, vec4 above) {
    float a = above.a + below.a * (1.0 - above.a);
    return vec4((above.rgb * above.a + below.rgb * below.a * (1.0 - above.a)) / max(a, 1e-6), a);
}
vec4 quad(Quad q, vec2 c, vec2 h) {
    vec4 bg = half4(q.fill), rr = half4(q.radii) * fr.scale, bw = half4(q.border) * fr.scale; // top, right, bottom, left
    if (abs(c.x) > h.x + 0.01 || abs(c.y) > h.y + 0.01) return vec4(0.0);
    if (bw == vec4(0.0) && rr == vec4(0.0)) return bg;
    float r = pick(c, rr);
    vec2 b = vec2(c.x < 0.0 ? bw.w : bw.y, c.y < 0.0 ? bw.x : bw.z);
    vec2 rb = vec2(b.x == 0.0 ? -0.5 : b.x, b.y == 0.0 ? -0.5 : b.y);
    vec2 cr = abs(c) - h, ctp = cr + r, ip = cr + rb;
    if (ip.x < -0.5 && ip.y < -0.5 && !(ctp.x >= 0.0 && ctp.y >= 0.0)) return bg;
    float outer = sdf(ctp, r), inner;
    if (ctp.x <= 0.0 || ctp.y <= 0.0) inner = -max(ip.x, ip.y);
    else if (ip.x > 0.0 || ip.y > 0.0) inner = -1.0;
    else if (rb.x == rb.y) inner = -(outer + rb.x);
    else {
        vec2 er = max(vec2(0.0), vec2(r) - rb);
        inner = (length(ctp / er) - 1.0) * (er.x + er.y) * -0.5;
    }
    vec4 col = bg;
    if (max(inner, outer) < 0.5) col = mix(bg, over(bg, half4(q.second)), clamp(0.5 - inner, 0.0, 1.0));
    col.a *= clamp(0.5 - outer, 0.0, 1.0);
    return col;
}
vec4 shadow(Quad q, vec2 p, vec2 h) {
    vec4 col = half4(q.fill);
    float r = pick(p, half4(q.radii) * fr.scale), blur = half4(q.shadow).x * fr.scale, a = 0.0;
    if (blur == 0.0) a = clamp(0.5 - sdf(abs(p) - h + r, r), 0.0, 1.0);
    else {
        float low = p.y - h.y, high = p.y + h.y;
        float from = clamp(-3.0 * blur, low, high), to = clamp(3.0 * blur, low, high);
        float st = (to - from) / 4.0, y = from + st * 0.5;
        for (int i = 0; i < 4; i++, y += st)
            a += blur_x(p.x, p.y - y, blur, r, h) * exp(-(y * y) / (2.0 * blur * blur)) / (sqrt(2.0 * 3.14159265) * blur) * st;
    }
    col.a *= a;
    return col;
}
// Two stops along `shadow.xy`, a direction in unit-box space.
vec4 gradient(Quad q, vec2 p, vec2 h) {
    vec2 g = p / max(h * 2.0, vec2(1e-4));
    if (abs(g.x) > 0.5 || abs(g.y) > 0.5) return vec4(0.0);
    vec2 dir = half4(q.shadow).xy;
    vec4 col = mix(half4(q.fill), half4(q.second), clamp(dot(g, dir) / max(abs(dir.x) + abs(dir.y), 1e-4) + 0.5, 0.0, 1.0));
    float r = pick(p, half4(q.radii) * fr.scale);
    if (r > 0.0) col.a *= clamp(0.5 - sdf(abs(p) - h + r, r), 0.0, 1.0);
    return col;
}
void main() {
    Quad q = quads[id];
    float cov = clip_of(q.flags, q.clip, gl_FragCoord.xy / fr.scale);
    vec2 h = q.rect.zw * fr.scale * 0.5;
    vec2 p = gl_FragCoord.xy - q.rect.xy * fr.scale - h;
    vec4 col = q.kind == 9u ? shadow(q, p, h) : q.kind == 10u ? gradient(q, p, h) : quad(q, p, h);
    ink = premul(col) * cov;
    if (ink.a <= 0.0) discard;
}
