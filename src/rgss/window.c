// Window: RGSS3's skinned window. Drawn from a 128x128 windowskin:
//   (0,0)   64x64  background, stretched        (64,0)  64x64 frame (16px corners)
//   (0,64)  64x64  background pattern, tiled    (64,64) 32x32 cursor (8px corners)
//   (80,16) 32x32  scroll arrows                (96,64) 32x32 pause sign, 4 frames
//   (64,96) 64x32  text colour swatches (read by scripts with get_pixel)
// The contents bitmap is drawn inside the padding, scrolled by ox/oy.
//
// Not implemented yet: tone (background tint).
#include "rgss.h"

#include <mruby/class.h>
#include <mruby/variable.h>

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
} Window;

static void draw_window(mrb_state *mrb, Drawable *d, int off_x, int off_y);

static void window_free(mrb_state *mrb, void *p) {
    Window *w = p;
    if (!w->disposed) drawable_unlink(&w->base);
    mrb_free(mrb, w);
}

static const struct mrb_data_type window_type = { "Window", window_free };

#define IV(name) mrb_intern_lit(mrb, name)

static Window *get_win(mrb_state *mrb, mrb_value self) {
    Window *w = mrb_data_get_ptr(mrb, self, &window_type);
    if (!w) mrb_raise(mrb, E_TYPE_ERROR, "uninitialized Window");
    if (w->disposed) rgss_raise_disposed(mrb, "window");
    return w;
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
    return self;
}

static mrb_value window_dispose(mrb_state *mrb, mrb_value self) {
    Window *w = DATA_PTR(self);
    if (w && !w->disposed) {
        w->disposed = 1;
        drawable_unlink(&w->base);
        w->skin = w->contents = NULL;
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
    plat_draw_tex(b->tex, &d);
}

// Draws a source rect with fixed-size corners (c px) and stretched edges/centre.
static void nine_slice(Bitmap *b, int sx, int sy, int sw, int sh, int c,
                       int dx, int dy, int dw, int dh, int alpha, int draw_center) {
    if (dw < 2 * c || dh < 2 * c) { // too small for corners: just stretch
        blit(b, sx, sy, sw, sh, dx, dy, dw, dh, alpha);
        return;
    }
    int ms = sw - 2 * c, mh = sh - 2 * c; // middle size in source
    int dm = dw - 2 * c, dhm = dh - 2 * c; // middle size on screen
    blit(b, sx, sy, c, c, dx, dy, c, c, alpha);
    blit(b, sx + sw - c, sy, c, c, dx + dw - c, dy, c, c, alpha);
    blit(b, sx, sy + sh - c, c, c, dx, dy + dh - c, c, c, alpha);
    blit(b, sx + sw - c, sy + sh - c, c, c, dx + dw - c, dy + dh - c, c, c, alpha);
    blit(b, sx + c, sy, ms, c, dx + c, dy, dm, c, alpha);
    blit(b, sx + c, sy + sh - c, ms, c, dx + c, dy + dh - c, dm, c, alpha);
    blit(b, sx, sy + c, c, mh, dx, dy + c, c, dhm, alpha);
    blit(b, sx + sw - c, sy + c, c, mh, dx + dw - c, dy + c, c, dhm, alpha);
    if (draw_center) blit(b, sx + c, sy + c, ms, mh, dx + c, dy + c, dm, dhm, alpha);
}

static void draw_window(mrb_state *mrb, Drawable *d, int off_x, int off_y) {
    Window *w = (Window *)d;
    if (!w->visible || w->openness == 0 || w->width <= 0 || w->height <= 0) return;
    Bitmap *skin = w->skin && w->skin->tex ? w->skin : NULL;

    // While opening/closing the window grows from its vertical centre.
    int wx = off_x + w->x;
    int wh = w->height * w->openness / 255;
    int wy = off_y + w->y + (w->height - wh) / 2;

    if (skin && wh > 0) {
        // Background: stretched base + tiled pattern, inset 2px under the frame.
        int bx = wx + 2, by = wy + 2, bw = w->width - 4, bh = wh - 4;
        int back = w->opacity * w->back_opacity / 255;
        if (bw > 0 && bh > 0 && back > 0) {
            blit(skin, 0, 0, 64, 64, bx, by, bw, bh, back);
            rgss_clip_push(bx, by, bw, bh);
            for (int ty = 0; ty < bh; ty += 64)
                for (int tx = 0; tx < bw; tx += 64)
                    blit(skin, 0, 64, 64, 64, bx + tx, by + ty, 64, 64, back);
            rgss_clip_pop();
        }
        nine_slice(skin, 64, 0, 64, 64, 16, wx, wy, w->width, wh, w->opacity, 0);
    }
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
        nine_slice(skin, 64, 64, 32, 32, 8, cx + cr->x - w->ox, cy + cr->y - w->oy,
                   cr->width, cr->height, alpha, 1);
    }
    Bitmap *c = w->contents;
    if (c && c->tex)
        blit(c, 0, 0, c->width, c->height, cx - w->ox, cy - w->oy, c->width, c->height, w->contents_opacity);
    rgss_clip_pop();

    if (!skin) return;
    // Scroll arrows when contents extend past the visible area.
    if (w->arrows_visible && c && c->tex) {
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
}
