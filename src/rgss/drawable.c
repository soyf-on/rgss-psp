// The draw list shared by all on-screen objects, and the z-sorted renderer.
#include "rgss.h"

#include <stdlib.h>

static Drawable *all;
static unsigned next_id;

void drawable_link(Drawable *d, void (*draw)(mrb_state *, Drawable *, int, int)) {
    d->id = next_id++;
    d->draw = draw;
    d->prev = NULL;
    d->next = all;
    if (all) all->prev = d;
    all = d;
}

void drawable_unlink(Drawable *d) {
    if (d->prev) d->prev->next = d->next;
    else if (all == d) all = d->next;
    if (d->next) d->next->prev = d->prev;
    d->prev = d->next = NULL;
}

static int cmp_drawables(const void *a, const void *b) {
    const Drawable *x = *(Drawable *const *)a, *y = *(Drawable *const *)b;
    if (x->z != y->z) return x->z < y->z ? -1 : 1;
    return x->id < y->id ? -1 : x->id > y->id;
}

// Draws every drawable whose viewport is `vp`, sorted, shifted by (off_x, off_y).
// Viewports call this for their children; Graphics.update calls it with NULL.
void rgss_render_group(mrb_state *mrb, Viewport *vp, int off_x, int off_y) {
    int n = 0;
    for (Drawable *d = all; d; d = d->next)
        if (d->viewport == vp) n++;
    if (n == 0) return;

    Drawable *stack_buf[256];
    Drawable **order = n <= 256 ? stack_buf : malloc(n * sizeof *order);
    if (!order) return;
    int i = 0;
    for (Drawable *d = all; d; d = d->next)
        if (d->viewport == vp) order[i++] = d;
    qsort(order, n, sizeof *order, cmp_drawables);
    for (i = 0; i < n; i++) order[i]->draw(mrb, order[i], off_x, off_y);
    if (order != stack_buf) free(order);
}

void rgss_render_all(mrb_state *mrb) {
    rgss_render_group(mrb, NULL, 0, 0);
}

// --- Clip stack ------------------------------------------------------------

#define CLIP_DEPTH 8
static RRect clips[CLIP_DEPTH];
static int clip_top; // clips[0] is the whole game screen

void rgss_clip_push(int x, int y, int w, int h) {
    clips[0] = (RRect){ 0, 0, plat_game_w, plat_game_h };
    RRect c = clips[clip_top];
    int x2 = x + w < c.x + c.width ? x + w : c.x + c.width;
    int y2 = y + h < c.y + c.height ? y + h : c.y + c.height;
    if (x < c.x) x = c.x;
    if (y < c.y) y = c.y;
    RRect n = { x, y, x2 - x, y2 - y };
    if (n.width < 0) n.width = 0;
    if (n.height < 0) n.height = 0;
    if (clip_top < CLIP_DEPTH - 1) clips[++clip_top] = n;
    plat_clip(n.x, n.y, n.width, n.height);
}

void rgss_clip_pop(void) {
    if (clip_top > 0) clip_top--;
    RRect c = clips[clip_top];
    if (clip_top == 0) plat_clip_reset();
    else plat_clip(c.x, c.y, c.width, c.height);
}
