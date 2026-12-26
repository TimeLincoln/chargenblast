/* gfx_gl.c: the drawing backend for OpenGL 3.3 core (gfx.h).

   The PowerVR takes screen-space vertices: x and y in pixels of the 640x480 frame, and 1/w for depth (larger is nearer).
   Its colour is texture x base colour + offset colour. Depth is written per fragment as a logarithm of W: the PowerVR keeps 1/W
   in a 32-bit float, whose relative precision a 24-bit fixed buffer holding 0.1/W cannot match at a distance (wall decals fought
   the wall). */
#define GL_GLEXT_PROTOTYPES
#ifdef __APPLE__                 /* macOS: its OpenGL core profile header (the C tests run there, tests/c) */
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "port.h"

static SDL_GLContext context;
static GLuint program, vao, vbo, white;
static GLint u_screen, u_squeeze, u_anchor, u_tex, u_alpha_test, u_shade, u_fog, u_fog_table, u_fog_density, u_fog_color, u_fog_color_vertex, u_textured, u_ignore_tex_alpha, u_alpha_ref;

static const char *vs_src =
    "#version 330 core\n"
    "layout(location=0) in vec3 pos;\n"
    "layout(location=1) in vec2 uv;\n"
    "layout(location=2) in vec4 col;\n"
    "layout(location=3) in vec4 ofs;\n"
    "layout(location=4) in float flatw;\n"
    "layout(location=5) in vec4 box;\n"
    "uniform vec2 screen;\n"
    "uniform float squeeze;\n"
    "uniform float anchor;\n"
    "noperspective out vec2 v_uv; noperspective out vec4 v_col; noperspective out vec4 v_ofs; noperspective out float v_invw;\n"
    "flat out float v_flat;\n"
    "flat out vec4 v_box;\n"
    "void main() {\n"
    /* pos.z is W. The vertices are in screen space already (the TA takes them projected), and OpenGL gets them with W 1:
       cutting a triangle at the screen's edge is then plain 2D. The PowerVR's way: 1/W and every attribute over W are
       linear in screen space, and each pixel divides by its 1/W. Given to OpenGL with the vertex's W instead, a far
       triangle it cut at the edge (W in the thousands) came out with a 1/W near the cut that made it the nearest thing
       on the screen: the sky over the road and the HUD */
    "  float w = clamp(pos.z, 1e-6, 1e9);\n"
    /* a wider picture (PORT_WIDESCREEN): the game drew a wider view into its 640 pixels and they are spread over the wider screen;
       a draw of the PowerVR's sprites (the HUD, the menus: render_draw squeeze) is drawn squeezed back to its 4:3 shape, in
       the middle */
    "  float x = anchor + (pos.x - anchor) * squeeze;\n"
    "  gl_Position = vec4(x / screen.x * 2.0 - 1.0, 1.0 - pos.y / screen.y * 2.0, 0.0, 1.0);\n"
    "  float iw = 1.0 / w;\n"
    "  v_uv = uv * iw; v_col = col * iw; v_ofs = ofs * iw; v_invw = iw; v_flat = flatw; v_box = box;\n"
    "}\n";

static const char *fs_src =
    "#version 330 core\n"
    "noperspective in vec2 v_uv; noperspective in vec4 v_col; noperspective in vec4 v_ofs; noperspective in float v_invw;\n"
    "flat in float v_flat;\n"
    "flat in vec4 v_box;\n"
    "uniform sampler2D tex;\n"
    "uniform int alpha_test, shade, textured, ignore_tex_alpha;\n"
    "uniform float alpha_ref;\n"
    "uniform int fog, fog_table[128];\n"
    "uniform float fog_density;\n"
    "uniform vec3 fog_color, fog_color_vertex;\n"
    /* the table's coefficient for a pixel's 1/W times the density, held to 1-255.99: the entry by its power of two (3 bits) and the next
       4 bits, and between an entry's two values (bits 8-15 its start, 0-7 its end) by the rest */
    "float fog_by_table(float iw) {\n"
    "  float z = clamp(iw * fog_density, 1.0, 255.9999);\n"
    "  float e = floor(log2(z));\n"
    "  float m = z * 16.0 / exp2(e) - 16.0;\n"
    "  int v = fog_table[clamp(int(e) * 16 + int(floor(m)), 0, 127)];\n"
    "  return mix(float((v >> 8) & 255), float(v & 255), fract(m)) / 255.0;\n"
    "}\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float pw = 1.0 / v_invw;\n"                  /* this pixel's W: the attributes over W, back to themselves */
    "  vec2 uv = v_uv * pw; vec4 col = v_col * pw; vec4 ofs = v_ofs * pw;\n"
    /* a screen sprite takes its picture from the texels its corners span and no others. On the console's 640 pixels its
       pixels fall on those texels' centres; drawn larger, the smoothing at its edge reached half a texel past it: the next
       letter of a font sheet, the unused rest of a logo's texture, a line along the sprite's side. Held half a texel in */
    "  if (v_flat > 0.0 && textured != 0) {\n"
    "    vec2 h = 0.5 / vec2(textureSize(tex, 0));\n"
    "    vec2 lo = v_box.xy + h, hi = v_box.zw - h, mid = (v_box.xy + v_box.zw) * 0.5;\n"
    "    uv = vec2(lo.x <= hi.x ? clamp(uv.x, lo.x, hi.x) : mid.x, lo.y <= hi.y ? clamp(uv.y, lo.y, hi.y) : mid.y);\n"
    "  }\n"
    "  vec4 t = texture(tex, uv);\n"
    "  if (ignore_tex_alpha != 0) t.a = 1.0;\n"
    "  vec4 c;\n"
    /* the PowerVR's shading instructions: decal, modulate, decal alpha, modulate alpha */
    "  if (textured == 0) c = col;\n"
    "  else if (shade == 0) c = t;\n"
    "  else if (shade == 1) c = vec4(t.rgb * col.rgb, t.a);\n"
    "  else if (shade == 2) c = vec4(mix(col.rgb, t.rgb, t.a), col.a);\n"
    "  else c = t * col;\n"
    "  c.rgb += ofs.rgb;\n"
    "  if (fog == 0) c.rgb = mix(c.rgb, fog_color, fog_by_table(v_invw));\n"
    "  else if (fog == 1) c.rgb = mix(c.rgb, fog_color_vertex, ofs.a);\n"
    "  else if (fog == 3) c = vec4(fog_color, fog_by_table(v_invw));\n"
    "  if (alpha_test != 0 && c.a < alpha_ref) discard;\n"
    "  o = c;\n"
    /* nearness as a logarithm of W, 0 at W = 2^20 and 1 at W = 2^-20: even relative steps in W over the whole range */
    /* a screen sprite has one W over the whole triangle: its constant, not an interpolation that rounding can tilt (two
       sprites at the same depth, the menu's text over its shadow, would otherwise win by triangle halves) */
    "  float w = v_flat > 0.0 ? v_flat : pw;\n"
    "  gl_FragDepth = clamp((20.0 - log2(max(w, 1e-6))) / 40.0, 0.0, 1.0);\n"
    "}\n";

static GLuint shader(GLenum kind, const char *src)
{
    GLuint s = glCreateShader(kind);
    GLint ok;
    glShaderSource(s, 1, &src, 0);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof log, 0, log);
        fprintf(stderr, PORT_NAME ": shader: %s\n", log);
        exit(2);
    }
    return s;
}

static void gl_setup(void)
{
    program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, vs_src));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, fs_src));
    glLinkProgram(program);
    u_screen = glGetUniformLocation(program, "screen");
    u_squeeze = glGetUniformLocation(program, "squeeze");
    u_anchor = glGetUniformLocation(program, "anchor");
    u_tex = glGetUniformLocation(program, "tex");
    u_alpha_test = glGetUniformLocation(program, "alpha_test");
    u_shade = glGetUniformLocation(program, "shade");
    u_fog = glGetUniformLocation(program, "fog");
    u_fog_table = glGetUniformLocation(program, "fog_table");
    u_fog_density = glGetUniformLocation(program, "fog_density");
    u_fog_color = glGetUniformLocation(program, "fog_color");
    u_fog_color_vertex = glGetUniformLocation(program, "fog_color_vertex");
    u_textured = glGetUniformLocation(program, "textured");
    u_ignore_tex_alpha = glGetUniformLocation(program, "ignore_tex_alpha");
    u_alpha_ref = glGetUniformLocation(program, "alpha_ref");
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(struct rvert), (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(struct rvert), (void *)12);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(struct rvert), (void *)20);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(struct rvert), (void *)24);
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(struct rvert), (void *)28);
    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(struct rvert), (void *)offsetof(struct rvert, box));
    for (int i = 0; i < 6; i++)
        glEnableVertexAttribArray(i);
    uint32_t px = 0xFFFFFFFF;
    glGenTextures(1, &white);
    glBindTexture(GL_TEXTURE_2D, white);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}


static int gl_init(SDL_Window *window)
{
    SDL_GLContext c = SDL_GL_CreateContext(window);
    if (!c)
        return 0;
    context = c;
    SDL_GL_SetSwapInterval(0);
    fprintf(stderr, PORT_NAME ": OpenGL %s, %s\n", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER));
    gl_setup();
    return 1;
}

static void gl_texture(unsigned *handle, int w, int h, const uint32_t *rgba)
{
    GLuint t = *handle;
    if (!t)
        glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    *handle = t;
}

/* an off-screen picture at least w x h */
struct target { GLuint fbo, color, depth; int w, h; };
static void use_target(struct target *t, int w, int h)
{
    if (!t->fbo) {
        glGenFramebuffers(1, &t->fbo);
        glGenTextures(1, &t->color);
        glGenRenderbuffers(1, &t->depth);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    if (w > t->w || h > t->h) {
        t->w = w > t->w ? w : t->w;
        t->h = h > t->h ? h : t->h;
        glBindTexture(GL_TEXTURE_2D, t->color);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t->w, t->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
        glBindRenderbuffer(GL_RENDERBUFFER, t->depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, t->w, t->h);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->color, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t->depth);
    }
}

static struct target game, rtt;     /* the game's picture; a render to a texture */
static int last_w, last_h;          /* the game's picture's size in its target */

static void gl_pass_begin(int to_texture, int w, int h, const float bg[3])
{
    use_target(to_texture ? &rtt : &game, w, h);
    if (!to_texture)
        last_w = w, last_h = h;
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glViewport(0, 0, w, h);
    glClearColor(bg[0], bg[1], bg[2], 1.0f);
    glClearDepth(0.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

static void gl_scene(float sw, float sh, const struct gfx_fog *fog, const struct rvert *v, unsigned n)
{
    glUseProgram(program);
    glUniform2f(u_screen, sw, sh);
    glUniform1i(u_tex, 0);
    glUniform1iv(u_fog_table, 128, fog->table);
    glUniform1f(u_fog_density, fog->density);
    glUniform3fv(u_fog_color, 1, fog->color);
    glUniform3fv(u_fog_color_vertex, 1, fog->vertex_color);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(struct rvert) * n, v, GL_STREAM_DRAW);
}

/* the TSP's blend factors: 2 and 3 are the "other" colour, which is the destination's for the source factor and the
   source's for the destination factor */
static const GLenum src_factor[8] = {GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
                                     GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA};
static const GLenum dst_factor[8] = {GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR,
                                     GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA};

static GLint wrap_mode(int w)
{
    return w == 1 ? GL_CLAMP_TO_EDGE : w == 2 ? GL_MIRRORED_REPEAT : GL_REPEAT;
}

static void gl_draw(const struct gfx_state *s, unsigned first, unsigned count)
{
    static const GLenum func[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    glBindTexture(GL_TEXTURE_2D, s->texture ? s->texture : white);
    GLint filter = s->filter ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap_mode(s->wrap_u));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap_mode(s->wrap_v));
    if (s->blend) {
        glEnable(GL_BLEND);
        glBlendFunc(src_factor[s->src & 7], dst_factor[s->dst & 7]);
    } else {
        glDisable(GL_BLEND);
    }
    glUniform1i(u_alpha_test, s->alpha_test);
    glUniform1f(u_squeeze, s->squeeze);
    glUniform1f(u_anchor, s->anchor);
    if (s->scissor) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(s->sx, s->sy, s->sw, s->sh);
    } else
        glDisable(GL_SCISSOR_TEST);
    glUniform1i(u_shade, s->shade);
    glUniform1i(u_fog, s->fog);
    glUniform1i(u_textured, s->textured);
    glUniform1i(u_ignore_tex_alpha, s->ignore_tex_alpha);
    glUniform1f(u_alpha_ref, s->alpha_ref);
    glDepthFunc(func[s->depth_func & 7]);
    glDepthMask(s->depth_write ? GL_TRUE : GL_FALSE);
    glDrawArrays(GL_TRIANGLES, first, count);
}

static void gl_pass_end(void)
{
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void gl_present(int fw, int fh, int x, int y, int vw, int vh)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, game.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBlitFramebuffer(0, 0, fw, fh, x, y, x + vw, y + vh, GL_COLOR_BUFFER_BIT, fw == vw && fh == vh ? GL_NEAREST : GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static const char *const filter_vs =
    "#version 330 core\n"
    "out vec2 uv;\n"
    "void main() {\n"
    "  vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);\n"
    "  uv = p * 0.5 + 0.5;\n"
    "  gl_Position = vec4(p, 0.0, 1.0);\n"
    "}\n";
static const char *const filter_fs =
    "#version 330 core\n"
    "in vec2 uv;\n"
    "out vec4 color;\n"
    "uniform sampler2D tex;\n"
    "uniform vec4 p0, p1, p2;\n"
#include "shaders/filter_body.inc"
    ;

static void gl_filter(int fw, int fh, int x, int y, int vw, int vh, const struct gfx_filter *f)
{
    static GLuint fprog;
    static GLint l_tex, l_p0, l_p1, l_p2;
    if (!fprog) {
        fprog = glCreateProgram();
        glAttachShader(fprog, shader(GL_VERTEX_SHADER, filter_vs));
        glAttachShader(fprog, shader(GL_FRAGMENT_SHADER, filter_fs));
        glLinkProgram(fprog);
        l_tex = glGetUniformLocation(fprog, "tex");
        l_p0 = glGetUniformLocation(fprog, "p0");
        l_p1 = glGetUniformLocation(fprog, "p1");
        l_p2 = glGetUniformLocation(fprog, "p2");
    }
    int bound;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(x, y, vw, vh);
    glUseProgram(fprog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, game.color);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1i(l_tex, 0);
    glUniform4f(l_p0, (float)f->scaler, f->scanlines, (float)f->size, f->mask);
    glUniform4f(l_p1, 0.28f * f->curve, (float)fw, (float)fh, 0.0f);
    glUniform4f(l_p2, 1.0f / game.w, 1.0f / game.h, 0.0f, 0.0f);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
}

static void gl_grab(uint32_t *px, int w, int h)
{
    static struct target s;
    use_target(&s, w, h);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, game.fbo);
    glBlitFramebuffer(0, 0, last_w, last_h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s.fbo);
    glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void gl_show(const uint32_t *px, int w, int h, int win_w, int win_h)
{
    static struct target s;
    int vw = win_w, vh = win_h, bound;
    if (win_w * h > win_h * w)
        vw = win_h * w / h;
    else
        vh = win_w * h / w;
    int x = (win_w - vw) / 2, y = (win_h - vh) / 2;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    use_target(&s, w, h);
    glBindTexture(GL_TEXTURE_2D, s.color);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, px);
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBlitFramebuffer(0, 0, w, h, x, y + vh, x + vw, y, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void gl_set_vsync(int on) { SDL_GL_SetSwapInterval(on ? 1 : 0); }

static void gl_read_target(uint32_t *out, int w, int h)
{
    static uint32_t rows[1024 * 1024];
    glBindFramebuffer(GL_READ_FRAMEBUFFER, rtt.fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rows);
    for (int y = 0; y < h; y++)                       /* GL's rows bottom first */
        for (int x = 0; x < w; x++)
            out[y * w + x] = rows[(h - 1 - y) * w + x];
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void gl_screenshot(unsigned char *px, int w, int h)
{
    unsigned char *rows = malloc((size_t)w * h * 3);
    if (!rows)
        return;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rows);
    for (int y = 0; y < h; y++)
        memcpy(px + (size_t)y * w * 3, rows + (size_t)(h - 1 - y) * w * 3, (size_t)w * 3);
    free(rows);
}

extern SDL_Window *port_window;
static void gl_swap(void)
{
    SDL_GL_SwapWindow(port_window);
}

const struct gfx_ops gfx_gl_ops = {
    "OpenGL", SDL_WINDOW_OPENGL, gl_init, gl_texture, gl_pass_begin, gl_scene, gl_draw, gl_pass_end,
    gl_present, gl_filter, gl_grab, gl_show, gl_read_target, gl_screenshot, gl_swap, gl_set_vsync,
};
