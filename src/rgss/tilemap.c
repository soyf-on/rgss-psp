// Tilemap: draws an RPG Maker VX Ace map from map_data (a Table x*y*4:
// layers 0-2 hold tile IDs, layer 3 holds shadow bits) using the tileset
// sheets in bitmaps[0..8] (A1, A2, A3, A4, A5, B, C, D, E).
//
// Tile IDs:
//   0-1023      B-E sheets, 256 tiles each (two 8-column halves of 16 rows)
//   1536-1663   A5 sheet, 8 columns
//   2048-8191   autotiles: kind = (id-2048)/48, pattern = (id-2048)%48;
//               each 32x32 tile is built from four 16x16 quarters of the
//               kind's block, chosen by pattern tables
// Tiles whose flag has 0x10 ("star") are drawn above characters, so the
// tilemap draws in two passes: z 0 (below characters) and z 200 (above).
//
// Not implemented yet: flash_data.
#include "rgss.h"

#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/variable.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// What one pass drew last time, in order, relative to its top-left visible
// tile: drawn again shifted by the scroll while nothing it depends on changed
// (building it -- reading every visible tile of 3 layers and working out
// autotile quarters -- was most of the map's drawing time on the PSP).
typedef struct {
    int valid;
    int tx0, ty0, tx1, ty1, step, layers;
    RTable *map, *flags;
    unsigned map_ver, flags_ver;
    void *sheets[9];
    struct { int sheet, start, count; } items[64]; // sheet -1: shadow rects (start/count into shadows)
    int nitems;
    PlatQuad *quads;
    int nq, cap;
    struct { short x, y; } *shadows;
    int ns, scap;
} PassCache;

typedef struct {
    Drawable lower; // z 0: everything except star tiles (plus shadows)
    Drawable upper; // z 200: star tiles
    int disposed, visible, ox, oy;
    int anim;          // frames counted by #update (autotile animation)
    mrb_value bitmaps; // the @bitmaps Array (9 entries)
    RTable *map_data, *flags; // cached from @map_data / @flags
    PassCache cache[2]; // lower, upper
} Tilemap;

#define TILE 32
#define STAR_FLAG 0x10
#define ANIM_INTERVAL 30 // frames per animation step of water/waterfalls

// Autotile quarter tables, in 16px units within the kind's block. Order of
// quarters: top-left, top-right, bottom-left, bottom-right.
static const unsigned char FLOOR_TABLE[48][4][2] = {
    {{2,4},{1,4},{2,3},{1,3}}, {{2,0},{1,4},{2,3},{1,3}}, {{2,4},{3,0},{2,3},{1,3}}, {{2,0},{3,0},{2,3},{1,3}},
    {{2,4},{1,4},{2,3},{3,1}}, {{2,0},{1,4},{2,3},{3,1}}, {{2,4},{3,0},{2,3},{3,1}}, {{2,0},{3,0},{2,3},{3,1}},
    {{2,4},{1,4},{2,1},{1,3}}, {{2,0},{1,4},{2,1},{1,3}}, {{2,4},{3,0},{2,1},{1,3}}, {{2,0},{3,0},{2,1},{1,3}},
    {{2,4},{1,4},{2,1},{3,1}}, {{2,0},{1,4},{2,1},{3,1}}, {{2,4},{3,0},{2,1},{3,1}}, {{2,0},{3,0},{2,1},{3,1}},
    {{0,4},{1,4},{0,3},{1,3}}, {{0,4},{3,0},{0,3},{1,3}}, {{0,4},{1,4},{0,3},{3,1}}, {{0,4},{3,0},{0,3},{3,1}},
    {{2,2},{1,2},{2,3},{1,3}}, {{2,2},{1,2},{2,3},{3,1}}, {{2,2},{1,2},{2,1},{1,3}}, {{2,2},{1,2},{2,1},{3,1}},
    {{2,4},{3,4},{2,3},{3,3}}, {{2,4},{3,4},{2,1},{3,3}}, {{2,0},{3,4},{2,3},{3,3}}, {{2,0},{3,4},{2,1},{3,3}},
    {{2,4},{1,4},{2,5},{1,5}}, {{2,0},{1,4},{2,5},{1,5}}, {{2,4},{3,0},{2,5},{1,5}}, {{2,0},{3,0},{2,5},{1,5}},
    {{0,4},{3,4},{0,3},{3,3}}, {{2,2},{1,2},{2,5},{1,5}}, {{0,2},{1,2},{0,3},{1,3}}, {{0,2},{1,2},{0,3},{3,1}},
    {{2,2},{3,2},{2,3},{3,3}}, {{2,2},{3,2},{2,1},{3,3}}, {{2,4},{3,4},{2,5},{3,5}}, {{2,0},{3,4},{2,5},{3,5}},
    {{0,4},{1,4},{0,5},{1,5}}, {{0,4},{3,0},{0,5},{1,5}}, {{0,2},{3,2},{0,3},{3,3}}, {{0,2},{1,2},{0,5},{1,5}},
    {{0,4},{3,4},{0,5},{3,5}}, {{2,2},{3,2},{2,5},{3,5}}, {{0,2},{3,2},{0,5},{3,5}}, {{0,0},{1,0},{0,1},{1,1}},
};

static const unsigned char WALL_TABLE[16][4][2] = {
    {{2,2},{1,2},{2,1},{1,1}}, {{0,2},{1,2},{0,1},{1,1}}, {{2,0},{1,0},{2,1},{1,1}}, {{0,0},{1,0},{0,1},{1,1}},
    {{2,2},{3,2},{2,1},{3,1}}, {{0,2},{3,2},{0,1},{3,1}}, {{2,0},{3,0},{2,1},{3,1}}, {{0,0},{3,0},{0,1},{3,1}},
    {{2,2},{1,2},{2,3},{1,3}}, {{0,2},{1,2},{0,3},{1,3}}, {{2,0},{1,0},{2,3},{1,3}}, {{0,0},{1,0},{0,3},{1,3}},
    {{2,2},{3,2},{2,3},{3,3}}, {{0,2},{3,2},{0,3},{3,3}}, {{2,0},{3,0},{2,3},{3,3}}, {{0,0},{3,0},{0,3},{3,3}},
};

static const unsigned char WATERFALL_TABLE[4][4][2] = {
    {{2,0},{1,0},{2,1},{1,1}}, {{0,0},{1,0},{0,1},{1,1}}, {{2,0},{3,0},{2,1},{3,1}}, {{0,0},{3,0},{0,1},{3,1}},
};

// A1 kinds: block position in tiles, and how the kind animates.
enum { STATIC, ANIMATED, WATERFALL };
static const struct { unsigned char x, y, type; } A1_KINDS[16] = {
    {0, 0, ANIMATED}, {0, 3, ANIMATED}, {6, 0, STATIC},    {6, 3, STATIC},
    {8, 0, ANIMATED}, {14, 0, WATERFALL}, {8, 3, ANIMATED}, {14, 3, WATERFALL},
    {0, 6, ANIMATED}, {6, 6, WATERFALL},  {8, 6, ANIMATED}, {14, 6, WATERFALL},
    {0, 9, ANIMATED}, {6, 9, WATERFALL},  {8, 9, ANIMATED}, {14, 9, WATERFALL},
};

// --- Quad collection ---------------------------------------------------------
// Quads are gathered per sheet for one layer at a time, then drawn in batches
// (layers must stay in order; within a layer tiles never overlap).

#define MAX_QUADS 4096
static PlatQuad quads[9][MAX_QUADS];
static int nquads[9];

static void add_quad(int sheet, int sx, int sy, int w, int h, int dx, int dy) {
    if (nquads[sheet] >= MAX_QUADS) return;
    quads[sheet][nquads[sheet]++] = (PlatQuad){ (short)sx, (short)sy, (short)w, (short)h, (short)dx, (short)dy };
}

static Bitmap *sheet_bitmap(mrb_state *mrb, Tilemap *t, int i) {
    if (!mrb_array_p(t->bitmaps) || i >= RARRAY_LEN(t->bitmaps)) return NULL;
    mrb_value v = RARRAY_PTR(t->bitmaps)[i];
    Bitmap *b = mrb_data_check_get_ptr(mrb, v, &rgss_bitmap_type);
    return b && b->tex && rgss_bitmap_full(b) ? b : NULL;
}

// The gathered quads, sheet by sheet, into the pass's cache.
static void flush_quads(mrb_state *mrb, Tilemap *t, PassCache *c) {
    for (int i = 0; i < 9; i++) {
        if (!nquads[i]) continue;
        if (sheet_bitmap(mrb, t, i) && c->nitems < 64) {
            if (c->nq + nquads[i] > c->cap) {
                int cap = (c->nq + nquads[i]) * 2;
                PlatQuad *q = realloc(c->quads, (size_t)cap * sizeof *q);
                if (!q) { nquads[i] = 0; continue; }
                c->quads = q;
                c->cap = cap;
            }
            memcpy(c->quads + c->nq, quads[i], (size_t)nquads[i] * sizeof(PlatQuad));
            c->items[c->nitems].sheet = i;
            c->items[c->nitems].start = c->nq;
            c->items[c->nitems].count = nquads[i];
            c->nitems++;
            c->nq += nquads[i];
        }
        nquads[i] = 0;
    }
}

// Adds the four quarters of an autotile from a block at (bx, by) on `sheet`.
static void add_autotile(int sheet, int bx, int by, const unsigned char (*q)[2], int dx, int dy) {
    for (int i = 0; i < 4; i++)
        add_quad(sheet, bx + q[i][0] * 16, by + q[i][1] * 16, 16, 16, dx + (i % 2) * 16, dy + (i / 2) * 16);
}

static void add_tile(Tilemap *t, int id, int dx, int dy) {
    if (id >= 2048 && id < 8192) {
        int kind = (id - 2048) / 48, pat = (id - 2048) % 48;
        if (kind < 16) { // A1: water etc.
            int bx = A1_KINDS[kind].x * TILE, by = A1_KINDS[kind].y * TILE;
            int step = t->anim / ANIM_INTERVAL;
            if (A1_KINDS[kind].type == WATERFALL) {
                by += (step % 3) * TILE;
                add_autotile(0, bx, by, WATERFALL_TABLE[pat & 3], dx, dy);
            } else {
                if (A1_KINDS[kind].type == ANIMATED) {
                    static const int cycle[4] = { 0, 1, 2, 1 };
                    bx += cycle[step % 4] * 2 * TILE;
                }
                add_autotile(0, bx, by, FLOOR_TABLE[pat], dx, dy);
            }
        } else if (kind < 48) { // A2: ground
            int i = kind - 16;
            add_autotile(1, (i % 8) * 2 * TILE, (i / 8) * 3 * TILE, FLOOR_TABLE[pat], dx, dy);
        } else if (kind < 80) { // A3: building walls/roofs
            int i = kind - 48;
            add_autotile(2, (i % 8) * 2 * TILE, (i / 8) * 2 * TILE, WALL_TABLE[pat & 15], dx, dy);
        } else { // A4: walls; rows alternate between top (floor-style) and side (wall-style)
            int i = kind - 80, row = i / 8;
            int bx = (i % 8) * 2 * TILE, by = (row / 2) * 5 * TILE + (row % 2 ? 3 * TILE : 0);
            if (row % 2 == 0) add_autotile(3, bx, by, FLOOR_TABLE[pat], dx, dy);
            else add_autotile(3, bx, by, WALL_TABLE[pat & 15], dx, dy);
        }
    } else if (id >= 1536 && id < 1664) { // A5
        int i = id - 1536;
        add_quad(4, (i % 8) * TILE, (i / 8) * TILE, TILE, TILE, dx, dy);
    } else if (id > 0 && id < 1024) { // B-E
        int n = id % 256;
        add_quad(5 + id / 256, ((n % 8) + (n >= 128 ? 8 : 0)) * TILE, ((n % 128) / 8) * TILE, TILE, TILE, dx, dy);
    }
}

static int is_star(Tilemap *t, int id) {
    return t->flags && id >= 0 && id < t->flags->xsize && (t->flags->data[id] & STAR_FLAG);
}

static void add_shadow(PassCache *c, int x, int y) {
    if (c->ns == c->scap) {
        int cap = c->scap ? c->scap * 2 : 256;
        void *p = realloc(c->shadows, (size_t)cap * sizeof *c->shadows);
        if (!p) return;
        c->shadows = p;
        c->scap = cap;
    }
    c->shadows[c->ns].x = (short)x;
    c->shadows[c->ns].y = (short)y;
    c->ns++;
}

// Builds a pass's draw list (positions relative to tile (tx0, ty0)).
static void build_pass(mrb_state *mrb, Tilemap *t, PassCache *c, int upper, int tx0, int ty0, int tx1, int ty1) {
    RTable *m = t->map_data;
    int layers = m->zsize < 3 ? m->zsize : 3;
    c->nitems = c->nq = c->ns = 0;
    // map column/row of each visible tile, worked out once (wrapping on looping maps)
    static int mxs[256], mys[256];
    for (int tx = tx0; tx <= tx1; tx++) mxs[tx - tx0] = ((tx % m->xsize) + m->xsize) % m->xsize;
    for (int ty = ty0; ty <= ty1; ty++) mys[ty - ty0] = ((ty % m->ysize) + m->ysize) % m->ysize;
    for (int z = 0; z < layers; z++) {
        for (int ty = ty0; ty <= ty1; ty++) {
            int my = mys[ty - ty0];
            for (int tx = tx0; tx <= tx1; tx++) {
                int id = rtable_get(m, mxs[tx - tx0], my, z);
                if (id == 0 || is_star(t, id) != upper) continue;
                add_tile(t, id, (tx - tx0) * TILE, (ty - ty0) * TILE);
            }
        }
        flush_quads(mrb, t, c);
        // Shadows go between layer 1 and layer 2: half-transparent black quarters.
        if (!upper && z == 1 && m->zsize > 3 && c->nitems < 64) {
            int start = c->ns;
            for (int ty = ty0; ty <= ty1; ty++) {
                int my = mys[ty - ty0];
                for (int tx = tx0; tx <= tx1; tx++) {
                    int bits = rtable_get(m, mxs[tx - tx0], my, 3) & 0x0F;
                    for (int q = 0; q < 4; q++)
                        if (bits & (1 << q)) add_shadow(c, (tx - tx0) * TILE + (q % 2) * 16, (ty - ty0) * TILE + (q / 2) * 16);
                }
            }
            if (c->ns > start) {
                c->items[c->nitems].sheet = -1;
                c->items[c->nitems].start = start;
                c->items[c->nitems].count = c->ns - start;
                c->nitems++;
            }
        }
    }
}

// Draws one pass. upper=0: all non-star tiles + shadows; upper=1: star tiles.
static void draw_pass(mrb_state *mrb, Tilemap *t, int off_x, int off_y, int upper) {
    rgss_stage("tilemap");
    RTable *m = t->map_data;
    if (!t->visible || !m || m->xsize <= 0 || m->ysize <= 0) return;
    RRect area;
    Viewport *vp = upper ? t->upper.viewport : t->lower.viewport;
    rgss_viewport_area(vp, &area);
    { // only the part the device shows (the map view is smaller than the game screen)
        RRect vis;
        rgss_visible_area(&vis);
        int x0 = area.x > vis.x ? area.x : vis.x, y0 = area.y > vis.y ? area.y : vis.y;
        int x1 = area.x + area.width < vis.x + vis.width ? area.x + area.width : vis.x + vis.width;
        int y1 = area.y + area.height < vis.y + vis.height ? area.y + area.height : vis.y + vis.height;
        if (x1 <= x0 || y1 <= y0) return;
        area = (RRect){ x0, y0, x1 - x0, y1 - y0 };
    }

    // Visible tile range: screen x of tile tx is off_x + tx*32 - ox.
    int left = area.x - off_x + t->ox, top = area.y - off_y + t->oy;
    int tx0 = left >= 0 ? left / TILE : -((-left + TILE - 1) / TILE);
    int ty0 = top >= 0 ? top / TILE : -((-top + TILE - 1) / TILE);
    int tx1 = (left + area.width + TILE - 1) / TILE, ty1 = (top + area.height + TILE - 1) / TILE;
    if (tx1 - tx0 >= 256) tx1 = tx0 + 255;
    if (ty1 - ty0 >= 256) ty1 = ty0 + 255;

    // rebuilt only when something it depends on changed
    PassCache *c = &t->cache[upper];
    void *sheets[9];
    for (int i = 0; i < 9; i++) sheets[i] = sheet_bitmap(mrb, t, i);
    int step = t->anim / ANIM_INTERVAL;
    int layers = m->zsize;
    if (!c->valid || c->tx0 != tx0 || c->ty0 != ty0 || c->tx1 != tx1 || c->ty1 != ty1 || c->step != step ||
        c->layers != layers || c->map != m || c->map_ver != m->version || c->flags != t->flags ||
        (t->flags && c->flags_ver != t->flags->version) || memcmp(c->sheets, sheets, sizeof sheets)) {
        build_pass(mrb, t, c, upper, tx0, ty0, tx1, ty1);
        c->valid = 1;
        c->tx0 = tx0; c->ty0 = ty0; c->tx1 = tx1; c->ty1 = ty1; c->step = step; c->layers = layers;
        c->map = m; c->map_ver = m->version;
        c->flags = t->flags; c->flags_ver = t->flags ? t->flags->version : 0;
        memcpy(c->sheets, sheets, sizeof sheets);
    }
    int bx = off_x + tx0 * TILE - t->ox, by = off_y + ty0 * TILE - t->oy;
    for (int i = 0; i < c->nitems; i++) {
        if (c->items[i].sheet < 0) {
            for (int k = 0; k < c->items[i].count; k++) {
                int j = c->items[i].start + k;
                plat_fill_rect(bx + c->shadows[j].x, by + c->shadows[j].y, 16, 16, 0x80000000);
            }
        } else {
            Bitmap *b = sheets[c->items[i].sheet];
            if (b) plat_draw_batch(b->tex, c->quads + c->items[i].start, c->items[i].count, 255, PLAT_BLEND_NORMAL, bx, by);
        }
    }
}

static void draw_lower(mrb_state *mrb, Drawable *d, int off_x, int off_y) {
    draw_pass(mrb, (Tilemap *)((char *)d - offsetof(Tilemap, lower)), off_x, off_y, 0);
}

static void mark_tilemap(mrb_state *mrb, Drawable *d) {
    Tilemap *t = (Tilemap *)((char *)d - offsetof(Tilemap, lower));
    for (int i = 0; i < 9; i++) {
        Bitmap *b = sheet_bitmap(mrb, t, i);
        if (b) rgss_mark_bitmap(b);
    }
}

static void draw_upper(mrb_state *mrb, Drawable *d, int off_x, int off_y) {
    draw_pass(mrb, (Tilemap *)((char *)d - offsetof(Tilemap, upper)), off_x, off_y, 1);
}

// --- Ruby methods ----------------------------------------------------------------

static void tilemap_free(mrb_state *mrb, void *p) {
    Tilemap *t = p;
    if (!t->disposed) {
        drawable_unlink(&t->lower);
        drawable_unlink(&t->upper);
    }
    for (int i = 0; i < 2; i++) { free(t->cache[i].quads); free(t->cache[i].shadows); }
    mrb_free(mrb, t);
}

static const struct mrb_data_type tilemap_type = { "Tilemap", tilemap_free };

#define IV(name) mrb_intern_lit(mrb, name)

static Tilemap *get_tm(mrb_state *mrb, mrb_value self) {
    Tilemap *t = mrb_data_get_ptr(mrb, self, &tilemap_type);
    if (!t) mrb_raise(mrb, E_TYPE_ERROR, "uninitialized Tilemap");
    return t;
}

static mrb_value tilemap_init(mrb_state *mrb, mrb_value self) {
    mrb_value viewport = mrb_nil_value();
    mrb_get_args(mrb, "|o", &viewport);
    Tilemap *t = mrb_calloc(mrb, 1, sizeof *t);
    Viewport *vp = rgss_get_viewport(mrb, viewport);
    t->lower.viewport = t->upper.viewport = vp;
    t->lower.z = 0;
    t->upper.z = 200;
    t->visible = 1;
    mrb_data_init(self, t, &tilemap_type);
    t->bitmaps = mrb_ary_new_capa(mrb, 9);
    for (int i = 0; i < 9; i++) mrb_ary_push(mrb, t->bitmaps, mrb_nil_value());
    mrb_iv_set(mrb, self, IV("@bitmaps"), t->bitmaps);
    mrb_iv_set(mrb, self, IV("@viewport"), viewport);
    drawable_link(&t->lower, draw_lower);
    t->lower.mark = mark_tilemap;
    drawable_link(&t->upper, draw_upper);
    return self;
}

static mrb_value tilemap_dispose(mrb_state *mrb, mrb_value self) {
    Tilemap *t = DATA_PTR(self);
    if (t && !t->disposed) {
        t->disposed = 1;
        drawable_unlink(&t->lower);
        drawable_unlink(&t->upper);
    }
    return mrb_nil_value();
}

static mrb_value tilemap_disposed(mrb_state *mrb, mrb_value self) {
    Tilemap *t = DATA_PTR(self);
    return mrb_bool_value(!t || t->disposed);
}

static mrb_value tilemap_update(mrb_state *mrb, mrb_value self) {
    get_tm(mrb, self)->anim++;
    return mrb_nil_value();
}

static mrb_value tilemap_bitmaps(mrb_state *mrb, mrb_value self) {
    return get_tm(mrb, self)->bitmaps;
}

#define TABLE_FIELD(name)                                                      \
    static mrb_value tilemap_get_##name(mrb_state *mrb, mrb_value self) {      \
        get_tm(mrb, self);                                                     \
        return mrb_iv_get(mrb, self, IV("@" #name));                           \
    }                                                                          \
    static mrb_value tilemap_set_##name(mrb_state *mrb, mrb_value self) {      \
        Tilemap *t = get_tm(mrb, self);                                        \
        mrb_value v;                                                           \
        mrb_get_args(mrb, "o", &v);                                            \
        t->name = rgss_get_table(mrb, v, 1);                                   \
        mrb_iv_set(mrb, self, IV("@" #name), v);                               \
        return v;                                                              \
    }
TABLE_FIELD(map_data) TABLE_FIELD(flags)

// flash_data is stored but not drawn yet (TODO).
static mrb_value tilemap_get_flash_data(mrb_state *mrb, mrb_value self) { get_tm(mrb, self); return mrb_iv_get(mrb, self, IV("@flash_data")); }
static mrb_value tilemap_set_flash_data(mrb_state *mrb, mrb_value self) {
    get_tm(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    mrb_iv_set(mrb, self, IV("@flash_data"), v);
    return v;
}

static mrb_value tilemap_get_viewport(mrb_state *mrb, mrb_value self) { get_tm(mrb, self); return mrb_iv_get(mrb, self, IV("@viewport")); }
static mrb_value tilemap_set_viewport(mrb_state *mrb, mrb_value self) {
    Tilemap *t = get_tm(mrb, self);
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    t->lower.viewport = t->upper.viewport = rgss_get_viewport(mrb, v);
    mrb_iv_set(mrb, self, IV("@viewport"), v);
    return v;
}

#define INT_FIELD(name)                                                        \
    static mrb_value tilemap_get_##name(mrb_state *mrb, mrb_value self) {      \
        return mrb_fixnum_value(get_tm(mrb, self)->name);                      \
    }                                                                          \
    static mrb_value tilemap_set_##name(mrb_state *mrb, mrb_value self) {      \
        mrb_int v;                                                             \
        mrb_get_args(mrb, "i", &v);                                            \
        get_tm(mrb, self)->name = (int)v;                                      \
        return mrb_fixnum_value(v);                                            \
    }
INT_FIELD(ox) INT_FIELD(oy)

static mrb_value tilemap_get_visible(mrb_state *mrb, mrb_value self) { return mrb_bool_value(get_tm(mrb, self)->visible); }
static mrb_value tilemap_set_visible(mrb_state *mrb, mrb_value self) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    get_tm(mrb, self)->visible = mrb_test(v);
    return v;
}

void rgss_init_tilemap(mrb_state *mrb) {
    struct RClass *c = mrb_define_class(mrb, "Tilemap", mrb->object_class);
    MRB_SET_INSTANCE_TT(c, MRB_TT_DATA);
    mrb_define_method(mrb, c, "initialize", tilemap_init, MRB_ARGS_OPT(1));
    mrb_define_method(mrb, c, "dispose", tilemap_dispose, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "disposed?", tilemap_disposed, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "update", tilemap_update, MRB_ARGS_NONE());
    mrb_define_method(mrb, c, "bitmaps", tilemap_bitmaps, MRB_ARGS_NONE());
#define ACC(name)                                                              \
    mrb_define_method(mrb, c, #name, tilemap_get_##name, MRB_ARGS_NONE());     \
    mrb_define_method(mrb, c, #name "=", tilemap_set_##name, MRB_ARGS_REQ(1));
    ACC(map_data) ACC(flags) ACC(flash_data) ACC(viewport) ACC(ox) ACC(oy) ACC(visible)
}
