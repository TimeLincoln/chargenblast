/* the control guide's drawings (port/art/): run-length coded alpha with a tint class per pixel */
#ifndef ART_H
#define ART_H
#include <stdint.h>

struct art {
    int w, h, runs;
    const unsigned char *rle;        /* (run, alpha, tint) triples, left to right, top to bottom */
};

/* tint 0 is drawn in `line`, tints 1..4 in tints[0..3] (the pad's Y, X, B and A letters; NULL: in `line` as well) */
void art_draw(uint32_t *f, int w, int h, int x, int y, const struct art *a, uint32_t line, const uint32_t *tints);

extern const struct art art_pad, art_key_q, art_key_w, art_key_e, art_key_a, art_key_d, art_mouse, art_mouse_left, art_mouse_move;
#endif
