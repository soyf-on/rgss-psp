// Bitmap: an image in RAM that scripts can draw into and sprites can show.
// Pixel work happens on the CPU; the platform layer uploads/draws it.
#include "rgss.h"

#include <mruby/class.h>
#include <mruby/string.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#include "../../vendor/stb/stb_image.h"

static void bitmap_free(mrb_state *mrb, void *p) {
    Bitmap *b = p;
    if (b->tex) plat_tex_destroy(b->tex);
    mrb_free(mrb, b);
}

const struct mrb_data_type rgss_bitmap_type = { "Bitmap", bitmap_free };

Bitmap *rgss_get_bitmap(mrb_state *mrb, mrb_value v, int allow_nil) {
    if (allow_nil && mrb_nil_p(v)) return NULL;
    Bitmap *b = mrb_data_get_ptr(mrb, v, &rgss_bitmap_type);
    if (!b) mrb_raise(mrb, E_TYPE_ERROR, "expected Bitmap");
    if (!b->tex) rgss_raise_disposed(mrb, "bitmap");
    return b;
}

static Bitmap *self_bitmap(mrb_state *mrb, mrb_value self) {
    return rgss_get_bitmap(mrb, self, 0);
}

static uint32_t *pixels(Bitmap *b, int *stride) { return plat_tex_pixels(b->tex, stride); }

static uint32_t color_to_px(const RColor *c) {
    return PX((int)c->red, (int)c->green, (int)c->blue, (int)c->alpha);
}

// Clips (x, y, w, h) to the bitmap; returns 0 if nothing is left.
static int clip_to(Bitmap *b, int *x, int *y, int *w, int *h) {
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > b->width) *w = b->width - *x;
    if (*y + *h > b->height) *h = b->height - *y;
    return *w > 0 && *h > 0;
}

// --- Loading ---------------------------------------------------------------

static unsigned char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = n > 0 ? malloc((size_t)n) : NULL;
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *len = (size_t)n;
    return buf;
}

// RGSS lets scripts omit the extension ("Graphics/System/Window").
static unsigned char *read_image_file(const char *path, size_t *len) {
    static const char *exts[] = { "", ".png", ".jpg", ".bmp" };
    char buf[512];
    for (unsigned i = 0; i < sizeof exts / sizeof exts[0]; i++) {
        snprintf(buf, sizeof buf, "%s%s", path, exts[i]);
        char real[512];
        const char *found = rgss_find_path(buf, real, sizeof real); // ignores case, like Windows
        unsigned char *data = found ? read_file(found, len) : NULL;
        if (data) return data;
    }
    return NULL;
}

static void load_image(mrb_state *mrb, Bitmap *b, const char *path) {
    size_t len;
    unsigned char *file = read_image_file(path, &len);
    if (!file) {
        struct RClass *enoent = mrb_class_get_under(mrb, mrb_module_get(mrb, "Errno"), "ENOENT");
        mrb_raisef(mrb, enoent, "No such file or directory - %s", path);
    }

    int w, h, comp;
    unsigned char *img = stbi_load_from_memory(file, (int)len, &w, &h, &comp, 4);
    free(file);
    if (!img) mrb_raisef(mrb, E_RUNTIME_ERROR, "failed to load image %s: %s", path, stbi_failure_reason());

    b->tex = plat_tex_create(w, h);
    if (!b->tex) {
        stbi_image_free(img);
        mrb_raisef(mrb, E_RUNTIME_ERROR, "out of memory loading %s (%dx%d)", path, w, h);
    }
    b->width = w;
    b->height = h;
    int stride;
    uint32_t *px = pixels(b, &stride);
    for (int y = 0; y < h; y++)
        memcpy(px + y * stride, img + (size_t)y * w * 4, (size_t)w * 4);
    stbi_image_free(img);
}

// Bitmap.new(filename) / Bitmap.new(width, height)
static mrb_value bitmap_init(mrb_state *mrb, mrb_value self) {
    Bitmap *b = mrb_malloc(mrb, sizeof *b);
    b->tex = NULL;
    b->width = b->height = 0;
    mrb_data_init(self, b, &rgss_bitmap_type);

    if (mrb_get_argc(mrb) == 1) {
        char *path;
        mrb_get_args(mrb, "z", &path);
        load_image(mrb, b, path);
    } else {
        mrb_int w, h;
        mrb_get_args(mrb, "ii", &w, &h);
        if (w <= 0 || h <= 0) mrb_raisef(mrb, E_ARGUMENT_ERROR, "invalid bitmap size %dx%d", (int)w, (int)h);
        b->tex = plat_tex_create((int)w, (int)h);
        if (!b->tex) mrb_raisef(mrb, E_RUNTIME_ERROR, "out of memory creating %dx%d bitmap", (int)w, (int)h);
        b->width = (int)w;
        b->height = (int)h;
    }
    return self;
}

// --- Simple queries --------------------------------------------------------

static mrb_value bitmap_dispose(mrb_state *mrb, mrb_value self) {
    Bitmap *b = DATA_PTR(self);
    if (b && b->tex) {
        plat_tex_destroy(b->tex);
        b->tex = NULL;
    }
    return mrb_nil_value();
}

static mrb_value bitmap_disposed(mrb_state *mrb, mrb_value self) {
    Bitmap *b = DATA_PTR(self);
    return mrb_bool_value(!b || !b->tex);
}

static mrb_value bitmap_width(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(self_bitmap(mrb, self)->width); }
static mrb_value bitmap_height(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(self_bitmap(mrb, self)->height); }

static mrb_value bitmap_rect(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    return rgss_rect_new(mrb, 0, 0, b->width, b->height);
}

// --- Filling ---------------------------------------------------------------

static void fill(Bitmap *b, int x, int y, int w, int h, uint32_t p) {
    if (!clip_to(b, &x, &y, &w, &h)) return;
    int stride;
    uint32_t *px = pixels(b, &stride);
    for (int j = y; j < y + h; j++) {
        uint32_t *row = px + j * stride + x;
        for (int i = 0; i < w; i++) row[i] = p;
    }
    plat_tex_dirty(b->tex);
}

// Reads a leading rect argument given either as (x, y, w, h, ...) or (rect, ...).
// Returns how many arguments it consumed (4 or 1).
static int get_rect_args(mrb_state *mrb, const mrb_value *argv, mrb_int argc, int need_after, RRect *out) {
    if (argc >= 1 + need_after && mrb_data_check_get_ptr(mrb, argv[0], &rgss_rect_type)) {
        *out = *(RRect *)DATA_PTR(argv[0]);
        return 1;
    }
    if (argc < 4 + need_after) mrb_raise(mrb, E_ARGUMENT_ERROR, "wrong number of arguments");
    out->x = (int)mrb_as_int(mrb, argv[0]);
    out->y = (int)mrb_as_int(mrb, argv[1]);
    out->width = (int)mrb_as_int(mrb, argv[2]);
    out->height = (int)mrb_as_int(mrb, argv[3]);
    return 4;
}

// fill_rect(x, y, w, h, color) / fill_rect(rect, color)
static mrb_value bitmap_fill_rect(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    const mrb_value *argv;
    mrb_int argc;
    mrb_get_args(mrb, "*", &argv, &argc);
    RRect r;
    int n = get_rect_args(mrb, argv, argc, 1, &r);
    fill(b, r.x, r.y, r.width, r.height, color_to_px(rgss_get_color(mrb, argv[n])));
    return self;
}

// clear_rect(x, y, w, h) / clear_rect(rect)
static mrb_value bitmap_clear_rect(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    const mrb_value *argv;
    mrb_int argc;
    mrb_get_args(mrb, "*", &argv, &argc);
    RRect r;
    get_rect_args(mrb, argv, argc, 0, &r);
    fill(b, r.x, r.y, r.width, r.height, 0);
    return self;
}

static mrb_value bitmap_clear(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    fill(b, 0, 0, b->width, b->height, 0);
    return self;
}

// gradient_fill_rect(x, y, w, h, c1, c2[, vertical]) / (rect, c1, c2[, vertical])
static mrb_value bitmap_gradient_fill_rect(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    const mrb_value *argv;
    mrb_int argc;
    mrb_get_args(mrb, "*", &argv, &argc);
    RRect r;
    int n = get_rect_args(mrb, argv, argc, 2, &r);
    RColor c1 = *rgss_get_color(mrb, argv[n]), c2 = *rgss_get_color(mrb, argv[n + 1]);
    int vertical = argc > n + 2 && mrb_test(argv[n + 2]);

    int x0 = r.x, y0 = r.y, w = r.width, h = r.height;
    int x = x0, y = y0;
    if (!clip_to(b, &x, &y, &w, &h)) return self;
    int span = vertical ? r.height : r.width;
    int stride;
    uint32_t *px = pixels(b, &stride);
    for (int j = y; j < y + h; j++) {
        for (int i = x; i < x + w; i++) {
            int pos = vertical ? j - y0 : i - x0;
            double t = span > 1 ? (double)pos / (span - 1) : 0;
            px[j * stride + i] = PX((int)(c1.red + (c2.red - c1.red) * t),
                                    (int)(c1.green + (c2.green - c1.green) * t),
                                    (int)(c1.blue + (c2.blue - c1.blue) * t),
                                    (int)(c1.alpha + (c2.alpha - c1.alpha) * t));
        }
    }
    plat_tex_dirty(b->tex);
    return self;
}

// --- Pixels ----------------------------------------------------------------

static mrb_value bitmap_get_pixel(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int x, y;
    mrb_get_args(mrb, "ii", &x, &y);
    if (x < 0 || y < 0 || x >= b->width || y >= b->height) return rgss_color_new(mrb, 0, 0, 0, 0);
    int stride;
    uint32_t p = pixels(b, &stride)[y * stride + x];
    return rgss_color_new(mrb, PX_R(p), PX_G(p), PX_B(p), PX_A(p));
}

static mrb_value bitmap_set_pixel(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int x, y;
    mrb_value c;
    mrb_get_args(mrb, "iio", &x, &y, &c);
    if (x < 0 || y < 0 || x >= b->width || y >= b->height) return self;
    int stride;
    pixels(b, &stride)[y * stride + x] = color_to_px(rgss_get_color(mrb, c));
    plat_tex_dirty(b->tex);
    return self;
}

// --- Copying ---------------------------------------------------------------

// Copies src_rect of src to (dx, dy), scaled to dw x dh (nearest neighbour).
static void blit(Bitmap *dst, int dx, int dy, int dw, int dh,
                 Bitmap *src, RRect sr, int opacity) {
    if (opacity <= 0 || sr.width <= 0 || sr.height <= 0 || dw <= 0 || dh <= 0) return;
    if (opacity > 255) opacity = 255;
    int ss, ds;
    uint32_t *sp = pixels(src, &ss), *dp = pixels(dst, &ds);
    for (int j = 0; j < dh; j++) {
        int y = dy + j;
        if (y < 0 || y >= dst->height) continue;
        int sy = sr.y + (int)((long)j * sr.height / dh);
        if (sy < 0 || sy >= src->height) continue;
        for (int i = 0; i < dw; i++) {
            int x = dx + i;
            if (x < 0 || x >= dst->width) continue;
            int sx = sr.x + (int)((long)i * sr.width / dw);
            if (sx < 0 || sx >= src->width) continue;
            uint32_t *d = &dp[y * ds + x];
            *d = blend_over(*d, sp[sy * ss + sx], opacity);
        }
    }
    plat_tex_dirty(dst->tex);
}

// blt(x, y, src_bitmap, src_rect[, opacity])
static mrb_value bitmap_blt(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int x, y, opacity = 255;
    mrb_value src, rect;
    mrb_get_args(mrb, "iioo|i", &x, &y, &src, &rect, &opacity);
    RRect r = *rgss_get_rect(mrb, rect);
    blit(b, (int)x, (int)y, r.width, r.height, rgss_get_bitmap(mrb, src, 0), r, (int)opacity);
    return self;
}

// stretch_blt(dest_rect, src_bitmap, src_rect[, opacity])
static mrb_value bitmap_stretch_blt(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_value drect, src, srect;
    mrb_int opacity = 255;
    mrb_get_args(mrb, "ooo|i", &drect, &src, &srect, &opacity);
    RRect d = *rgss_get_rect(mrb, drect);
    blit(b, d.x, d.y, d.width, d.height, rgss_get_bitmap(mrb, src, 0), *rgss_get_rect(mrb, srect), (int)opacity);
    return self;
}

// --- Effects ---------------------------------------------------------------

// blur: 3x3 box blur (one pass), like RGSS's soft blur.
static void box_blur(Bitmap *b) {
    int stride;
    uint32_t *px = pixels(b, &stride);
    int w = b->width, h = b->height;
    uint32_t *src = malloc((size_t)w * h * 4);
    if (!src) return;
    for (int y = 0; y < h; y++) memcpy(src + y * w, px + y * stride, (size_t)w * 4);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int r = 0, g = 0, bl = 0, a = 0, n = 0;
            for (int j = y - 1; j <= y + 1; j++) {
                if (j < 0 || j >= h) continue;
                for (int i = x - 1; i <= x + 1; i++) {
                    if (i < 0 || i >= w) continue;
                    uint32_t p = src[j * w + i];
                    r += PX_R(p); g += PX_G(p); bl += PX_B(p); a += PX_A(p);
                    n++;
                }
            }
            px[y * stride + x] = PX(r / n, g / n, bl / n, a / n);
        }
    }
    free(src);
    plat_tex_dirty(b->tex);
}

static mrb_value bitmap_blur(mrb_state *mrb, mrb_value self) {
    box_blur(self_bitmap(mrb, self));
    return self;
}

// radial_blur(angle, division): averages `division` copies of the image
// rotated across `angle` degrees around its centre.
static mrb_value bitmap_radial_blur(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int angle, division;
    mrb_get_args(mrb, "ii", &angle, &division);
    angle = clamp_int((int)angle, 0, 360);
    division = clamp_int((int)division, 2, 100);
    int stride;
    uint32_t *px = pixels(b, &stride);
    int w = b->width, h = b->height;
    uint32_t *src = malloc((size_t)w * h * 4);
    if (!src) return self;
    for (int y = 0; y < h; y++) memcpy(src + y * w, px + y * stride, (size_t)w * 4);
    double cx = (w - 1) / 2.0, cy = (h - 1) / 2.0;
    double cs[100], sn[100];
    for (int k = 0; k < division; k++) {
        double t = ((double)k / (division - 1) - 0.5) * angle * 3.14159265358979 / 180.0;
        cs[k] = cos(t);
        sn[k] = sin(t);
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int r = 0, g = 0, bl = 0, a = 0, n = 0;
            for (int k = 0; k < division; k++) {
                int sx = (int)(cx + (x - cx) * cs[k] - (y - cy) * sn[k] + 0.5);
                int sy = (int)(cy + (x - cx) * sn[k] + (y - cy) * cs[k] + 0.5);
                n++;
                if (sx < 0 || sy < 0 || sx >= w || sy >= h) continue;
                uint32_t p = src[sy * w + sx];
                r += PX_R(p); g += PX_G(p); bl += PX_B(p); a += PX_A(p);
            }
            px[y * stride + x] = PX(r / n, g / n, bl / n, a / n);
        }
    }
    free(src);
    plat_tex_dirty(b->tex);
    return self;
}

// hue_change(degrees): rotates every pixel's hue (HSV), keeping saturation,
// brightness and alpha.
static mrb_value bitmap_hue_change(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int hue;
    mrb_get_args(mrb, "i", &hue);
    int shift = (int)(((hue % 360) + 360) % 360);
    if (shift == 0) return self;
    int stride;
    uint32_t *px = pixels(b, &stride);
    for (int y = 0; y < b->height; y++) {
        for (int x = 0; x < b->width; x++) {
            uint32_t p = px[y * stride + x];
            int r = PX_R(p), g = PX_G(p), bl = PX_B(p);
            int mx = r > g ? (r > bl ? r : bl) : (g > bl ? g : bl);
            int mn = r < g ? (r < bl ? r : bl) : (g < bl ? g : bl);
            int d = mx - mn;
            if (d == 0) continue; // grey: no hue
            double h;
            if (mx == r) h = 60.0 * (g - bl) / d;
            else if (mx == g) h = 60.0 * (bl - r) / d + 120;
            else h = 60.0 * (r - g) / d + 240;
            h = fmod(h + shift + 360.0, 360.0);
            // back to RGB with the same max (value) and min
            double hp = h / 60.0;
            double xfrac = d * (1 - fabs(fmod(hp, 2.0) - 1));
            double rr, gg, bb;
            switch ((int)hp) {
            case 0: rr = d; gg = xfrac; bb = 0; break;
            case 1: rr = xfrac; gg = d; bb = 0; break;
            case 2: rr = 0; gg = d; bb = xfrac; break;
            case 3: rr = 0; gg = xfrac; bb = d; break;
            case 4: rr = xfrac; gg = 0; bb = d; break;
            default: rr = d; gg = 0; bb = xfrac; break;
            }
            px[y * stride + x] = PX((int)(rr + mn + 0.5), (int)(gg + mn + 0.5), (int)(bb + mn + 0.5), PX_A(p));
        }
    }
    plat_tex_dirty(b->tex);
    return self;
}

// dup/clone: a new bitmap with the same pixels (the image cache clones
// bitmaps before hue_change).
static mrb_value bitmap_copy(mrb_state *mrb, mrb_value self) {
    mrb_value orig;
    mrb_get_args(mrb, "o", &orig);
    Bitmap *src = rgss_get_bitmap(mrb, orig, 0);
    Bitmap *b = mrb_malloc(mrb, sizeof *b);
    b->tex = plat_tex_create(src->width, src->height);
    b->width = src->width;
    b->height = src->height;
    mrb_data_init(self, b, &rgss_bitmap_type);
    if (!b->tex) mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory copying bitmap");
    int ss, ds;
    uint32_t *sp = pixels(src, &ss), *dp = pixels(b, &ds);
    for (int y = 0; y < src->height; y++) memcpy(dp + y * ds, sp + y * ss, (size_t)src->width * 4);
    // A copied Font would otherwise be shared between the two bitmaps.
    return self;
}

// --- Setup -----------------------------------------------------------------

void rgss_init_bitmap(mrb_state *mrb) {
    struct RClass *c = mrb_define_class(mrb, "Bitmap", mrb->object_class);
    MRB_SET_INSTANCE_TT(c, MRB_TT_DATA);
    mrb_define_method(mrb, c, "initialize", bitmap_init, MRB_ARGS_ARG(1, 1));
    mrb_define_method(mrb, c, "dispose", bitmap_dispose, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "disposed?", bitmap_disposed, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "width", bitmap_width, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "height", bitmap_height, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "rect", bitmap_rect, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "fill_rect", bitmap_fill_rect, MRB_ARGS_ANY());
    mrb_define_method(mrb, c, "clear_rect", bitmap_clear_rect, MRB_ARGS_ANY());
    mrb_define_method(mrb, c, "clear", bitmap_clear, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "gradient_fill_rect", bitmap_gradient_fill_rect, MRB_ARGS_ANY());
    mrb_define_method(mrb, c, "get_pixel", bitmap_get_pixel, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, c, "set_pixel", bitmap_set_pixel, MRB_ARGS_REQ(3));
    mrb_define_method(mrb, c, "blt", bitmap_blt, MRB_ARGS_ARG(4, 1));
    mrb_define_method(mrb, c, "stretch_blt", bitmap_stretch_blt, MRB_ARGS_ARG(3, 1));
    mrb_define_method(mrb, c, "blur", bitmap_blur, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "radial_blur", bitmap_radial_blur, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, c, "hue_change", bitmap_hue_change, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, c, "initialize_copy", bitmap_copy, MRB_ARGS_REQ(1));
}
