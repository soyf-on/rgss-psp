// Window: RGSS3's skinned window. Drawn from a 128x128 windowskin:
//   (0,0)   64x64  background, stretched        (64,0)  64x64 frame (16px corners)
//   (0,64)  64x64  background pattern, tiled    (64,64) 32x32 cursor (8px corners)
//   (80,16) 32x32  scroll arrows                (96,64) 32x32 pause sign, 4 frames
//   (64,96) 64x32  text colour swatches (read by scripts with get_pixel)
// The contents bitmap is drawn inside the padding, scrolled by ox/oy.
//
// The background + frame (and the cursor) are composed on the CPU into cached
// images and drawn as one texture each: fewer draw calls on the PSP, and no
// seams between pieces when the window is shown scaled.
//
// Not implemented yet: tone (background tint).
#include "rgss.h"

#include <mruby/class.h>
#include <mruby/variable.h>
#include <stdio.h>

typedef struct {
    Drawable base; // must be first; holds z and viewport
    int disposed;

    // Cached from @windowskin / @contents / @cursor_rect / @tone (which keep them alive).
    Bitmap *skin, *contents;
    RRect *cursor_rect;
    RTone *tone;

    int x, y, width, height, ox, oy;
    int padding, padding_bottom;
    int opacity, back_opacity, contents_opacity, openness;
    int active, visible, arrows_visible, pause;
    int anim; // frames counted by #update, drives cursor blink and pause sign

    // Cached images and what they were built from.
    PlatTexture *bg_cache;
    Bitmap *bg_skin;
    int bg_w, bg_h, bg_back_opacity;
    PlatTexture *cur_cache;
    Bitmap *cur_skin;
    int cur_w, cur_h;
} Window;

static void draw_window(mrb_state *mrb, Drawable *d, int off_x, int off_y);

static int window_bounds(Drawable *d, RRect *out) {
    Window *w = (Window *)d;
    if (!w->visible || w->openness == 0) return 0;
    *out = (RRect){ w->x, w->y, w->width, w->height };
    return 1;
}

static void mark_window(mrb_state *mrb, Drawable *d) {
    Window *w = (Window *)d;
    if (w->skin) rgss_mark_bitmap(w->skin);
    if (w->contents) rgss_mark_bitmap(w->contents);
}

static void free_caches(Window *w) {
    if (w->bg_cache) plat_tex_destroy(w->bg_cache);
    if (w->cur_cache) plat_tex_destroy(w->cur_cache);
    w->bg_cache = w->cur_cache = NULL;
}

static void window_free(mrb_state *mrb, void *p) {
    Window *w = p;
    if (!w->disposed) drawable_unlink(&w->base);
    free_caches(w);
    mrb_free(mrb, w);
}

static const struct mrb_data_type window_type = { "Window", window_free };

#define IV(name) mrb_intern_lit(mrb, name)

static Window *get_win(mrb_state *mrb, mrb_value self) {
    Window *w = mrb_data_get_ptr(mrb, self, &window_type);
    if (!w) mrb_raise(mrb, E_TYPE_ERROR, "uninitialized Window");
    return w; // disposed windows stay readable, like sprites (see sprite.c)
}

static mrb_value new_bitmap(mrb_state *mrb, int w, int h) {
    mrb_value args[2] = { mrb_fixnum_value(w), mrb_fixnum_value(h) };
    return mrb_obj_new(mrb, mrb_class_get(mrb, "Bitmap"), 2, args);
}

// Window.new([x, y, width, height]) (RGSS3 also accepts a viewport-less 0-arg form)
static mrb_value window_init(mrb_state *mrb, mrb_value self) {
    mrb_int x = 0, y = 0, width = 0, height = 0;
    mrb_get_args(mrb, "|iiii", &x, &y, &width, &height);

    Window *w = mrb_calloc(mrb, 1, sizeof *w);
    w->x = (int)x;
    w->y = (int)y;
    w->width = (int)width;
    w->height = (int)height;
    w->padding = w->padding_bottom = 12;
    w->opacity = 255;
    w->back_opacity = 192;
    w->contents_opacity = 255;
    w->openness = 255;
    w->active = w->visible = w->arrows_visible = 1;
    w->base.z = 100;
    mrb_data_init(self, w, &window_type);

    mrb_value contents = new_bitmap(mrb, 1, 1);
    mrb_value cursor = rgss_rect_new(mrb, 0, 0, 0, 0);
    mrb_value tone = rgss_tone_new(mrb, 0, 0, 0, 0);
    mrb_iv_set(mrb, self, IV("@contents"), contents);
    mrb_iv_set(mrb, self, IV("@cursor_rect"), cursor);
    mrb_iv_set(mrb, self, IV("@tone"), tone);
    w->contents = DATA_PTR(contents);
    w->cursor_rect = DATA_PTR(cursor);
    w->tone = DATA_PTR(tone);

    drawable_link(&w->base, draw_window);
    w->base.bounds = window_bounds;
    w->base.mark = mark_window;
    return self;
}

static mrb_value window_dispose(mrb_state *mrb, mrb_value self) {
    Window *w = DATA_PTR(self);
    if (w && !w->disposed) {
        w->disposed = 1;
        drawable_unlink(&w->base);
        free_caches(w);
    }
    return mrb_nil_value();
}

static mrb_value window_disposed(mrb_state *mrb, mrb_value self) {
    Window *w = DATA_PTR(self);
    return mrb_bool_value(!w || w->disposed);
}

static mrb_value window_update(mrb_state *mrb, mrb_value self) {
    get_win(mrb, self)->anim++;
    return mrb_nil_value();
}

static mrb_value window_move(mrb_state *mrb, mrb_value self) {
    Window *w = get_win(mrb, self);
    mrb_int x, y, width, height;
    mrb_get_args(mrb, "iiii", &x, &y, &width, &height);
    w->x = (int)x;
    w->y = (int)y;
    w->width = (int)width;
    w->height = (int)height;
    return self;
}

static mrb_value window_is_open(mrb_state *mrb, mrb_value self) { return mrb_bool_value(get_win(mrb, self)->openness == 255); }
static mrb_value window_is_close(mrb_state *mrb, mrb_value self) { return mrb_bool_value(get_win(mrb, self)->openness == 0); }

// --- Object-valued attributes ----------------------------------------------------

static mrb_value window_get_windowskin(mrb_state *mrb, mrb_value self) { get_win(mrb, self); return mrb_iv_get(mrb, self, IV("@windowskin")); }
static mrb_value window_set_windowskin(mrb_state *mrb, mrb_value self) {
    Window *w = get_win(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    w->skin = rgss_get_bitmap(mrb, v, 1);
    mrb_iv_set(mrb, self, IV("@windowskin"), v);
    return v;
}

static mrb_value window_get_contents(mrb_state *mrb, mrb_value self) { get_win(mrb, self); return mrb_iv_get(mrb, self, IV("@contents")); }
static mrb_value window_set_contents(mrb_state *mrb, mrb_value self) {
    Window *w = get_win(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    w->contents = rgss_get_bitmap(mrb, v, 1);
    mrb_iv_set(mrb, self, IV("@contents"), v);
    return v;
}

static mrb_value window_get_viewport(mrb_state *mrb, mrb_value self) { get_win(mrb, self); return mrb_iv_get(mrb, self, IV("@viewport")); }
static mrb_value window_set_viewport(mrb_state *mrb, mrb_value self) {
    Window *w = get_win(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    w->base.viewport = rgss_get_viewport(mrb, v);
    mrb_iv_set(mrb, self, IV("@viewport"), v);
    return v;
}

static mrb_value window_get_cursor_rect(mrb_state *mrb, mrb_value self) { get_win(mrb, self); return mrb_iv_get(mrb, self, IV("@cursor_rect")); }
static mrb_value window_set_cursor_rect(mrb_state *mrb, mrb_value self) {
    Window *w = get_win(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    *w->cursor_rect = *rgss_get_rect(mrb, v);
    return v;
}

static mrb_value window_get_tone(mrb_state *mrb, mrb_value self) { get_win(mrb, self); return mrb_iv_get(mrb, self, IV("@tone")); }
static mrb_value window_set_tone(mrb_state *mrb, mrb_value self) {
    Window *w = get_win(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    *w->tone = *rgss_get_tone(mrb, v);
    return v;
}

// --- Plain attributes ---------------------------------------------------------------

#define INT_FIELD(name, field, lo, hi)                                         \
    static mrb_value window_get_##name(mrb_state *mrb, mrb_value self) {       \
        return mrb_fixnum_value(get_win(mrb, self)->field);                    \
    }                                                                          \
    static mrb_value window_set_##name(mrb_state *mrb, mrb_value self) {       \
        mrb_int v;                                                             \
        mrb_get_args(mrb, "i", &v);                                            \
        get_win(mrb, self)->field = clamp_int((int)v, lo, hi);                 \
        return mrb_fixnum_value(v);                                            \
    }
INT_FIELD(x, x, INT32_MIN, INT32_MAX)
INT_FIELD(y, y, INT32_MIN, INT32_MAX)
INT_FIELD(z, base.z, INT32_MIN, INT32_MAX)
INT_FIELD(width, width, INT32_MIN, INT32_MAX)
INT_FIELD(height, height, INT32_MIN, INT32_MAX)
INT_FIELD(ox, ox, INT32_MIN, INT32_MAX)
INT_FIELD(oy, oy, INT32_MIN, INT32_MAX)
INT_FIELD(padding_bottom, padding_bottom, INT32_MIN, INT32_MAX)
INT_FIELD(opacity, opacity, 0, 255)
INT_FIELD(back_opacity, back_opacity, 0, 255)
INT_FIELD(contents_opacity, contents_opacity, 0, 255)
INT_FIELD(openness, openness, 0, 255)

static mrb_value window_get_padding(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(get_win(mrb, self)->padding); }
// Setting padding also sets padding_bottom (RGSS3 behaviour).
static mrb_value window_set_padding(mrb_state *mrb, mrb_value self) {
    Window *w = get_win(mrb, self);
    mrb_int v;
    mrb_get_args(mrb, "i", &v);
    w->padding = w->padding_bottom = (int)v;
    return mrb_fixnum_value(v);
}

#define BOOL_FIELD(name)                                                       \
    static mrb_value window_get_##name(mrb_state *mrb, mrb_value self) {       \
        return mrb_bool_value(get_win(mrb, self)->name);                       \
    }                                                                          \
    static mrb_value window_set_##name(mrb_state *mrb, mrb_value self) {       \
        mrb_value v;                                                           \
        mrb_get_args(mrb, "o", &v);                                            \
        get_win(mrb, self)->name = mrb_test(v);                                \
        return v;                                                              \
    }
BOOL_FIELD(active) BOOL_FIELD(visible) BOOL_FIELD(arrows_visible) BOOL_FIELD(pause)

// --- Rendering --------------------------------------------------------------------

static void blit(Bitmap *b, int sx, int sy, int sw, int sh, float dx, float dy, float dw, float dh, int alpha) {
    if (dw <= 0 || dh <= 0 || alpha <= 0) return;
    PlatDraw d = { sx, sy, sw, sh, dx, dy, dw, dh, (unsigned char)clamp_int(alpha, 0, 255), PLAT_BLEND_NORMAL, 0 };
    rgss_bitmap_draw(b, &d);
}

// CPU compositing into a cache image: copies src rect (sx,sy,sw,sh) of the
// skin onto dst at (dx,dy) scaled to dw x dh, blended over what's there.
// `smooth` uses bilinear sampling (for the stretched background gradient).
static void cpu_blit(const uint32_t *src, int ss, int sx, int sy, int sw, int sh,
                     uint32_t *dst, int ds, int dst_w, int dst_h,
                     int dx, int dy, int dw, int dh, int opacity, int smooth) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    for (int j = 0; j < dh; j++) {
        int y = dy + j;
        if (y < 0 || y >= dst_h) continue;
        for (int i = 0; i < dw; i++) {
            int x = dx + i;
            if (x < 0 || x >= dst_w) continue;
            uint32_t p;
            if (smooth && (dw != sw || dh != sh)) {
                float fx = (i + 0.5f) * sw / dw - 0.5f, fy = (j + 0.5f) * sh / dh - 0.5f;
                int x0 = (int)fx, y0 = (int)fy;
                if (fx < 0) { fx = 0; x0 = 0; }
                if (fy < 0) { fy = 0; y0 = 0; }
                int x1 = x0 + 1 < sw ? x0 + 1 : x0, y1 = y0 + 1 < sh ? y0 + 1 : y0;
                float ax = fx - x0, ay = fy - y0;
                uint32_t a = src[(sy + y0) * ss + sx + x0], b = src[(sy + y0) * ss + sx + x1];
                uint32_t c = src[(sy + y1) * ss + sx + x0], d = src[(sy + y1) * ss + sx + x1];
#define LERP2(sh_) (int)(((((a >> sh_) & 0xFF) * (1 - ax) + ((b >> sh_) & 0xFF) * ax) * (1 - ay) + \
                          (((c >> sh_) & 0xFF) * (1 - ax) + ((d >> sh_) & 0xFF) * ax) * ay) + 0.5f)
                p = PX(LERP2(0), LERP2(8), LERP2(16), LERP2(24));
#undef LERP2
            } else {
                p = src[(sy + j * sh / dh) * ss + sx + i * sw / dw];
            }
            dst[y * ds + x] = blend_over(dst[y * ds + x], p, opacity);
        }
    }
}

// Nine-slice from the skin into a cache image (c px corners, stretched edges).
static void cpu_nine_slice(const uint32_t *src, int ss, int sx, int sy, int sw, int sh, int c,
                           uint32_t *dst, int ds, int w, int h, int draw_center) {
    if (w < 2 * c || h < 2 * c) {
        cpu_blit(src, ss, sx, sy, sw, sh, dst, ds, w, h, 0, 0, w, h, 255, 0);
        return;
    }
    int ms = sw - 2 * c, mh = sh - 2 * c, dm = w - 2 * c, dhm = h - 2 * c;
    cpu_blit(src, ss, sx, sy, c, c, dst, ds, w, h, 0, 0, c, c, 255, 0);
    cpu_blit(src, ss, sx + sw - c, sy, c, c, dst, ds, w, h, w - c, 0, c, c, 255, 0);
    cpu_blit(src, ss, sx, sy + sh - c, c, c, dst, ds, w, h, 0, h - c, c, c, 255, 0);
    cpu_blit(src, ss, sx + sw - c, sy + sh - c, c, c, dst, ds, w, h, w - c, h - c, c, c, 255, 0);
    cpu_blit(src, ss, sx + c, sy, ms, c, dst, ds, w, h, c, 0, dm, c, 255, 0);
    cpu_blit(src, ss, sx + c, sy + sh - c, ms, c, dst, ds, w, h, c, h - c, dm, c, 255, 0);
    cpu_blit(src, ss, sx, sy + c, c, mh, dst, ds, w, h, 0, c, c, dhm, 255, 0);
    cpu_blit(src, ss, sx + sw - c, sy + c, c, mh, dst, ds, w, h, w - c, c, c, dhm, 255, 0);
    if (draw_center) cpu_blit(src, ss, sx + c, sy + c, ms, mh, dst, ds, w, h, c, c, dm, dhm, 255, 0);
}

// (Re)builds the background+frame image if the size, skin or back_opacity changed.
static PlatTexture *background_image(Window *w, Bitmap *skin) {
    if (w->bg_cache && w->bg_skin == skin && w->bg_w == w->width && w->bg_h == w->height &&
        w->bg_back_opacity == w->back_opacity && !plat_tex_is_dirty_since(skin->tex, w->bg_cache))
        return w->bg_cache;
    if (w->bg_cache) plat_tex_destroy(w->bg_cache);
    rgss_perf.window_rebuilds++;
    w->bg_cache = plat_tex_create(w->width, w->height);
    if (!w->bg_cache) return NULL;
    w->bg_skin = skin;
    w->bg_w = w->width;
    w->bg_h = w->height;
    w->bg_back_opacity = w->back_opacity;
    int ss, ds;
    const uint32_t *src = plat_tex_pixels(skin->tex, &ss);
    uint32_t *dst = plat_tex_pixels(w->bg_cache, &ds);
    int bw = w->width - 4, bh = w->height - 4;
    if (bw > 0 && bh > 0 && w->back_opacity > 0) {
        // Background inset 2px under the frame: stretched base + tiled pattern.
        cpu_blit(src, ss, 0, 0, 64, 64, dst + 2 * ds + 2, ds, bw, bh, 0, 0, bw, bh, w->back_opacity, 1);
        for (int ty = 0; ty < bh; ty += 64)
            for (int tx = 0; tx < bw; tx += 64)
                cpu_blit(src, ss, 0, 64, 64, 64, dst + 2 * ds + 2, ds, bw, bh, tx, ty, 64, 64, w->back_opacity, 0);
    }
    cpu_nine_slice(src, ss, 64, 0, 64, 64, 16, dst, ds, w->width, w->height, 0);
    plat_tex_dirty(w->bg_cache);
    return w->bg_cache;
}

static PlatTexture *cursor_image(Window *w, Bitmap *skin, int cw, int ch) {
    if (w->cur_cache && w->cur_skin == skin && w->cur_w == cw && w->cur_h == ch &&
        !plat_tex_is_dirty_since(skin->tex, w->cur_cache))
        return w->cur_cache;
    if (w->cur_cache) plat_tex_destroy(w->cur_cache);
    rgss_perf.window_rebuilds++;
    w->cur_cache = plat_tex_create(cw, ch);
    if (!w->cur_cache) return NULL;
    w->cur_skin = skin;
    w->cur_w = cw;
    w->cur_h = ch;
    int ss, ds;
    const uint32_t *src = plat_tex_pixels(skin->tex, &ss);
    uint32_t *dst = plat_tex_pixels(w->cur_cache, &ds);
    cpu_nine_slice(src, ss, 64, 64, 32, 32, 8, dst, ds, cw, ch, 1);
    plat_tex_dirty(w->cur_cache);
    return w->cur_cache;
}

static void draw_image(PlatTexture *t, int w, int h, float dx, float dy, float dw, float dh, int alpha) {
    if (!t || alpha <= 0 || dw <= 0 || dh <= 0) return;
    PlatDraw d = { 0, 0, w, h, dx, dy, dw, dh, (unsigned char)clamp_int(alpha, 0, 255), PLAT_BLEND_NORMAL, 0 };
    plat_draw_tex(t, &d);
}

static void draw_window(mrb_state *mrb, Drawable *d, int off_x, int off_y) {
    Window *w = (Window *)d;
#ifdef PSP
    static char stage[128];
    snprintf(stage, sizeof stage, "drawing window %dx%d at %d,%d open %d cursor %dx%d contents %dx%d",
             w->width, w->height, w->x, w->y, w->openness, w->cursor_rect->width, w->cursor_rect->height,
             w->contents ? w->contents->width : -1, w->contents ? w->contents->height : -1);
    plat_stage = stage;
#endif
    if (!w->visible || w->openness == 0 || w->width <= 0 || w->height <= 0) return;
    // (a skin drawn by a script may be sparse: the CPU code needs all of it)
    Bitmap *skin = w->skin && !w->skin->disposed && rgss_bitmap_full(w->skin) ? w->skin : NULL;

    // While opening/closing the window grows from its vertical centre.
    int wx = off_x + w->x;
    int wh = w->height * w->openness / 255;
    int wy = off_y + w->y + (w->height - wh) / 2;

    if (skin && wh > 0)
        draw_image(background_image(w, skin), w->width, w->height, wx, wy, w->width, wh, w->opacity);
    if (w->openness < 255) return; // contents only show when fully open

    int cx = wx + w->padding, cy = wy + w->padding;
    int cw = w->width - 2 * w->padding, ch = w->height - w->padding - w->padding_bottom;
    if (cw <= 0 || ch <= 0) return;

    rgss_clip_push(cx, cy, cw, ch);
    // Cursor (under the contents), blinking while the window is active.
    RRect *cr = w->cursor_rect;
    if (skin && cr->width > 0 && cr->height > 0) {
        int alpha = 255;
        if (w->active) {
            int t = w->anim % 40;
            alpha = 255 - (t < 20 ? t : 40 - t) * 6;
        }
        alpha = alpha * w->contents_opacity / 255;
        draw_image(cursor_image(w, skin, cr->width, cr->height), cr->width, cr->height,
                   cx + cr->x - w->ox, cy + cr->y - w->oy, cr->width, cr->height, alpha);
    }
    Bitmap *c = w->contents;
    if (c && c->tex)
        blit(c, 0, 0, c->width, c->height, cx - w->ox, cy - w->oy, c->width, c->height, w->contents_opacity);
    rgss_clip_pop();

    if (!skin) return;
    // Scroll arrows when contents extend past the visible area.
    if (w->arrows_visible && c && !c->disposed) {
        int mx = wx + w->width / 2, my = wy + w->height / 2;
        if (w->oy > 0) blit(skin, 88, 16, 16, 8, mx - 8, wy + 4, 16, 8, 255);
        if (w->oy + ch < c->height) blit(skin, 88, 40, 16, 8, mx - 8, wy + w->height - 12, 16, 8, 255);
        if (w->ox > 0) blit(skin, 80, 24, 8, 16, wx + 4, my - 8, 8, 16, 255);
        if (w->ox + cw < c->width) blit(skin, 104, 24, 8, 16, wx + w->width - 12, my - 8, 8, 16, 255);
    }
    // Pause sign: 4 animation frames in a 2x2 grid, shown at the bottom centre.
    if (w->pause) {
        int f = (w->anim / 8) % 4;
        blit(skin, 96 + (f % 2) * 16, 64 + (f / 2) * 16, 16, 16,
             wx + w->width / 2 - 8, wy + w->height - 16, 16, 16, 255);
    }
}

// __message_layer = true: part of the message box group (see drawable.c).
static mrb_value window_set_message_layer(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    get_win(mrb, self)->base.layer = mrb_test(v) ? LAYER_MESSAGE : LAYER_UI;
    return v;
}

// --- Setup ------------------------------------------------------------------------

void rgss_init_window(mrb_state *mrb) {
    struct RClass *c = mrb_define_class(mrb, "Window", mrb->object_class);
    MRB_SET_INSTANCE_TT(c, MRB_TT_DATA);
    mrb_define_method(mrb, c, "initialize", window_init, MRB_ARGS_OPT(4));
    mrb_define_method(mrb, c, "dispose", window_dispose, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "disposed?", window_disposed, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "update", window_update, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "move", window_move, MRB_ARGS_REQ(4));
    mrb_define_method(mrb, c, "open?", window_is_open, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "close?", window_is_close, MRB_ARGS_NONE());
#define ACC(name)                                                              \
    mrb_define_method(mrb, c, #name, window_get_##name, MRB_ARGS_NONE());      \
    mrb_define_method(mrb, c, #name "=", window_set_##name, MRB_ARGS_REQ(1));
    ACC(windowskin) ACC(contents) ACC(viewport) ACC(cursor_rect) ACC(tone)
    ACC(x) ACC(y) ACC(z) ACC(width) ACC(height) ACC(ox) ACC(oy)
    ACC(padding) ACC(padding_bottom)
    ACC(opacity) ACC(back_opacity) ACC(contents_opacity) ACC(openness)
    ACC(active) ACC(visible) ACC(arrows_visible) ACC(pause)
    mrb_define_method(mrb, c, "__message_layer=", window_set_message_layer, MRB_ARGS_REQ(1));
}
