// Viewport: a clipped region of the screen with its own scroll offset and z.
// Sprites/windows created with a viewport are drawn inside it.
//
// Not implemented yet: color/tone/flash effects.
#include "rgss.h"

#include <mruby/class.h>
#include <mruby/variable.h>

struct Viewport {
    Drawable base; // must be first
    int disposed;
    RRect *rect;   // held by @rect
    RColor *color; // held by @color
    RTone *tone;   // held by @tone
    int ox, oy, visible;
};

static void viewport_free(mrb_state *mrb, void *p) {
    Viewport *v = p;
    if (!v->disposed) drawable_unlink(&v->base);
    mrb_free(mrb, v);
}

static const struct mrb_data_type viewport_type = { "Viewport", viewport_free };

#define IV(name) mrb_intern_lit(mrb, name)

static Viewport *get_vp(mrb_state *mrb, mrb_value self) {
    Viewport *v = mrb_data_get_ptr(mrb, self, &viewport_type);
    if (!v) mrb_raise(mrb, E_TYPE_ERROR, "uninitialized Viewport");
    return v; // disposed viewports stay readable, like sprites (see sprite.c)
}

Viewport *rgss_get_viewport(mrb_state *mrb, mrb_value v) {
    if (mrb_nil_p(v)) return NULL;
    Viewport *vp = mrb_data_get_ptr(mrb, v, &viewport_type);
    if (!vp) mrb_raise(mrb, E_TYPE_ERROR, "expected Viewport");
    return vp;
}

void rgss_viewport_area(Viewport *vp, RRect *out) {
    if (vp) *out = *vp->rect;
    else *out = (RRect){ 0, 0, plat_game_w, plat_game_h };
}

static void viewport_draw(mrb_state *mrb, Drawable *d, int off_x, int off_y) {
    rgss_stage("viewport");
    Viewport *v = (Viewport *)d;
    if (!v->visible || v->rect->width <= 0 || v->rect->height <= 0) return;
    rgss_clip_push(v->rect->x, v->rect->y, v->rect->width, v->rect->height);
    rgss_render_group(mrb, v, v->rect->x - v->ox, v->rect->y - v->oy);
    rgss_clip_pop();
}

// Viewport.new / Viewport.new(rect) / Viewport.new(x, y, w, h)
static mrb_value viewport_init(mrb_state *mrb, mrb_value self) {
    mrb_value *argv;
    mrb_int argc;
    mrb_get_args(mrb, "*", &argv, &argc);
    RRect r = { 0, 0, plat_game_w, plat_game_h };
    if (argc == 1) r = *rgss_get_rect(mrb, argv[0]);
    else if (argc == 4)
        r = (RRect){ (int)mrb_as_int(mrb, argv[0]), (int)mrb_as_int(mrb, argv[1]),
                     (int)mrb_as_int(mrb, argv[2]), (int)mrb_as_int(mrb, argv[3]) };
    else if (argc != 0) mrb_raise(mrb, E_ARGUMENT_ERROR, "wrong number of arguments");

    Viewport *v = mrb_calloc(mrb, 1, sizeof *v);
    v->visible = 1;
    mrb_data_init(self, v, &viewport_type);
    mrb_value rect = rgss_rect_new(mrb, r.x, r.y, r.width, r.height);
    mrb_value color = rgss_color_new(mrb, 0, 0, 0, 0);
    mrb_value tone = rgss_tone_new(mrb, 0, 0, 0, 0);
    mrb_iv_set(mrb, self, IV("@rect"), rect);
    mrb_iv_set(mrb, self, IV("@color"), color);
    mrb_iv_set(mrb, self, IV("@tone"), tone);
    v->rect = DATA_PTR(rect);
    v->color = DATA_PTR(color);
    v->tone = DATA_PTR(tone);
    drawable_link(&v->base, viewport_draw);
    return self;
}

static mrb_value viewport_dispose(mrb_state *mrb, mrb_value self) {
    Viewport *v = DATA_PTR(self);
    if (v && !v->disposed) {
        v->disposed = 1;
        drawable_unlink(&v->base);
    }
    return mrb_nil_value();
}

static mrb_value viewport_disposed(mrb_state *mrb, mrb_value self) {
    Viewport *v = DATA_PTR(self);
    return mrb_bool_value(!v || v->disposed);
}

// TODO: flash effect.
static mrb_value viewport_flash(mrb_state *mrb, mrb_value self) { get_vp(mrb, self); return mrb_nil_value(); }
static mrb_value viewport_update(mrb_state *mrb, mrb_value self) { get_vp(mrb, self); return mrb_nil_value(); }

#define OBJ_FIELD(name, getter)                                                \
    static mrb_value vp_get_##name(mrb_state *mrb, mrb_value self) {           \
        get_vp(mrb, self);                                                     \
        return mrb_iv_get(mrb, self, IV("@" #name));                           \
    }                                                                          \
    static mrb_value vp_set_##name(mrb_state *mrb, mrb_value self) {           \
        Viewport *v = get_vp(mrb, self);                                       \
        mrb_value o;                                                           \
        mrb_get_args(mrb, "o", &o);                                            \
        *v->name = *getter(mrb, o);                                            \
        return o;                                                              \
    }
OBJ_FIELD(rect, rgss_get_rect) OBJ_FIELD(color, rgss_get_color) OBJ_FIELD(tone, rgss_get_tone)

#define INT_FIELD(name, field)                                                 \
    static mrb_value vp_get_##name(mrb_state *mrb, mrb_value self) {           \
        return mrb_fixnum_value(get_vp(mrb, self)->field);                     \
    }                                                                          \
    static mrb_value vp_set_##name(mrb_state *mrb, mrb_value self) {           \
        mrb_int i;                                                             \
        mrb_get_args(mrb, "i", &i);                                            \
        get_vp(mrb, self)->field = (int)i;                                     \
        return mrb_fixnum_value(i);                                            \
    }
INT_FIELD(z, base.z) INT_FIELD(ox, ox) INT_FIELD(oy, oy)

static mrb_value vp_get_visible(mrb_state *mrb, mrb_value self) { return mrb_bool_value(get_vp(mrb, self)->visible); }
static mrb_value vp_set_visible(mrb_state *mrb, mrb_value self) {
    mrb_value o;
    mrb_get_args(mrb, "o", &o);
    get_vp(mrb, self)->visible = mrb_test(o);
    return o;
}

// __map_layer = true: this viewport is the map (see drawable.c's layout).
static mrb_value vp_set_map_layer(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    get_vp(mrb, self)->base.layer = mrb_test(v) ? LAYER_MAP : LAYER_UI;
    return v;
}

// __field_layer = true: battlefield etc., scaled to cover the screen.
static mrb_value vp_set_field_layer(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    get_vp(mrb, self)->base.layer = mrb_test(v) ? LAYER_FIELD : LAYER_UI;
    return v;
}

// __picture_layer = true: the pictures (CGs are zoomed, see drawable.c).
static mrb_value vp_set_picture_layer(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    get_vp(mrb, self)->base.layer = mrb_test(v) ? LAYER_PICTURE : LAYER_UI;
    return v;
}

void rgss_init_viewport(mrb_state *mrb) {
    struct RClass *c = mrb_define_class(mrb, "Viewport", mrb->object_class);
    MRB_SET_INSTANCE_TT(c, MRB_TT_DATA);
    mrb_define_method(mrb, c, "initialize", viewport_init, MRB_ARGS_ANY());
    mrb_define_method(mrb, c, "dispose", viewport_dispose, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "disposed?", viewport_disposed, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "flash", viewport_flash, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, c, "update", viewport_update, MRB_ARGS_NONE());
#define ACC(name)                                                              \
    mrb_define_method(mrb, c, #name, vp_get_##name, MRB_ARGS_NONE());          \
    mrb_define_method(mrb, c, #name "=", vp_set_##name, MRB_ARGS_REQ(1));
    ACC(rect) ACC(color) ACC(tone) ACC(z) ACC(ox) ACC(oy) ACC(visible)
    mrb_define_method(mrb, c, "__map_layer=", vp_set_map_layer, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, c, "__field_layer=", vp_set_field_layer, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, c, "__picture_layer=", vp_set_picture_layer, MRB_ARGS_REQ(1));
}
