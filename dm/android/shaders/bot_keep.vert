#version 450
// DM_BOT_KEEP (gfx_vk_bottom.inc): a kept picture drawn again over the game's UI target; box: its corners in NDC (x0, y0, x1, y1)
layout(push_constant) uniform P { vec4 box; vec4 tint; } pc;
layout(location = 0) out vec2 uv;
void main() {
    int i = gl_VertexIndex;
    vec2 q = vec2((i == 1 || i == 2 || i == 4) ? 1.0 : 0.0, (i == 2 || i == 4 || i == 5) ? 1.0 : 0.0);
    uv = q; gl_Position = vec4(mix(pc.box.xy, pc.box.zw, q), 0.0, 1.0);
}
