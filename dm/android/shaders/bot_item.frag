#version 450
// DM_BOT_ITEMS (gfx_vk_items.inc): one item's mark on the lower screen's map. tint.a, its whole part: 1: the game's own icon with a thin outline; 2: a square piece of a texture
// (tint: its corner and side) as a box's side; 3: a texture as it is (a test's sheet); 4: a spark of tint.rgb. Its fraction: .25: higher than the player, .5: lower: see-through
layout(set = 0, binding = 0) uniform sampler2D t;
layout(push_constant) uniform P { vec4 box; vec4 tint; } pc;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
vec4 look(vec2 q, vec2 s) {   // a texture of 128 or 256 texels, a mark of about 30: 16 looks a pixel, as it has no smaller levels here
    vec4 i = vec4(0.0); for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { vec2 u = q + (vec2(x, y) - 1.5) * s; vec4 e = textureLod(t, u, 0.0); e.a *= step(0.0, min(min(u.x, u.y), min(1.0 - u.x, 1.0 - u.y))); i += vec4(e.rgb * e.a, e.a); } return i / 16.0;
}
float h1(vec2 v) { return fract(sin(dot(v, vec2(12.9898, 78.233))) * 43758.5453); }
float vn(vec2 v) { vec2 i = floor(v), f = fract(v); f = f * f * (3.0 - 2.0 * f); return mix(mix(h1(i), h1(i + vec2(1, 0)), f.x), mix(h1(i + vec2(0, 1)), h1(i + vec2(1, 1)), f.x), f.y); }
void main() {
    int mode = int(pc.tint.a); float lv = fract(pc.tint.a); vec2 p = uv - 0.5;
    if (mode >= 20) {   // DM_BOT_PLAN: the map picture (tint.r its scale, .gb its corner, the fraction its turn), from the game's light to the screen's
        vec2 S = vec2(1240.0, 1080.0), q = (uv - pc.tint.gb) * S; float a = lv * 6.2831853, ca = cos(a), sa = sin(a); q = vec2(ca * q.x + sa * q.y, -sa * q.x + ca * q.y) / pc.tint.r / S; vec3 bg = mix(vec3(0.016, 0.02, 0.035), vec3(0.008, 0.01, 0.018), uv.y);
        if (any(lessThan(q, vec2(0.0))) || any(greaterThan(q, vec2(1.0)))) { o = vec4(bg, 1.0); return; } vec3 e = textureLod(t, q, 0.0).rgb; float g = step(1e-5, e.r + e.g + e.b); e *= exp2(-0.5 * float(mode - 20)); { float l = max(dot(e, vec3(0.2126, 0.7152, 0.0722)), 1e-6), k = l * (1.0 + l / 4.0) / (1.0 + l); e *= k / l; e = mix(vec3(k), e, 1.12); } o = vec4(mix(bg, e, g), 1.0); return; }
    if (mode == 3) { vec4 e = textureLod(t, uv, 0.0); o = vec4(mix(vec3(0.1), e.rgb, max(e.a, 0.35)), 1.0); return; }
    if (mode == 4) { vec2 b = abs(p) * 2.0; float d = sqrt(b.x) + sqrt(b.y), e = fwidth(d); o = vec4(mix(pc.tint.rgb, vec3(1.0), smoothstep(0.95, 0.45, d)), 1.0 - smoothstep(1.0 - e, 1.0, d)); return; }
    if (mode == 5) {   // a rounded plate (the map's controls): tint.r width / height, .g its corner's radius (of the height; of the width when that is less), .b 0 dark, 1 dark with a light frame, 2 white, 3 grey, 4 the game's yellow
        vec2 s = vec2(pc.tint.r, 1.0), q = abs(p) * s; float r = pc.tint.g * min(s.x, 1.0), d = length(max(q - s * 0.5 + r, 0.0)) - r, e = fwidth(p.y); int k = int(pc.tint.b + 0.5);
        vec4 f = k == 2 ? vec4(0.9, 0.9, 0.9, 1.0) : k == 3 ? vec4(0.3, 0.3, 0.32, 1.0) : k == 4 ? vec4(1.0, 0.72, 0.03, 1.0) : k == 5 ? vec4(mix(vec3(0.03, 0.035, 0.06), vec3(0.012, 0.014, 0.024), uv.y), 0.94) : k == 6 ? vec4(mix(vec3(0.16, 0.19, 0.28), vec3(0.07, 0.085, 0.14), uv.y), 1.0) : k == 7 ? vec4(0.018, 0.02, 0.032, 1.0) : k == 1 ? vec4(0.035, 0.035, 0.04, 0.85) : vec4(0.01, 0.01, 0.012, 0.62);
        if (k == 5) f.rgb += vec3(0.10, 0.12, 0.18) * smoothstep(-3.5 * e, -1.5 * e, d); if (k == 6) f.rgb += vec3(0.25, 0.28, 0.35) * smoothstep(-3.0 * e, -1.5 * e, d);
        if (k == 1) f = mix(f, vec4(0.9, 0.9, 0.9, 1.0), smoothstep(-4.5 * e, -3.5 * e, d)); o = vec4(f.rgb, f.a * (1.0 - smoothstep(-e, 0.0, d))); return; }
    if (mode == 8) {   // all of a bubble's: an eye, struck through when they are off
        vec2 q = vec2(abs(p.x), abs(p.y)); float e = fwidth(p.y), l = length(vec2(p.x, abs(p.y) + 0.30)) - 0.54, g = 1.0 - smoothstep(0.03, 0.03 + e, abs(l)), k = length(p) - 0.13; g = max(g, 1.0 - smoothstep(0.0, e, k));
        vec3 c = vec3(0.9); if (pc.tint.r > 0.5) { float d = abs(p.x + p.y) * 0.7071, u = abs(p.x - p.y) * 0.7071; g *= smoothstep(0.06, 0.06 + e, d); g = max(g * 0.45, (1.0 - smoothstep(0.03, 0.03 + e, d)) * step(u, 0.42)); } o = vec4(c, g); return; }
    if (mode == 9) {   // a filter's round button: tint.r how much of it is shown (the ring), .g its bubble is open
        float d = length(p) * 2.0, e = fwidth(p.y) * 2.0, a = atan(p.x, -p.y); if (a < 0.0) a += 6.2831853; vec3 c = mix(vec3(0.05, 0.06, 0.10), vec3(0.012, 0.014, 0.024), smoothstep(-0.5, 0.4, p.y)); c += vec3(0.05, 0.055, 0.07) * (1.0 - smoothstep(0.0, 0.5, length(p - vec2(-0.12, -0.26)) * 1.6));
        float g = smoothstep(0.90 - e, 0.90, d), on = step(a, pc.tint.r * 6.2832 + 0.001); vec3 w = pc.tint.g > 0.5 ? vec3(1.0, 0.72, 0.03) : vec3(0.85); c = mix(c, on > 0.5 ? w : w * 0.16, g); o = vec4(c, (1.0 - smoothstep(1.0 - e, 1.0, d)) * mix(0.88, 1.0, g)); return; }
    if (mode == 10) { float d = abs(p.x) * 2.0 - pow(max(1.0 - uv.y, 0.0), 1.5), e = fwidth(d); o = vec4(vec3(0.012, 0.014, 0.024), 0.94 * (1.0 - smoothstep(-e, 0.0, d))); return; }   // the bubble's tail
    if (mode == 7) {   // the events button: the mark the game itself puts on its map
        float d = length(p), e = fwidth(p.y), g = max(1.0 - smoothstep(0.04, 0.04 + e, abs(d - 0.42)), 1.0 - smoothstep(0.0, e, max(abs(p.x) - 0.055, max(p.y - 0.10, -0.27 - p.y)))); g = max(g, 1.0 - smoothstep(0.0, e, max(abs(p.x) - 0.055, abs(p.y - 0.21) - 0.05)));
        vec3 c = mix(vec3(0.0), vec3(1.0, 0.92, 0.05), g); if (pc.tint.r > 0.5) c = vec3(dot(c, vec3(0.3, 0.6, 0.1))) * 0.4; o = vec4(c, (1.0 - smoothstep(0.46, 0.46 + e, d)) * (pc.tint.r > 0.5 ? 0.6 : 1.0)); return; }
    if (mode == 6) {   // the still (0: a compass, its needle up) or follow (1: the player's arrow in a turning ring) button
        float d = length(p), e = fwidth(p.y), a = atan(p.x, -p.y), g = 0.0; vec3 w = vec3(0.9), c = w; g = 1.0 - smoothstep(0.03, 0.03 + e, abs(d - 0.44));
        if (pc.tint.r > 0.5) { float s = abs(a); g *= smoothstep(0.38, 0.42, s) * smoothstep(0.38, 0.42, 3.14159 - s);
            vec2 q = vec2(abs(p.x), p.y); float t = max(q.x * 0.93 + q.y * 0.37 - (-0.27) * -0.37 , q.y - 0.24 + (0.17 - q.x) * 0.55); if (p.y > -0.30) { float m = 1.0 - smoothstep(-e, e, max(q.x - (p.y + 0.29) * 0.42, p.y - 0.24 + max(0.12 - q.x, 0.0) * 0.8)); c = mix(c, vec3(0.85, 0.02, 0.02), m); g = max(g, m); } }
        else { float m = 1.0 - smoothstep(-e, e, abs(p.x) * 2.7 + abs(p.y) - 0.33); c = mix(c, p.y < 0.0 ? vec3(0.85, 0.02, 0.02) : vec3(0.9), m); g = max(g, m); for (int k = 0; k < 4; k++) { float t = 1.5708 * float(k); vec2 z = vec2(sin(t), -cos(t)); float u = dot(p, z), v = abs(dot(p, vec2(-z.y, z.x))); if (u > 0.36 && u < 0.44) g = max(g, 1.0 - smoothstep(0.02, 0.02 + e, v)); } }
        o = vec4(c, g); return; }
    bool far = lv > 0.1; vec3 rim = vec3(0.004, 0.004, 0.006), c; float m;
    if (mode == 2) { vec2 b = abs(p) * 2.0, px = fwidth(uv) * 2.0; float g = max(b.x, b.y), w = max(px.x, px.y), in_ = 0.80; c = vec3(0.0); vec2 q = p / in_ + 0.5, s = fwidth(q) / 8.0;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) c += textureLod(t, pc.tint.xy + clamp(q + (vec2(x, y) - 3.5) * s, 0.0, 1.0) * pc.tint.z, 0.0).rgb; c /= 64.0;
        float r = in_ + w * 1.5; c = mix(c, rim, smoothstep(in_ - w * 0.5, in_ + w * 0.5, g)); o = vec4(c, 1.0 - smoothstep(r - w * 0.5, r + w * 0.5, g)); if (far) o.a *= 0.36; return; }
    if (mode == 11) {   // a machine's symbol in its colour (tint.rgb) with a dark outline, as beside a rider's face on the game's own markers; .75: switched off
        vec2 q = p / 0.86 + 0.5, px = fwidth(q); float i = look(q, px / 4.0).a, m = i; for (int k = 0; k < 24; k++) { float a = 0.2617994 * float(k); m = max(m, look(q + vec2(cos(a), sin(a)) * 2.2 * px, px / 4.0).a); }
        o = vec4(pc.tint.rgb * i / max(m, 1e-4), m); if (lv > 0.7) o = vec4(vec3(dot(o.rgb, vec3(0.3, 0.6, 0.1))) * 0.4, o.a * 0.55); else if (lv > 0.1) o.a *= 0.36; return; }
    if (pc.tint.b > 0.5) {   // a patch: the game's own picture of it (its black border is in it), faint streaks moving through its colour (tint.g: seconds)
        vec2 q = p / 0.98 + 0.5; vec4 i = look(q, fwidth(q) / 4.0); float t = pc.tint.g, n = vn(vec2(q.x * 22.0, q.y * 3.0 - t * 1.2)) * 0.6 + vn(vec2(q.x * 44.0 + 9.0, q.y * 5.0 - t * 1.9)) * 0.4;
        o = vec4(i.rgb / max(i.a, 1e-3) * mix(0.90, 1.10, n), i.a); if (far) o.a *= 0.36; if (pc.tint.r > 0.5) o = vec4(vec3(dot(o.rgb, vec3(0.3, 0.6, 0.1))) * 0.5, o.a * 0.55); return; }
    vec2 q = p / 0.90 + 0.5, px = fwidth(q); vec4 i = look(q, px / 4.0); float r = 1.5; m = i.a;
    for (int k = 0; k < 12; k++) { float a = 0.5235988 * float(k); m = max(m, look(q + vec2(cos(a), sin(a)) * r * px, px / 4.0).a); }   // the outline: the icon's shape widened by r pixels
    c = i.rgb;
    o = vec4((c + rim * (m - i.a)) / max(m, 1e-4), m); if (far) o.a *= 0.36; if (pc.tint.r > 0.5) o = vec4(vec3(dot(o.rgb, vec3(0.3, 0.6, 0.1))) * 0.5, o.a * 0.55);   // tint.r: a button switched off
}
