/* gfx.h: the drawing backends. draw.c and render.c decide what is drawn and where; a backend (gfx_gl.c: OpenGL 3.3 core,
   gfx_vk.c: Vulkan 1.0) does the drawing. The window is made for the backend that is used (platform.c). */
#ifndef GFX_H
#define GFX_H
#include <stdint.h>
#include <SDL3/SDL.h>
#include "render.h"

/* the state of a draw (draw.c: bind_state) */
struct gfx_state {
    unsigned texture;               /* a handle from texture(); 0 the white pixel */
    uint8_t filter;                 /* 0 nearest, 1 linear */
    uint8_t wrap_u, wrap_v;         /* 0 repeat, 1 clamp, 2 mirror */
    uint8_t blend, src, dst;        /* blend on; the PowerVR's factors (0-7) */
    uint8_t depth_func, depth_write;/* the PowerVR's compare (0-7, as in rdraw) and whether it writes */
    uint8_t alpha_test, shade, fog, textured, ignore_tex_alpha;
    uint8_t scissor;                /* on: the rectangle below, in pixels of the picture */
    float squeeze, anchor, alpha_ref;
    int sx, sy, sw, sh;
};

/* the fog registers as one render has them */
struct gfx_fog {
    int table[128];
    float density, color[3], vertex_color[3];
};

/* the retro filters, done on the GPU on the game's picture at whatever size it was drawn (shaders/filter_body.glsl) */
struct gfx_filter {
    int scaler;                     /* 0 off, 1 sharp, 2 2xSaI, 3 xBR */
    float scanlines, mask, curve;   /* 0 to 1, each */
    int size;                       /* the scanlines' thickness, 1 to 3 */
};

struct gfx_ops {
    const char *name;
    uint64_t window_flag;                                  /* SDL_WINDOW_OPENGL or SDL_WINDOW_VULKAN */
    int (*init)(SDL_Window *window);                       /* 1 if it works; 0 and the window is made again for the next */
    /* a texture of w x h RGBA pixels (bytes r g b a, rows top first): *handle is 0 for a new one, else replaced */
    void (*texture)(unsigned *handle, int w, int h, const uint32_t *rgba);
    /* a render: the game's picture (to_texture 0: kept for present, grab) or a render to a texture (read_target), w x h, cleared to bg */
    void (*pass_begin)(int to_texture, int w, int h, const float bg[3]);
    void (*scene)(float sw, float sh, const struct gfx_fog *fog, const struct rvert *v, unsigned n);  /* the vertices, the game's size */
    void (*draw)(const struct gfx_state *s, unsigned first, unsigned count);
    void (*pass_end)(void);
    /* the game's picture, its first fw x fh pixels, into the window at x, y, vw x vh (nearest if it is the same size) */
    void (*present)(int fw, int fh, int x, int y, int vw, int vh);
    /* the same through the filters: the picture's first fw x fh pixels, filtered, into the window at x, y, vw x vh (the rest black) */
    void (*filter)(int fw, int fh, int x, int y, int vw, int vh, const struct gfx_filter *f);
    void (*grab)(uint32_t *px, int w, int h);              /* the game's picture as w x h pixels 0xAARRGGBB, rows top first */
    void (*show)(const uint32_t *px, int w, int h, int win_w, int win_h);   /* w x h pixels 0xAARRGGBB into the window, in its shape and centred */
    void (*read_target)(uint32_t *out, int w, int h);      /* the render to a texture's pixels (bytes r g b a), rows top first */
    void (*screenshot)(unsigned char *rgb, int w, int h);  /* what the window will show, as w x h RGB, rows top first */
    void (*swap)(void);
    void (*set_vsync)(int on);                             /* wait for the display's refresh when swapping (0: as soon as it can) */
};

extern const struct gfx_ops gfx_gl_ops, gfx_vk_ops;
extern SDL_Window *port_window;                            /* platform.c: the window */
extern const struct gfx_ops *gfx;                          /* the one in use */
#endif
