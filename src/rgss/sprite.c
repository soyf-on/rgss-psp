// Sprite: shows (part of) a Bitmap on screen, optionally inside a Viewport.
//
// Not implemented yet: angle, wave, color/tone/flash tinting.
#include "rgss.h"

#include <mruby/class.h>
#include <mruby/variable.h>
#include <stdlib.h>

typedef struct Sprite {
    Drawable base; // must be first; holds z and viewport
    int disposed;

    // Cached pointers into objects held by this sprite's instance variables
    // (@bitmap, @src_rect, @color, @tone, @viewport), which keep them alive.
    Bitmap *bitmap;
    RRect *src_rect;
    RColor *color;
    RTone *tone;

    int x, y, ox, oy;
    double zoom_x, zoom_y, angle;
    int wave_amp, wave_length, wave_speed;
    double wave_phase;
    int mirror, visible;
    int bush_depth, bush_opacity, opacity, blend_type;
} Sprite;

static void draw_sprite(mrb_state *mrb, Drawable *d, int off_x, int off_y);

static int sprite_bounds(Drawable *d, RRect *out) {
    Sprite *s = (Sprite *)d;
    if (!s->visible || !s->bitmap || s->opacity == 0 || !s->src_rect) return 0;
    // Only the part of the source rect that has pixels (a big, mostly blank
    // bitmap holding a small popup counts as small).
    Bitmap *b = s->bitmap;
    if (!b->tex) return 0;
    int x0 = s->src_rect->x, y0 = s->src_rect->y;
    int x1 = x0 + s->src_rect->width, y1 = y0 + s->src_rect->height;
    if (x0 < b->rx) x0 = b->rx;
    if (y0 < b->ry) y0 = b->ry;
    if (x1 > b->rx + b->tw) x1 = b->rx + b->tw;
    if (y1 > b->ry + b->th) y1 = b->ry + b->th;
    if (x1 <= x0 || y1 <= y0) return 0;
    *out = (RRect){ s->x + (int)((x0 - s->src_rect->x - s->ox) * s->zoom_x),
                    s->y + (int)((y0 - s->src_rect->y - s->oy) * s->zoom_y),
                    (int)((x1 - x0) * s->zoom_x), (int)((y1 - y0) * s->zoom_y) };
    return 1;
}

static void mark_sprite(mrb_state *mrb, Drawable *d) {
    Sprite *s = (Sprite *)d;
    if (s->bitmap) rgss_mark_bitmap(s->bitmap);
}

static void sprite_free(mrb_state *mrb, void *p) {
    Sprite *s = p;
    if (!s->disposed) drawable_unlink(&s->base);
    mrb_free(mrb, s);
}

static const struct mrb_data_type sprite_type = { "Sprite", sprite_free };

int rgss_sprite_untransformed(mrb_state *mrb, mrb_value self) {
    Sprite *s = mrb_data_check_get_ptr(mrb, self, &sprite_type);
    return s && s->zoom_x == 1.0 && s->zoom_y == 1.0 && s->angle == 0 && s->wave_amp == 0;
}

// Like RGSS3, a disposed sprite's properties can still be read and set (games
// rely on it, e.g. disposing one sprite through two variables); it just
// isn't drawn any more.

static Sprite *get_sprite(mrb_state *mrb, mrb_value self) {
    Sprite *s = mrb_data_get_ptr(mrb, self, &sprite_type);
    if (!s) mrb_raise(mrb, E_TYPE_ERROR, "uninitialized Sprite");
    return s;
}

#define IV(name) mrb_intern_lit(mrb, name)

// Sprite.new([viewport])
static mrb_value sprite_init(mrb_state *mrb, mrb_value self) {
    mrb_value viewport = mrb_nil_value();
    mrb_get_args(mrb, "|o", &viewport);

    Viewport *vp = rgss_get_viewport(mrb, viewport);
    Sprite *s = mrb_calloc(mrb, 1, sizeof *s);
    s->base.viewport = vp;
    s->zoom_x = s->zoom_y = 1.0;
    s->visible = 1;
    s->opacity = 255;
    s->bush_opacity = 128;
    s->wave_length = 180;
    s->wave_speed = 360;
    mrb_data_init(self, s, &sprite_type);

    mrb_value r = rgss_rect_new(mrb, 0, 0, 0, 0);
    mrb_value c = rgss_color_new(mrb, 0, 0, 0, 0);
    mrb_value t = rgss_tone_new(mrb, 0, 0, 0, 0);
    mrb_iv_set(mrb, self, IV("@src_rect"), r);
    mrb_iv_set(mrb, self, IV("@color"), c);
    mrb_iv_set(mrb, self, IV("@tone"), t);
    mrb_iv_set(mrb, self, IV("@viewport"), viewport);
    s->src_rect = DATA_PTR(r);
    s->color = DATA_PTR(c);
    s->tone = DATA_PTR(t);

    drawable_link(&s->base, draw_sprite);
    s->base.bounds = sprite_bounds;
    s->base.mark = mark_sprite;
    return self;
}

static mrb_value sprite_dispose(mrb_state *mrb, mrb_value self) {
    Sprite *s = DATA_PTR(self);
    if (s && !s->disposed) {
        s->disposed = 1;
        drawable_unlink(&s->base);
    }
    return mrb_nil_value();
}

static mrb_value sprite_disposed(mrb_state *mrb, mrb_value self) {
    Sprite *s = DATA_PTR(self);
    return mrb_bool_value(!s || s->disposed);
}

// --- bitmap / src_rect / color / tone ---------------------------------------

static mrb_value sprite_get_bitmap(mrb_state *mrb, mrb_value self) {
    get_sprite(mrb, self);
    return mrb_iv_get(mrb, self, IV("@bitmap"));
}

// Setting a bitmap also resets src_rect to cover the whole bitmap (as RGSS does).
static mrb_value sprite_set_bitmap(mrb_state *mrb, mrb_value self) {
    Sprite *s = get_sprite(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    Bitmap *b = rgss_get_bitmap(mrb, v, 1);
    s->bitmap = b;
    mrb_iv_set(mrb, self, IV("@bitmap"), v);
    if (b) *s->src_rect = (RRect){ 0, 0, b->width, b->height };
    return v;
}

static mrb_value sprite_get_src_rect(mrb_state *mrb, mrb_value self) {
    get_sprite(mrb, self);
    return mrb_iv_get(mrb, self, IV("@src_rect"));
}

// Assigning copies the values: the sprite keeps its own Rect/Color/Tone objects.
static mrb_value sprite_set_src_rect(mrb_state *mrb, mrb_value self) {
    Sprite *s = get_sprite(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    *s->src_rect = *rgss_get_rect(mrb, v);
    return v;
}

static mrb_value sprite_get_color(mrb_state *mrb, mrb_value self) {
    get_sprite(mrb, self);
    return mrb_iv_get(mrb, self, IV("@color"));
}

static mrb_value sprite_set_color(mrb_state *mrb, mrb_value self) {
    Sprite *s = get_sprite(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    *s->color = *rgss_get_color(mrb, v);
    return v;
}

static mrb_value sprite_get_tone(mrb_state *mrb, mrb_value self) {
    get_sprite(mrb, self);
    return mrb_iv_get(mrb, self, IV("@tone"));
}

static mrb_value sprite_set_tone(mrb_state *mrb, mrb_value self) {
    Sprite *s = get_sprite(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    *s->tone = *rgss_get_tone(mrb, v);
    return v;
}

static mrb_value sprite_get_viewport(mrb_state *mrb, mrb_value self) {
    get_sprite(mrb, self);
    return mrb_iv_get(mrb, self, IV("@viewport"));
}

static mrb_value sprite_set_viewport(mrb_state *mrb, mrb_value self) {
    Sprite *s = get_sprite(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    s->base.viewport = rgss_get_viewport(mrb, v);
    mrb_iv_set(mrb, self, IV("@viewport"), v);
    return v;
}

// --- Plain fields -----------------------------------------------------------

#define INT_FIELD(name, lo, hi)                                                \
    static mrb_value sprite_get_##name(mrb_state *mrb, mrb_value self) {       \
        return mrb_fixnum_value(get_sprite(mrb, self)->name);                  \
    }                                                                          \
    static mrb_value sprite_set_##name(mrb_state *mrb, mrb_value self) {       \
        mrb_int v;                                                             \
        mrb_get_args(mrb, "i", &v);                                            \
        get_sprite(mrb, self)->name = clamp_int((int)v, lo, hi);               \
        return mrb_fixnum_value(v);                                            \
    }
INT_FIELD(x, INT32_MIN, INT32_MAX) INT_FIELD(y, INT32_MIN, INT32_MAX)
INT_FIELD(ox, INT32_MIN, INT32_MAX) INT_FIELD(oy, INT32_MIN, INT32_MAX)
INT_FIELD(bush_depth, 0, INT32_MAX) INT_FIELD(bush_opacity, 0, 255)
INT_FIELD(opacity, 0, 255) INT_FIELD(blend_type, 0, 2)
INT_FIELD(wave_amp, INT32_MIN, INT32_MAX) INT_FIELD(wave_length, INT32_MIN, INT32_MAX) INT_FIELD(wave_speed, INT32_MIN, INT32_MAX)

static mrb_value sprite_get_z(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(get_sprite(mrb, self)->base.z); }
static mrb_value sprite_set_z(mrb_state *mrb, mrb_value self) {
    mrb_int v;
    mrb_get_args(mrb, "i", &v);
    get_sprite(mrb, self)->base.z = (int)v;
    return mrb_fixnum_value(v);
}

// For native speedups (speedups.c): fields set the way the setters above do
// (same clamping). Returns 0 if v isn't a Sprite.
int rgss_sprite_set(mrb_state *mrb, mrb_value v, int field, mrb_int value) {
    Sprite *s = mrb_data_check_get_ptr(mrb, v, &sprite_type);
    if (!s) return 0;
    switch (field) {
    case RGSS_SPR_X: s->x = (int)value; break;
    case RGSS_SPR_Y: s->y = (int)value; break;
    case RGSS_SPR_Z: s->base.z = (int)value; break;
    case RGSS_SPR_OPACITY: s->opacity = clamp_int((int)value, 0, 255); break;
    case RGSS_SPR_BLEND: s->blend_type = clamp_int((int)value, 0, 2); break;
    case RGSS_SPR_BUSH: s->bush_depth = clamp_int((int)value, 0, INT32_MAX); break;
    case RGSS_SPR_VISIBLE: s->visible = value != 0; break;
    default: return 0;
    }
    return 1;
}

int rgss_sprite_get(mrb_state *mrb, mrb_value v, int field, mrb_int *out) {
    Sprite *s = mrb_data_check_get_ptr(mrb, v, &sprite_type);
    if (!s) return 0;
    switch (field) {
    case RGSS_SPR_X: *out = s->x; break;
    case RGSS_SPR_Y: *out = s->y; break;
    case RGSS_SPR_Z: *out = s->base.z; break;
    default: return 0;
    }
    return 1;
}

RRect *rgss_sprite_src_rect(mrb_state *mrb, mrb_value v) {
    Sprite *s = mrb_data_check_get_ptr(mrb, v, &sprite_type);
    return s ? s->src_rect : NULL;
}

#define FLOAT_FIELD(name)                                                      \
    static mrb_value sprite_get_##name(mrb_state *mrb, mrb_value self) {       \
        return mrb_float_value(mrb, get_sprite(mrb, self)->name);              \
    }                                                                          \
    static mrb_value sprite_set_##name(mrb_state *mrb, mrb_value self) {       \
        mrb_float v;                                                           \
        mrb_get_args(mrb, "f", &v);                                            \
        get_sprite(mrb, self)->name = v;                                       \
        return mrb_float_value(mrb, v);                                        \
    }
FLOAT_FIELD(zoom_x) FLOAT_FIELD(zoom_y) FLOAT_FIELD(angle) FLOAT_FIELD(wave_phase)

#define BOOL_FIELD(name)                                                       \
    static mrb_value sprite_get_##name(mrb_state *mrb, mrb_value self) {       \
        return mrb_bool_value(get_sprite(mrb, self)->name);                    \
    }                                                                          \
    static mrb_value sprite_set_##name(mrb_state *mrb, mrb_value self) {       \
        mrb_value v;                                                           \
        mrb_get_args(mrb, "o", &v);                                            \
        get_sprite(mrb, self)->name = mrb_test(v);                             \
        return v;                                                              \
    }
BOOL_FIELD(visible) BOOL_FIELD(mirror)

static mrb_value sprite_width(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(get_sprite(mrb, self)->src_rect->width); }
static mrb_value sprite_height(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(get_sprite(mrb, self)->src_rect->height); }

// TODO: flash effect (needs colour tinting).
static mrb_value sprite_flash(mrb_state *mrb, mrb_value self) { get_sprite(mrb, self); return mrb_nil_value(); }
static mrb_value sprite_update(mrb_state *mrb, mrb_value self) { get_sprite(mrb, self); return mrb_nil_value(); }

// --- Rendering --------------------------------------------------------------

// Draws rows [y0, y1) of the clipped source rect with the given opacity.
static void draw_part(Sprite *s, RRect src, float dx, float dy, int y0, int y1, int opacity) {
    if (y1 <= y0 || opacity <= 0) return;
    PlatDraw d = {
        .sx = src.x, .sy = src.y + y0, .sw = src.width, .sh = y1 - y0,
        .dx = dx, .dy = dy + y0 * (float)s->zoom_y,
        .dw = src.width * (float)s->zoom_x, .dh = (y1 - y0) * (float)s->zoom_y,
        .alpha = (unsigned char)opacity, .blend = (unsigned char)s->blend_type,
        .mirror = (unsigned char)s->mirror,
        .tint = s->color && s->color->alpha > 0
                    ? ((unsigned)s->color->alpha << 24) | ((unsigned)s->color->red << 16) |
                          ((unsigned)s->color->green << 8) | (unsigned)s->color->blue
                    : 0,
    };
    rgss_bitmap_draw(s->bitmap, &d);
}

static void draw_sprite(mrb_state *mrb, Drawable *d, int off_x, int off_y) {
    rgss_stage("sprite");
    Sprite *s = (Sprite *)d;
    Bitmap *b = s->bitmap;
    if (!b || !b->tex || !s->visible || s->opacity == 0) return;
    if (s->zoom_x <= 0 || s->zoom_y <= 0) return;

    // Clip the source rect to the bitmap, shifting the destination to match.
    RRect src = *s->src_rect;
    int cut_left = 0, cut_top = 0;
    if (src.x < 0) { cut_left = -src.x; src.width += src.x; src.x = 0; }
    if (src.y < 0) { cut_top = -src.y; src.height += src.y; src.y = 0; }
    if (src.x + src.width > b->width) src.width = b->width - src.x;
    if (src.y + src.height > b->height) src.height = b->height - src.y;
    if (src.width <= 0 || src.height <= 0) return;

    float dx = off_x + s->x + (cut_left - s->ox) * (float)s->zoom_x;
    float dy = off_y + s->y + (cut_top - s->oy) * (float)s->zoom_y;

    // Entirely outside what the device shows: nothing to draw (characters
    // off the map view are most of a big map's sprites).
    if (s->angle == 0 && s->wave_amp == 0) {
        RRect vis;
        rgss_visible_area(&vis);
        float w = src.width * (float)s->zoom_x, h = src.height * (float)s->zoom_y;
        if (dx + w < vis.x || dy + h < vis.y || dx > vis.x + vis.width || dy > vis.y + vis.height) return;
    }

    // Bush effect: the bottom bush_depth rows are drawn more transparent.
    int bush_from = src.height - s->bush_depth;
    if (bush_from < 0) bush_from = 0;
    draw_part(s, src, dx, dy, 0, bush_from, s->opacity);
    draw_part(s, src, dx, dy, bush_from, src.height, s->opacity * s->bush_opacity / 255);
}

// __field_layer = true: scaled to cover the screen (menu backgrounds).
static mrb_value sprite_set_field_layer(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    get_sprite(mrb, self)->base.layer = mrb_test(v) ? LAYER_FIELD : LAYER_UI;
    return v;
}

// __message_layer = true: drawn with the message box (see drawable.c).
static mrb_value sprite_set_message_layer(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    get_sprite(mrb, self)->base.layer = mrb_test(v) ? LAYER_MESSAGE : LAYER_UI;
    return v;
}

// --- Setup ------------------------------------------------------------------

void rgss_init_sprite(mrb_state *mrb) {
    struct RClass *c = mrb_define_class(mrb, "Sprite", mrb->object_class);
    MRB_SET_INSTANCE_TT(c, MRB_TT_DATA);
    mrb_define_method(mrb, c, "initialize", sprite_init, MRB_ARGS_OPT(1));
    mrb_define_method(mrb, c, "dispose", sprite_dispose, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "disposed?", sprite_disposed, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "flash", sprite_flash, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, c, "update", sprite_update, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "width", sprite_width, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "height", sprite_height, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "__message_layer=", sprite_set_message_layer, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, c, "__field_layer=", sprite_set_field_layer, MRB_ARGS_REQ(1));

#define ACCESSOR(name)                                                         \
    mrb_define_method(mrb, c, #name, sprite_get_##name, MRB_ARGS_NONE());      \
    mrb_define_method(mrb, c, #name "=", sprite_set_##name, MRB_ARGS_REQ(1));
    ACCESSOR(bitmap) ACCESSOR(src_rect) ACCESSOR(viewport)
    ACCESSOR(color) ACCESSOR(tone)
    ACCESSOR(x) ACCESSOR(y) ACCESSOR(z) ACCESSOR(ox) ACCESSOR(oy)
    ACCESSOR(zoom_x) ACCESSOR(zoom_y) ACCESSOR(angle)
    ACCESSOR(wave_amp) ACCESSOR(wave_length) ACCESSOR(wave_speed) ACCESSOR(wave_phase)
    ACCESSOR(mirror) ACCESSOR(visible)
    ACCESSOR(bush_depth) ACCESSOR(bush_opacity) ACCESSOR(opacity) ACCESSOR(blend_type)
}
