// Graphics: the per-frame heartbeat. Game scripts run their own loop and
// call Graphics.update once per frame; that draws everything and waits for
// the next 1/60 s tick.
//
// Not implemented yet: transitions with a mask image (they crossfade instead).
#include "rgss.h"
#include "../profiler.h"

#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/gc.h>
#include <stdio.h>

RgssPerf rgss_perf;
static int frame_count;
static unsigned frames_total; // never reset by scripts

// Frame timing, reported to the log every 300 frames:
//   script = game logic between frames, draw = building the frame,
//   wait = waiting for the GPU to finish the previous frame / for vsync.
static unsigned long t_frame_end, sum_script, sum_draw, sum_end, max_total;
static unsigned stat_frames, stat_slow;
static double tot_script, tot_draw; // since start, for Graphics.__perf
static int skip_total; // frames not drawn (frame pacing, below)
static int pace_div = 1; // drawing every pace_div-th frame

static void perf_frame(unsigned long t_start, unsigned long t_drawn, unsigned long t_end) {
    unsigned long script = t_frame_end ? t_start - t_frame_end : 0;
    if (script > 100000 && rgss_mrb) { // a hitch: log what the GC was doing
        mrb_gc *gc = &rgss_mrb->gc;
        printf("[slow] frame %u: script %lu ms (gc state %d, live %lu, live after mark %lu)\n", frames_total,
               script / 1000, (int)gc->state, (unsigned long)gc->live, (unsigned long)gc->live_after_mark);
    }
    {   // image loading in slow frames: where the time went
        extern unsigned long rgss_image_loads, rgss_image_load_us, rgss_rgi_read_us, rgss_rgi_lz4_us,
            rgss_rgi_alloc_us, rgss_rgi_bytes, rgss_load_free_us, rgss_load_frees, rgss_find_us,
            rgss_rgi_open_us, rgss_rgi_total_us;
        static unsigned long p_n, p_us, p_rd, p_lz, p_al, p_b, p_fu, p_fn, p_fi, p_op, p_tt;
        if (script > 100000 && rgss_image_loads != p_n)
            printf("[slow]   images: %lu loads %lu ms (find %lu ms; .rgi: read %lu KB in %lu ms, unpack %lu ms, alloc %lu ms;"
                   " out of memory %lu times, freeing %lu ms; open %lu ms, .rgi total %lu ms)\n",
                   rgss_image_loads - p_n, (rgss_image_load_us - p_us) / 1000, (rgss_find_us - p_fi) / 1000,
                   (rgss_rgi_bytes - p_b) / 1024, (rgss_rgi_read_us - p_rd) / 1000, (rgss_rgi_lz4_us - p_lz) / 1000,
                   (rgss_rgi_alloc_us - p_al) / 1000, rgss_load_frees - p_fn, (rgss_load_free_us - p_fu) / 1000,
                   (rgss_rgi_open_us - p_op) / 1000, (rgss_rgi_total_us - p_tt) / 1000);
        extern char rgss_slowest_load[64];
        extern unsigned long rgss_slowest_load_us;
        if (script > 100000 && rgss_image_loads != p_n)
            printf("[slow]   slowest: %s %lu ms\n", rgss_slowest_load, rgss_slowest_load_us / 1000);
        rgss_slowest_load_us = 0; // (a slow frame's loads all happen in that frame)
        p_op = rgss_rgi_open_us; p_tt = rgss_rgi_total_us;
        p_fu = rgss_load_free_us; p_fn = rgss_load_frees; p_fi = rgss_find_us;
        p_n = rgss_image_loads; p_us = rgss_image_load_us; p_rd = rgss_rgi_read_us; p_lz = rgss_rgi_lz4_us;
        p_al = rgss_rgi_alloc_us; p_b = rgss_rgi_bytes;
    }
    unsigned long end = plat_wait_us; // waiting happens inside the frame calls
    unsigned long draw = (t_end - t_start) > end ? (t_end - t_start) - end : 0;
    plat_wait_us = 0;
    (void)t_drawn;
    tot_script += script;
    tot_draw += draw;
    sum_script += script;
    sum_draw += draw;
    sum_end += end;
    if (script + draw > max_total) max_total = script + draw;
    if (script + draw > 16683) stat_slow++;
    t_frame_end = t_end;
    if (++stat_frames == 300) {
        printf("[perf] per frame: script %.1f ms, draw %.1f ms, wait %.1f ms | worst %.1f ms, %u/300 slow"
               " | draws %u, glyphs %u new/%u cached, window rebuilds %u, skipped %d, pace 1/%d\n",
               sum_script / 300 / 1000.0, sum_draw / 300 / 1000.0, sum_end / 300 / 1000.0,
               max_total / 1000.0, stat_slow, plat_draw_count / 300,
               rgss_perf.glyph_renders / 300, rgss_perf.glyph_hits / 300, rgss_perf.window_rebuilds / 300,
               skip_total, pace_div);
        skip_total = 0;
        rgss_drawprof_report();
        { extern void rgss_audio_report(void); rgss_audio_report(); }
        plat_report_memory(); // (the log is written out by a background thread on the PSP)
        sum_script = sum_draw = sum_end = max_total = 0;
        stat_frames = stat_slow = 0;
        plat_draw_count = 0;
        rgss_perf = (RgssPerf){ 0 };
    }
}

// PSP profiling: hottest methods every 1200 frames.
static void maybe_profile_report(mrb_state *mrb) {
#ifdef PSP
    static int n;
    if (profiler_active() && !profiler_manual() && ++n % 1200 == 0) profiler_report(mrb, 1);
#else
    (void)mrb;
#endif
}
static int frame_rate = 60;
static int brightness = 255;

// Graphics.freeze keeps a copy of the screen here and shows it, unchanged,
// until Graphics.transition fades from it to the new scene.
static PlatTexture *frozen_tex;
static int frozen;

// The frozen image is a copy of the device screen, drawn back unscaled.
static void draw_frozen(int alpha) {
    rgss_device_transform();
    PlatDraw d = { 0, 0, PLAT_SCREEN_W, PLAT_SCREEN_H, 0, 0, PLAT_SCREEN_W, PLAT_SCREEN_H,
                   (unsigned char)alpha, PLAT_BLEND_NORMAL, 0 };
    plat_draw_tex(frozen_tex, &d);
}

// One frame: the scene (unless frozen), the frozen image on top with
// frozen_alpha (0 = none), then brightness. Waits for the next 1/60 s.
// Frame pacing. The game's logic must run 60 times a second; when the PSP
// can't also draw every frame, drawing only every 2nd (or 3rd) frame, always
// the same pattern, keeps motion even -- skipping whenever we happen to fall
// behind gave irregular steps (judder). The divisor follows the measured
// cost of a frame (script time every frame + drawing time when drawn), with
// hysteresis so it doesn't flap. At divisor > 1 the logic is held to 60/s by
// sleeping when ahead (drawn frames no longer wait for each vblank).
#define FRAME_US 16683
// Players found the steady 30/20 fps of PACE_MAX > 1 laggier than 60 with an
// occasional skipped frame, so the divisor stays 1 and frames are skipped
// only to catch up (at most MAX_SKIP in a row).
#define PACE_MAX 1
#define MAX_SKIP 2
static unsigned long next_due;     // when the next logical frame is due
static unsigned long pace_prev_end; // end of the previous frame (script time = gap to the next)
static float ema_script, ema_draw; // averages, microseconds
static int pace_votes, skipped;
int rgss_pace_div(void) { return pace_div; }

static int skip_this_frame(unsigned long now) {
    if (plat_deterministic) return 0;
    if (pace_prev_end && now > pace_prev_end) {
        float sc = (float)(now - pace_prev_end);
        if (sc > 200000) sc = 200000; // (a loading hitch shouldn't swing the average)
        ema_script += (sc - ema_script) * 0.05f;
    }
    // the smallest divisor whose cost fits a frame, with a margin
    int want = 1;
    while (want < PACE_MAX && ema_script + ema_draw / want > 15500) want++;
    if (want > pace_div) {
        if (++pace_votes > 30) { pace_div = want; pace_votes = 0; }       // ~0.5 s too slow: step down
    } else if (want < pace_div && ema_script + ema_draw / (pace_div - 1) < 13500) {
        if (++pace_votes > 180) { pace_div--; pace_votes = 0; }           // ~3 s comfortably fast: step up
    } else {
        pace_votes = 0;
    }
    if (!next_due || now > next_due + 6 * FRAME_US) next_due = now; // far behind: start the schedule over
    if (pace_div > 1 && now + 1000 < next_due) plat_sleep_us(next_due - now); // don't run ahead of 60/s
    next_due += FRAME_US;
    if (pace_div > 1 && frames_total % pace_div != 0) {
        skip_total++;
        return 1;
    }
    if (pace_div == 1 && now > next_due && skipped < MAX_SKIP) { // behind: catch up
        skipped++;
        skip_total++;
        return 1;
    }
    skipped = 0;
    return 0;
}

static void render_frame_with(mrb_state *mrb, int frozen_alpha) {
    unsigned long t_start = plat_time_us();
    plat_poll();
    if (skip_this_frame(t_start)) {
        perf_frame(t_start, t_start, plat_time_us());
        pace_prev_end = plat_time_us();
        frame_count++;
        frames_total++;
        if (!plat_running()) mrb_raise(mrb, rgss_quit_class, "quit requested");
        return;
    }
    unsigned long t_draw = plat_time_us(), wait0 = plat_wait_us;
    plat_begin_frame(0xFF000000);
    if (frozen) {
        draw_frozen(255);
    } else {
        rgss_drawprof_on = frames_total % 10 == 0 && !plat_deterministic; // (timing every 10th frame)
        rgss_render_all(mrb);
        rgss_drawprof_on = 0;
        if (frozen_alpha > 0) draw_frozen(frozen_alpha);
    }
    rgss_device_transform();
    if (brightness < 255)
        plat_fill_rect(0, 0, PLAT_SCREEN_W, PLAT_SCREEN_H, (unsigned)(255 - brightness) << 24);
    unsigned long t_drawn = plat_time_us();
    plat_end_frame();
    {   // drawing cost of this frame, without waiting for the GPU/vblank
        unsigned long now = plat_time_us(), waited = plat_wait_us - wait0;
        float dc = (float)((now - t_draw) > waited ? (now - t_draw) - waited : 0);
        ema_draw += (dc - ema_draw) * 0.1f;
    }
    perf_frame(t_start, t_drawn, plat_time_us());
    pace_prev_end = plat_time_us();
    maybe_profile_report(mrb);
    frame_count++;
    frames_total++;
    if (!plat_running()) mrb_raise(mrb, rgss_quit_class, "quit requested");
}

static void render_frame(mrb_state *mrb) {
    if (plat_trace && frame_count % 30 == 0) plat_trace_line("frame %d", frame_count);
    render_frame_with(mrb, 0);
    rgss_audio_update();
    // every 5 seconds: stay under budget (walking all cached images takes a
    // while on the PSP; an image that doesn't fit frees memory at once anyway)
    if (frame_count % 300 == 150) rgss_free_memory(mrb, 0);
}

int rgss_frame_count(void) { return frame_count; }
unsigned rgss_frames_total(void) { return frames_total; }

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

static mrb_value gfx_freeze(mrb_state *mrb, mrb_value self) {
    // a scene change: a good moment to get under the memory budget (the next
    // scene loads its images; a pause now isn't seen, one mid-battle is)
    rgss_free_memory(mrb, 0);
    if (!frozen_tex) frozen_tex = plat_tex_create(PLAT_SCREEN_W, PLAT_SCREEN_H);
    if (!frozen_tex) mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory (Graphics.freeze)");
    int stride;
    uint32_t *px = plat_tex_pixels(frozen_tex, &stride); // sets stride: keep separate
    plat_snapshot(px, stride);
    plat_tex_dirty(frozen_tex);
    frozen = 1;
    return mrb_nil_value();
}

// transition([duration[, filename[, vague]]]): fades from the frozen image to
// the current scene over `duration` frames. TODO: mask images (filename).
static mrb_value gfx_transition(mrb_state *mrb, mrb_value self) {
    mrb_int duration = 10, vague = 40;
    char *filename = NULL;
    mrb_get_args(mrb, "|iz!i", &duration, &filename, &vague);
    if (!frozen) return mrb_nil_value();
    frozen = 0;
    for (mrb_int i = 1; i < duration; i++)
        render_frame_with(mrb, (int)(255 * (duration - i) / duration));
    return mrb_nil_value();
}

// snap_to_bitmap -> a new game-screen-sized Bitmap with what's on screen
// (the device screen stretched back up; games use it blurred, as a background).
static mrb_value gfx_snap_to_bitmap(mrb_state *mrb, mrb_value self) {
    static uint32_t dev[PLAT_SCREEN_MAX_W * PLAT_SCREEN_MAX_H];
    plat_snapshot(dev, PLAT_SCREEN_W);
    mrb_value args[2] = { mrb_fixnum_value(plat_game_w), mrb_fixnum_value(plat_game_h) };
    mrb_value bmp = mrb_obj_new(mrb, mrb_class_get(mrb, "Bitmap"), 2, args);
    Bitmap *b = rgss_get_bitmap(mrb, bmp, 0);
    int stride;
    uint32_t *px = rgss_bitmap_write(b, 0, 0, plat_game_w, plat_game_h, &stride);
    if (!px) mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory for snap_to_bitmap");
    // Evenly scaled, the inverse of the field layer's mapping: shown as a
    // background (which covers the screen), it looks exactly like the screen
    // did. Rows past the screen's top/bottom repeat its edge.
    float s, ox, oy;
    rgss_field_mapping(&s, &ox, &oy);
    for (int y = 0; y < plat_game_h; y++) {
        int dy = clamp_int((int)(y * s + oy), 0, PLAT_SCREEN_H - 1);
        for (int x = 0; x < plat_game_w; x++) {
            int dx = clamp_int((int)(x * s + ox), 0, PLAT_SCREEN_W - 1);
            px[y * stride + x] = dev[dy * PLAT_SCREEN_W + dx];
        }
    }
    plat_tex_dirty(b->tex);
    return bmp;
}

// Graphics.__trace(str): a trace-mode log line (see plat_trace_line).
static mrb_value gfx_trace(mrb_state *mrb, mrb_value self) {
    char *str;
    mrb_get_args(mrb, "z", &str);
    plat_trace_line("%s", str);
    return mrb_nil_value();
}

// Graphics.__message_position(pos): 0 top, 1 middle, 2 bottom.
static mrb_value gfx_message_position(mrb_state *mrb, mrb_value self) {
    mrb_int p;
    mrb_get_args(mrb, "i", &p);
    rgss_set_message_position((int)p);
    return mrb_nil_value();
}

// Graphics.__profile(:reset) / Graphics.__profile(:report, "label"): manual
// profiler reports for dev scripts (profiler.c).
static mrb_value gfx_profile(mrb_state *mrb, mrb_value self) {
    mrb_sym what;
    char *label = "";
    mrb_get_args(mrb, "n|z", &what, &label);
    if (what == mrb_intern_lit(mrb, "reset")) profiler_reset();
    else {
        printf("[profile] ---- %s\n", label);
        profiler_report(mrb, 1);
    }
    return mrb_nil_value();
}

// Graphics.__popup_mode = bool: small windows/sprites shown bigger (drawable.c).
static mrb_value gfx_popup_mode(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    rgss_set_popup_mode(mrb_test(v));
    return v;
}

// Graphics.__camera(x, y): where the player is (game coordinates), for the
// full-size map view. Called every frame by ruby/psp_layout.rb.
static mrb_value gfx_camera(mrb_state *mrb, mrb_value self) {
    mrb_int x, y;
    mrb_get_args(mrb, "ii", &x, &y);
    rgss_set_camera((int)x, (int)y);
    return mrb_nil_value();
}
static mrb_value gfx_frame_reset(mrb_state *mrb, mrb_value self) { return mrb_nil_value(); }

// Graphics.__perf -> [frames, script ms, draw ms] since start (dev tools).
extern unsigned long rgss_image_load_us, rgss_image_loads, rgss_image_load_bytes;
// Graphics.__load_stats -> [image loads, ms spent, KB of pixels] since start (dev)
static mrb_value gfx_load_stats(mrb_state *mrb, mrb_value self) {
    mrb_value v[3] = { mrb_int_value(mrb, (mrb_int)rgss_image_loads), mrb_float_value(mrb, rgss_image_load_us / 1000.0f),
                       mrb_int_value(mrb, (mrb_int)(rgss_image_load_bytes / 1024)) };
    return mrb_ary_new_from_values(mrb, 3, v);
}

static mrb_value gfx_method_gen(mrb_state *mrb, mrb_value self) { return mrb_int_value(mrb, (mrb_int)mrb_method_gen); }

static mrb_value gfx_perf(mrb_state *mrb, mrb_value self) {
    mrb_value v[3] = { mrb_fixnum_value((mrb_int)frames_total), mrb_float_value(mrb, tot_script / 1000.0),
                       mrb_float_value(mrb, tot_draw / 1000.0) };
    return mrb_ary_new_from_values(mrb, 3, v);
}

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

// play_movie(filename): videos aren't supported (TODO). Must exist anyway:
// scripts detect RGSS3 (vs. RGSS2) by checking `defined? Graphics.play_movie`.
static mrb_value gfx_play_movie(mrb_state *mrb, mrb_value self) {
    char *name;
    mrb_get_args(mrb, "z", &name);
    printf("Graphics.play_movie(%s): movies aren't supported, skipped\n", name);
    return mrb_nil_value();
}

// The game screen size (default 544x416; scripts may change it up to 640x480).
static mrb_value gfx_width(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(plat_game_w); }
static mrb_value gfx_height(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(plat_game_h); }
static mrb_value gfx_resize_screen(mrb_state *mrb, mrb_value self) {
    mrb_int w, h;
    mrb_get_args(mrb, "ii", &w, &h);
    plat_set_game_size(clamp_int((int)w, 1, PLAT_GAME_MAX_W), clamp_int((int)h, 1, PLAT_GAME_MAX_H));
    if (frozen_tex) { // the frozen image must match the new size
        plat_tex_destroy(frozen_tex);
        frozen_tex = NULL;
        frozen = 0;
    }
    return mrb_nil_value();
}

void rgss_init_graphics(mrb_state *mrb) {
    struct RClass *m = mrb_define_module(mrb, "Graphics");
    mrb_define_module_function(mrb, m, "update", gfx_update, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "wait", gfx_wait, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "fadeout", gfx_fadeout, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "fadein", gfx_fadein, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "freeze", gfx_freeze, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "transition", gfx_transition, MRB_ARGS_OPT(3));
    mrb_define_module_function(mrb, m, "snap_to_bitmap", gfx_snap_to_bitmap, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "play_movie", gfx_play_movie, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "__camera", gfx_camera, MRB_ARGS_REQ(2));
    mrb_define_module_function(mrb, m, "__message_position", gfx_message_position, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "__popup_mode=", gfx_popup_mode, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "__profile", gfx_profile, MRB_ARGS_ARG(1, 1));
    mrb_define_module_function(mrb, m, "__trace", gfx_trace, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "frame_reset", gfx_frame_reset, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "frame_count", gfx_get_frame_count, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "__perf", gfx_perf, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "__method_gen", gfx_method_gen, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "__load_stats", gfx_load_stats, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "frame_count=", gfx_set_frame_count, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "frame_rate", gfx_get_frame_rate, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "frame_rate=", gfx_set_frame_rate, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "brightness", gfx_get_brightness, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "brightness=", gfx_set_brightness, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "width", gfx_width, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "height", gfx_height, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "resize_screen", gfx_resize_screen, MRB_ARGS_REQ(2));
}
