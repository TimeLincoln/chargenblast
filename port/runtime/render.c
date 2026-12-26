/* render.c: the game's pictures. The NAOMI library's drawing calls (nl*, the sprite and polygon submission) record what a
   frame draws (draw.c); port_render_frame draws the records through the drawing backend in use (gfx.h) and clears them. */
#include <stdint.h>
#include <stdio.h>

#include "gfx.h"
#include "port.h"
#include "render.h"

const struct gfx_ops *gfx;

static float background[3];

/* the colour the frame is cleared to: the background plane's (pvr.c) */
void render_set_background(float r, float g, float b)
{
    background[0] = r;
    background[1] = g;
    background[2] = b;
}

void port_render_init(void)
{
    render_setup();
}

static void frame(int to_texture, int w, int h)
{
    gfx->pass_begin(to_texture, w, h, background);
    render_flush(w, h);
    gfx->pass_end();
}

/* where a picture w x h units in shape goes in the window */
static void fit(int win_w, int win_h, int w, int h, int *vw, int *vh)
{
    *vw = win_w, *vh = win_h;
    if (win_w * h > win_h * w)
        *vw = win_h * w / h;
    else
        *vh = win_w * h / w;
}

void render_grab(uint32_t *px, int w, int h)
{
    gfx->grab(px, w, h);
}

void render_show(const uint32_t *px, int w, int h, int win_w, int win_h)
{
    gfx->show(px, w, h, win_w, win_h);
}

/* the picture in the window, in its shape (PORT_WIDESCREEN) and centred. It is drawn a whole number of times as large as the game's 240
   lines: the next size up, then taken down to the window, so that every pixel of the game's looks as wide as the others; with
   "Exact pixels" the largest that fits, with a black edge */
const struct gfx_filter *render_filter;      /* set by platform.c while the retro filters are on */

void port_render_frame(int w, int h)
{
    int vw, vh;
    fit(w, h, PORT_ASPECT_W, PORT_ASPECT_H, &vw, &vh);
    if (vw < 1 || vh < 1)
        return;
    int times = (vh + 239) / 240;
    if (setting[SET_EXACT] && vh >= 240)
        times = vh / 240, vh = times * 240, vw = vh * PORT_ASPECT_W / PORT_ASPECT_H;
    static const int mult[] = {0, 2, 3, 4, 6, 8, 12};          /* SET_RENDERRES: the 3D drawn this many times the game's 240 lines, then scaled to the window */
    if (setting[SET_RENDERRES] > 0 && setting[SET_RENDERRES] < 7)
        times = mult[setting[SET_RENDERRES]];
    int fh = times * 240, fw = fh * PORT_ASPECT_W / PORT_ASPECT_H, x = (w - vw) / 2, y = (h - vh) / 2;
    frame(0, fw, fh);
    if (render_filter)
        gfx->filter(fw, fh, x, y, vw, vh, render_filter);
    else
        gfx->present(fw, fh, x, y, vw, vh);
}

/* a render to a texture: the frame's records drawn into an off-screen target of w x h, the pixels read back as RGBA
   (rows top first) */
extern int render_target_w, render_target_h;

void port_render_to(uint32_t *out, int w, int h)
{
    render_target_w = w;
    render_target_h = h;
    frame(1, w, h);
    render_target_w = render_target_h = 0;
    gfx->read_target(out, w, h);
}
