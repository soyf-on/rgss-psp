// Pieces the boot code (ruby/boot.rb) needs from C: zlib inflate for the
// compressed scripts, and running a script's source at the top level.
#include "rgss.h"

#include <mruby/compile.h>
#include <mruby/string.h>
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

void rgss_init_script(mrb_state *mrb) {
    struct RClass *zlib = mrb_define_module(mrb, "Zlib");
    struct RClass *inflate = mrb_define_class_under(mrb, zlib, "Inflate", mrb->object_class);
    mrb_define_class_method(mrb, inflate, "inflate", zlib_inflate, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_eval_script", eval_script, MRB_ARGS_REQ(2));
}
