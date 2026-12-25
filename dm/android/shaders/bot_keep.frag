#version 450
// DM_BOT_KEEP: the kept texture as it is, its alpha times tint.a (the fade in); blended over the target (source alpha)
layout(set = 0, binding = 0) uniform sampler2D t;
layout(push_constant) uniform P { vec4 box; vec4 tint; } pc;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
// a small picture drawn more than twice its size (DM_BOT_PICKED): cubic (B-spline and Catmull-Rom halves), its colour weighted by its alpha so no dark rim shows
vec4 w4(float x) { float a = 1.0 - x; vec4 b = vec4(a * a * a, 3.0 * x * x * x - 6.0 * x * x + 4.0, 3.0 * a * a * a - 6.0 * a * a + 4.0, x * x * x) / 6.0;
    vec4 c = vec4(-x + 2.0 * x * x - x * x * x, 2.0 - 5.0 * x * x + 3.0 * x * x * x, x + 4.0 * x * x - 3.0 * x * x * x, -x * x + x * x * x) * 0.5; return mix(b, c, 0.5); }
vec4 big(vec2 p, ivec2 sz) { vec2 q = p - 0.5; ivec2 i = ivec2(floor(q)); vec4 wx = w4(q.x - float(i.x)), wy = w4(q.y - float(i.y)), s = vec4(0.0);
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { ivec2 e = i + ivec2(x - 1, y - 1); if (any(lessThan(e, ivec2(0))) || any(greaterThanEqual(e, sz))) continue;
        vec4 c = texelFetch(t, e, 0); s += vec4(c.rgb * c.a, c.a) * wx[x] * wy[y]; }
    s = max(s, vec4(0.0)); return s.a > 0.001 ? vec4(s.rgb / s.a, min(s.a, 1.0)) : vec4(0.0); }
// alpha above 2 (DM_BOT_PICKED :blur, its alpha less 2): only its colours, a gaussian over about a third of the picture
vec3 wash(vec2 p) { vec3 s = vec3(0.0); float n = 0.0; for (int y = 0; y < 10; y++) for (int x = 0; x < 16; x++) { vec2 c = (vec2(x, y) + 0.5) / vec2(16.0, 10.0), d = (c - p) / vec2(0.12, 0.16);   // (fixed places: a grid that moved with the pixel left stripes)
    float w = exp(-0.5 * dot(d, d)); s += textureLod(t, c, 0.0).rgb * w; n += w; } return s / n; }
void main() { if (pc.tint.a < 0.0) { o = vec4(texture(t, uv).rgb, -pc.tint.a); return; }   // DM_BOT_STILL: the whole kept picture, that strong (its own alpha is what shows through it)
    if (pc.tint.a > 1.5) { o = vec4(wash(uv) * pc.tint.rgb, pc.tint.a - 2.0); return; } ivec2 sz = textureSize(t, 0); vec2 fw = fwidth(uv) * vec2(sz); vec4 c = max(fw.x, fw.y) < 0.5 ? big(uv * vec2(sz), sz) : texture(t, uv); o = vec4(c.rgb * pc.tint.rgb, c.a * pc.tint.a); }
