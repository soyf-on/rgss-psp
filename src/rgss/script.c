// Pieces the boot code (ruby/boot.rb) needs from C: zlib inflate for the
// compressed scripts, and running a script's source at the top level.
#include "rgss.h"

#include <mruby/compile.h>
#include <mruby/array.h>
#include <mruby/string.h>
#include <mruby/variable.h>
#include <stdlib.h>
#include <zlib.h>

// Zlib::Inflate.inflate(data) -> String
static mrb_value zlib_inflate(mrb_state *mrb, mrb_value self) {
    mrb_value src;
    mrb_get_args(mrb, "S", &src);
    z_stream zs = { 0 };
    if (inflateInit(&zs) != Z_OK) mrb_raise(mrb, E_RUNTIME_ERROR, "zlib init failed");
    zs.next_in = (Bytef *)RSTRING_PTR(src);
    zs.avail_in = (uInt)RSTRING_LEN(src);
    mrb_value out = mrb_str_new_capa(mrb, RSTRING_LEN(src) * 4 + 64);
    char buf[16384];
    int rc;
    do {
        zs.next_out = (Bytef *)buf;
        zs.avail_out = sizeof buf;
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            inflateEnd(&zs);
            mrb_raisef(mrb, E_RUNTIME_ERROR, "zlib inflate failed (%d)", rc);
        }
        mrb_str_cat(mrb, out, buf, sizeof buf - zs.avail_out);
    } while (rc != Z_STREAM_END);
    inflateEnd(&zs);
    return out;
}

// __rgss_eval_script(code, name): compiles and runs code at the top level, so
// its classes, methods and constants are global like in RGSS. Errors are
// re-raised with the script's name as the file name.
static mrb_value eval_script(mrb_state *mrb, mrb_value self) {
    mrb_value code;
    char *name;
    mrb_get_args(mrb, "Sz", &code, &name);
    mrbc_context *cx = mrbc_context_new(mrb);
    mrbc_filename(mrb, cx, name);
    mrb_load_nstring_cxt(mrb, RSTRING_PTR(code), RSTRING_LEN(code), cx);
    mrbc_context_free(mrb, cx);
    if (mrb->exc) {
        mrb_value exc = mrb_obj_value(mrb->exc);
        mrb->exc = NULL;
        mrb_exc_raise(mrb, exc);
    }
    return mrb_nil_value();
}

// Scene_Base#update_all_windows does, every frame: for each instance variable
// name, get its value and call update on it if it's a Window. This is the
// same loop in C (ruby/speedups.rb installs it if the game's method is the
// default one).
static int collect_iv_name(mrb_state *mrb, mrb_sym sym, mrb_value v, void *p) {
    (void)v;
    mrb_ary_push(mrb, *(mrb_value *)p, mrb_symbol_value(sym));
    return 0;
}

static mrb_value update_all_windows(mrb_state *mrb, mrb_value self) {
    mrb_value names = mrb_ary_new(mrb);
    mrb_iv_foreach(mrb, self, collect_iv_name, &names);
    struct RClass *window = mrb_class_get(mrb, "Window");
    mrb_sym update = mrb_intern_lit(mrb, "update");
    int ai = mrb_gc_arena_save(mrb);
    for (mrb_int i = 0; i < RARRAY_LEN(names); i++) {
        mrb_value v = mrb_iv_get(mrb, self, mrb_symbol(RARRAY_PTR(names)[i]));
        if (mrb_obj_is_kind_of(mrb, v, window)) mrb_funcall_argv(mrb, v, update, 0, NULL);
        mrb_gc_arena_restore(mrb, ai);
    }
    return mrb_nil_value();
}

// Desktop testing: RGSS_NO_SPEEDUPS=1 turns ruby/speedups.rb off (to check
// the replacements change nothing).
static mrb_value speedups_off(mrb_state *mrb, mrb_value self) {
#ifdef PSP
    return mrb_false_value();
#else
    return mrb_bool_value(getenv("RGSS_NO_SPEEDUPS") != NULL);
#endif
}

void rgss_init_script(mrb_state *mrb) {
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_speedups_off?", speedups_off, MRB_ARGS_NONE());
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_update_all_windows", update_all_windows, MRB_ARGS_NONE());
    struct RClass *zlib = mrb_define_module(mrb, "Zlib");
    struct RClass *inflate = mrb_define_class_under(mrb, zlib, "Inflate", mrb->object_class);
    mrb_define_class_method(mrb, inflate, "inflate", zlib_inflate, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_eval_script", eval_script, MRB_ARGS_REQ(2));
}
