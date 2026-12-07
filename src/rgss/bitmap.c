// Bitmap: an image in RAM that scripts can draw into and sprites can show.
// Pixel work happens on the CPU; the platform layer uploads/draws it.
#include "rgss.h"

#include <mruby/class.h>
#include <mruby/string.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <png.h>
#include <setjmp.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#include "../../vendor/stb/stb_image.h"

// Blank bitmaps bigger than this are sparse (see Bitmap in rgss.h).
#define SPARSE_MIN_PIXELS (256 * 256)

// --- Recently disposed images -----------------------------------------------
// VX Ace's default scripts dispose some cached images right after use (every
// face drawn in a message box is loaded again for the next one). Reading and
// decoding a PNG from the memory stick is slow on the PSP, so the decoded
// pixels of an image loaded from a file and disposed unchanged are kept for a
// while; loading the same file again takes them instead of decoding.
// Images in the PSP's big-texture region (reserved for textures anyway) may
// be bigger and take more room: when a new texture needs the space they go
// first (plat_reserve_pressure). Battle animations are disposed after each
// use and were loaded again (~150-400 ms) for the next attack.
#define RECENT_MAX 16
#define RECENT_BYTES (3L * 1024 * 1024)        // in the heap
#define RECENT_ITEM_MAX (1L * 1024 * 1024)
#define RECENT_BIG_BYTES (10L * 1024 * 1024)   // in the big-texture region
#define RECENT_BIG_ITEM_MAX (5L * 1024 * 1024)
static struct { char *path; PlatTexture *tex; int w, h; long bytes; unsigned age; int big; } recent[RECENT_MAX];
static unsigned recent_clock;

static long tex_bytes_of(Bitmap *b) { return (long)b->tw * b->th * (plat_tex_is16(b->tex) ? 2 : 4); }

static void recent_drop(int i) {
    plat_tex_destroy(recent[i].tex);
    free(recent[i].path);
    recent[i].tex = NULL;
    recent[i].path = NULL;
}

void rgss_bitmap_recent_clear(void) {
    for (int i = 0; i < RECENT_MAX; i++)
        if (recent[i].tex) recent_drop(i);
}

// Drops the oldest kept image in the big-texture region (plat_reserve_pressure).
static int recent_drop_big(void) {
    int old = -1;
    for (int i = 0; i < RECENT_MAX; i++)
        if (recent[i].tex && recent[i].big && (old < 0 || recent[i].age < recent[old].age)) old = i;
    if (old < 0) return 0;
    recent_drop(old);
    return 1;
}

// Gives up b's texture: kept if it's an unchanged image from a file, else freed.
static void release_tex(Bitmap *b) {
    if (b->tex) {
        long bytes = tex_bytes_of(b);
        int big = plat_tex_in_reserve(b->tex);
        if (b->file && !b->modified && bytes <= (big ? RECENT_BIG_ITEM_MAX : RECENT_ITEM_MAX)) {
            plat_reserve_pressure = recent_drop_big;
            long total = bytes, limit = big ? RECENT_BIG_BYTES : RECENT_BYTES;
            int slot = -1;
            for (int i = 0; i < RECENT_MAX; i++) {
                if (recent[i].tex) { if (recent[i].big == big) total += recent[i].bytes; }
                else if (slot < 0) slot = i;
            }
            while (total > limit || slot < 0) { // make room: drop the oldest (of the same kind, for the total)
                int old = -1;
                for (int i = 0; i < RECENT_MAX; i++)
                    if (recent[i].tex && (slot < 0 || recent[i].big == big) &&
                        (old < 0 || recent[i].age < recent[old].age)) old = i;
                if (old < 0) break;
                if (recent[old].big == big) total -= recent[old].bytes;
                recent_drop(old);
                if (slot < 0) slot = old;
            }
            recent[slot].path = b->file;
            recent[slot].tex = b->tex;
            recent[slot].w = b->width;
            recent[slot].h = b->height;
            recent[slot].bytes = bytes;
            recent[slot].big = big;
            recent[slot].age = ++recent_clock;
            b->file = NULL;
        } else {
            plat_tex_destroy(b->tex);
        }
        b->tex = NULL;
    }
    free(b->file);
    b->file = NULL;
}

// Takes a kept image of that file, if there is one.
static int recent_take(Bitmap *b, const char *path) {
    for (int i = 0; i < RECENT_MAX; i++) {
        if (!recent[i].tex || strcmp(recent[i].path, path) != 0) continue;
        b->tex = recent[i].tex;
        b->width = recent[i].w;
        b->height = recent[i].h;
        b->rx = b->ry = 0;
        b->tw = b->width;
        b->th = b->height;
        b->file = recent[i].path;
        b->modified = 0;
        recent[i].tex = NULL;
        recent[i].path = NULL;
        return 1;
    }
    return 0;
}

static void bitmap_free(mrb_state *mrb, void *p) {
    Bitmap *b = p;
    release_tex(b);
    mrb_free(mrb, b);
}

const struct mrb_data_type rgss_bitmap_type = { "Bitmap", bitmap_free };

Bitmap *rgss_get_bitmap(mrb_state *mrb, mrb_value v, int allow_nil) {
    if (allow_nil && mrb_nil_p(v)) return NULL;
    Bitmap *b = mrb_data_get_ptr(mrb, v, &rgss_bitmap_type);
    if (!b) mrb_raise(mrb, E_TYPE_ERROR, "expected Bitmap");
    if (b->disposed) rgss_raise_disposed(mrb, "bitmap");
    return b;
}

static void cover_all(Bitmap *b) { b->rx = b->ry = 0; b->tw = b->width; b->th = b->height; }

uint32_t *rgss_bitmap_write(Bitmap *b, int x, int y, int w, int h, int *stride) {
    if (w <= 0 || h <= 0) return NULL;
    b->modified = 1;
    if (!b->tex || x < b->rx || y < b->ry || x + w > b->rx + b->tw || y + h > b->ry + b->th) {
        // Grow to the union of the old area and this one.
        int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
        // 1 transparent pixel of margin, so smooth scaling at the edge blends
        // with transparency as it would with the full-size image.
        if (x0 > 0) x0--;
        if (y0 > 0) y0--;
        if (x1 < b->width) x1++;
        if (y1 < b->height) y1++;
        if (b->tex) {
            if (b->rx < x0) x0 = b->rx;
            if (b->ry < y0) y0 = b->ry;
            if (b->rx + b->tw > x1) x1 = b->rx + b->tw;
            if (b->ry + b->th > y1) y1 = b->ry + b->th;
        }
        PlatTexture *t = plat_tex_create(x1 - x0, y1 - y0);
        if (!t) return NULL;
        if (b->tex) {
            int os, ns;
            uint32_t *np = plat_tex_pixels(t, &ns);
            for (int j = 0; j < b->th; j++)
                for (int i = 0; i < b->tw; i++) {
                    // (read_px-style: the old texture may be 16-bit)
                    uint32_t v;
                    if (plat_tex_is16(b->tex)) v = plat_px_from16(plat_tex_pixels16(b->tex, &os)[j * os + i]);
                    else v = plat_tex_pixels(b->tex, &os)[j * os + i];
                    np[(j + b->ry - y0) * ns + (i + b->rx - x0)] = v;
                }
            plat_tex_destroy(b->tex);
        }
        b->tex = t;
        b->rx = x0; b->ry = y0; b->tw = x1 - x0; b->th = y1 - y0;
    }
    uint32_t *p = plat_tex_pixels(b->tex, stride);
    return p - ((long)b->ry * *stride + b->rx);
}

int rgss_bitmap_full(Bitmap *b) {
    int stride;
    if (b->tex && b->rx == 0 && b->ry == 0 && b->tw == b->width && b->th == b->height) return 1;
    return rgss_bitmap_write(b, 0, 0, b->width, b->height, &stride) != NULL;
}

void rgss_bitmap_dirty(Bitmap *b) {
    if (b->tex) plat_tex_dirty(b->tex);
}

void rgss_bitmap_draw(Bitmap *b, const PlatDraw *d) {
    if (!b->tex || d->sw <= 0 || d->sh <= 0) return;
    int x0 = d->sx, y0 = d->sy, x1 = d->sx + d->sw, y1 = d->sy + d->sh;
    int cx0 = x0 > b->rx ? x0 : b->rx, cy0 = y0 > b->ry ? y0 : b->ry;
    int cx1 = x1 < b->rx + b->tw ? x1 : b->rx + b->tw, cy1 = y1 < b->ry + b->th ? y1 : b->ry + b->th;
    if (cx1 <= cx0 || cy1 <= cy0) return;
    PlatDraw c = *d;
    float scx = d->dw / d->sw, scy = d->dh / d->sh;
    c.sx = cx0 - b->rx; c.sy = cy0 - b->ry; c.sw = cx1 - cx0; c.sh = cy1 - cy0;
    c.dx = d->dx + (d->mirror ? (x1 - cx1) : (cx0 - x0)) * scx;
    c.dy = d->dy + (cy0 - y0) * scy;
    c.dw = c.sw * scx;
    c.dh = c.sh * scy;
    plat_draw_tex(b->tex, &c);
}

static Bitmap *self_bitmap(mrb_state *mrb, mrb_value self) {
    return rgss_get_bitmap(mrb, self, 0);
}

// Pixels for writing the whole of a just-made texture (loading).
static uint32_t *pixels(Bitmap *b, int *stride) { return plat_tex_pixels(b->tex, stride); }

// Reading a pixel (bitmap coordinates) without converting a 16-bit bitmap.
static inline uint32_t read_px(Bitmap *b, int x, int y) {
    int stride;
    x -= b->rx;
    y -= b->ry;
    if (!b->tex || x < 0 || y < 0 || x >= b->tw || y >= b->th) return 0;
    if (plat_tex_is16(b->tex)) return plat_px_from16(plat_tex_pixels16(b->tex, &stride)[y * stride + x]);
    return plat_tex_pixels(b->tex, &stride)[y * stride + x];
}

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

// PNG decoding with libpng, row by row straight into the bitmap's pixels: no
// temporary full-size copies (a 960x1152 animation sheet would otherwise need
// ~14 MB at once, too much for the PSP). With allow16, images whose pixels
// are all fully opaque or fully transparent are stored 16-bit (half the
// memory); if a semi-transparent pixel turns up, it starts over at 32-bit.
// Returns 0 ok, 1 not a PNG/broken, 2 out of memory.
// libpng errors jump back into load_png; the message is kept for the log.
static char png_err_msg[160];

static void png_err(png_structp png, png_const_charp msg) {
    snprintf(png_err_msg, sizeof png_err_msg, "%s", msg);
    png_longjmp(png, 1);
}

static void png_warn(png_structp png, png_const_charp msg) { (void)png; (void)msg; }

static int load_png(const char *path, Bitmap *b, int allow16) {
    png_err_msg[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(png_err_msg, sizeof png_err_msg, "can't open (errno %d)", errno);
        return 1;
    }
    unsigned char sig[8];
    if (fread(sig, 1, 8, f) != 8 || png_sig_cmp(sig, 0, 8)) {
        snprintf(png_err_msg, sizeof png_err_msg, "not a PNG");
        fclose(f);
        return 1;
    }
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, png_err, png_warn);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    if (!info) {
        if (png) png_destroy_read_struct(&png, NULL, NULL);
        fclose(f);
        return 2;
    }
    PlatTexture *volatile tex = NULL;
    png_bytep *volatile rows = NULL;
    volatile int result = 1;
    if (setjmp(png_jmpbuf(png))) { // libpng reports errors by jumping here
        if (tex && result != 0) plat_tex_destroy(tex);
        free(rows);
        png_destroy_read_struct(&png, &info, NULL);
        fclose(f);
        return result == 0 ? 1 : result;
    }
    png_init_io(png, f);
    png_set_sig_bytes(png, 8);
    // Be as lenient as Windows: problems libpng calls "benign" (e.g. a known
    // bad sRGB colour profile) are warnings, and colour profiles are ignored
    // (RGSS ignores them too). Some libpng builds treat these as errors.
    png_set_benign_errors(png, 1);
#ifdef PNG_SET_OPTION_SUPPORTED
    png_set_option(png, PNG_SKIP_sRGB_CHECK_PROFILE, PNG_OPTION_ON);
#endif
    static const png_byte ignore_chunks[] = { 'i', 'C', 'C', 'P', 0, 's', 'R', 'G', 'B', 0, 'c', 'H', 'R', 'M', 0,
                                              'g', 'A', 'M', 'A', 0 };
    png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_NEVER, ignore_chunks, 4);
    png_read_info(png, info);
    png_uint_32 w = png_get_image_width(png, info), h = png_get_image_height(png, info);
    int type = png_get_color_type(png, info), depth = png_get_bit_depth(png, info);
    // Everything becomes 8-bit RGBA, our pixel format.
    if (type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (type == PNG_COLOR_TYPE_GRAY && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (depth == 16) png_set_strip_16(png);
    if (type == PNG_COLOR_TYPE_GRAY || type == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    if (!(type & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    int interlaced = png_get_interlace_type(png, info) != PNG_INTERLACE_NONE;
    png_set_interlace_handling(png);
    png_read_update_info(png, info);

    if (allow16 && !interlaced) {
        tex = plat_tex_create16((int)w, (int)h);
        rows = malloc((size_t)w * 4); // one decoded row at a time
        if (!tex || !rows) {
            result = 2;
            png_error(png, "out of memory");
        }
        int stride;
        uint16_t *px = plat_tex_pixels16(tex, &stride);
        int soft = 0;
        unsigned char *row = (unsigned char *)rows;
        for (png_uint_32 y = 0; y < h && !soft; y++) {
            png_read_row(png, row, NULL);
            for (png_uint_32 x = 0; x < w; x++) {
                unsigned char a = row[x * 4 + 3];
                if (a != 0 && a != 255) { soft = 1; break; }
                uint32_t p;
                memcpy(&p, row + x * 4, 4);
                px[y * stride + x] = a ? plat_px_to16(p) : 0;
            }
        }
        free(rows);
        rows = NULL;
        if (soft) { // needs real alpha: decode again at 32-bit
            plat_tex_destroy(tex);
            png_destroy_read_struct(&png, &info, NULL);
            fclose(f);
            return load_png(path, b, 0);
        }
        png_read_end(png, NULL);
        png_destroy_read_struct(&png, &info, NULL);
        fclose(f);
        b->tex = tex;
        b->width = (int)w;
        b->height = (int)h;
        cover_all(b);
        plat_tex_dirty(tex);
        return 0;
    }

    tex = plat_tex_create((int)w, (int)h);
    rows = malloc(sizeof(png_bytep) * h);
    if (!tex || !rows) {
        result = 2;
        png_error(png, "out of memory");
    }
    int stride;
    uint32_t *px = plat_tex_pixels(tex, &stride);
    for (png_uint_32 y = 0; y < h; y++) rows[y] = (png_bytep)(px + y * stride);
    png_read_image(png, rows);
    png_read_end(png, NULL);
    free(rows);
    png_destroy_read_struct(&png, &info, NULL);
    fclose(f);
    b->tex = tex;
    b->width = (int)w;
    b->height = (int)h;
    cover_all(b);
    plat_tex_dirty(tex);
    return 0;
}

// --- Pre-decoded images (.rgi, made by tools/imgpack.c) -------------------------
// The pixels exactly as load_png would produce them, LZ4 compressed: loading
// is a read and a fast decompress instead of PNG decoding (slow on the PSP).

// LZ4 block decompression (bounds-checked). Returns bytes written or -1.
static long lz4_decode(const unsigned char *src, long srclen, unsigned char *dst, long dstcap) {
    const unsigned char *ip = src, *iend = src + srclen;
    unsigned char *op = dst, *oend = dst + dstcap;
    while (ip < iend) {
        unsigned token = *ip++;
        long lit = token >> 4;
        if (lit == 15) {
            unsigned c;
            do { if (ip >= iend) return -1; c = *ip++; lit += c; } while (c == 255);
        }
        if (lit > iend - ip || lit > oend - op) return -1;
        // short copies 8 bytes at a time (may copy a little extra, only where
        // there's room on both sides): most runs are a few bytes, and a
        // memcpy call each was a big part of decoding on the PSP
        if (lit <= 16 && iend - ip >= 16 && oend - op >= 16) {
            memcpy(op, ip, 8);
            memcpy(op + 8, ip + 8, 8);
        } else {
            memcpy(op, ip, (size_t)lit);
        }
        op += lit;
        ip += lit;
        if (ip >= iend) break; // the last sequence has only literals
        if (iend - ip < 2) return -1;
        long off = ip[0] | ip[1] << 8;
        ip += 2;
        if (off == 0 || off > op - dst) return -1;
        long ml = token & 15;
        if (ml == 15) {
            unsigned c;
            do { if (ip >= iend) return -1; c = *ip++; ml += c; } while (c == 255);
        }
        ml += 4;
        if (ml > oend - op) return -1;
        const unsigned char *m = op - off;
        if (off >= 8 && ml <= 16 && oend - op >= 16) { // (non-overlapping 8-byte steps)
            memcpy(op, m, 8);
            memcpy(op + 8, m + 8, 8);
            op += ml;
        } else if (off >= ml) {
            memcpy(op, m, (size_t)ml);
            op += ml;
        } else {
            // overlapping: a pattern of `off` bytes repeated (long runs in
            // images, e.g. transparent areas). Copy what's there, which then
            // doubles what can be copied in one go.
            while (ml > 0) {
                long n = op - m;
                if (n > ml) n = ml;
                memcpy(op, m, (size_t)n);
                op += n;
                ml -= n;
            }
        }
    }
    return op - dst;
}

static unsigned rd16(const unsigned char *p) { return p[0] | p[1] << 8; }
static unsigned long rd32(const unsigned char *p) { return rd16(p) | (unsigned long)rd16(p + 2) << 16; }

// Loads <name>.rgi next to the PNG if there is one. 0 ok, 1 none/unusable, 2 out of memory.
// split of .rgi loads (diagnostics, in [slow] log lines): file reading, LZ4, texture allocation
unsigned long rgss_rgi_read_us, rgss_rgi_lz4_us, rgss_rgi_alloc_us, rgss_rgi_bytes, rgss_load_free_us, rgss_load_frees,
    rgss_find_us, rgss_rgi_open_us, rgss_rgi_total_us;

static int hexval(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// Graphics.rgp (tools/rgipak.py): all the .rgi files in one, opened once.
// Its index is read on first use; names are the images' paths relative to
// the game folder, lower case, UTF-8 (the PSP copy stores non-ASCII file
// names %XX-encoded: decoded for the lookup).
static FILE *rgp;
static int rgp_tried, rgp_n;
static struct RgpEntry { const char *name; unsigned long off, size; } *rgp_index;
static char *rgp_names;

static int rgp_cmp(const void *a, const void *b) {
    return strcmp(((const struct RgpEntry *)a)->name, ((const struct RgpEntry *)b)->name);
}

static void rgp_open(void) {
    rgp_tried = 1;
    FILE *f = fopen("Graphics.rgp", "rb");
    if (!f) return;
    unsigned char h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RGP1", 4)) { fclose(f); return; }
    unsigned long n = rd32(h + 4), isz = rd32(h + 8);
    unsigned char *ix = malloc(isz ? isz : 1);
    struct RgpEntry *e = malloc((n ? n : 1) * sizeof *e);
    char *names = malloc(isz ? isz : 1); // (names, each 0-terminated; shorter than the index)
    if (!ix || !e || !names || fread(ix, 1, isz, f) != isz) { free(ix); free(e); free(names); fclose(f); return; }
    unsigned long p = 0, q = 0;
    for (unsigned long i = 0; i < n; i++) {
        if (p + 10 > isz) { n = i; break; }
        unsigned len = rd16(ix + p + 8);
        if (p + 10 + len > isz) { n = i; break; }
        e[i].off = rd32(ix + p);
        e[i].size = rd32(ix + p + 4);
        memcpy(names + q, ix + p + 10, len);
        names[q + len] = '\0';
        e[i].name = names + q;
        q += len + 1;
        p += 10 + len;
    }
    free(ix);
    qsort(e, n, sizeof *e, rgp_cmp);
    rgp = f;
    rgp_index = e;
    rgp_names = names;
    rgp_n = (int)n;
    printf("[file] Graphics.rgp: %d images\n", rgp_n);
}

// Positions `rgp` at the .rgi for this path's image; 0 if the archive hasn't it.
static struct RgpEntry *rgp_find(const char *rgi_path);
static int rgp_seek(const char *rgi_path) {
    struct RgpEntry *e = rgp_find(rgi_path);
    return e && fseek(rgp, (long)e->off, SEEK_SET) == 0;
}

static struct RgpEntry *rgp_find(const char *rgi_path) {
    if (!rgp_tried) rgp_open();
    if (!rgp) return NULL;
    char key[520];
    size_t k = 0;
    for (const char *s = rgi_path; *s && k < sizeof key - 1; s++) {
        int hi, lo;
        if (s[0] == '%' && s[1] && s[2] && (hi = hexval(s[1])) >= 0 && (lo = hexval(s[2])) >= 0) {
            key[k++] = (char)(hi * 16 + lo);
            s += 2;
        } else {
            key[k++] = (char)tolower((unsigned char)*s);
        }
    }
    key[k] = '\0';
    struct RgpEntry probe = { key, 0, 0 };
    return bsearch(&probe, rgp_index, (size_t)rgp_n, sizeof *rgp_index, rgp_cmp);
}

static int load_rgi(const char *png_path, Bitmap *b) {
#ifndef PSP
    if (getenv("RGSS_NO_RGI")) return 1; // desktop testing: PNGs only
#endif
    char path[520];
    size_t n = strlen(png_path);
    if (n < 4 || n + 1 > sizeof path) return 1;
    snprintf(path, sizeof path, "%.*s.rgi", (int)(n - 4), png_path);
    unsigned long t_open = plat_time_us();
    int shared = rgp_seek(path); // (from Graphics.rgp, else the image's own .rgi)
    FILE *f = shared ? rgp : fopen(path, "rb");
    rgss_rgi_open_us += plat_time_us() - t_open;
    if (!f) return 1;
    unsigned char h[20];
    int result = 1;
    unsigned char *comp = NULL;
    PlatTexture *tex = NULL;
    if (fread(h, 1, 20, f) == 20 && !memcmp(h, "RGI1", 4)) {
        int w = (int)rd16(h + 4), ht = (int)rd16(h + 6), bpp = h[8];
        unsigned stride = rd16(h + 10);
        unsigned long raw_size = rd32(h + 12), clen = rd32(h + 16);
        if (w > 0 && ht > 0 && (bpp == 2 || bpp == 4) && raw_size == (unsigned long)stride * ht * bpp) {
            unsigned long t0 = plat_time_us();
            plat_tex_next_uncleared(); // (the whole raw size is decoded into it, or it's thrown away)
            tex = bpp == 2 ? plat_tex_create16(w, ht) : plat_tex_create(w, ht);
            comp = malloc(clen ? clen : 1);
            unsigned long t1 = plat_time_us(), t2 = t1;
            rgss_rgi_alloc_us += t1 - t0;
            if (!tex || !comp) {
                printf("[memory] no room for %s (%dx%d, %s): texture region %ld KB free\n", path, w, ht,
                       !tex ? "pixels" : "file data", plat_reserved_free() / 1024);
                plat_report_memory();
                result = 2;
            } else if (fread(comp, 1, clen, f) == clen) {
                t2 = plat_time_us();
                rgss_rgi_read_us += t2 - t1;
                rgss_rgi_bytes += clen;
                int tstride;
                unsigned char *dst = bpp == 2 ? (unsigned char *)plat_tex_pixels16(tex, &tstride)
                                              : (unsigned char *)plat_tex_pixels(tex, &tstride);
                if ((unsigned)tstride == stride) { // straight into the texture
                    if (lz4_decode(comp, (long)clen, dst, (long)raw_size) == (long)raw_size) result = 0;
                } else { // (another row layout: through a temporary buffer)
                    memset(dst, 0, (size_t)tstride * ht * bpp); // (its padding isn't written below)
                    unsigned char *tmp = malloc(raw_size);
                    if (!tmp) result = 2;
                    else {
                        if (lz4_decode(comp, (long)clen, tmp, (long)raw_size) == (long)raw_size) {
                            for (int y = 0; y < ht; y++)
                                memcpy(dst + (size_t)y * tstride * bpp, tmp + (size_t)y * stride * bpp, (size_t)w * bpp);
                            result = 0;
                        }
                        free(tmp);
                    }
                }
            }
            if (result == 0) {
                rgss_rgi_lz4_us += plat_time_us() - t2;
                b->tex = tex;
                b->width = w;
                b->height = ht;
                cover_all(b);
                plat_tex_dirty(tex);
                tex = NULL;
            }
        }
    }
    if (tex) plat_tex_destroy(tex);
    free(comp);
    if (!shared) fclose(f);
    rgss_rgi_total_us += plat_time_us() - t_open;
    return result;
}

// Other formats (JPEG, BMP: rare in RPG Maker games) via stb_image.
static int load_other(const char *path, Bitmap *b) {
    size_t len;
    unsigned char *file = read_file(path, &len);
    if (!file) return 1;
    int w, h, comp;
    unsigned char *img = stbi_load_from_memory(file, (int)len, &w, &h, &comp, 4);
    free(file);
    if (!img) return 1;
    b->tex = plat_tex_create(w, h);
    if (!b->tex) {
        stbi_image_free(img);
        return 2;
    }
    b->width = w;
    b->height = h;
    cover_all(b);
    int stride;
    uint32_t *px = pixels(b, &stride);
    for (int y = 0; y < h; y++) memcpy(px + y * stride, img + (size_t)y * w * 4, (size_t)w * 4);
    stbi_image_free(img);
    plat_tex_dirty(b->tex);
    return 0;
}

// Finds the file (RGSS lets scripts omit the extension and ignores case).
static const char *find_image(const char *path, char *buf, size_t n) {
    static const char *exts[] = { "", ".png", ".jpg", ".bmp" };
    char tmp[512];
    // In Graphics.rgp (made from those files): no folder to search. A folder
    // read from the memory stick the first time costs ~50-150 ms.
    for (unsigned i = 0; i < sizeof exts / sizeof exts[0]; i++) {
        size_t len = (size_t)snprintf(tmp, sizeof tmp, "%s%s", path, exts[i]);
        if (len < 5 || len >= sizeof tmp || len >= n) continue;
        const char *e = tmp + len - 4;
        if (strcasecmp(e, ".png") && strcasecmp(e, ".jpg") && strcasecmp(e, ".bmp")) continue;
        char rgi[520];
        snprintf(rgi, sizeof rgi, "%.*s.rgi", (int)(len - 4), tmp);
        if (rgp_find(rgi)) {
            memcpy(buf, tmp, len + 1);
            return buf;
        }
    }
    for (unsigned i = 0; i < sizeof exts / sizeof exts[0]; i++) {
        snprintf(tmp, sizeof tmp, "%s%s", path, exts[i]);
        const char *found = rgss_find_path(tmp, buf, n);
        if (found) {
            if (found != buf) snprintf(buf, n, "%s", found);
            return buf;
        }
    }
    return NULL;
}

// Time spent loading images (dev stats: Graphics.__load_stats).
unsigned long rgss_image_load_us, rgss_image_loads, rgss_image_load_bytes;

static void load_image_timed(mrb_state *mrb, Bitmap *b, const char *path);
char rgss_slowest_load[64]; // (the slowest image load since the last [slow] report)
unsigned long rgss_slowest_load_us;
static void load_image(mrb_state *mrb, Bitmap *b, const char *path) {
    unsigned long t = plat_time_us();
    load_image_timed(mrb, b, path);
    unsigned long dt = plat_time_us() - t;
    if (dt > rgss_slowest_load_us) {
        rgss_slowest_load_us = dt;
        snprintf(rgss_slowest_load, sizeof rgss_slowest_load, "%s", path);
    }
    rgss_image_load_us += dt;
    rgss_image_loads++;
    if (b->tex) rgss_image_load_bytes += (unsigned long)b->tw * b->th * (plat_tex_is16(b->tex) ? 2 : 4);
}

static void load_image_timed(mrb_state *mrb, Bitmap *b, const char *path) {
    char real[512];
    unsigned long tf = plat_time_us();
    int found = find_image(path, real, sizeof real) != NULL;
    rgss_find_us += plat_time_us() - tf;
    if (!found) {
        printf("[file] image not found: %s\n", path);
        plat_log_commit();
        struct RClass *enoent = mrb_class_get_under(mrb, mrb_module_get(mrb, "Errno"), "ENOENT");
        mrb_raisef(mrb, enoent, "No such file or directory - %s", path);
    }
    // Full-screen artwork keeps 32-bit colour (smooth gradients would band).
    char lower[512];
    size_t n = 0;
    for (; real[n] && n < sizeof lower - 1; n++) lower[n] = (char)tolower((unsigned char)real[n]);
    lower[n] = '\0';
    int allow16 = !strstr(lower, "titles") && !strstr(lower, "parallaxes") && !strstr(lower, "pictures") &&
                  !strstr(lower, "battlebacks");
    plat_trace_line("load image %s", real);
    if (recent_take(b, real)) return; // decoded already
    int r = load_rgi(real, b);
    if (r == 2) { // out of memory: free unused cached images and try once more
        unsigned long t = plat_time_us();
        rgss_free_memory(mrb, 1);
        rgss_load_free_us += plat_time_us() - t;
        rgss_load_frees++;
        r = load_rgi(real, b);
    }
    if (r == 0) {
        b->file = strdup(real);
        b->modified = 0;
        return;
    }
    r = load_png(real, b, allow16);
    if (r == 1) {
        printf("[file] libpng couldn't read %s: %s\n", real, png_err_msg);
        r = load_other(real, b);
    }
    plat_trace_line("  -> %d (%dx%d %s)", r, b->width, b->height, b->tex && plat_tex_is16(b->tex) ? "16-bit" : "32-bit");
    if (r == 2) { // out of memory: free unused cached images and try once more
        printf("[memory] out of memory loading %s, freeing cache\n", path);
        rgss_free_memory(mrb, 1);
        r = load_png(real, b, allow16);
        if (r == 1) r = load_other(real, b);
    }
    if (r == 2) {
        printf("[file] out of memory for %s\n", path);
        plat_report_memory();
        plat_log_commit();
        mrb_raisef(mrb, E_RUNTIME_ERROR, "out of memory loading %s", path);
    }
    if (r != 0) {
        printf("[file] can't decode %s\n", path);
        plat_log_commit();
        mrb_raisef(mrb, E_RUNTIME_ERROR, "failed to load image %s", path);
    }    b->file = strdup(real);
    b->modified = 0;
}

// Bitmap.new(filename) / Bitmap.new(width, height)
static mrb_value bitmap_init(mrb_state *mrb, mrb_value self) {
    Bitmap *b = mrb_calloc(mrb, 1, sizeof *b);
    b->used_frame = rgss_frames_total();
    mrb_data_init(self, b, &rgss_bitmap_type);

    if (mrb_get_argc(mrb) == 1) {
        char *path;
        mrb_get_args(mrb, "z", &path);
        load_image(mrb, b, path);
    } else {
        mrb_int w, h;
        mrb_get_args(mrb, "ii", &w, &h);
        if (w <= 0 || h <= 0) mrb_raisef(mrb, E_ARGUMENT_ERROR, "invalid bitmap size %dx%d", (int)w, (int)h);
        b->width = (int)w;
        b->height = (int)h;
        if ((long)w * h > SPARSE_MIN_PIXELS) return self; // sparse: no pixels until drawn on
        b->tex = plat_tex_create((int)w, (int)h);
        if (!b->tex) { // free unused cached images and try once more
            rgss_free_memory(mrb, 1);
            b->tex = plat_tex_create((int)w, (int)h);
        }
        if (!b->tex) mrb_raisef(mrb, E_RUNTIME_ERROR, "out of memory creating %dx%d bitmap", (int)w, (int)h);
        cover_all(b);
    }
    return self;
}

// --- Simple queries --------------------------------------------------------

static mrb_value bitmap_dispose(mrb_state *mrb, mrb_value self) {
    Bitmap *b = DATA_PTR(self);
    if (b && !b->disposed) {
        release_tex(b);
        b->disposed = 1;
    }
    return mrb_nil_value();
}

static mrb_value bitmap_disposed(mrb_state *mrb, mrb_value self) {
    Bitmap *b = DATA_PTR(self);
    return mrb_bool_value(!b || b->disposed);
}

static mrb_value bitmap_width(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(self_bitmap(mrb, self)->width); }
static mrb_value bitmap_height(mrb_state *mrb, mrb_value self) { return mrb_fixnum_value(self_bitmap(mrb, self)->height); }

static mrb_value bitmap_rect(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    return rgss_rect_new(mrb, 0, 0, b->width, b->height);
}

// --- Filling ---------------------------------------------------------------

// Out of memory while drawing: raise (after one try at freeing cached images).
static uint32_t *write_or_raise(Bitmap *b, int x, int y, int w, int h, int *stride) {
    uint32_t *px = rgss_bitmap_write(b, x, y, w, h, stride);
    if (!px) {
        mrb_state *mrb = rgss_mrb; // (E_RUNTIME_ERROR needs it)
        rgss_free_memory(mrb, 1);
        px = rgss_bitmap_write(b, x, y, w, h, stride);
        if (!px) mrb_raisef(mrb, E_RUNTIME_ERROR, "out of memory drawing on a %dx%d bitmap", b->width, b->height);
    }
    return px;
}

static void fill(Bitmap *b, int x, int y, int w, int h, uint32_t p) {
    if (!clip_to(b, &x, &y, &w, &h)) return;
    if (p == 0) { // clearing: only where there are pixels already
        if (!b->tex) return;
        int x1 = x + w, y1 = y + h;
        if (x < b->rx) x = b->rx;
        if (y < b->ry) y = b->ry;
        if (x1 > b->rx + b->tw) x1 = b->rx + b->tw;
        if (y1 > b->ry + b->th) y1 = b->ry + b->th;
        w = x1 - x;
        h = y1 - y;
        if (w <= 0 || h <= 0) return;
    }
    int stride;
    uint32_t *px = write_or_raise(b, x, y, w, h, &stride);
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
    if ((long)b->width * b->height > SPARSE_MIN_PIXELS && b->tex) { // blank again: drop the pixels
        plat_tex_destroy(b->tex);
        b->tex = NULL;
        b->tw = b->th = 0;
        return self;
    }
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
    uint32_t *px = write_or_raise(b, x, y, w, h, &stride);
    // The colour depends only on the position along the gradient: work it out
    // once per column (or row), in single-precision floats (fast on the PSP).
    int len = vertical ? h : w;
    uint32_t line_buf[256], *line = len <= 256 ? line_buf : malloc((size_t)len * 4);
    if (!line) return self;
    for (int k = 0; k < len; k++) {
        int pos = vertical ? y + k - y0 : x + k - x0;
        float t = span > 1 ? (float)pos / (span - 1) : 0;
        line[k] = PX((int)(c1.red + (float)(c2.red - c1.red) * t), (int)(c1.green + (float)(c2.green - c1.green) * t),
                     (int)(c1.blue + (float)(c2.blue - c1.blue) * t), (int)(c1.alpha + (float)(c2.alpha - c1.alpha) * t));
    }
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) px[j * stride + i] = line[vertical ? j - y : i - x];
    if (line != line_buf) free(line);
    plat_tex_dirty(b->tex);
    return self;
}

// --- Pixels ----------------------------------------------------------------

static mrb_value bitmap_get_pixel(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int x, y;
    mrb_get_args(mrb, "ii", &x, &y);
    if (x < 0 || y < 0 || x >= b->width || y >= b->height) return rgss_color_new(mrb, 0, 0, 0, 0);
    uint32_t p = read_px(b, (int)x, (int)y);
    return rgss_color_new(mrb, PX_R(p), PX_G(p), PX_B(p), PX_A(p));
}

static mrb_value bitmap_set_pixel(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int x, y;
    mrb_value c;
    mrb_get_args(mrb, "iio", &x, &y, &c);
    if (x < 0 || y < 0 || x >= b->width || y >= b->height) return self;
    uint32_t p = color_to_px(rgss_get_color(mrb, c));
    if (p == 0 && read_px(b, (int)x, (int)y) == 0) return self; // stays blank
    int stride;
    write_or_raise(b, (int)x, (int)y, 1, 1, &stride)[y * stride + x] = p;
    plat_tex_dirty(b->tex);
    return self;
}

// --- Copying ---------------------------------------------------------------

// Copies src_rect of src to (dx, dy), scaled to dw x dh (nearest neighbour).
static void blit(Bitmap *dst, int dx, int dy, int dw, int dh,
                 Bitmap *src, RRect sr, int opacity) {
    if (opacity <= 0 || sr.width <= 0 || sr.height <= 0 || dw <= 0 || dh <= 0) return;
    if (opacity > 255) opacity = 255;
    if (!src->tex) return; // nothing drawn on the source: all transparent
    src->used_frame = rgss_frames_total(); // drawn from: still needed (memory.c)
    int cx = dx, cy = dy, cw = dw, ch = dh;
    if (!clip_to(dst, &cx, &cy, &cw, &ch)) return;
    int ss, ds;
    uint32_t *dp = write_or_raise(dst, cx, cy, cw, ch, &ds);
    // (after growing dst: src may be the same bitmap)
    int src16 = plat_tex_is16(src->tex);
    uint32_t *sp = src16 ? NULL : plat_tex_pixels(src->tex, &ss);
    uint16_t *sp16 = src16 ? plat_tex_pixels16(src->tex, &ss) : NULL;
    int sx0 = src->rx, sy0 = src->ry, sx1 = src->rx + src->tw, sy1 = src->ry + src->th;
    if (sp) sp -= (long)sy0 * ss + sx0;
    if (sp16) sp16 -= (long)sy0 * ss + sx0;
    // source column of each destination column, worked out once (a division
    // each); -1 where nothing is drawn
    int *col = malloc((size_t)dw * sizeof(int));
    if (!col) return;
    for (int i = 0; i < dw; i++) {
        int x = dx + i, sx = sr.x + (int)((long)i * sr.width / dw);
        col[i] = (x < 0 || x >= dst->width || sx < sx0 || sx >= sx1) ? -1 : sx;
    }
    for (int j = 0; j < dh; j++) {
        int y = dy + j;
        if (y < 0 || y >= dst->height) continue;
        int sy = sr.y + (int)((long)j * sr.height / dh);
        if (sy < sy0 || sy >= sy1) continue;
        for (int i = 0; i < dw; i++) {
            int x = dx + i, sx = col[i];
            if (sx < 0) continue;
            uint32_t *d = &dp[y * ds + x];
            *d = blend_over(*d, src16 ? plat_px_from16(sp16[sy * ss + sx]) : sp[sy * ss + sx], opacity);
        }
    }
    free(col);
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
// Only the drawn area (grown by the 1-pixel reach) changes: further out
// everything is and stays transparent.
static void box_blur(Bitmap *b) {
    if (!b->tex) return;
    int gx = b->rx - 1, gy = b->ry - 1, gw = b->tw + 2, gh = b->th + 2;
    if (!clip_to(b, &gx, &gy, &gw, &gh)) return;
    int stride;
    uint32_t *px = write_or_raise(b, gx, gy, gw, gh, &stride);
    int ox = b->rx, oy = b->ry, w = b->tw, h = b->th; // the (grown) area
    uint32_t *src = malloc((size_t)w * h * 4);
    if (!src) return;
    for (int y = 0; y < h; y++) memcpy(src + y * w, px + (long)(y + oy) * stride + ox, (size_t)w * 4);
    // Inside pixels (all 9 neighbours in the area) the fast way: each pixel's
    // bytes 0+2 and 1+3 summed as two 16-bit lanes, rows summed once, and the
    // division by 9 as a multiply ((s * 7282) >> 16 == s / 9 for s <= 2295).
    // Same result as the general loop below, which does the edges.
    uint32_t *hs = w >= 3 && h >= 3 ? malloc((size_t)w * 3 * 2 * 4) : NULL; // 3 rows of lane sums
    if (hs) {
        uint32_t *row[3][2];
        for (int k = 0; k < 3; k++) { row[k][0] = hs + (size_t)w * (2 * k); row[k][1] = hs + (size_t)w * (2 * k + 1); }
        for (int y = 0; y < h; y++) {
            uint32_t *s0 = row[y % 3][0], *s1 = row[y % 3][1];
            const uint32_t *in = src + (size_t)y * w;
            for (int x = 1; x < w - 1; x++) {
                uint32_t a = in[x - 1], b = in[x], c = in[x + 1];
                s0[x] = (a & 0x00FF00FF) + (b & 0x00FF00FF) + (c & 0x00FF00FF);
                s1[x] = ((a >> 8) & 0x00FF00FF) + ((b >> 8) & 0x00FF00FF) + ((c >> 8) & 0x00FF00FF);
            }
            if (y < 2) continue;
            int cy = y - 1; // the row now complete
            uint32_t *a0 = row[(y + 1) % 3][0], *a1 = row[(y + 1) % 3][1]; // y-2
            uint32_t *b0 = row[(y + 2) % 3][0], *b1 = row[(y + 2) % 3][1]; // y-1
            uint32_t *out = px + (long)(cy + oy) * stride + ox;
            for (int x = 1; x < w - 1; x++) {
                uint32_t l0 = a0[x] + b0[x] + s0[x], l1 = a1[x] + b1[x] + s1[x];
                uint32_t c0 = ((l0 & 0xFFFF) * 7282) >> 16, c2 = ((l0 >> 16) * 7282) >> 16;
                uint32_t c1 = ((l1 & 0xFFFF) * 7282) >> 16, c3 = ((l1 >> 16) * 7282) >> 16;
                out[x] = c0 | (c1 << 8) | (c2 << 16) | (c3 << 24);
            }
        }
        free(hs);
    }
    for (int y = 0; y < h; y++) {
        int edge_row = !hs || y == 0 || y == h - 1;
        for (int x = 0; x < w; x++) {
            if (!edge_row && x != 0 && x != w - 1) x = w - 1; // (the inside is done)
            int r = 0, g = 0, bl = 0, a = 0, n = 0;
            for (int j = y - 1; j <= y + 1; j++) {
                if (j + oy < 0 || j + oy >= b->height) continue;
                for (int i = x - 1; i <= x + 1; i++) {
                    if (i + ox < 0 || i + ox >= b->width) continue;
                    n++;
                    if (i < 0 || j < 0 || i >= w || j >= h) continue; // outside the area: transparent
                    uint32_t p = src[j * w + i];
                    r += PX_R(p); g += PX_G(p); bl += PX_B(p); a += PX_A(p);
                }
            }
            px[(long)(y + oy) * stride + x + ox] = PX(r / n, g / n, bl / n, a / n);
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
// rotated across `angle` degrees around its centre. Integer math (the PSP
// has no hardware doubles): each copy's source position is stepped along a
// row by fixed-point additions.
static mrb_value bitmap_radial_blur(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int angle, division;
    mrb_get_args(mrb, "ii", &angle, &division);
    angle = clamp_int((int)angle, 0, 360);
    division = clamp_int((int)division, 2, 100);
    if (!b->tex) return self; // blank stays blank
    int stride;
    uint32_t *px = write_or_raise(b, 0, 0, b->width, b->height, &stride);
    int w = b->width, h = b->height;
    uint32_t *src = malloc((size_t)w * h * 4);
    int *acc = malloc((size_t)w * 4 * sizeof(int));
    if (!src || !acc) { free(src); free(acc); return self; }
    for (int y = 0; y < h; y++) memcpy(src + y * w, px + y * stride, (size_t)w * 4);
    float cx = (w - 1) / 2.0f, cy = (h - 1) / 2.0f;
    int32_t cs[100], sn[100]; // 16.16
    for (int k = 0; k < division; k++) {
        float t = ((float)k / (division - 1) - 0.5f) * angle * 3.14159265f / 180.0f;
        cs[k] = (int32_t)(cosf(t) * 65536.0f);
        sn[k] = (int32_t)(sinf(t) * 65536.0f);
    }
    for (int y = 0; y < h; y++) {
        memset(acc, 0, (size_t)w * 4 * sizeof(int));
        for (int k = 0; k < division; k++) {
            // source position for x = 0, +0.5 for rounding; then + (cos, sin) per pixel
            float fx = cx + (0 - cx) * cs[k] / 65536.0f - (y - cy) * sn[k] / 65536.0f + 0.5f;
            float fy = cy + (0 - cx) * sn[k] / 65536.0f + (y - cy) * cs[k] / 65536.0f + 0.5f;
            int32_t sx = (int32_t)(fx * 65536.0f), sy = (int32_t)(fy * 65536.0f);
            for (int x = 0; x < w; x++, sx += cs[k], sy += sn[k]) {
                int ix = sx >> 16, iy = sy >> 16;
                if (ix < 0 || iy < 0 || ix >= w || iy >= h) continue;
                uint32_t p = src[iy * w + ix];
                int *a = acc + x * 4;
                a[0] += PX_R(p); a[1] += PX_G(p); a[2] += PX_B(p); a[3] += PX_A(p);
            }
        }
        int n = (int)division;
        for (int x = 0; x < w; x++) {
            int *a = acc + x * 4;
            px[y * stride + x] = PX(a[0] / n, a[1] / n, a[2] / n, a[3] / n);
        }
    }
    free(src);
    free(acc);
    plat_tex_dirty(b->tex);
    return self;
}

// hue_change(degrees): rotates every pixel's hue (HSV), keeping saturation,
// brightness and alpha. Single-precision floats: the PSP has no hardware
// doubles, and this runs over whole animation sheets.
static mrb_value bitmap_hue_change(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    mrb_int hue;
    mrb_get_args(mrb, "i", &hue);
    int shift = (int)(((hue % 360) + 360) % 360);
    if (shift == 0 || !b->tex) return self;
    int stride; // transparent black has no hue: only the drawn area can change
    uint32_t *px = write_or_raise(b, b->rx, b->ry, b->tw, b->th, &stride);
    // The result only depends on the color: remembered (sheets repeat colors a
    // lot, and the float math below is slow on a PSP). key = rgb + 1, 0 = empty.
    static uint32_t memo_key[4096], memo_val[4096];
    memset(memo_key, 0, sizeof memo_key);
    for (int y = b->ry; y < b->ry + b->th; y++) {
        for (int x = b->rx; x < b->rx + b->tw; x++) {
            uint32_t p = px[y * stride + x];
            uint32_t rgb = p & 0xFFFFFF, slot = (rgb ^ (rgb >> 12)) & 4095;
            if (memo_key[slot] == rgb + 1) {
                px[y * stride + x] = memo_val[slot] | (p & 0xFF000000);
                continue;
            }
            int r = PX_R(p), g = PX_G(p), bl = PX_B(p);
            int mx = r > g ? (r > bl ? r : bl) : (g > bl ? g : bl);
            int mn = r < g ? (r < bl ? r : bl) : (g < bl ? g : bl);
            int d = mx - mn;
            if (d == 0) { // grey: no hue
                memo_key[slot] = rgb + 1;
                memo_val[slot] = rgb;
                continue;
            }
            float h;
            if (mx == r) h = 60.0f * (g - bl) / d;
            else if (mx == g) h = 60.0f * (bl - r) / d + 120;
            else h = 60.0f * (r - g) / d + 240;
            h = fmodf(h + shift + 360.0f, 360.0f);
            // back to RGB with the same max (value) and min
            float hp = h / 60.0f;
            float xfrac = d * (1 - fabsf(fmodf(hp, 2.0f) - 1));
            float rr, gg, bb;
            switch ((int)hp) {
            case 0: rr = d; gg = xfrac; bb = 0; break;
            case 1: rr = xfrac; gg = d; bb = 0; break;
            case 2: rr = 0; gg = d; bb = xfrac; break;
            case 3: rr = 0; gg = xfrac; bb = d; break;
            case 4: rr = xfrac; gg = 0; bb = d; break;
            default: rr = d; gg = 0; bb = xfrac; break;
            }
            uint32_t out = PX((int)(rr + mn + 0.5f), (int)(gg + mn + 0.5f), (int)(bb + mn + 0.5f), 0);
            memo_key[slot] = rgb + 1;
            memo_val[slot] = out;
            px[y * stride + x] = out | (p & 0xFF000000);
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
    Bitmap *b = mrb_calloc(mrb, 1, sizeof *b);
    b->used_frame = rgss_frames_total();
    b->width = src->width;
    b->height = src->height;
    mrb_data_init(self, b, &rgss_bitmap_type);
    if (!src->tex) return self; // a blank sparse bitmap: so is the copy
    b->tex = plat_tex_create(src->tw, src->th);
    if (!b->tex) mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory copying bitmap");
    b->rx = src->rx; b->ry = src->ry; b->tw = src->tw; b->th = src->th;
    int ds;
    uint32_t *dp = pixels(b, &ds);
    int ss; // whole rows at a time (what read_px gives, pixel by pixel)
    if (plat_tex_is16(src->tex)) {
        const uint16_t *sp = plat_tex_pixels16(src->tex, &ss);
        for (int y = 0; y < src->th; y++)
            for (int x = 0; x < src->tw; x++) dp[y * ds + x] = plat_px_from16(sp[y * ss + x]);
    } else {
        const uint32_t *sp = plat_tex_pixels(src->tex, &ss);
        for (int y = 0; y < src->th; y++) memcpy(dp + (long)y * ds, sp + (long)y * ss, (size_t)src->tw * 4);
    }
    plat_tex_dirty(b->tex);
    // A copied Font would otherwise be shared between the two bitmaps.
    return self;
}

// __blank?: true if every pixel is fully transparent (e.g. invisible face
// graphics some games use only as name tags).
static mrb_value bitmap_blank(mrb_state *mrb, mrb_value self) {
    Bitmap *b = self_bitmap(mrb, self);
    for (int y = b->ry; y < b->ry + b->th && b->tex; y++)
        for (int x = b->rx; x < b->rx + b->tw; x++)
            if (PX_A(read_px(b, x, y))) return mrb_false_value();
    return mrb_true_value();
}

// __bytes: memory used by the pixels (for diagnostics).
static mrb_value bitmap_bytes(mrb_state *mrb, mrb_value self) {
    Bitmap *b = DATA_PTR(self);
    if (!b || !b->tex) return mrb_fixnum_value(0);
    return mrb_fixnum_value((mrb_int)b->tw * b->th * (plat_tex_is16(b->tex) ? 2 : 4));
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
    mrb_define_method(mrb, c, "__blank?", bitmap_blank, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "__bytes", bitmap_bytes, MRB_ARGS_NONE());
}
