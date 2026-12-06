// Shared declarations for the RGSS3 classes (Rect, Color, Tone, Bitmap,
// Sprite, Graphics, Input), implemented in C on top of platform.h.
#ifndef RGSS_H
#define RGSS_H

#include <mruby.h>
#include <mruby/data.h>
#include <stdint.h>

#include "../platform.h"

// --- Value types ---------------------------------------------------------

typedef struct { int x, y, width, height; } RRect;
typedef struct { double red, green, blue, alpha; } RColor;   // each 0..255
typedef struct { double red, green, blue, gray; } RTone;     // -255..255, gray 0..255

extern const struct mrb_data_type rgss_rect_type, rgss_color_type, rgss_tone_type;

// Create a new Ruby object of that class with the given values.
mrb_value rgss_rect_new(mrb_state *mrb, int x, int y, int w, int h);
mrb_value rgss_color_new(mrb_state *mrb, double r, double g, double b, double a);
mrb_value rgss_tone_new(mrb_state *mrb, double r, double g, double b, double gray);

// Unwrap; raise TypeError if `v` is the wrong class.
RRect *rgss_get_rect(mrb_state *mrb, mrb_value v);
RColor *rgss_get_color(mrb_state *mrb, mrb_value v);
RTone *rgss_get_tone(mrb_state *mrb, mrb_value v);

// --- Table ---------------------------------------------------------------

typedef struct {
    int dim, xsize, ysize, zsize;
    int16_t *data;
    unsigned version; // bumped on every change (the tilemap caches what it built)
} RTable;

// Unwraps a Table (raises if `v` is something else; nil allowed if allow_nil).
RTable *rgss_get_table(mrb_state *mrb, mrb_value v, int allow_nil);

static inline int rtable_get(const RTable *t, int x, int y, int z) {
    if (x < 0 || y < 0 || z < 0 || x >= t->xsize || y >= t->ysize || z >= t->zsize) return 0;
    return t->data[((long)z * t->ysize + y) * t->xsize + x];
}

// --- Bitmap --------------------------------------------------------------

// Pixels live in `tex`, which covers the area (rx, ry, tw, th) of the
// bitmap; everything outside it is transparent. Loaded images cover all of
// it. Big blank bitmaps start with no texture at all and grow it to cover
// what gets drawn ("sparse"): some scripts make several full-screen bitmaps
// just to draw a small gauge on each, which wouldn't fit in a PSP's memory.
typedef struct {
    PlatTexture *tex; // NULL: nothing drawn yet (or disposed)
    int width, height;
    int rx, ry, tw, th;   // the area tex covers
    int disposed;
    unsigned use_mark;    // == the current mark: shown by something (memory.c)
    unsigned used_frame;  // frame (rgss_frames_total) it was created or last drawn from
    char *file;           // loaded from this file (malloc'd), or NULL
    int modified;         // drawn on since it was loaded
} Bitmap;

// Pixels to write the (already clipped) area x, y, w, h: grows the texture
// to cover it first. Indexed in bitmap coordinates: p[y * stride + x].
// NULL if out of memory.
extern mrb_state *rgss_mrb;
uint32_t *rgss_bitmap_write(Bitmap *b, int x, int y, int w, int h, int *stride);
// Makes the texture cover the whole bitmap (for code that needs all of it).
// 0 if out of memory.
int rgss_bitmap_full(Bitmap *b);
void rgss_bitmap_dirty(Bitmap *b);
// Drops the decoded images kept after dispose (see bitmap.c); memory.c.
void rgss_bitmap_recent_clear(void);
// Draws part of a bitmap: d's source rect is in bitmap coordinates; only
// the part the texture covers is drawn (the rest is transparent anyway).
void rgss_bitmap_draw(Bitmap *b, const PlatDraw *d);

extern const struct mrb_data_type rgss_bitmap_type;

// Returns NULL if `v` is nil. Raises RGSSError if disposed.
Bitmap *rgss_get_bitmap(mrb_state *mrb, mrb_value v, int allow_nil);

// --- Drawables -----------------------------------------------------------
// Everything that appears on screen (Sprite, Window, Viewport, ...) embeds a
// Drawable as its first member. Graphics.update draws all linked drawables
// sorted by z (ties: creation order). A Viewport draws its own children,
// clipped to its rect.

typedef struct Viewport Viewport;
typedef struct Drawable Drawable;

struct Drawable {
    Drawable *prev, *next; // all live drawables
    unsigned id;           // creation order
    int z;
    Viewport *viewport;    // NULL = directly on screen
    // Screen layout (see drawable.c): LAYER_MAP = the map viewport (shown at
    // full size around the player); LAYER_PLANE = a plane, which follows the
    // map when there is one (fog, parallax); LAYER_MESSAGE = message box and
    // its name/choice windows (full device width); LAYER_FIELD = battlefield
    // and menu backgrounds (cover the screen); LAYER_PICTURE = the pictures
    // viewport (zoomed to the device width while a CG covers the screen,
    // scrolled with the analog stick); 0 = everything else (shrunk).
    unsigned char layer;
    // Draws the object shifted by (off_x, off_y) (the viewport's position).
    void (*draw)(mrb_state *mrb, Drawable *self, int off_x, int off_y);
    unsigned char kind;    // which draw function (diagnostics)
    // Calls rgss_mark_bitmap for every bitmap it shows (memory.c); optional.
    void (*mark)(mrb_state *mrb, Drawable *self);
    // Its rectangle on the game screen (windows, sprites), for showing small
    // ones bigger (see popup mode in drawable.c); 0 if not shown. Optional.
    int (*bounds)(Drawable *self, RRect *out);
};

// Call once when the object is created / disposed (or freed).
void drawable_link_named(Drawable *d, void (*draw)(mrb_state *, Drawable *, int, int), const char *name);
#define drawable_link(d, draw) drawable_link_named(d, draw, #draw)
// Draw time per kind of object, measured on every 10th frame (diagnostics, [draw] log lines)
extern int rgss_drawprof_on;
void rgss_drawprof_report(void);
void drawable_unlink(Drawable *d);

enum { LAYER_UI = 0, LAYER_MAP = 1, LAYER_PLANE = 2, LAYER_MESSAGE = 3, LAYER_FIELD = 4, LAYER_PICTURE = 5 };

// CG view: called once per Input.update with the stick (-127..127) to scroll
// a zoomed CG up and down.
void rgss_cg_scroll(int stick_y);

// LAYER_FIELD (battlefield, menu backgrounds): the game screen scaled to
// cover the whole device screen, centred, top and bottom cut off. Gives that
// mapping: device = game * scale + (ox, oy).
void rgss_field_mapping(float *scale, float *ox, float *oy);

// Where the message box is (0 top, 1 middle, 2 bottom): message-layer windows
// are shown bigger, filling the device width, anchored there.
void rgss_set_message_position(int pos);
// Popup mode (on the map and in battle): small windows and sprites drawn
// directly on screen are shown bigger, centred where they'd be.
void rgss_set_popup_mode(int on);

// Direct access to a Sprite's fields for speedups.c (same clamping as the
// setters); 0 if v isn't a Sprite.
enum { RGSS_SPR_X, RGSS_SPR_Y, RGSS_SPR_Z, RGSS_SPR_OPACITY, RGSS_SPR_BLEND, RGSS_SPR_BUSH, RGSS_SPR_VISIBLE };
int rgss_sprite_set(mrb_state *mrb, mrb_value v, int field, mrb_int value);
int rgss_sprite_get(mrb_state *mrb, mrb_value v, int field, mrb_int *out);
RRect *rgss_sprite_src_rect(mrb_state *mrb, mrb_value v);

// Focus point (usually the player) in game screen coordinates; the full-size
// map view is centred on it as far as the map allows.
void rgss_set_camera(int x, int y);
void rgss_camera_rect(int *x, int *y, int *w, int *h);
// The sprite isn't zoomed, rotated or waved (its picture is its src_rect at x, y).
int rgss_sprite_untransformed(mrb_state *mrb, mrb_value sprite);
// Drawing transform for full-screen effects (brightness, frozen image): the
// whole device screen, unscaled.
void rgss_device_transform(void);
// The part of the game screen that's on the device screen under the current
// transform (game coordinates; may extend past the game screen's edges).
void rgss_visible_area(RRect *out);

// --- Memory (memory.c) -----------------------------------------------------
// Cached images that nothing is showing can be freed when memory is tight.

void rgss_mark_bitmap(Bitmap *b);
// Marks every bitmap shown by a live drawable.
void rgss_mark_all(mrb_state *mrb);
// Calls each drawable's mark function (drawable.c).
void rgss_drawables_mark(mrb_state *mrb);
// Frees unused cached images if memory use is over budget (or `force`).
// Returns how many were freed.
int rgss_free_memory(mrb_state *mrb, int force);
int rgss_frame_count(void);
unsigned rgss_frames_total(void); // frames since start (scripts can't reset it)

// Draws everything; called by Graphics.update.
void rgss_render_all(mrb_state *mrb);
// Draws the drawables inside `vp` (NULL = top level), shifted by the offset.
void rgss_render_group(mrb_state *mrb, Viewport *vp, int off_x, int off_y);

// Nested clipping: push intersects with the current clip rect, pop restores it.
void rgss_clip_push(int x, int y, int w, int h);
void rgss_clip_pop(void);

// Unwraps a Viewport argument (nil allowed). Raises if it's something else.
Viewport *rgss_get_viewport(mrb_state *mrb, mrb_value v);
// The area a drawable covers: its viewport's rect, or the whole screen.
void rgss_viewport_area(Viewport *vp, RRect *out);

// --- Misc ----------------------------------------------------------------

// Pixel helpers for the R,G,B,A byte layout used by PlatTexture.
#define PX_R(p) ((p) & 0xFF)
#define PX_G(p) (((p) >> 8) & 0xFF)
#define PX_B(p) (((p) >> 16) & 0xFF)
#define PX_A(p) ((p) >> 24)
#define PX(r, g, b, a) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))

// Draws src over dst ("source over" compositing), with src alpha scaled by
// opacity (0-255). Both colours are straight alpha.
static inline uint32_t blend_over(uint32_t dst, uint32_t src, int opacity) {
    int sa = PX_A(src) * opacity / 255;
    if (sa == 0) return dst;
    if (sa == 255) return src;
    int da = PX_A(dst);
    int oa = sa + da * (255 - sa) / 255;
    if (oa == 0) return 0;
    int dw = da * (255 - sa) / 255; // destination's remaining weight
    return PX((PX_R(src) * sa + PX_R(dst) * dw) / oa,
              (PX_G(src) * sa + PX_G(dst) * dw) / oa,
              (PX_B(src) * sa + PX_B(dst) * dw) / oa,
              oa);
}

static inline int clamp_int(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline double clamp_dbl(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

// Finds a file like Windows does, ignoring letter case ("Iconset" finds
// IconSet.png's base name). Returns `path` itself if it exists as written,
// else the real path written into buf, else NULL.
const char *rgss_find_path(const char *path, char *buf, size_t bufsize);

// Performance counters, reset every report (see graphics.c).
typedef struct {
    unsigned draws;          // texture draw calls
    unsigned glyph_renders;  // glyphs rendered by FreeType (cache misses)
    unsigned glyph_hits;     // glyphs served from the cache
    unsigned window_rebuilds;// window background/cursor images rebuilt
} RgssPerf;
extern RgssPerf rgss_perf;

// Records what's being drawn (shown by the PSP watchdog if drawing hangs).
#ifdef PSP
extern volatile const char *plat_stage;
#define rgss_stage(what) (plat_stage = "drawing " what)
#else
#define rgss_stage(what) ((void)0)
#endif

// Raise RGSSError("disposed <what>").
void rgss_raise_disposed(mrb_state *mrb, const char *what);

// Raised by Graphics.update when the user quits; not a StandardError, so
// game scripts' `rescue => e` can't swallow it.
extern struct RClass *rgss_quit_class;

// Per-module setup, called from rgss_init().
void rgss_init_types(mrb_state *mrb);
void rgss_init_table(mrb_state *mrb);
void rgss_init_marshal(mrb_state *mrb);
void rgss_init_fs(mrb_state *mrb);
void rgss_init_script(mrb_state *mrb);
void rgss_init_speedups(mrb_state *mrb);
void rgss_init_audio(mrb_state *mrb);
void rgss_audio_update(void); // once a frame
void rgss_init_memory(mrb_state *mrb);
void rgss_init_bitmap(mrb_state *mrb);
void rgss_init_sprite(mrb_state *mrb);
void rgss_init_viewport(mrb_state *mrb);
void rgss_init_window(mrb_state *mrb);
void rgss_init_plane(mrb_state *mrb);
void rgss_init_tilemap(mrb_state *mrb);
void rgss_init_text(mrb_state *mrb);
void rgss_init_graphics(mrb_state *mrb);
void rgss_init_input(mrb_state *mrb);

void rgss_init(mrb_state *mrb);

#endif
