#include "art.h"
#include "menu_look.h"

void art_draw(uint32_t *f, int w, int h, int x, int y, const struct art *a, uint32_t line, const uint32_t *tints)
{
    int at = 0;
    for (int i = 0; i < a->runs; i++) {
        int run = a->rle[i * 3], alpha = a->rle[i * 3 + 1], tint = a->rle[i * 3 + 2];
        if (alpha) {
            uint32_t rgb = tint && tints ? tints[tint - 1] : line;
            for (int k = 0; k < run; k++) {
                int px = x + (at + k) % a->w, py = y + (at + k) / a->w;
                if (px >= 0 && px < w && py >= 0 && py < h)
                    look_fill(f, w, h, px, py, px, py, rgb, alpha);
            }
        }
        at += run;
    }
}
