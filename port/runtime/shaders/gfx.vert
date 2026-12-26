#version 450
/* the Vulkan backend's vertex shader: the same as gfx_gl.c's, with the screen's y running down (the picture's rows top first) */
layout(location=0) in vec3 pos;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 col;
layout(location=3) in vec4 ofs;
layout(location=4) in float flatw;
layout(location=5) in vec4 box;
layout(push_constant) uniform PC {
    vec2 screen; float squeeze; float anchor;
    float alpha_ref; int alpha_test; int shade; int fog;
    int textured; int ignore_tex_alpha; int pad0; int pad1;
} pc;
layout(location=0) noperspective out vec2 v_uv;
layout(location=1) noperspective out vec4 v_col;
layout(location=2) noperspective out vec4 v_ofs;
layout(location=3) noperspective out float v_invw;
layout(location=4) flat out float v_flat;
layout(location=5) flat out vec4 v_box;
void main() {
    float w = clamp(pos.z, 1e-6, 1e9);
    float x = pc.anchor + (pos.x - pc.anchor) * pc.squeeze;
    gl_Position = vec4(x / pc.screen.x * 2.0 - 1.0, pos.y / pc.screen.y * 2.0 - 1.0, 0.0, 1.0);
    float iw = 1.0 / w;
    v_uv = uv * iw; v_col = col * iw; v_ofs = ofs * iw; v_invw = iw; v_flat = flatw; v_box = box;
}
