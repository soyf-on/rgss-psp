// Registers all RGSS classes and the shared error classes.
#include "rgss.h"

#include <mruby/class.h>

struct RClass *rgss_quit_class;
static struct RClass *rgss_error_class;

void rgss_raise_disposed(mrb_state *mrb, const char *what) {
    mrb_raisef(mrb, rgss_error_class, "disposed %s", what);
}

mrb_state *rgss_mrb; // for the few places without one at hand

void rgss_init(mrb_state *mrb) {
    rgss_mrb = mrb;
    rgss_error_class = mrb_define_class(mrb, "RGSSError", mrb->eStandardError_class);
    rgss_quit_class = mrb_define_class(mrb, "RGSSQuit", mrb->eException_class);

    // Bitmap.new raises Errno::ENOENT for missing files, like RGSS (mruby-errno isn't built).
    struct RClass *errno_mod = mrb_define_module(mrb, "Errno");
    mrb_define_class_under(mrb, errno_mod, "ENOENT", mrb->eStandardError_class);

    rgss_init_types(mrb);
    rgss_init_table(mrb);
    rgss_init_marshal(mrb);
    rgss_init_fs(mrb);
    rgss_init_script(mrb);
    rgss_init_speedups(mrb);
    rgss_init_audio(mrb);
    rgss_init_bitmap(mrb);
    rgss_init_text(mrb);
    rgss_init_sprite(mrb);
    rgss_init_viewport(mrb);
    rgss_init_window(mrb);
    rgss_init_plane(mrb);
    rgss_init_tilemap(mrb);
    rgss_init_graphics(mrb);
    rgss_init_input(mrb);
    rgss_init_memory(mrb); // needs Bitmap
}
