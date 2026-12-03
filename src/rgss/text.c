// Text drawing: Bitmap#draw_text, Bitmap#text_size and Font.exist?, using
// FreeType. Fonts are the .ttf/.otf files in the game's Fonts/ folder; the
// Font object's settings (name, size, bold, colours, ...) live in Ruby
// (ruby/font.rb) and are read here when drawing.
//
// Speed: a font file is read into RAM the first time it's used (FreeType
// would otherwise read the memory stick for every glyph), and rendered glyphs
// are cached.
//
// TODO: check RGSS's exact size/baseline metrics.
#include "rgss.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H
#include FT_TRUETYPE_TABLES_H

#include <mruby/array.h>
#include <mruby/string.h>
#include <mruby/variable.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define FONT_DIR "Fonts"
#define MAX_FACES 16

typedef struct {
    FT_Face face;
    int bold, italic;  // the file's own style
    char path[512];
    int in_memory;     // face re-opened from a RAM copy of the file
    int cur_size;      // last size set with FT_Set_Pixel_Sizes
} FaceEntry;

static FT_Library ft;
static FaceEntry faces[MAX_FACES];
static int face_count;

static void load_fonts(void) {
    if (FT_Init_FreeType(&ft) != 0) {
        fprintf(stderr, "FreeType init failed\n");
        return;
    }
    DIR *dir = opendir(FONT_DIR);
    if (!dir) {
        fprintf(stderr, "no %s folder: text won't be drawn\n", FONT_DIR);
        return;
    }
    struct dirent *e;
    while ((e = readdir(dir)) && face_count < MAX_FACES) {
        const char *ext = strrchr(e->d_name, '.');
        if (!ext || (strcasecmp(ext, ".ttf") && strcasecmp(ext, ".otf") && strcasecmp(ext, ".ttc")))
            continue;
        char path[512];
        snprintf(path, sizeof path, "%s/%s", FONT_DIR, e->d_name);
        FT_Face f;
        if (FT_New_Face(ft, path, 0, &f) != 0) {
            fprintf(stderr, "can't load font %s\n", path);
            continue;
        }
        FaceEntry *fe = &faces[face_count++];
        *fe = (FaceEntry){ f, (f->style_flags & FT_STYLE_FLAG_BOLD) != 0,
                           (f->style_flags & FT_STYLE_FLAG_ITALIC) != 0, "", 0, 0 };
        snprintf(fe->path, sizeof fe->path, "%s", path);
    }
    closedir(dir);
}

// Switches a face to a RAM copy of its file (once, when first drawn with).
static void face_to_memory(FaceEntry *fe) {
    if (fe->in_memory) return;
    fe->in_memory = 1;
    FILE *f = fopen(fe->path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = n > 0 ? malloc((size_t)n) : NULL; // kept for the face's lifetime
    if (buf && fread(buf, 1, (size_t)n, f) == (size_t)n) {
        FT_Face mem;
        if (FT_New_Memory_Face(ft, buf, n, 0, &mem) == 0) {
            FT_Done_Face(fe->face);
            fe->face = mem;
            fe->cur_size = 0;
            buf = NULL;
        }
    }
    free(buf);
    fclose(f);
}

// RGSS draws text with Windows GDI, where a font size is the cell height:
// usWinAscent + usWinDescent (OS/2 table), not the em size. So VL Gothic
// "24" has 20 px glyphs. With the em rounded to whole pixels and FreeType's
// default hinting, text_size widths and draw_text pixel extents match the
// original engine (checked against RGSS301 under Wine).
static long win_cell(FT_Face f, long *ascent, long *descent) {
    TT_OS2 *os2 = FT_Get_Sfnt_Table(f, FT_SFNT_OS2);
    if (os2 && os2->usWinAscent + os2->usWinDescent > 0) {
        *ascent = os2->usWinAscent;
        *descent = os2->usWinDescent;
    } else {
        *ascent = f->ascender;
        *descent = -f->descender;
    }
    return *ascent + *descent;
}

// Text height as GDI reports it (text_size): ascent and descent rounded separately.
static int gdi_height(FaceEntry *fe, int size) {
    long asc, desc, cell = win_cell(fe->face, &asc, &desc);
    return (int)((double)size * asc / cell + 0.5) + (int)((double)size * desc / cell + 0.5);
}

// The em size follows from that rounded height (e.g. VL Gothic 16 -> height
// 15 -> 12 px em, as the original engine does).
static void face_set_size(FaceEntry *fe, int size) {
    if (fe->cur_size == size) return;
    fe->cur_size = size;
    FT_Face f = fe->face;
    long asc, desc, cell = win_cell(f, &asc, &desc);
    long em = (long)((double)gdi_height(fe, size) * f->units_per_EM / cell + 0.5);
    FT_Set_Char_Size(f, 0, (FT_F26Dot6)(em << 6), 72, 72);
}

// Best face for one family name: exact style first, then any style of that family.
static FaceEntry *find_family(const char *name, int bold, int italic) {
    FaceEntry *any = NULL;
    for (int i = 0; i < face_count; i++) {
        if (!faces[i].face->family_name || strcasecmp(faces[i].face->family_name, name) != 0) continue;
        if (faces[i].bold == bold && faces[i].italic == italic) return &faces[i];
        if (!any || (!faces[i].bold && !faces[i].italic)) any = &faces[i];
    }
    return any;
}

// Font#name may be a String or an Array of fallbacks. If none is installed,
// use the first font found so text still shows.
static FaceEntry *find_face(mrb_state *mrb, mrb_value name, int bold, int italic) {
    if (mrb_array_p(name)) {
        for (mrb_int i = 0; i < RARRAY_LEN(name); i++) {
            mrb_value n = mrb_ary_ref(mrb, name, i);
            if (!mrb_string_p(n)) continue;
            FaceEntry *f = find_family(mrb_str_to_cstr(mrb, n), bold, italic);
            if (f) return f;
        }
    } else if (mrb_string_p(name)) {
        FaceEntry *f = find_family(mrb_str_to_cstr(mrb, name), bold, italic);
        if (f) return f;
    }
    return face_count ? &faces[0] : NULL;
}

// --- Font settings ---------------------------------------------------------

typedef struct {
    FaceEntry *fe;
    int size, bold, italic, outline, shadow;
    RColor color, out_color;
} FontSpec;

static mrb_value ivar(mrb_state *mrb, mrb_value obj, const char *name) {
    return mrb_iv_get(mrb, obj, mrb_intern_cstr(mrb, name));
}

static void read_font(mrb_state *mrb, mrb_value bitmap, FontSpec *fs) {
    mrb_value font = mrb_funcall(mrb, bitmap, "font", 0);
    fs->size = (int)mrb_as_int(mrb, ivar(mrb, font, "@size"));
    if (fs->size < 1) fs->size = 1;
    fs->bold = mrb_test(ivar(mrb, font, "@bold"));
    fs->italic = mrb_test(ivar(mrb, font, "@italic"));
    fs->outline = mrb_test(ivar(mrb, font, "@outline"));
    fs->shadow = mrb_test(ivar(mrb, font, "@shadow"));
    fs->color = *rgss_get_color(mrb, ivar(mrb, font, "@color"));
    fs->out_color = *rgss_get_color(mrb, ivar(mrb, font, "@out_color"));
    fs->fe = find_face(mrb, ivar(mrb, font, "@name"), fs->bold, fs->italic);
    if (fs->fe) {
        face_to_memory(fs->fe);
        face_set_size(fs->fe, fs->size);
    }
}

// --- Layout ----------------------------------------------------------------

// Decodes one UTF-8 character; invalid bytes come back as '?'.
static unsigned utf8_next(const unsigned char **p, const unsigned char *end) {
    const unsigned char *s = *p;
    unsigned c = *s++;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (c >= 0x80 && extra == 0) { *p = s; return '?'; }
    if (extra) c &= 0x3F >> extra;
    while (extra-- > 0) {
        if (s >= end || (*s & 0xC0) != 0x80) { *p = s; return '?'; }
        c = (c << 6) | (*s++ & 0x3F);
    }
    *p = s;
    return c;
}

// Loads and renders one glyph, applying synthetic bold/italic when the face
// doesn't have that style itself.
static FT_GlyphSlot render_glyph(const FontSpec *fs, unsigned ch) {
    FT_Face f = fs->fe->face;
    if (FT_Load_Char(f, ch, FT_LOAD_DEFAULT) != 0) return NULL;
    if (fs->italic && !fs->fe->italic) FT_GlyphSlot_Oblique(f->glyph);
    if (fs->bold && !fs->fe->bold) FT_GlyphSlot_Embolden(f->glyph);
    if (FT_Render_Glyph(f->glyph, FT_RENDER_MODE_NORMAL) != 0) return NULL;
    return f->glyph;
}

// --- Glyph cache ---------------------------------------------------------------
// Direct-mapped: each (font, size, style, character) has one slot.

typedef struct {
    FaceEntry *fe;
    unsigned ch;
    unsigned short size;
    unsigned char bold, italic, used;
    short left, top, advance;
    unsigned short w, h;
    unsigned char *bmp; // w*h coverage values
} Glyph;

#define GLYPH_SLOTS 2048
static Glyph glyph_cache[GLYPH_SLOTS];

static const Glyph *get_glyph(const FontSpec *fs, unsigned ch) {
    unsigned h = (ch * 2654435761u) ^ ((unsigned)fs->size * 40503u) ^ ((unsigned)(fs->fe - faces) << 3) ^
                 ((unsigned)fs->bold << 1) ^ (unsigned)fs->italic;
    Glyph *g = &glyph_cache[h & (GLYPH_SLOTS - 1)];
    if (g->used && g->ch == ch && g->fe == fs->fe && g->size == fs->size && g->bold == fs->bold &&
        g->italic == fs->italic) {
        rgss_perf.glyph_hits++;
        return g;
    }
    rgss_perf.glyph_renders++;
    face_set_size(fs->fe, fs->size);
    FT_GlyphSlot slot = render_glyph(fs, ch);
    if (!slot) return NULL;
    FT_Bitmap *bm = &slot->bitmap;
    free(g->bmp);
    g->bmp = bm->width && bm->rows ? malloc((size_t)bm->width * bm->rows) : NULL;
    if (g->bmp)
        for (unsigned r = 0; r < bm->rows; r++)
            memcpy(g->bmp + r * bm->width, bm->buffer + r * bm->pitch, bm->width);
    *g = (Glyph){ fs->fe, ch, (unsigned short)fs->size, (unsigned char)fs->bold, (unsigned char)fs->italic, 1,
                  (short)slot->bitmap_left, (short)slot->bitmap_top, (short)(slot->advance.x >> 6),
                  g->bmp ? (unsigned short)bm->width : 0, g->bmp ? (unsigned short)bm->rows : 0, g->bmp };
    return g;
}

static int line_height(const FontSpec *fs) {
    FT_Size_Metrics *m = &fs->fe->face->size->metrics;
    return (int)((m->ascender - m->descender) >> 6);
}

static int text_width(const FontSpec *fs, const char *s, size_t len) {
    const unsigned char *p = (const unsigned char *)s, *end = p + len;
    int w = 0;
    while (p < end) {
        const Glyph *g = get_glyph(fs, utf8_next(&p, end));
        if (g) w += g->advance;
    }
    return w;
}

// Renders the string's coverage (0-255 per pixel) into a w x h buffer,
// starting at (pen_x, baseline).
static void render_mask(const FontSpec *fs, const char *s, size_t len,
                        unsigned char *mask, int w, int h, int pen_x, int baseline) {
    const unsigned char *p = (const unsigned char *)s, *end = p + len;
    while (p < end) {
        const Glyph *g = get_glyph(fs, utf8_next(&p, end));
        if (!g) continue;
        int gx = pen_x + g->left, gy = baseline - g->top;
        for (int row = 0; row < g->h; row++) {
            int y = gy + row;
            if (y < 0 || y >= h) continue;
            for (int col = 0; col < g->w; col++) {
                int x = gx + col;
                if (x < 0 || x >= w) continue;
                unsigned char v = g->bmp[row * g->w + col];
                unsigned char *m = &mask[y * w + x];
                if (v > *m) *m = v;
            }
        }
        pen_x += g->advance;
    }
}

// Blends a coverage mask onto the bitmap in one colour. The mask is mw wide
// and gets squeezed horizontally into dw pixels (RGSS shrinks text that's
// too wide instead of cutting it off).
static void blend_mask(Bitmap *b, const unsigned char *mask, int mw, int mh,
                       int dx, int dy, int dw, const RColor *c) {
    int stride;
    uint32_t *px = plat_tex_pixels(b->tex, &stride);
    uint32_t col = PX((int)c->red, (int)c->green, (int)c->blue, 0);
    for (int y = 0; y < mh; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= b->height) continue;
        for (int x = 0; x < dw; x++) {
            int tx = dx + x;
            if (tx < 0 || tx >= b->width) continue;
            int m = mask[y * mw + (dw == mw ? x : (int)((long)x * mw / dw))];
            if (!m) continue;
            uint32_t src = col | ((uint32_t)(m * (int)c->alpha / 255) << 24);
            px[ty * stride + tx] = blend_over(px[ty * stride + tx], src, 255);
        }
    }
}

// --- Ruby methods ------------------------------------------------------------

// draw_text(x, y, w, h, text[, align]) / draw_text(rect, text[, align])
// align: 0 left, 1 center, 2 right. Text is vertically centred in the box.
static mrb_value bitmap_draw_text(mrb_state *mrb, mrb_value self) {
    Bitmap *b = rgss_get_bitmap(mrb, self, 0);
    mrb_value *argv;
    mrb_int argc;
    mrb_get_args(mrb, "*", &argv, &argc);

    RRect r;
    int n;
    if (argc >= 2 && mrb_data_check_get_ptr(mrb, argv[0], &rgss_rect_type)) {
        r = *(RRect *)DATA_PTR(argv[0]);
        n = 1;
    } else if (argc >= 5) {
        r = (RRect){ (int)mrb_as_int(mrb, argv[0]), (int)mrb_as_int(mrb, argv[1]),
                     (int)mrb_as_int(mrb, argv[2]), (int)mrb_as_int(mrb, argv[3]) };
        n = 4;
    } else {
        mrb_raise(mrb, E_ARGUMENT_ERROR, "wrong number of arguments");
    }
    mrb_value str = mrb_obj_as_string(mrb, argv[n]);
    int align = argc > n + 1 ? (int)mrb_as_int(mrb, argv[n + 1]) : 0;

    FontSpec fs;
    read_font(mrb, self, &fs);
    if (!fs.fe || RSTRING_LEN(str) == 0 || r.width <= 0 || r.height <= 0) return self;
    const char *s = RSTRING_PTR(str);
    size_t len = (size_t)RSTRING_LEN(str);

    int tw = text_width(&fs, s, len);
    if (tw <= 0) return self;
    int lh = line_height(&fs);
    int ascent = (int)(fs.fe->face->size->metrics.ascender >> 6);

    // Mask with a 1 px border so the outline fits around the glyphs.
    int mw = tw + 2, mh = lh + 2;
    unsigned char *mask = calloc((size_t)mw * mh, 1);
    if (!mask) mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory drawing text");
    render_mask(&fs, s, len, mask, mw, mh, 1, 1 + ascent);

    int dw = mw <= r.width + 2 ? mw : r.width; // squeeze if too wide (fits the box like RGSS)
    int dx = r.x - 1;
    if (dw == mw) {
        if (align == 1) dx += (r.width - tw) / 2;
        else if (align == 2) dx += r.width - tw;
    }
    int dy = r.y - 1 + (r.height - lh) / 2;

    if (fs.shadow) {
        RColor sh = { 0, 0, 0, fs.color.alpha };
        blend_mask(b, mask, mw, mh, dx + 1, dy + 1, dw, &sh);
    }
    if (fs.outline) {
        // Outline = the glyph mask grown by 1 px in every direction.
        unsigned char *grown = calloc((size_t)mw * mh, 1);
        if (grown) {
            for (int y = 0; y < mh; y++)
                for (int x = 0; x < mw; x++) {
                    int m = 0;
                    for (int j = y - 1; j <= y + 1; j++)
                        for (int i = x - 1; i <= x + 1; i++)
                            if (i >= 0 && j >= 0 && i < mw && j < mh && mask[j * mw + i] > m)
                                m = mask[j * mw + i];
                    grown[y * mw + x] = (unsigned char)m;
                }
            blend_mask(b, grown, mw, mh, dx, dy, dw, &fs.out_color);
            free(grown);
        }
    }
    blend_mask(b, mask, mw, mh, dx, dy, dw, &fs.color);
    free(mask);
    plat_tex_dirty(b->tex);
    return self;
}

// text_size(str) -> Rect(0, 0, width, height)
static mrb_value bitmap_text_size(mrb_state *mrb, mrb_value self) {
    rgss_get_bitmap(mrb, self, 0);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    mrb_value str = mrb_obj_as_string(mrb, v);
    FontSpec fs;
    read_font(mrb, self, &fs);
    if (!fs.fe) return rgss_rect_new(mrb, 0, 0, 0, 0);
    return rgss_rect_new(mrb, 0, 0, text_width(&fs, RSTRING_PTR(str), (size_t)RSTRING_LEN(str)),
                         gdi_height(fs.fe, fs.size));
}

// Font.exist?(name)
static mrb_value font_exist(mrb_state *mrb, mrb_value self) {
    char *name;
    mrb_get_args(mrb, "z", &name);
    return mrb_bool_value(find_family(name, 0, 0) != NULL);
}

void rgss_init_text(mrb_state *mrb) {
    load_fonts();
    struct RClass *bitmap = mrb_class_get(mrb, "Bitmap");
    mrb_define_method(mrb, bitmap, "draw_text", bitmap_draw_text, MRB_ARGS_ANY());
    mrb_define_method(mrb, bitmap, "text_size", bitmap_text_size, MRB_ARGS_REQ(1));
    struct RClass *font = mrb_define_class(mrb, "Font", mrb->object_class);
    mrb_define_class_method(mrb, font, "exist?", font_exist, MRB_ARGS_REQ(1));
}
