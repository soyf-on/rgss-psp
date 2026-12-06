// Table: a 1-3 dimensional grid of 16-bit integers (map tiles, parameter
// curves, ...). Its Marshal form (_dump/_load) is five int32s (dimensions,
// xsize, ysize, zsize, total) followed by the int16 values.
#include "rgss.h"

#include <mruby/class.h>
#include <mruby/string.h>
#include <string.h>

typedef RTable Table; // see rgss.h

static void table_free(mrb_state *mrb, void *p) {
    Table *t = p;
    mrb_free(mrb, t->data);
    mrb_free(mrb, t);
}

static const struct mrb_data_type table_type = { "Table", table_free };
static struct RClass *table_class;

static Table *get_table(mrb_state *mrb, mrb_value self) {
    Table *t = mrb_data_get_ptr(mrb, self, &table_type);
    if (!t) mrb_raise(mrb, E_TYPE_ERROR, "uninitialized Table");
    return t;
}

RTable *rgss_get_table(mrb_state *mrb, mrb_value v, int allow_nil) {
    if (allow_nil && mrb_nil_p(v)) return NULL;
    return get_table(mrb, v);
}

// Resizes, keeping values that are still inside the new bounds.
static void table_resize_to(mrb_state *mrb, Table *t, int dim, int x, int y, int z) {
    // Zero sizes are valid (RPG Maker data contains e.g. 0x0 animation frames).
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (z < 0) z = 0;
    size_t n = (size_t)x * y * z;
    int16_t *nd = mrb_calloc(mrb, n > 0 ? n : 1, sizeof(int16_t));
    if (t->data) {
        int cx = x < t->xsize ? x : t->xsize, cy = y < t->ysize ? y : t->ysize, cz = z < t->zsize ? z : t->zsize;
        for (int k = 0; k < cz; k++)
            for (int j = 0; j < cy; j++)
                memcpy(&nd[(k * y + j) * x], &t->data[(k * t->ysize + j) * t->xsize], (size_t)cx * sizeof(int16_t));
        mrb_free(mrb, t->data);
    }
    t->data = nd;
    t->version++;
    t->dim = dim;
    t->xsize = x;
    t->ysize = y;
    t->zsize = z;
}

// Table.new(xsize[, ysize[, zsize]]) and Table#resize(...)
static void table_args(mrb_state *mrb, Table *t) {
    mrb_int x, y = 1, z = 1;
    int argc = mrb_get_args(mrb, "i|ii", &x, &y, &z);
    table_resize_to(mrb, t, argc, (int)x, (int)y, (int)z);
}

static mrb_value table_init(mrb_state *mrb, mrb_value self) {
    Table *t = mrb_calloc(mrb, 1, sizeof *t);
    mrb_data_init(self, t, &table_type);
    table_args(mrb, t);
    return self;
}

static mrb_value table_resize(mrb_state *mrb, mrb_value self) {
    table_args(mrb, get_table(mrb, self));
    return self;
}

static mrb_value table_xsize(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(get_table(mrb, self)->xsize); }
static mrb_value table_ysize(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(get_table(mrb, self)->ysize); }
static mrb_value table_zsize(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(get_table(mrb, self)->zsize); }

// Index of (x, y, z), or -1 if out of range. Missing coordinates count as 0.
static long table_index(Table *t, const mrb_value *argv, int argc, mrb_state *mrb) {
    mrb_int c[3] = { 0, 0, 0 };
    for (int i = 0; i < argc && i < 3; i++) c[i] = mrb_as_int(mrb, argv[i]);
    if (c[0] < 0 || c[0] >= t->xsize || c[1] < 0 || c[1] >= t->ysize || c[2] < 0 || c[2] >= t->zsize)
        return -1;
    return ((long)c[2] * t->ysize + c[1]) * t->xsize + c[0];
}

// table[x, y, z] -> Integer, or nil when out of range (like RGSS)
static mrb_value table_aref(mrb_state *mrb, mrb_value self) {
    Table *t = get_table(mrb, self);
    const mrb_value *argv;
    mrb_int argc;
    mrb_get_args(mrb, "*", &argv, &argc);
    if (argc != t->dim) mrb_raisef(mrb, E_ARGUMENT_ERROR, "wrong number of arguments (%d for %d)", (int)argc, t->dim);
    long i = table_index(t, argv, (int)argc, mrb);
    return i < 0 ? mrb_nil_value() : mrb_fixnum_value(t->data[i]);
}

// table[x, y, z] = value (stored as a signed 16-bit integer)
static mrb_value table_aset(mrb_state *mrb, mrb_value self) {
    Table *t = get_table(mrb, self);
    const mrb_value *argv;
    mrb_int argc;
    mrb_get_args(mrb, "*", &argv, &argc);
    if (argc != t->dim + 1) mrb_raisef(mrb, E_ARGUMENT_ERROR, "wrong number of arguments (%d for %d)", (int)argc, t->dim + 1);
    long i = table_index(t, argv, (int)argc - 1, mrb);
    mrb_value v = argv[argc - 1];
    if (i >= 0) { t->data[i] = (int16_t)mrb_as_int(mrb, v); t->version++; }
    return v;
}

static void put_i32(char *p, int32_t v) { memcpy(p, &v, 4); } // the PSP and PCs are little-endian
static int32_t get_i32(const char *p) { int32_t v; memcpy(&v, p, 4); return v; }

static mrb_value table_dump(mrb_state *mrb, mrb_value self) {
    Table *t = get_table(mrb, self);
    long n = (long)t->xsize * t->ysize * t->zsize;
    mrb_value s = mrb_str_new(mrb, NULL, 20 + n * 2);
    char *p = RSTRING_PTR(s);
    put_i32(p, t->dim);
    put_i32(p + 4, t->xsize);
    put_i32(p + 8, t->ysize);
    put_i32(p + 12, t->zsize);
    put_i32(p + 16, (int32_t)n);
    memcpy(p + 20, t->data, (size_t)n * 2);
    return s;
}

static mrb_value table_load(mrb_state *mrb, mrb_value klass) {
    mrb_value s;
    mrb_get_args(mrb, "S", &s);
    const char *p = RSTRING_PTR(s);
    if (RSTRING_LEN(s) < 20) mrb_raise(mrb, E_ARGUMENT_ERROR, "bad Table data");
    int dim = get_i32(p), x = get_i32(p + 4), y = get_i32(p + 8), z = get_i32(p + 12);
    long n = get_i32(p + 16);
    if (x < 0 || y < 0 || z < 0 || n != (long)x * y * z || RSTRING_LEN(s) < 20 + n * 2)
        mrb_raise(mrb, E_ARGUMENT_ERROR, "bad Table data");
    Table *t = mrb_calloc(mrb, 1, sizeof *t);
    mrb_value obj = mrb_obj_value(mrb_data_object_alloc(mrb, mrb_class_ptr(klass), t, &table_type));
    table_resize_to(mrb, t, dim, x, y, z);
    memcpy(t->data, p + 20, (size_t)n * 2);
    t->version++;
    return obj;
}

static mrb_value table_copy(mrb_state *mrb, mrb_value self) {
    mrb_value orig;
    mrb_get_args(mrb, "o", &orig);
    Table *src = get_table(mrb, orig);
    Table *t = mrb_calloc(mrb, 1, sizeof *t);
    mrb_data_init(self, t, &table_type);
    table_resize_to(mrb, t, src->dim, src->xsize, src->ysize, src->zsize);
    memcpy(t->data, src->data, (size_t)src->xsize * src->ysize * src->zsize * sizeof(int16_t));
    t->version++;
    return self;
}

void rgss_init_table(mrb_state *mrb) {
    table_class = mrb_define_class(mrb, "Table", mrb->object_class);
    MRB_SET_INSTANCE_TT(table_class, MRB_TT_DATA);
    mrb_define_method(mrb, table_class, "initialize", table_init, MRB_ARGS_ARG(1, 2));
    mrb_define_method(mrb, table_class, "initialize_copy", table_copy, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, table_class, "resize", table_resize, MRB_ARGS_ARG(1, 2));
    mrb_define_method(mrb, table_class, "xsize", table_xsize, MRB_ARGS_NONE());
    mrb_define_method(mrb, table_class, "ysize", table_ysize, MRB_ARGS_NONE());
    mrb_define_method(mrb, table_class, "zsize", table_zsize, MRB_ARGS_NONE());
    mrb_define_method(mrb, table_class, "[]", table_aref, MRB_ARGS_ANY());
    mrb_define_method(mrb, table_class, "[]=", table_aset, MRB_ARGS_ANY());
    mrb_define_method(mrb, table_class, "_dump", table_dump, MRB_ARGS_OPT(1));
    mrb_define_class_method(mrb, table_class, "_load", table_load, MRB_ARGS_REQ(1));
}
