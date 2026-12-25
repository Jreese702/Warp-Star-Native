#version 450
// The lower screen's composite (front_bot.inc bot_compose): one rectangle of a texture onto one rectangle of the swapchain image; both from the push constants
layout(push_constant) uniform PC { vec4 dst; vec4 uv; vec4 tint; vec4 blur; vec4 w0; vec4 w1; vec4 w2; vec4 w3; } pc;   // dst: x0, y0, x1, y1 in clip space; uv: u0, v0, u1, v1
layout(location = 0) out vec2 o_uv;
void main() {
    vec2 c = vec2(gl_VertexIndex & 1, (gl_VertexIndex >> 1) & 1);   // a strip of four corners
    gl_Position = vec4(mix(pc.dst.xy, pc.dst.zw, c), 0.0, 1.0);
    o_uv = mix(pc.uv.xy, pc.uv.zw, c);
}
