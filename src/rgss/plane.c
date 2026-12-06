// Plane: a bitmap repeated endlessly over its viewport (or the whole screen),
// scrolled with ox/oy. Used for parallax backgrounds, fog and the like.
//
// Not implemented yet: color/tone tinting.
#include "rgss.h"

#include <math.h>
#include <mruby/class.h>
#include <mruby/variable.h>

typedef struct {
    Drawable base; // must be first; holds z and viewport
    int disposed;
    Bitmap *bitmap; // cached from @bitmap (which keeps it alive)
    RColor *color;  // @color
    RTone *tone;    // @tone
    int ox, oy, visible, opacity, blend_type;
    double zoom_x, zoom_y;
} Plane;

static void draw_plane(mrb_state *mrb, Drawable *d, int off_x, int off_y);

static void mark_plane(mrb_state *mrb, Drawable *d) {
    Plane *p = (Plane *)d;
    if (p->bitmap) rgss_mark_bitmap(p->bitmap);
}

static void plane_free(mrb_state *mrb, void *p) {
    Plane *pl = p;
    if (!pl->disposed) drawable_unlink(&pl->base);
    mrb_free(mrb, pl);
}

static const struct mrb_data_type plane_type = { "Plane", plane_free };

#define IV(name) mrb_intern_lit(mrb, name)

// Disposed planes stay readable, like sprites (see sprite.c).
static Plane *get_plane(mrb_state *mrb, mrb_value self) {
    Plane *p = mrb_data_get_ptr(mrb, self, &plane_type);
    if (!p) mrb_raise(mrb, E_TYPE_ERROR, "uninitialized Plane");
    return p;
}

static mrb_value plane_init(mrb_state *mrb, mrb_value self) {
    mrb_value viewport = mrb_nil_value();
    mrb_get_args(mrb, "|o", &viewport);
    Plane *p = mrb_calloc(mrb, 1, sizeof *p);
    p->base.viewport = rgss_get_viewport(mrb, viewport);
    p->base.layer = LAYER_PLANE;
    p->visible = 1;
    p->opacity = 255;
    p->zoom_x = p->zoom_y = 1.0;
    mrb_data_init(self, p, &plane_type);
    mrb_value c = rgss_color_new(mrb, 0, 0, 0, 0);
    mrb_value t = rgss_tone_new(mrb, 0, 0, 0, 0);
    mrb_iv_set(mrb, self, IV("@color"), c);
    mrb_iv_set(mrb, self, IV("@tone"), t);
    mrb_iv_set(mrb, self, IV("@viewport"), viewport);
    p->color = DATA_PTR(c);
    p->tone = DATA_PTR(t);
    drawable_link(&p->base, draw_plane);
    p->base.mark = mark_plane;
    return self;
}

static mrb_value plane_dispose(mrb_state *mrb, mrb_value self) {
    Plane *p = DATA_PTR(self);
    if (p && !p->disposed) {
        p->disposed = 1;
        drawable_unlink(&p->base);
    }
    return mrb_nil_value();
}

static mrb_value plane_disposed(mrb_state *mrb, mrb_value self) {
    Plane *p = DATA_PTR(self);
    return mrb_bool_value(!p || p->disposed);
}

static mrb_value plane_get_bitmap(mrb_state *mrb, mrb_value self) { get_plane(mrb, self); return mrb_iv_get(mrb, self, IV("@bitmap")); }
static mrb_value plane_set_bitmap(mrb_state *mrb, mrb_value self) {
    Plane *p = get_plane(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    p->bitmap = rgss_get_bitmap(mrb, v, 1);
    mrb_iv_set(mrb, self, IV("@bitmap"), v);
    return v;
}

static mrb_value plane_get_viewport(mrb_state *mrb, mrb_value self) { get_plane(mrb, self); return mrb_iv_get(mrb, self, IV("@viewport")); }
static mrb_value plane_set_viewport(mrb_state *mrb, mrb_value self) {
    Plane *p = get_plane(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    p->base.viewport = rgss_get_viewport(mrb, v);
    mrb_iv_set(mrb, self, IV("@viewport"), v);
    return v;
}

static mrb_value plane_get_color(mrb_state *mrb, mrb_value self) { get_plane(mrb, self); return mrb_iv_get(mrb, self, IV("@color")); }
static mrb_value plane_set_color(mrb_state *mrb, mrb_value self) {
    Plane *p = get_plane(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    *p->color = *rgss_get_color(mrb, v);
    return v;
}

static mrb_value plane_get_tone(mrb_state *mrb, mrb_value self) { get_plane(mrb, self); return mrb_iv_get(mrb, self, IV("@tone")); }
static mrb_value plane_set_tone(mrb_state *mrb, mrb_value self) {
    Plane *p = get_plane(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    *p->tone = *rgss_get_tone(mrb, v);
    return v;
}

#define INT_FIELD(name, field, lo, hi)                                         \
    static mrb_value plane_get_##name(mrb_state *mrb, mrb_value self) {        \
        return mrb_fixnum_value(get_plane(mrb, self)->field);                  \
    }                                                                          \
    static mrb_value plane_set_##name(mrb_state *mrb, mrb_value self) {        \
        mrb_int v;                                                             \
        mrb_get_args(mrb, "i", &v);                                            \
        get_plane(mrb, self)->field = clamp_int((int)v, lo, hi);               \
        return mrb_fixnum_value(v);                                            \
    }
INT_FIELD(z, base.z, INT32_MIN, INT32_MAX)
INT_FIELD(ox, ox, INT32_MIN, INT32_MAX)
INT_FIELD(oy, oy, INT32_MIN, INT32_MAX)
INT_FIELD(opacity, opacity, 0, 255)
INT_FIELD(blend_type, blend_type, 0, 2)

#define FLOAT_FIELD(name)                                                      \
    static mrb_value plane_get_##name(mrb_state *mrb, mrb_value self) {        \
        return mrb_float_value(mrb, get_plane(mrb, self)->name);               \
    }                                                                          \
    static mrb_value plane_set_##name(mrb_state *mrb, mrb_value self) {        \
        mrb_float v;                                                           \
        mrb_get_args(mrb, "f", &v);                                            \
        get_plane(mrb, self)->name = v;                                        \
        return mrb_float_value(mrb, v);                                        \
    }
FLOAT_FIELD(zoom_x) FLOAT_FIELD(zoom_y)

static mrb_value plane_get_visible(mrb_state *mrb, mrb_value self) { return mrb_bool_value(get_plane(mrb, self)->visible); }
static mrb_value plane_set_visible(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    get_plane(mrb, self)->visible = mrb_test(v);
    return v;
}

// Tiles the bitmap over the area, starting from a phase given by ox/oy.
static void draw_plane(mrb_state *mrb, Drawable *d, int off_x, int off_y) {
    rgss_stage("plane");
    Plane *p = (Plane *)d;
    Bitmap *b = p->bitmap;
    if (!p->visible || !b || !b->tex || p->opacity == 0 || p->zoom_x <= 0 || p->zoom_y <= 0) return;
    if (!rgss_bitmap_full(b)) return; // tiling needs the whole image
    RRect area;
    rgss_viewport_area(p->base.viewport, &area);
    if (!p->base.viewport) rgss_visible_area(&area); // covers whatever is on screen in this layout
    else { // only the part of the viewport the device shows (the map view is smaller than the game screen)
        RRect vis;
        rgss_visible_area(&vis);
        int x0 = area.x > vis.x ? area.x : vis.x, y0 = area.y > vis.y ? area.y : vis.y;
        int x1 = area.x + area.width < vis.x + vis.width ? area.x + area.width : vis.x + vis.width;
        int y1 = area.y + area.height < vis.y + vis.height ? area.y + area.height : vis.y + vis.height;
        if (x1 <= x0 || y1 <= y0) return;
        area = (RRect){ x0, y0, x1 - x0, y1 - y0 };
    }
    float tw = (float)(b->width * p->zoom_x), th = (float)(b->height * p->zoom_y);
    if (tw < 1 || th < 1) return;
    // Screen position of a tile's corner: area origin shifted back by ox/oy (+ viewport scroll).
    float start_x = (float)area.x - fmodf((float)(p->ox * p->zoom_x) + (float)(area.x - off_x), tw);
    float start_y = (float)area.y - fmodf((float)(p->oy * p->zoom_y) + (float)(area.y - off_y), th);
    if (start_x > area.x) start_x -= tw;
    if (start_y > area.y) start_y -= th;
    for (float y = start_y; y < area.y + area.height; y += th)
        for (float x = start_x; x < area.x + area.width; x += tw) {
            PlatDraw dr = { 0, 0, b->width, b->height, x, y, tw, th,
                            (unsigned char)p->opacity, (unsigned char)p->blend_type, 0 };
            plat_draw_tex(b->tex, &dr);
        }
}

void rgss_init_plane(mrb_state *mrb) {
    struct RClass *c = mrb_define_class(mrb, "Plane", mrb->object_class);
    MRB_SET_INSTANCE_TT(c, MRB_TT_DATA);
    mrb_define_method(mrb, c, "initialize", plane_init, MRB_ARGS_OPT(1));
    mrb_define_method(mrb, c, "dispose", plane_dispose, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "disposed?", plane_disposed, MRB_ARGS_NONE());
#define ACC(name)                                                              \
    mrb_define_method(mrb, c, #name, plane_get_##name, MRB_ARGS_NONE());       \
    mrb_define_method(mrb, c, #name "=", plane_set_##name, MRB_ARGS_REQ(1));
    ACC(bitmap) ACC(viewport) ACC(color) ACC(tone) ACC(z) ACC(ox) ACC(oy)
    ACC(opacity) ACC(blend_type) ACC(zoom_x) ACC(zoom_y) ACC(visible)
}
