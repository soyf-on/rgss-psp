// Rect, Color, Tone: small value objects. They're C structs so the renderer
// can read them without calling into Ruby.
#include "rgss.h"

#include <mruby/class.h>
#include <mruby/string.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const struct mrb_data_type rgss_rect_type = { "Rect", mrb_free };
const struct mrb_data_type rgss_color_type = { "Color", mrb_free };
const struct mrb_data_type rgss_tone_type = { "Tone", mrb_free };

static struct RClass *rect_class, *color_class, *tone_class;

// Allocates the struct on first use (initialize may be called on a fresh object).
static void *ensure_data(mrb_state *mrb, mrb_value self, const struct mrb_data_type *type, size_t size) {
    void *p = DATA_PTR(self);
    if (!p) {
        p = mrb_calloc(mrb, 1, size);
        mrb_data_init(self, p, type);
    }
    return p;
}

static mrb_value new_of(mrb_state *mrb, struct RClass *c, const struct mrb_data_type *type, void *data) {
    return mrb_obj_value(mrb_data_object_alloc(mrb, c, data, type));
}

// --- Rect ----------------------------------------------------------------

mrb_value rgss_rect_new(mrb_state *mrb, int x, int y, int w, int h) {
    RRect *r = mrb_malloc(mrb, sizeof *r);
    *r = (RRect){ x, y, w, h };
    return new_of(mrb, rect_class, &rgss_rect_type, r);
}

RRect *rgss_get_rect(mrb_state *mrb, mrb_value v) {
    return mrb_data_get_ptr(mrb, v, &rgss_rect_type) ? DATA_PTR(v)
         : (mrb_raise(mrb, E_TYPE_ERROR, "expected Rect"), NULL);
}

// Rect.new / Rect#set: () or (x, y, w, h) or (rect)
static void rect_assign(mrb_state *mrb, RRect *r) {
    mrb_int x = 0, y = 0, w = 0, h = 0;
    mrb_value other;
    mrb_int argc = mrb_get_argc(mrb);
    if (argc == 1) {
        mrb_get_args(mrb, "o", &other);
        *r = *rgss_get_rect(mrb, other);
        return;
    }
    if (argc != 0) mrb_get_args(mrb, "iiii", &x, &y, &w, &h);
    *r = (RRect){ (int)x, (int)y, (int)w, (int)h };
}

static mrb_value rect_init(mrb_state *mrb, mrb_value self) {
    rect_assign(mrb, ensure_data(mrb, self, &rgss_rect_type, sizeof(RRect)));
    return self;
}

static mrb_value rect_set(mrb_state *mrb, mrb_value self) {
    rect_assign(mrb, rgss_get_rect(mrb, self));
    return self;
}

static mrb_value rect_empty(mrb_state *mrb, mrb_value self) {
    *rgss_get_rect(mrb, self) = (RRect){ 0, 0, 0, 0 };
    return self;
}

static mrb_value rect_eq(mrb_state *mrb, mrb_value self) {
    mrb_value o;
    mrb_get_args(mrb, "o", &o);
    if (!mrb_data_check_get_ptr(mrb, o, &rgss_rect_type)) return mrb_false_value();
    RRect *a = rgss_get_rect(mrb, self), *b = DATA_PTR(o);
    return mrb_bool_value(a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height);
}

static mrb_value rect_to_s(mrb_state *mrb, mrb_value self) {
    RRect *r = rgss_get_rect(mrb, self);
    char buf[64];
    snprintf(buf, sizeof buf, "(%d, %d, %d, %d)", r->x, r->y, r->width, r->height);
    return mrb_str_new_cstr(mrb, buf);
}

#define RECT_FIELD(name)                                                       \
    static mrb_value rect_get_##name(mrb_state *mrb, mrb_value self) {         \
        return mrb_fixnum_value(rgss_get_rect(mrb, self)->name);               \
    }                                                                          \
    static mrb_value rect_set_##name(mrb_state *mrb, mrb_value self) {         \
        mrb_int v;                                                             \
        mrb_get_args(mrb, "i", &v);                                            \
        rgss_get_rect(mrb, self)->name = (int)v;                               \
        return mrb_fixnum_value(v);                                            \
    }
RECT_FIELD(x) RECT_FIELD(y) RECT_FIELD(width) RECT_FIELD(height)

// --- Color / Tone -------------------------------------------------------
// Both are four clamped doubles; they share code via a small descriptor.

typedef struct {
    const struct mrb_data_type *type;
    double lo[4], hi[4];
    double def4; // default for the 4th component when given 3 args
} QuadKind;

static const QuadKind color_kind = { &rgss_color_type, { 0, 0, 0, 0 }, { 255, 255, 255, 255 }, 255 };
static const QuadKind tone_kind = { &rgss_tone_type, { -255, -255, -255, 0 }, { 255, 255, 255, 255 }, 0 };

static double *quad_get(mrb_state *mrb, mrb_value v, const QuadKind *k) {
    double *q = mrb_data_get_ptr(mrb, v, k->type);
    if (!q) mrb_raisef(mrb, E_TYPE_ERROR, "expected %s", k->type->struct_name);
    return q;
}

// (r, g, b[, 4th]) or (other) or ()
static void quad_assign(mrb_state *mrb, double *q, const QuadKind *k) {
    mrb_int argc = mrb_get_argc(mrb);
    double v[4] = { 0, 0, 0, 0 };
    if (argc == 1) {
        mrb_value o;
        mrb_get_args(mrb, "o", &o);
        double *src = quad_get(mrb, o, k);
        for (int i = 0; i < 4; i++) q[i] = src[i];
        return;
    }
    if (argc != 0) {
        mrb_float a, b, c, d = k->def4;
        mrb_get_args(mrb, "fff|f", &a, &b, &c, &d);
        v[0] = a; v[1] = b; v[2] = c; v[3] = d;
    }
    for (int i = 0; i < 4; i++) q[i] = clamp_dbl(v[i], k->lo[i], k->hi[i]);
}

static mrb_value quad_init(mrb_state *mrb, mrb_value self, const QuadKind *k) {
    quad_assign(mrb, ensure_data(mrb, self, k->type, sizeof(double) * 4), k);
    return self;
}

static mrb_value color_init(mrb_state *mrb, mrb_value self) { return quad_init(mrb, self, &color_kind); }
static mrb_value tone_init(mrb_state *mrb, mrb_value self) { return quad_init(mrb, self, &tone_kind); }
static mrb_value color_set(mrb_state *mrb, mrb_value self) { quad_assign(mrb, quad_get(mrb, self, &color_kind), &color_kind); return self; }
static mrb_value tone_set(mrb_state *mrb, mrb_value self) { quad_assign(mrb, quad_get(mrb, self, &tone_kind), &tone_kind); return self; }

#define QUAD_FIELD(kind, prefix, name, idx)                                    \
    static mrb_value prefix##_get_##name(mrb_state *mrb, mrb_value self) {     \
        return mrb_float_value(mrb, quad_get(mrb, self, &kind)[idx]);          \
    }                                                                          \
    static mrb_value prefix##_set_##name(mrb_state *mrb, mrb_value self) {     \
        mrb_float v;                                                           \
        mrb_get_args(mrb, "f", &v);                                            \
        quad_get(mrb, self, &kind)[idx] = clamp_dbl(v, kind.lo[idx], kind.hi[idx]); \
        return mrb_float_value(mrb, v);                                        \
    }
QUAD_FIELD(color_kind, color, red, 0) QUAD_FIELD(color_kind, color, green, 1)
QUAD_FIELD(color_kind, color, blue, 2) QUAD_FIELD(color_kind, color, alpha, 3)
QUAD_FIELD(tone_kind, tone, red, 0) QUAD_FIELD(tone_kind, tone, green, 1)
QUAD_FIELD(tone_kind, tone, blue, 2) QUAD_FIELD(tone_kind, tone, gray, 3)

static mrb_value quad_eq(mrb_state *mrb, mrb_value self, const QuadKind *k) {
    mrb_value o;
    mrb_get_args(mrb, "o", &o);
    double *b = mrb_data_check_get_ptr(mrb, o, k->type);
    if (!b) return mrb_false_value();
    double *a = quad_get(mrb, self, k);
    return mrb_bool_value(a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3]);
}
static mrb_value color_eq(mrb_state *mrb, mrb_value self) { return quad_eq(mrb, self, &color_kind); }
static mrb_value tone_eq(mrb_state *mrb, mrb_value self) { return quad_eq(mrb, self, &tone_kind); }

static mrb_value quad_to_s(mrb_state *mrb, mrb_value self, const QuadKind *k) {
    double *q = quad_get(mrb, self, k);
    char buf[96];
    snprintf(buf, sizeof buf, "(%f, %f, %f, %f)", q[0], q[1], q[2], q[3]);
    return mrb_str_new_cstr(mrb, buf);
}
static mrb_value color_to_s(mrb_state *mrb, mrb_value self) { return quad_to_s(mrb, self, &color_kind); }
static mrb_value tone_to_s(mrb_state *mrb, mrb_value self) { return quad_to_s(mrb, self, &tone_kind); }

mrb_value rgss_color_new(mrb_state *mrb, double r, double g, double b, double a) {
    RColor *c = mrb_malloc(mrb, sizeof *c);
    *c = (RColor){ clamp_dbl(r, 0, 255), clamp_dbl(g, 0, 255), clamp_dbl(b, 0, 255), clamp_dbl(a, 0, 255) };
    return new_of(mrb, color_class, &rgss_color_type, c);
}

mrb_value rgss_tone_new(mrb_state *mrb, double r, double g, double b, double gray) {
    RTone *t = mrb_malloc(mrb, sizeof *t);
    *t = (RTone){ clamp_dbl(r, -255, 255), clamp_dbl(g, -255, 255), clamp_dbl(b, -255, 255), clamp_dbl(gray, 0, 255) };
    return new_of(mrb, tone_class, &rgss_tone_type, t);
}

RColor *rgss_get_color(mrb_state *mrb, mrb_value v) { return (RColor *)quad_get(mrb, v, &color_kind); }
RTone *rgss_get_tone(mrb_state *mrb, mrb_value v) { return (RTone *)quad_get(mrb, v, &tone_kind); }

// --- dup / clone -----------------------------------------------------------
// The copy starts with no struct; give it its own copy of the original's.

static mrb_value copy_data(mrb_state *mrb, mrb_value self, const struct mrb_data_type *type, size_t size) {
    mrb_value orig;
    mrb_get_args(mrb, "o", &orig);
    if (mrb_obj_equal(mrb, self, orig)) return self;
    void *src = mrb_data_get_ptr(mrb, orig, type);
    if (!src) mrb_raisef(mrb, E_TYPE_ERROR, "expected %s", type->struct_name);
    void *dst = DATA_PTR(self);
    if (!dst || DATA_TYPE(self) != type) {
        dst = mrb_malloc(mrb, size);
        mrb_data_init(self, dst, type);
    }
    memcpy(dst, src, size);
    return self;
}

static mrb_value rect_copy(mrb_state *mrb, mrb_value self) { return copy_data(mrb, self, &rgss_rect_type, sizeof(RRect)); }
static mrb_value color_copy(mrb_state *mrb, mrb_value self) { return copy_data(mrb, self, &rgss_color_type, sizeof(RColor)); }
static mrb_value tone_copy(mrb_state *mrb, mrb_value self) { return copy_data(mrb, self, &rgss_tone_type, sizeof(RTone)); }

// --- Marshal form ----------------------------------------------------------
// Color and Tone are dumped as four little-endian doubles.

static mrb_value quad_dump(mrb_state *mrb, mrb_value self, const QuadKind *k) {
    double *q = quad_get(mrb, self, k);
    return mrb_str_new(mrb, (const char *)q, sizeof(double) * 4);
}

static mrb_value quad_load(mrb_state *mrb, mrb_value klass, const QuadKind *k) {
    mrb_value s;
    mrb_get_args(mrb, "S", &s);
    if (RSTRING_LEN(s) < (mrb_int)(sizeof(double) * 4)) mrb_raisef(mrb, E_ARGUMENT_ERROR, "bad %s data", k->type->struct_name);
    double *q = mrb_malloc(mrb, sizeof(double) * 4);
    memcpy(q, RSTRING_PTR(s), sizeof(double) * 4);
    return new_of(mrb, mrb_class_ptr(klass), k->type, q);
}

static mrb_value color_dump(mrb_state *mrb, mrb_value self) { return quad_dump(mrb, self, &color_kind); }
static mrb_value tone_dump(mrb_state *mrb, mrb_value self) { return quad_dump(mrb, self, &tone_kind); }
static mrb_value color_load(mrb_state *mrb, mrb_value klass) { return quad_load(mrb, klass, &color_kind); }
static mrb_value tone_load(mrb_state *mrb, mrb_value klass) { return quad_load(mrb, klass, &tone_kind); }

// --- Setup ---------------------------------------------------------------

void rgss_init_types(mrb_state *mrb) {
    rect_class = mrb_define_class(mrb, "Rect", mrb->object_class);
    MRB_SET_INSTANCE_TT(rect_class, MRB_TT_DATA);
    mrb_define_method(mrb, rect_class, "initialize", rect_init, MRB_ARGS_OPT(4));
    mrb_define_method(mrb, rect_class, "set", rect_set, MRB_ARGS_OPT(4));
    mrb_define_method(mrb, rect_class, "initialize_copy", rect_copy, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, rect_class, "empty", rect_empty, MRB_ARGS_NONE());
    mrb_define_method(mrb, rect_class, "==", rect_eq, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, rect_class, "to_s", rect_to_s, MRB_ARGS_NONE());
    mrb_define_method(mrb, rect_class, "inspect", rect_to_s, MRB_ARGS_NONE());
#define DEF_RECT(name)                                                         \
    mrb_define_method(mrb, rect_class, #name, rect_get_##name, MRB_ARGS_NONE()); \
    mrb_define_method(mrb, rect_class, #name "=", rect_set_##name, MRB_ARGS_REQ(1));
    DEF_RECT(x) DEF_RECT(y) DEF_RECT(width) DEF_RECT(height)

    color_class = mrb_define_class(mrb, "Color", mrb->object_class);
    MRB_SET_INSTANCE_TT(color_class, MRB_TT_DATA);
    mrb_define_method(mrb, color_class, "initialize", color_init, MRB_ARGS_OPT(4));
    mrb_define_method(mrb, color_class, "set", color_set, MRB_ARGS_OPT(4));
    mrb_define_method(mrb, color_class, "initialize_copy", color_copy, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, color_class, "_dump", color_dump, MRB_ARGS_OPT(1));
    mrb_define_class_method(mrb, color_class, "_load", color_load, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, color_class, "==", color_eq, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, color_class, "to_s", color_to_s, MRB_ARGS_NONE());
    mrb_define_method(mrb, color_class, "inspect", color_to_s, MRB_ARGS_NONE());

    tone_class = mrb_define_class(mrb, "Tone", mrb->object_class);
    MRB_SET_INSTANCE_TT(tone_class, MRB_TT_DATA);
    mrb_define_method(mrb, tone_class, "initialize", tone_init, MRB_ARGS_OPT(4));
    mrb_define_method(mrb, tone_class, "set", tone_set, MRB_ARGS_OPT(4));
    mrb_define_method(mrb, tone_class, "initialize_copy", tone_copy, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, tone_class, "_dump", tone_dump, MRB_ARGS_OPT(1));
    mrb_define_class_method(mrb, tone_class, "_load", tone_load, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, tone_class, "==", tone_eq, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, tone_class, "to_s", tone_to_s, MRB_ARGS_NONE());
    mrb_define_method(mrb, tone_class, "inspect", tone_to_s, MRB_ARGS_NONE());

#define DEF_QUAD(cls, prefix, name)                                            \
    mrb_define_method(mrb, cls, #name, prefix##_get_##name, MRB_ARGS_NONE());  \
    mrb_define_method(mrb, cls, #name "=", prefix##_set_##name, MRB_ARGS_REQ(1));
    DEF_QUAD(color_class, color, red) DEF_QUAD(color_class, color, green)
    DEF_QUAD(color_class, color, blue) DEF_QUAD(color_class, color, alpha)
    DEF_QUAD(tone_class, tone, red) DEF_QUAD(tone_class, tone, green)
    DEF_QUAD(tone_class, tone, blue) DEF_QUAD(tone_class, tone, gray)
}
