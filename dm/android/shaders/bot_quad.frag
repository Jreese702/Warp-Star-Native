#version 450
// The lower screen's composite (front_bot.inc bc_draw): the texture times the tint (the blurred upper picture dimmed; the HUD image as it is, premultiplied).
// blur.z > 0: the (halved down) texture stretched up with a cubic B-spline (four bilinear reads; blur.xy: the texture's size): smooth, with no texel edges
// or ripple (bilinear shows each texel's edges; spaced taps showed a grid)
// blur.z < 0: the texture blurred, radius -blur.z texels (gblur: the HUD image under a menu, DM_BOT_HUDBLUR)
// blur.w > 0: the road going on below the upper screen (DM_BOT_ART road): the texture holds a band of the upper picture (w2: its x, y, w, h in the picture's pixels);
// each lower screen pixel is put where it would be in the upper picture's pixels below its bottom edge (w1.x: the lower screen's left edge there, w1.yz: its width and
// height there, w0.w: the gap between the screens), then onto the ground plane through the vanishing point (w0.xy): the road's lines go on at their own angles, and
// its ground (nearer than the picture shows) is the band's ground repeated in depth, mirrored
// w0.w > 0 (blur.w 0): a coverage (the game's caption, DM_BOT_BANDS, 12-13): the texture's alpha is the transmittance; the tint's colour at (1 - alpha) * tint.a, blended over
// w2.w > 0 (blur.w 0): the mode cards' slices (DM_BOT_BANDCARD, 12-13): the texture holds 4 cards' slices one under another (w1.x: a card's step in v) and the held
// card's fill at w1.zw; the card whose frame (w2.xy, in the first card) is nearest that fill in hue is the one read (no read back): w2.z 2, its frame colour; 1, the
// quad's rectangle (pc.uv, given in the first card) in that card, opaque. Hue: both linear (w2.w 2: the reads are raw bytes, decoded here; 1: the view decoded
// them), each divided by its largest channel (the fill is a darker, greyer shade of the frame: Air Ride 139,30,19 against 222,2,0). w0[q] > 0: card q's own fill
// to match instead of its frame (RGB bytes + 1, DM_BOT_BANDCARD's c0..c3)
layout(push_constant) uniform PC { vec4 dst; vec4 uv; vec4 tint; vec4 blur; vec4 w0; vec4 w1; vec4 w2; vec4 w3; } pc;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 o_uv;
layout(location = 0) out vec4 o;
vec4 cubic(vec2 uv) {
    vec2 sz = pc.blur.xy, p = uv * sz - 0.5, i = floor(p), f = p - i;
    vec2 f2 = f * f, f3 = f2 * f;
    vec2 w0 = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0, w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0, w2 = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0, w3 = f3 / 6.0;
    vec2 g0 = w0 + w1, g1 = w2 + w3, h0 = (i - 0.5 + w1 / g0) / sz, h1 = (i + 1.5 + w3 / g1) / sz;
    return (texture(tex, vec2(h0.x, h0.y)) * g0.x + texture(tex, vec2(h1.x, h0.y)) * g1.x) * g0.y
         + (texture(tex, vec2(h0.x, h1.y)) * g0.x + texture(tex, vec2(h1.x, h1.y)) * g1.x) * g1.y;
}
vec4 gblur(vec2 uv, float r) {   // blur.z < 0 (12-13, DM_BOT_HUDBLUR): a soft blur of radius r texels, 7 x 7 reads with Gaussian weights; premultiplied colour and transmittance alike
    vec2 ts = (r / 3.0) / vec2(textureSize(tex, 0)); vec4 s = vec4(0.0); float wt = 0.0;
    for (int y = -3; y <= 3; y++) for (int x = -3; x <= 3; x++) { float w = exp(-float(x * x + y * y) / 4.5); s += texture(tex, uv + vec2(float(x), float(y)) * ts) * w; wt += w; }
    return s / wt;
}
vec3 lin(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); }   // sRGB bytes to linear
vec3 enc(vec3 l) { return mix(l * 12.92, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, l)); }   // linear to sRGB bytes
const vec3 NK = vec3(4.0, 8.0, 13.0) / 255.0;   // the cards' names' near black
float ink(vec3 C, vec3 K) {   // how much of K over white C is (0 off the line from white to K: other art)
    vec3 D = K - 1.0; float a = clamp(dot(C - 1.0, D) / max(dot(D, D), 1e-4), 0.0, 1.0); return a * (1.0 - smoothstep(0.035, 0.08, length(C - (1.0 + a * D)))); }
vec3 hue(vec3 c) { return c / max(max(max(c.r, c.g), c.b), 1e-4); }   // its largest channel 1 (darker or lighter shades alike)
void main() {
    vec2 uv = o_uv;
    if (pc.blur.w <= 0.0 && pc.w2.w > 0.0) {   // DM_BOT_BANDCARD: the held card's mode picked here (w0: the held fills given, w1.zw the held fill's texel, w2.xy the frames')
        bool raw = pc.w2.w > 1.5; vec3 kr = texture(tex, pc.w1.zw).rgb, KB = raw ? kr : enc(kr), key = hue(lin(KB)); float off = 0.0, best = 1e9, far = 0.0;
        for (int q = 0; q < 4; q++) { vec3 c = texture(tex, pc.w2.xy + vec2(0.0, float(q) * abs(pc.w1.x))).rgb; c = raw ? lin(c) : c; float fd = 0.0;
            if (pc.w0[q] > 0.5) { float v = pc.w0[q] - 1.0; vec3 fb = vec3(floor(v / 65536.0), mod(floor(v / 256.0), 256.0), mod(v, 256.0)) / 255.0; c = lin(fb);
                vec3 dd = abs(fb - KB); fd = max(max(dd.r, dd.g), dd.b); }
            vec3 d = hue(c) - key; float e = dot(d, d); if (e < best) { best = e; off = float(q) * abs(pc.w1.x); far = fd; } }
        // no card's: a hue no card has, or a held fill given that is not this one (Lessons' 85,22,0 has Top Ride's hue; 12-13 the user: 
        //): plain bands in the held card's own colour, lit as the slices are, no name
        bool none = best > 0.05 || far > 40.0 / 255.0;
        float qi = floor(off / max(abs(pc.w1.x), 1e-6) + 0.5), ts = qi < 0.5 ? pc.w3.x : qi < 1.5 ? pc.w3.y : qi < 2.5 ? pc.w3.z : pc.w3.w, t = abs(ts);
        // the card as the desk shows it: DM_BOT_BANDCARD_GRADE (tint.rgb a, blur.xyz b; a 0: none): the sheet's bytes B lit enc(a * B + b) (the sheet's bytes are
        // linear; measured on the Thor's desk); DM_BOT_BANDCARD_LOOK (w3: the card's colour + 1, 0 none; negative: its name in the bottom band): the frame's colour
        // (the fill, mode 2, is the frame's texel) and the slices' frame-coloured pixels exactly that
        vec3 T = vec3(0.0), f = vec3(0.0);
        if (t > 0.5) { float v = t - 1.0; T = vec3(floor(v / 65536.0), mod(floor(v / 256.0), 256.0), mod(v, 256.0)) / 255.0; }
        f = texture(tex, pc.w2.xy + vec2(0.0, off)).rgb; f = raw ? f : enc(f);
        vec3 B, g; float a = 1.0;
        if (pc.w2.z > 5.5) {   // modes 6..9 (DM_BOT_HOVER, 12-13): the hovered option's name (its strip under the cells: blur.xyz, -blur.w) in the gap the held mode's
                               // name leaves in its own menu: centred at that name's place across the card (tint[card], w1.y the cell's rows), 46% down the cell, at
                               // the strip's scale (Race 60% of the cell's height; 45% of the card's width at most); keyed from the strip's own background (its first texel); 7, 9 the bottom band (the
                               // name's, DM_BOT_BANDNAME_AT); 8, 9 the strip from an sRGB picture (its texels decoded by the blit)
            float md = pc.w2.z; bool lo = (md > 6.5 && md < 7.5) || md > 8.5, ss = md > 7.5;
            if (none || lo != (ts < 0.0)) { o = vec4(0.0); return; }
            float cx = qi < 0.5 ? pc.tint.x : qi < 1.5 ? pc.tint.y : qi < 2.5 ? pc.tint.z : pc.tint.w;
            vec2 sz = vec2(textureSize(tex, 0)); vec4 R = vec4(pc.blur.xyz, -pc.blur.w);
            float sh = (R.w - R.y) * sz.y + 1.0, asp = ((R.z - R.x) * sz.x + 1.0) / sh, nh = pc.w1.y, h = sh * 0.6 * nh / 84.0, w = h * asp;   // (the strip's scale kept: Race 60% of the cell)
            if (w > 0.45 * sz.x) { w = 0.45 * sz.x; h = w / asp; }
            vec2 t = (vec2(uv.x * sz.x, uv.y * nh) - vec2(cx * sz.x - 0.5 * w, 0.46 * nh - 0.5 * h)) / vec2(w, h);
            if (any(lessThan(t, vec2(0.0))) || any(greaterThan(t, vec2(1.0)))) { o = vec4(0.0); return; }
            vec3 r = texture(tex, mix(R.xy, R.zw, t)).rgb, rb = texture(tex, R.xy).rgb;
            vec3 C = raw ? r : enc(r), K = raw ? rb : enc(rb);   // (keyed by its difference from the background, however the strip was encoded: ss unused)
            float a = smoothstep(0.10, 0.30, length(C - K));
            if (pc.w1.x < 0.0) { o = vec4(raw ? C : lin(C), 1.0); return; }   // DM_BOT_HOVER_SHOW=1: the strip as it is, opaque (to check the copy)
            o = vec4(raw ? NK : lin(NK), a); return;   // drawn in the cards' names' near black (12-13: its own colour came out washed out, a ghost)
        }
        if (pc.w2.z > 4.5) {   // mode 5 (DM_BOT_BANDLESSON): Lessons' lettering or icon, its white over the band, only when no mode's card is held
            if (!none) { o = vec4(0.0); return; }
            vec3 r = texture(tex, uv).rgb; vec3 C = raw ? r : enc(r); float w = smoothstep(0.55, 0.9, min(min(C.r, C.g), C.b));
            o = vec4(1.0, 1.0, 1.0, w); return;
        }
        if (pc.w2.z > 2.5) {   // modes 3 and 4 (DM_BOT_BANDNAME): the card's name from its cell (w1.y: a cell's step) over the top (3) or bottom (4) band, the card's
                               // band only: the cell is the name on white, so its ink a = 1 - the smallest channel and its colour unmixed from the white
            if (none || (pc.w2.z > 3.5) != (ts < 0.0)) { o = vec4(0.0); return; }
            vec3 r = texture(tex, uv + vec2(0.0, qi * pc.w1.y)).rgb; vec3 C = raw ? r : enc(r);
            if (uv.y < pc.tint.a) { a = ink(C, NK); B = NK; }   // the name's rows (above tint.a, the dots' strip): its near-black ink only, whatever art moves through its box
            else { a = ink(C, f); B = f; }   // the dots' strip: the frame colour's
            g = pc.tint.r > 0.0 ? enc(clamp(pc.tint.rgb * B + pc.blur.xyz, 0.0, 1.0)) : B; if (t > 0.5 && uv.y >= pc.tint.a) g = T;
            o = vec4(raw ? g : lin(g), a); return;
        }
        if (none) {   // no card's: DM_BOT_BANDCARD_NONE's colour of the moment (tint.a: RRGGBB + 1, the compositor swings it; 0: none), else the held fill, lit
            g = pc.tint.r > 0.0 ? enc(clamp(pc.tint.rgb * KB + pc.blur.xyz, 0.0, 1.0)) : KB;
            if (pc.tint.a > 0.5) { float v = pc.tint.a - 1.0; g = vec3(floor(v / 65536.0), mod(floor(v / 256.0), 256.0), mod(v, 256.0)) / 255.0; }
            o = vec4(raw ? g : lin(g), 1.0); return;
        }
        vec3 r = texture(tex, (pc.w2.z > 1.5 ? pc.w2.xy : uv) + vec2(0.0, off)).rgb; B = raw ? r : enc(r);   // (B: the stored bytes, the view's decode undone)
        B = mix(B, vec3(1.0), ink(B, NK));   // the names keyed out of the art (the only near black on the cards): white again where they lay on white
        g = pc.tint.r > 0.0 ? enc(clamp(pc.tint.rgb * B + pc.blur.xyz, 0.0, 1.0)) : B;
        if (t > 0.5) g = mix(T, g, smoothstep(0.03, 0.12, length(B - f)));   // (the frame's colour and its antialiased edge: the look)
        o = vec4(raw ? g : lin(g), a); return;
    }
    if (pc.blur.w > 0.0) {
        float ybot = pc.w2.y + pc.w2.w, vx = pc.w0.x, vy = pc.w0.y;
        vec2 t = vec2(pc.w1.x + uv.x * pc.w1.y, ybot + pc.w0.w + uv.y * pc.w1.z);   // this pixel in the upper picture's pixels, below its bottom edge
        float d = t.y - vy, X = (t.x - vx) / d, Z = 1.0 / d;   // on the ground: across (X) and depth (Z, 1 / the rows below the vanishing point)
        float zb = 1.0 / (ybot - vy), W = 1.0 / (pc.w2.y - vy) - zb;   // the band's depths: its bottom row zb, its top zb + W
        // nearer than the picture shows: the band's ground again, mirrored back and forth (no seam). The true depths would magnify the band 5 to 30 times (coarse
        // bands); instead the lower screen's depths (its top row the picture's bottom row) walk w1.w bands: the texture at the band's own density, the lines still
        // on their rays through the vanishing point
        float et = zb - 1.0 / (ybot + pc.w0.w - vy), eb = zb - 1.0 / (ybot + pc.w0.w + pc.w1.z - vy);
        float m = mod((zb - Z - et) / max(eb - et, 1e-6) * pc.w1.w * W, 2.0 * W); m = m > W ? 2.0 * W - m : m;
        float Zs = zb + m;
        uv = (vec2(vx + X / Zs, vy + 1.0 / Zs) - pc.w2.xy) / pc.w2.zw;
    }
    vec4 c = pc.blur.z > 0.0 ? cubic(uv) : pc.blur.z < 0.0 ? gblur(uv, -pc.blur.z) : texture(tex, uv);
    if (pc.blur.w <= 0.0 && pc.w0.z > 0.0) c.rgb = mix(c.rgb * 12.92, 1.055 * pow(c.rgb, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c.rgb));   // linear to sRGB bytes
    if (pc.blur.w <= 0.0 && pc.w2.w <= 0.0 && pc.w0.y > 0.0) { o = vec4(c.rgb, pc.w0.y); return; }   // DM_BOT_STILL: the kept lower picture over this one, that strong
    // w0.x > 0 (12-24, DM_BOT_OUTLINE): a black edge w0.x texels wide around what the HUD image holds, inside w3 (its corners in the texture): its alpha is what still shows
    // through, so black is only less of it; what is faint (a shadow, a glow: under about half) gets none
    if (pc.blur.w <= 0.0 && pc.w2.w <= 0.0 && pc.w0.x > 0.0 && all(greaterThanEqual(uv, pc.w3.xy)) && all(lessThanEqual(uv, pc.w3.zw))) {
        vec2 ts = 1.0 / vec2(textureSize(tex, 0)); float a = 1.0;
        for (int i = 0; i < 16; i++) { float t = float(i) * 0.3926991; vec2 d = vec2(cos(t), sin(t)); a = min(a, texture(tex, uv + d * pc.w0.x * ts).a); if ((i & 1) == 0) a = min(a, texture(tex, uv + d * pc.w0.x * 0.5 * ts).a); }
        c.a = min(c.a, smoothstep(0.05, 0.6, a)); }
    if (pc.blur.w <= 0.0 && pc.w0.w > 0.0) { o = vec4(pc.tint.rgb, (1.0 - c.a) * pc.tint.a); return; }
    if (pc.blur.w <= 0.0 && pc.w1.w > 0.0) { float l = dot(c.rgb, vec3(0.2126, 0.7152, 0.0722)); c.rgb = max(mix(vec3(l), c.rgb, pc.w1.w), 0.0); }   // DM_BOT_ART_SAT (12-14: the copied backdrop )
    o = c * pc.tint;
}
