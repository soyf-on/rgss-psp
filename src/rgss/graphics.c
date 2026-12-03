// Graphics: the per-frame heartbeat. Game scripts run their own loop and
// call Graphics.update once per frame; that draws everything and waits for
// the next 1/60 s tick.
//
// Not implemented yet: freeze/transition effects, snap_to_bitmap.
#include "rgss.h"

static int frame_count;
static int frame_rate = 60;
static int brightness = 255;

static void render_frame(mrb_state *mrb) {
    plat_poll();
    plat_begin_frame(0xFF000000);
    rgss_sprites_render(mrb);
    if (brightness < 255)
        plat_fill_rect(0, 0, PLAT_SCREEN_W, PLAT_SCREEN_H, (unsigned)(255 - brightness) << 24);
    plat_end_frame();
    frame_count++;
    if (!plat_running()) mrb_raise(mrb, rgss_quit_class, "quit requested");
}

static mrb_value gfx_update(mrb_state *mrb, mrb_value self) {
    render_frame(mrb);
    return mrb_nil_value();
}

static mrb_value gfx_wait(mrb_state *mrb, mrb_value self) {
    mrb_int n;
    mrb_get_args(mrb, "i", &n);
    for (mrb_int i = 0; i < n; i++) render_frame(mrb);
    return mrb_nil_value();
}

// Fades the whole screen to black (fadeout) or back (fadein) over n frames.
static void fade(mrb_state *mrb, int n, int to) {
    int from = brightness;
    for (int i = 1; i <= n; i++) {
        brightness = from + (to - from) * i / n;
        render_frame(mrb);
    }
    brightness = to;
}

static mrb_value gfx_fadeout(mrb_state *mrb, mrb_value self) {
    mrb_int n;
    mrb_get_args(mrb, "i", &n);
    fade(mrb, (int)n, 0);
    return mrb_nil_value();
}

static mrb_value gfx_fadein(mrb_state *mrb, mrb_value self) {
    mrb_int n;
    mrb_get_args(mrb, "i", &n);
    fade(mrb, (int)n, 255);
    return mrb_nil_value();
}

// TODO: real freeze/transition (needs render-to-texture). For now the scene
// change just happens instantly.
static mrb_value gfx_freeze(mrb_state *mrb, mrb_value self) { return mrb_nil_value(); }
static mrb_value gfx_transition(mrb_state *mrb, mrb_value self) { return mrb_nil_value(); }
static mrb_value gfx_frame_reset(mrb_state *mrb, mrb_value self) { return mrb_nil_value(); }

static mrb_value gfx_get_frame_count(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(frame_count); }
static mrb_value gfx_set_frame_count(mrb_state *mrb, mrb_value self) {
    mrb_int v;
    mrb_get_args(mrb, "i", &v);
    frame_count = (int)v;
    return mrb_fixnum_value(v);
}

static mrb_value gfx_get_frame_rate(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(frame_rate); }
static mrb_value gfx_set_frame_rate(mrb_state *mrb, mrb_value self) {
    // The display runs at 60 Hz; the value is kept so scripts read back what they set.
    mrb_int v;
    mrb_get_args(mrb, "i", &v);
    frame_rate = clamp_int((int)v, 10, 120);
    return mrb_fixnum_value(v);
}

static mrb_value gfx_get_brightness(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(brightness); }
static mrb_value gfx_set_brightness(mrb_state *mrb, mrb_value self) {
    mrb_int v;
    mrb_get_args(mrb, "i", &v);
    brightness = clamp_int((int)v, 0, 255);
    return mrb_fixnum_value(v);
}

// TODO: decide how the 544x416 game screen maps onto the PSP's 480x272.
static mrb_value gfx_width(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(PLAT_SCREEN_W); }
static mrb_value gfx_height(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(PLAT_SCREEN_H); }
static mrb_value gfx_resize_screen(mrb_state *mrb, mrb_value self) { return mrb_nil_value(); }

void rgss_init_graphics(mrb_state *mrb) {
    struct RClass *m = mrb_define_module(mrb, "Graphics");
    mrb_define_module_function(mrb, m, "update", gfx_update, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "wait", gfx_wait, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "fadeout", gfx_fadeout, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "fadein", gfx_fadein, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "freeze", gfx_freeze, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "transition", gfx_transition, MRB_ARGS_OPT(3));
    mrb_define_module_function(mrb, m, "frame_reset", gfx_frame_reset, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "frame_count", gfx_get_frame_count, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "frame_count=", gfx_set_frame_count, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "frame_rate", gfx_get_frame_rate, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "frame_rate=", gfx_set_frame_rate, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "brightness", gfx_get_brightness, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "brightness=", gfx_set_brightness, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "width", gfx_width, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "height", gfx_height, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "resize_screen", gfx_resize_screen, MRB_ARGS_REQ(2));
}
