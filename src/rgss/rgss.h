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

// --- Bitmap --------------------------------------------------------------

typedef struct {
    PlatTexture *tex; // NULL once disposed
    int width, height;
} Bitmap;

extern const struct mrb_data_type rgss_bitmap_type;

// Returns NULL if `v` is nil. Raises RGSSError if disposed.
Bitmap *rgss_get_bitmap(mrb_state *mrb, mrb_value v, int allow_nil);

// --- Misc ----------------------------------------------------------------

// Pixel helpers for the R,G,B,A byte layout used by PlatTexture.
#define PX_R(p) ((p) & 0xFF)
#define PX_G(p) (((p) >> 8) & 0xFF)
#define PX_B(p) (((p) >> 16) & 0xFF)
#define PX_A(p) ((p) >> 24)
#define PX(r, g, b, a) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))

static inline int clamp_int(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline double clamp_dbl(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

// Raise RGSSError("disposed <what>").
void rgss_raise_disposed(mrb_state *mrb, const char *what);

// Raised by Graphics.update when the user quits; not a StandardError, so
// game scripts' `rescue => e` can't swallow it.
extern struct RClass *rgss_quit_class;

// Draws all visible sprites; called by Graphics.update.
void rgss_sprites_render(mrb_state *mrb);

// Per-module setup, called from rgss_init().
void rgss_init_types(mrb_state *mrb);
void rgss_init_bitmap(mrb_state *mrb);
void rgss_init_sprite(mrb_state *mrb);
void rgss_init_graphics(mrb_state *mrb);
void rgss_init_input(mrb_state *mrb);

void rgss_init(mrb_state *mrb);

#endif
