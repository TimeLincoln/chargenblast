#version 450
/* the Vulkan backend's fragment shader: the same as gfx_gl.c's (the PowerVR's shading, fog and depth) */
layout(location=0) noperspective in vec2 v_uv;
layout(location=1) noperspective in vec4 v_col;
layout(location=2) noperspective in vec4 v_ofs;
layout(location=3) noperspective in float v_invw;
layout(location=4) flat in float v_flat;
layout(location=5) flat in vec4 v_box;
layout(set=0, binding=0, std140) uniform Fog {
    ivec4 table[32];
    vec4 density;          /* x */
    vec4 color;
    vec4 color_vertex;
} fogu;
layout(set=1, binding=0) uniform texture2D tex;
layout(set=2, binding=0) uniform sampler smp;
layout(push_constant) uniform PC {
    vec2 screen; float squeeze; float anchor;
    float alpha_ref; int alpha_test; int shade; int fog;
    int textured; int ignore_tex_alpha; int pad0; int pad1;
} pc;
layout(location=0) out vec4 o;
/* the table's coefficient for a pixel's 1/W times the density, held to 1-255.99: the entry by its power of two (3 bits) and the next
   4 bits, and between an entry's two values (bits 8-15 its start, 0-7 its end) by the rest */
float fog_by_table(float iw) {
    float z = clamp(iw * fogu.density.x, 1.0, 255.9999);
    float e = floor(log2(z));
    float m = z * 16.0 / exp2(e) - 16.0;
    int i = clamp(int(e) * 16 + int(floor(m)), 0, 127);
    int v = fogu.table[i >> 2][i & 3];
    return mix(float((v >> 8) & 255), float(v & 255), fract(m)) / 255.0;
}
void main() {
    float pw = 1.0 / v_invw;
    vec2 uv = v_uv * pw; vec4 col = v_col * pw; vec4 ofs = v_ofs * pw;
    /* a screen sprite takes its picture from the texels its corners span and no others (see gfx_gl.c) */
    if (v_flat > 0.0 && pc.textured != 0) {
        vec2 h = 0.5 / vec2(textureSize(sampler2D(tex, smp), 0));
        vec2 lo = v_box.xy + h, hi = v_box.zw - h, mid = (v_box.xy + v_box.zw) * 0.5;
        uv = vec2(lo.x <= hi.x ? clamp(uv.x, lo.x, hi.x) : mid.x, lo.y <= hi.y ? clamp(uv.y, lo.y, hi.y) : mid.y);
    }
    vec4 t = texture(sampler2D(tex, smp), uv);
    if (pc.ignore_tex_alpha != 0) t.a = 1.0;
    vec4 c;
    if (pc.textured == 0) c = col;
    else if (pc.shade == 0) c = t;
    else if (pc.shade == 1) c = vec4(t.rgb * col.rgb, t.a);
    else if (pc.shade == 2) c = vec4(mix(col.rgb, t.rgb, t.a), col.a);
    else c = t * col;
    c.rgb += ofs.rgb;
    if (pc.fog == 0) c.rgb = mix(c.rgb, fogu.color.rgb, fog_by_table(v_invw));
    else if (pc.fog == 1) c.rgb = mix(c.rgb, fogu.color_vertex.rgb, ofs.a);
    else if (pc.fog == 3) c = vec4(fogu.color.rgb, fog_by_table(v_invw));
    if (pc.alpha_test != 0 && c.a < pc.alpha_ref) discard;
    o = c;
    /* nearness as a logarithm of W: 0 at W = 2^20 and 1 at W = 2^-20; a screen sprite has one W over the whole triangle */
    float w = v_flat > 0.0 ? v_flat : pw;
    gl_FragDepth = clamp((20.0 - log2(max(w, 1e-6))) / 40.0, 0.0, 1.0);
}
