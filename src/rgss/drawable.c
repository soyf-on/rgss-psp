// The draw list shared by all on-screen objects, and the z-sorted renderer.
//
// Screen layout on the 480x272 device screen (games draw on e.g. 640x480):
// the map viewport (marked LAYER_MAP by ruby/psp_layout.rb) is drawn at full
// size, scrolled so the player stays in view; planes follow it (fog etc.);
// everything else (windows, pictures, menus, battles) is shrunk evenly to fit,
// except a CG: a picture covering the whole game screen is shown at the
// device width (top and bottom cut off) and scrolled with the analog stick.
#include "rgss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Drawable *all;
static unsigned next_id;

// --- Draw time per kind (diagnostics) ---------------------------------------
#define KINDS 8
static struct { void (*fn)(mrb_state *, Drawable *, int, int); const char *name; unsigned long us, n, gpu_us; } kinds[KINDS];
// GPU markers of the last profiled frame: marks 2i/2i+1 around a drawable of kind mark_kind[i]
static unsigned char mark_kind[127];
static char mark_what[127][48]; // its image and size (the costliest ones are reported)
static int marks_n, marks_pending;
static struct { unsigned long us; unsigned char kind; char what[48]; } top_gpu[3]; // since the last report

// "name WxH" of the first bitmap a drawable shows, and its size on screen
static void describe(mrb_state *mrb, Drawable *d, char *out, size_t n) {
    extern Bitmap *rgss_mark_probe;
    extern int rgss_mark_probing;
    out[0] = '\0';
    rgss_mark_probe = NULL;
    if (d->mark) { rgss_mark_probing = 1; d->mark(mrb, d); rgss_mark_probing = 0; }
    Bitmap *b = rgss_mark_probe;
    const char *name = b && b->file ? b->file : "(drawn)";
    const char *slash = strrchr(name, '/');
    if (slash) name = slash + 1;
    RRect r = { 0, 0, 0, 0 };
    if (d->bounds) d->bounds(d, &r);
    if (b) snprintf(out, n, "%.20s %dx%d on %dx%d", name, b->width, b->height, r.width, r.height);
}

static void collect_gpu_marks(void) { // (that frame has finished drawing by now)
    if (!marks_pending) return;
    marks_pending = 0;
    for (int i = 0; i < marks_n; i++) {
        unsigned long a = plat_gpu_mark_time(2 * i), b = plat_gpu_mark_time(2 * i + 1);
        if (a && b && b >= a && b - a < 100000) {
            kinds[mark_kind[i]].gpu_us += b - a;
            int slot = -1; // (the 3 costliest single draws)
            for (int k = 0; k < 3; k++)
                if (b - a > top_gpu[k].us && (slot < 0 || top_gpu[k].us < top_gpu[slot].us)) slot = k;
            if (slot >= 0) {
                top_gpu[slot].us = b - a;
                top_gpu[slot].kind = mark_kind[i];
                memcpy(top_gpu[slot].what, mark_what[i], sizeof top_gpu[slot].what);
            }
        }
    }
}
int rgss_drawprof_on;
static unsigned long drawprof_frames;

static unsigned char kind_of(void (*fn)(mrb_state *, Drawable *, int, int), const char *name) {
    for (int i = 0; i < KINDS; i++) {
        if (kinds[i].fn == fn) return (unsigned char)i;
        if (!kinds[i].fn) { kinds[i].fn = fn; kinds[i].name = name; return (unsigned char)i; }
    }
    return KINDS - 1;
}

void rgss_drawprof_report(void) {
    if (!drawprof_frames) return;
    printf("[draw] per frame:");
    for (int i = 0; i < KINDS; i++)
        if (kinds[i].fn && kinds[i].n)
            printf(" %s %.2f ms (%lu, gpu %.2f ms)", kinds[i].name, kinds[i].us / 1000.0 / drawprof_frames,
                   kinds[i].n / drawprof_frames, kinds[i].gpu_us / 1000.0 / drawprof_frames);
    printf("\n");
    if (top_gpu[0].us || top_gpu[1].us || top_gpu[2].us) {
        printf("[draw] costliest on gpu:");
        for (int k = 0; k < 3; k++)
            if (top_gpu[k].us)
                printf(" %s %.2f ms [%s];", kinds[top_gpu[k].kind].name, top_gpu[k].us / 1000.0, top_gpu[k].what);
        printf("\n");
    }
    memset(top_gpu, 0, sizeof top_gpu);
    for (int i = 0; i < KINDS; i++) kinds[i].us = kinds[i].n = kinds[i].gpu_us = 0;
    drawprof_frames = 0;
}

void drawable_link_named(Drawable *d, void (*draw)(mrb_state *, Drawable *, int, int), const char *name) {
    d->id = next_id++;
    d->draw = draw;
    d->kind = kind_of(draw, name);
    d->prev = NULL;
    d->next = all;
    if (all) all->prev = d;
    all = d;
}

void rgss_drawables_mark(mrb_state *mrb) {
    for (Drawable *d = all; d; d = d->next)
        if (d->mark) d->mark(mrb, d);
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

static int cam_x, cam_y; // top-left of the full-size map view, in game coordinates

void rgss_set_camera(int x, int y) {
    int vw = PLAT_SCREEN_W, vh = PLAT_SCREEN_H;
    cam_x = plat_game_w > vw ? clamp_int(x - vw / 2, 0, plat_game_w - vw) : (plat_game_w - vw) / 2;
    cam_y = plat_game_h > vh ? clamp_int(y - vh / 2, 0, plat_game_h - vh) : (plat_game_h - vh) / 2;
}

// The full-size map view on the device: x, y in game coordinates, and size.
void rgss_camera_rect(int *x, int *y, int *w, int *h) {
    *x = cam_x; *y = cam_y; *w = PLAT_SCREEN_W; *h = PLAT_SCREEN_H;
}

// The current transform, mirrored here so rgss_visible_area can invert it.
static float cur_scale = 1, cur_x = 0, cur_y = 0;

static void set_transform(float scale, float x, float y) {
    cur_scale = scale;
    cur_x = x;
    cur_y = y;
    plat_set_transform(scale, x, y);
}

void rgss_device_transform(void) { set_transform(1, 0, 0); }

// Whole game screen shrunk evenly to fit, centred.
static void ui_transform(void) {
    float sx = (float)PLAT_SCREEN_W / plat_game_w, sy = (float)PLAT_SCREEN_H / plat_game_h;
    float s = sx < sy ? sx : sy;
    if (s > 1) s = 1;
    set_transform(s, (PLAT_SCREEN_W - plat_game_w * s) / 2, (PLAT_SCREEN_H - plat_game_h * s) / 2);
}

static void map_transform(void) { set_transform(1, (float)-cam_x, (float)-cam_y); }

void rgss_field_mapping(float *scale, float *ox, float *oy) {
    float sx = (float)PLAT_SCREEN_W / plat_game_w, sy = (float)PLAT_SCREEN_H / plat_game_h;
    float s = sx > sy ? sx : sy;
    *scale = s;
    *ox = (PLAT_SCREEN_W - plat_game_w * s) / 2;
    *oy = (PLAT_SCREEN_H - plat_game_h * s) / 2;
}

// Battlefield and menu backgrounds: cover the screen (no black side bars).
static void field_transform(void) {
    float s, x, y;
    rgss_field_mapping(&s, &x, &y);
    set_transform(s, x, y);
}

static int message_pos = 2;
void rgss_set_message_position(int pos) { message_pos = pos; }

// Message windows: game screen scaled to fill the device width (bigger text
// than the evenly shrunk UI), anchored to the message box's position.
static void message_transform(void) {
    float s = (float)PLAT_SCREEN_W / plat_game_w;
    if (s > 1) s = 1;
    float extra = PLAT_SCREEN_H - plat_game_h * s; // negative: part of the screen is cut off
    float oy = message_pos == 0 ? 0 : message_pos == 1 ? extra / 2 : extra;
    set_transform(s, (PLAT_SCREEN_W - plat_game_w * s) / 2, oy);
}

// Popups: a small window or sprite (with the evenly shrunk UI its text would
// be hard to read) at the message windows' bigger scale, centred on where
// the UI transform would put it, kept on screen.
static int popup_mode;
void rgss_set_popup_mode(int on) { popup_mode = on; }

static int popup_transform(const RRect *r) {
    if (r->width <= 0 || r->height <= 0) return 0;
    if (r->width > plat_game_w * 6 / 10 || r->height > plat_game_h * 6 / 10) return 0; // not small
    float u = (float)PLAT_SCREEN_W / plat_game_w, uy = (float)PLAT_SCREEN_H / plat_game_h;
    if (uy < u) u = uy;
    if (u > 1) u = 1;
    float ux = (PLAT_SCREEN_W - plat_game_w * u) / 2, uyo = (PLAT_SCREEN_H - plat_game_h * u) / 2;
    float p = (float)PLAT_SCREEN_W / plat_game_w; // the message windows' scale
    if (p > 1) p = 1;
    if (p <= u) return 0;
    float cx = (r->x + r->width / 2.0f) * u + ux, cy = (r->y + r->height / 2.0f) * u + uyo;
    float left = cx - r->width * p / 2, top = cy - r->height * p / 2;
    float maxl = PLAT_SCREEN_W - r->width * p, maxt = PLAT_SCREEN_H - r->height * p;
    if (left > maxl) left = maxl;
    if (top > maxt) top = maxt;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    set_transform(p, left - r->x * p, top - r->y * p);
    return 1;
}

// CG view. The game screen at the device width is taller than the device:
// cg_scroll (device pixels) is how far down it is scrolled.
static float cg_scroll;
static int cg_shown;         // a CG was drawn zoomed in the last rendered frame
static int cg_hidden_frames; // Input.updates since one was last shown

static float cg_scale(void) {
    float s = (float)PLAT_SCREEN_W / plat_game_w;
    return s > 1 ? 1 : s;
}

static float cg_max_scroll(void) {
    float m = plat_game_h * cg_scale() - PLAT_SCREEN_H;
    return m > 0 ? m : 0;
}

void rgss_cg_scroll(int stick_y) {
    if (!cg_shown) {
        // Gone for a while (not just swapped for the next one): the next CG
        // starts at the top again.
        if (++cg_hidden_frames > 30) cg_scroll = 0;
        return;
    }
    cg_hidden_frames = 0;
    cg_scroll += stick_y * (5.0f / 127); // up to 5 device pixels per frame
    if (cg_scroll < 0) cg_scroll = 0;
    if (cg_scroll > cg_max_scroll()) cg_scroll = cg_max_scroll();
}

// Is one of the pictures in `vp` a CG (covers the whole game screen)?
static int has_cg(Viewport *vp) {
    for (Drawable *d = all; d; d = d->next) {
        RRect r;
        if (d->viewport == vp && d->bounds && d->bounds(d, &r) &&
            r.x <= 0 && r.y <= 0 && r.x + r.width >= plat_game_w && r.y + r.height >= plat_game_h)
            return 1;
    }
    return 0;
}

static void cg_transform(void) {
    float s = cg_scale();
    if (cg_scroll > cg_max_scroll()) cg_scroll = cg_max_scroll();
    set_transform(s, (PLAT_SCREEN_W - plat_game_w * s) / 2, -(float)(int)cg_scroll);
}

void rgss_visible_area(RRect *out) {
    int x0 = (int)((0 - cur_x) / cur_scale) - 1, y0 = (int)((0 - cur_y) / cur_scale) - 1;
    int x1 = (int)((PLAT_SCREEN_W - cur_x) / cur_scale) + 2, y1 = (int)((PLAT_SCREEN_H - cur_y) / cur_scale) + 2;
    *out = (RRect){ x0, y0, x1 - x0, y1 - y0 };
}

static void draw_one(mrb_state *mrb, Drawable *d, int off_x, int off_y) {
    if (!rgss_drawprof_on || !strcmp(kinds[d->kind].name, "viewport_draw")) { // (a viewport times its children)
        d->draw(mrb, d, off_x, off_y);
        return;
    }
    unsigned long t = plat_time_us();
    int m = marks_n < 127 ? marks_n++ : -1;
    if (m >= 0) { mark_kind[m] = d->kind; describe(mrb, d, mark_what[m], sizeof mark_what[m]); plat_gpu_mark(2 * m); }
    d->draw(mrb, d, off_x, off_y);
    if (m >= 0) plat_gpu_mark(2 * m + 1);
    kinds[d->kind].us += plat_time_us() - t;
    kinds[d->kind].n++;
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
    if (vp == NULL) {
        // Top level: each object gets its layout transform (children of a
        // viewport inherit the viewport's).
        int map_active = 0, cg = 0;
        for (i = 0; i < n; i++)
            if (order[i]->layer == LAYER_MAP) map_active = 1;
        for (i = 0; i < n; i++) {
            int layer = order[i]->layer;
            if (map_active && (layer == LAYER_MAP || layer == LAYER_PLANE)) map_transform();
            else if (layer == LAYER_MESSAGE) message_transform();
            else if (layer == LAYER_FIELD) field_transform();
            else if (layer == LAYER_PICTURE && has_cg((Viewport *)order[i])) { cg = 1; cg_transform(); }
            else {
                RRect r;
                Drawable *d = order[i];
                if (!(popup_mode && layer == LAYER_UI && d->bounds && d->bounds(d, &r) && popup_transform(&r)))
                    ui_transform();
            }
            draw_one(mrb, order[i], off_x, off_y);
        }
        cg_shown = cg;
    } else {
        for (i = 0; i < n; i++) draw_one(mrb, order[i], off_x, off_y);
    }
    if (order != stack_buf) free(order);
}

void rgss_render_all(mrb_state *mrb) {
    collect_gpu_marks();
    if (rgss_drawprof_on) { drawprof_frames++; marks_n = 0; marks_pending = 1; }
    rgss_render_group(mrb, NULL, 0, 0);
    rgss_device_transform();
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
