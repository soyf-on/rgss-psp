// Native versions of hot default-script methods, for ruby/speedups.rb:
//   - Game_Map's event searches (events_xy and friends)
//   - Game_CharacterBase#screen_x / screen_y and Game_Event#near_the_screen?,
//     with Game_Map#adjust_x / adjust_y folded in
//
// They read instance variables directly instead of calling methods, but only
// while each method involved is still the original from the default scripts
// (recorded with __rgss_note_original when that script ran). If anything was
// changed (by a later script, or for one object's class), or a value isn't a
// plain number, they call the methods normally, so the results are always
// the same as the Ruby code's, including Integer vs Float.
#include "rgss.h"

#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/hash.h>
#include <mruby/proc.h>
#include <mruby/string.h>
#include <mruby/variable.h>
#include <mruby/internal.h>
#include <mruby/object.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- Instance variable reads ---------------------------------------------------
// mrb_iv_get looks a variable up through the object's "shape" every time,
// and for objects with many variables (characters have dozens) that goes
// through a big hash table, which is slow on the PSP's small CPU cache. Each
// read site here remembers where the variable was for the last shape seen,
// like the VM's own inline caches would.
typedef struct { const mrb_iv_shape *shape; mrb_sym sym; int idx; } IvSite;

static inline mrb_value ivget_site(mrb_state *mrb, mrb_value obj, mrb_sym sym, IvSite *site) {
    if (mrb_type(obj) == MRB_TT_OBJECT) {
        struct RObject *o = mrb_obj_ptr(obj);
        if (MRB_OBJ_SHAPED_P(o) && o->iv) {
            mrb_shaped_iv *siv = (mrb_shaped_iv *)o->iv;
            int idx;
            if (site->shape == siv->shape && site->sym == sym) {
                idx = site->idx;
            } else {
                idx = mrb_shape_lookup(mrb, siv->shape, sym);
                site->shape = siv->shape;
                site->sym = sym;
                site->idx = idx;
            }
            if (idx < 0) return mrb_nil_value();
            mrb_value v = siv->values[idx];
            return mrb_undef_p(v) ? mrb_nil_value() : v;
        }
    }
    return mrb_iv_get(mrb, obj, sym);
}
#define IVGET(mrb, obj, sym) ({ static IvSite site_; ivget_site(mrb, obj, sym, &site_); })

// --- Recorded original methods -------------------------------------------

enum {
    O_POS, O_POS_NT, O_STARTING,                        // Game_CharacterBase / Game_Event
    O_ADJ_X, O_ADJ_Y, O_LOOP_H, O_LOOP_V,               // Game_Map
    O_GM_W, O_GM_H, O_TILE_X, O_TILE_Y,                 // Game_Map
    O_SHIFT_Y, O_JUMP_H, O_OBJ_CHAR,                    // Game_CharacterBase
    O_MAP_W, O_MAP_H, O_MAP_SCROLL,                     // RPG::Map
    O_GFX_W, O_GFX_H,                                   // Graphics
    // Game_CharacterBase attribute readers
    A_TILE_ID, A_CHAR_NAME, A_CHAR_INDEX, A_PATTERN, A_DIRECTION, A_OPACITY, A_BLEND, A_BUSH, A_TRANSPARENT,
    O_SRC_RECT,                                         // Sprite#src_rect
    // Sprite_Character#update and what it calls
    O_SPR_UPDATE, O_SB_UPDATE, O_SB_UPDATE_ANIM, O_SB_ANIM_P,
    O_SC_UPDATE_BITMAP, O_SC_UPDATE_BALLOON, O_SC_SETUP_EFFECT, O_SC_UPDATE_POS, O_SP1_UPDATE_POS, O_MOVE_ANIM,
    O_SCREEN_Z, O_SCREEN_Z_REGION, A_ANIM_ID, A_BALLOON_ID,
    O_SET_X, O_SET_Y, O_SET_Z, O_SET_OPACITY, O_SET_BLEND, O_SET_BUSH, O_SET_VISIBLE, O_RECT_SET,
    // Game_CharacterBase#update and what it calls
    O_GCB_UPDATE_ANIM, O_GCB_ANIME_COUNT, O_MOVING, O_JUMPING, O_RMS, O_RMS_8DIR, O_DASH,
    O_GCB_UPDATE_STOP, O_GC_UPDATE_STOP, O_GE_UPDATE_STOP, O_VAR_GET,
    O_ALIVE_MEMBERS,
    O_COUNT
};
static const char *const slot_names[O_COUNT] = {
    "pos?", "pos_nt?", "starting",
    "adjust_x", "adjust_y", "loop_horizontal?", "loop_vertical?",
    "width", "height", "screen_tile_x", "screen_tile_y",
    "shift_y", "jump_height", "object_character?",
    "map_width", "map_height", "map_scroll_type",
    "gfx_width", "gfx_height",
    "tile_id", "character_name", "character_index", "pattern", "direction", "opacity", "blend_type",
    "bush_depth", "transparent", "src_rect",
    "sprite_update", "sb_update", "update_animation", "animation?",
    "update_bitmap", "update_balloon", "setup_new_effect", "sc_update_position", "sp1_update_position", "move_animation",
    "screen_z", "screen_z_region", "animation_id", "balloon_id",
    "x=", "y=", "z=", "opacity=", "blend_type=", "bush_depth=", "visible=", "rect_set",
    "update_animation_c", "update_anime_count", "moving?", "jumping?", "real_move_speed", "real_move_speed_8dir", "dash?",
    "gcb_update_stop", "gc_update_stop", "ge_update_stop", "variables_get",
    "alive_members",
};
static mrb_method_t orig[O_COUNT];
static mrb_bool have[O_COUNT];
static mrb_sym orig_mid[O_COUNT]; // the method's name

// The proc an alias stands for (aliases of Ruby methods are wrapper procs).
static const struct RProc *resolve(mrb_method_t m) {
    const struct RProc *p = MRB_METHOD_PROC(m);
    return p && MRB_PROC_ALIAS_P(p) ? p->upper : p;
}

static mrb_bool same_method(mrb_method_t a, mrb_method_t b) {
    if (MRB_METHOD_UNDEF_P(a) || MRB_METHOD_UNDEF_P(b)) return FALSE;
    if (MRB_METHOD_FUNC_P(a) != MRB_METHOD_FUNC_P(b)) return FALSE;
    return MRB_METHOD_FUNC_P(a) ? MRB_METHOD_FUNC(a) == MRB_METHOD_FUNC(b) : resolve(a) == resolve(b);
}

// __rgss_note_original(klass, :name, "slot" = name): remembers klass's
// current method for that slot. The first recording wins.
static mrb_value note_original(mrb_state *mrb, mrb_value self) {
    struct RClass *c;
    mrb_sym name;
    const char *slot = NULL;
    mrb_get_args(mrb, "cn|z", &c, &name, &slot);
    if (!slot) slot = mrb_sym_name(mrb, name);
    for (int i = 0; i < O_COUNT; i++) {
        if (strcmp(slot, slot_names[i]) != 0) continue;
        if (have[i]) return mrb_false_value();
        mrb_method_t m = mrb_method_search_vm(mrb, &c, name);
        if (MRB_METHOD_UNDEF_P(m)) return mrb_false_value();
        // Kept alive, so its address can't be reused by a later method.
        if (!MRB_METHOD_FUNC_P(m) && MRB_METHOD_PROC(m))
            mrb_gc_register(mrb, mrb_obj_value((struct RProc *)MRB_METHOD_PROC(m)));
        orig[i] = m;
        orig_mid[i] = name;
        have[i] = TRUE;
        return mrb_true_value();
    }
    mrb_raisef(mrb, E_ARGUMENT_ERROR, "unknown speedup slot %s", slot);
    return mrb_nil_value();
}

// True if obj's method for `slot` is still the recorded original. The answer
// is remembered per slot for the last class asked about, until any method
// anywhere changes (mrb_method_gen, bumped by mruby on every such change).
static struct RClass *ok_class[O_COUNT];
static uint32_t ok_gen[O_COUNT];
static mrb_bool ok_result[O_COUNT];

static mrb_bool is_original(mrb_state *mrb, mrb_value obj, int slot) {
    if (!have[slot] || mrb_immediate_p(obj)) return FALSE;
    struct RClass *c = mrb_class(mrb, obj), *k = c;
    if (ok_class[slot] == k && ok_gen[slot] == mrb_method_gen) return ok_result[slot];
    mrb_bool r = same_method(mrb_method_search_vm(mrb, &c, orig_mid[slot]), orig[slot]);
    ok_class[slot] = k;
    ok_gen[slot] = mrb_method_gen;
    ok_result[slot] = r;
    return r;
}

// --- Numbers with Ruby's Integer/Float rules -------------------------------

// (mrb_float: the same precision as Ruby's Floats, so results match exactly)
typedef struct { mrb_bool is_int; mrb_int i; mrb_float f; } Num;

static mrb_bool to_num(mrb_value v, Num *n) {
    if (mrb_integer_p(v)) { n->is_int = TRUE; n->i = mrb_integer(v); n->f = (mrb_float)n->i; return TRUE; }
    if (mrb_float_p(v)) { n->is_int = FALSE; n->i = 0; n->f = mrb_float(v); return TRUE; }
    return FALSE;
}
static Num num_int(mrb_int i) { Num n = { TRUE, i, (mrb_float)i }; return n; }
static Num num_add(Num a, Num b) {
    if (a.is_int && b.is_int) return num_int(a.i + b.i);
    Num n = { FALSE, 0, a.f + b.f }; return n;
}
static Num num_sub(Num a, Num b) {
    if (a.is_int && b.is_int) return num_int(a.i - b.i);
    Num n = { FALSE, 0, a.f - b.f }; return n;
}
static Num num_mul(Num a, Num b) {
    if (a.is_int && b.is_int) return num_int(a.i * b.i);
    Num n = { FALSE, 0, a.f * b.f }; return n;
}
static mrb_int int_div(mrb_int a, mrb_int b) { // Ruby's floor division (b > 0 here)
    mrb_int q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) q--;
    return q;
}
static mrb_bool num_lt(Num a, Num b) { return (a.is_int && b.is_int) ? a.i < b.i : a.f < b.f; }
static mrb_bool num_le(Num a, Num b) { return (a.is_int && b.is_int) ? a.i <= b.i : a.f <= b.f; }
static mrb_value num_value(mrb_state *mrb, Num n) {
    return n.is_int ? mrb_int_value(mrb, n.i) : mrb_float_value(mrb, n.f);
}

static mrb_sym sym_x, sym_y, sym_through, sym_starting_iv, sym_real_x, sym_real_y, sym_display_x,
    sym_display_y, sym_map, sym_width, sym_height, sym_scroll_type, sym_tile_id, sym_character_name,
    sym_jump_count, sym_jump_peak, sym_game_map, sym_ruby_screen_x, sym_ruby_screen_y,
    sym_ruby_near_the_screen;

static mrb_bool iv_num(mrb_state *mrb, mrb_value obj, mrb_sym iv, Num *n) {
    return to_num(IVGET(mrb, obj, iv), n);
}

// Graphics.width / height (the C functions' values).
static mrb_bool graphics_size(mrb_state *mrb, int slot, mrb_int *out) {
    static struct RClass *graphics;
    if (!graphics) graphics = mrb_module_get(mrb, "Graphics");
    mrb_value g = mrb_obj_value(graphics);
    if (!is_original(mrb, g, slot)) return FALSE;
    *out = slot == O_GFX_W ? plat_game_w : plat_game_h;
    return TRUE;
}

// $game_map.adjust_x(x) / adjust_y(y), if everything it uses is original.
static mrb_bool adjust(mrb_state *mrb, mrb_value gm, Num x, int vertical, Num *out) {
    if (!is_original(mrb, gm, vertical ? O_ADJ_Y : O_ADJ_X) || !is_original(mrb, gm, vertical ? O_LOOP_V : O_LOOP_H))
        return FALSE;
    mrb_value map = IVGET(mrb, gm, sym_map);
    if (!is_original(mrb, map, O_MAP_SCROLL)) return FALSE;
    mrb_value st = IVGET(mrb, map, sym_scroll_type);
    Num d;
    if (!mrb_integer_p(st) || !iv_num(mrb, gm, vertical ? sym_display_y : sym_display_x, &d)) return FALSE;
    mrb_int s = mrb_integer(st);
    mrb_bool loop = vertical ? (s == 1 || s == 3) : (s == 2 || s == 3);
    if (loop) {
        // x < @display_x - (width - screen_tile_x) / 2  ?  x - @display_x + @map.width
        int sz = vertical ? O_GM_H : O_GM_W, msz = vertical ? O_MAP_H : O_MAP_W;
        mrb_int g;
        mrb_value mw = IVGET(mrb, map, vertical ? sym_height : sym_width);
        if (!is_original(mrb, gm, sz) || !is_original(mrb, map, msz) || !mrb_integer_p(mw) ||
            !is_original(mrb, gm, vertical ? O_TILE_Y : O_TILE_X) ||
            !graphics_size(mrb, vertical ? O_GFX_H : O_GFX_W, &g))
            return FALSE;
        mrb_int tiles = int_div(g, 32);
        Num thr = num_sub(d, num_int(int_div(mrb_integer(mw) - tiles, 2)));
        if (num_lt(x, thr)) {
            *out = num_add(num_sub(x, d), num_int(mrb_integer(mw)));
            return TRUE;
        }
    }
    *out = num_sub(x, d);
    return TRUE;
}

// Desktop testing: RGSS_CHECK_NATIVE=1 also runs the Ruby original on every
// call and logs any difference (value or Integer/Float type).
static int check_native = -1;
static long checks, fast_hits, mismatches;
static mrb_value checked(mrb_state *mrb, mrb_value self, mrb_value fast, mrb_bool was_fast, mrb_sym ruby,
                         mrb_int argc, const mrb_value *argv) {
    if (was_fast) fast_hits++;
    if (check_native < 0) {
#ifdef PSP
        check_native = 0;
#else
        check_native = getenv("RGSS_CHECK_NATIVE") != NULL;
#endif
    }
    if (!check_native || !was_fast) return fast;
    mrb_value slow = mrb_funcall_argv(mrb, self, ruby, argc, argv);
    checks++;
    if (!mrb_eql(mrb, fast, slow) && ++mismatches <= 20) {
        mrb_value a = mrb_inspect(mrb, fast), b = mrb_inspect(mrb, slow);
        printf("[native check] %s: native %s, ruby %s\n", mrb_sym_name(mrb, ruby), RSTRING_PTR(a), RSTRING_PTR(b));
    }
    if (checks % 200000 == 0)
        printf("[native check] %ld checked, %ld mismatches, %ld fast\n", checks, mismatches, fast_hits);
    return fast;
}

// Game_CharacterBase#screen_x: $game_map.adjust_x(@real_x) * 32 + 16
static mrb_value screen_x(mrb_state *mrb, mrb_value self) {
    mrb_value gm = mrb_gv_get(mrb, sym_game_map);
    Num rx, a;
    if (iv_num(mrb, self, sym_real_x, &rx) && adjust(mrb, gm, rx, 0, &a))
        return checked(mrb, self, num_value(mrb, num_add(num_mul(a, num_int(32)), num_int(16))), TRUE,
                       sym_ruby_screen_x, 0, NULL);
    return mrb_funcall_argv(mrb, self, sym_ruby_screen_x, 0, NULL);
}

// Game_CharacterBase#screen_y:
//   $game_map.adjust_y(@real_y) * 32 + 32 - shift_y - jump_height
static mrb_value screen_y(mrb_state *mrb, mrb_value self) {
    mrb_value gm = mrb_gv_get(mrb, sym_game_map);
    Num ry, a;
    if (iv_num(mrb, self, sym_real_y, &ry) && adjust(mrb, gm, ry, 1, &a) &&
        is_original(mrb, self, O_SHIFT_Y) && is_original(mrb, self, O_OBJ_CHAR) &&
        is_original(mrb, self, O_JUMP_H)) {
        // shift_y: object_character? ? 0 : 4
        mrb_value tile = IVGET(mrb, self, sym_tile_id), name = IVGET(mrb, self, sym_character_name);
        // jump_height: (@jump_peak * @jump_peak - d * d) / 2, d = @jump_count - @jump_peak
        mrb_value jc = IVGET(mrb, self, sym_jump_count), jp = IVGET(mrb, self, sym_jump_peak);
        if (mrb_integer_p(tile) && mrb_string_p(name) && mrb_integer_p(jc) && mrb_integer_p(jp)) {
            mrb_bool object = mrb_integer(tile) > 0 || (RSTRING_LEN(name) > 0 && RSTRING_PTR(name)[0] == '!');
            mrb_int p = mrb_integer(jp), d = mrb_integer(jc) - p;
            mrb_int jump = int_div(p * p - d * d, 2);
            Num r = num_add(num_mul(a, num_int(32)), num_int(32));
            r = num_sub(r, num_int(object ? 0 : 4));
            r = num_sub(r, num_int(jump));
            return checked(mrb, self, num_value(mrb, r), TRUE, sym_ruby_screen_y, 0, NULL);
        }
    }
    return mrb_funcall_argv(mrb, self, sym_ruby_screen_y, 0, NULL);
}

// Game_Event#near_the_screen?(dx = 12, dy = 8):
//   ax = $game_map.adjust_x(@real_x) - Graphics.width / 2 / 32
//   ay = $game_map.adjust_y(@real_y) - Graphics.height / 2 / 32
//   ax >= -dx && ax <= dx && ay >= -dy && ay <= dy
static mrb_value near_the_screen(mrb_state *mrb, mrb_value self) {
    mrb_value dxv = mrb_fixnum_value(12), dyv = mrb_fixnum_value(8);
    mrb_int argc = mrb_get_args(mrb, "|oo", &dxv, &dyv);
    mrb_value gm = mrb_gv_get(mrb, sym_game_map);
    Num rx, ry, ax, ay;
    mrb_int gw, gh;
    if (mrb_integer_p(dxv) && mrb_integer_p(dyv) && iv_num(mrb, self, sym_real_x, &rx) &&
        iv_num(mrb, self, sym_real_y, &ry) && graphics_size(mrb, O_GFX_W, &gw) &&
        graphics_size(mrb, O_GFX_H, &gh) && adjust(mrb, gm, rx, 0, &ax) && adjust(mrb, gm, ry, 1, &ay)) {
        ax = num_sub(ax, num_int(int_div(int_div(gw, 2), 32)));
        ay = num_sub(ay, num_int(int_div(int_div(gh, 2), 32)));
        Num dx = num_int(mrb_integer(dxv)), dy = num_int(mrb_integer(dyv));
        Num ndx = num_int(-dx.i), ndy = num_int(-dy.i);
        mrb_value args[2] = { dxv, dyv };
        return checked(mrb, self, mrb_bool_value(num_le(ndx, ax) && num_le(ax, dx) && num_le(ndy, ay) && num_le(ay, dy)),
                       TRUE, sym_ruby_near_the_screen, argc, args);
    }
    mrb_value args[2] = { dxv, dyv };
    return mrb_funcall_argv(mrb, self, sym_ruby_near_the_screen, argc, args);
}

// --- Sprite_Character -------------------------------------------------------

// character.<attribute>: the instance variable if the reader is the original.
static mrb_sym attr_iv[O_COUNT]; // "@name" for the attribute slots
static mrb_value attr(mrb_state *mrb, mrb_value obj, int slot) {
    if (is_original(mrb, obj, slot)) return IVGET(mrb, obj, attr_iv[slot]);
    return mrb_funcall_argv(mrb, obj, orig_mid[slot], 0, NULL);
}

static mrb_int floor_mod(mrb_int a, mrb_int b) { mrb_int m = a % b; return (m != 0 && (m < 0) != (b < 0)) ? m + b : m; }

static mrb_sym sym_character, sym_cw, sym_ch, sym_character_index, sym_set, sym_opacity_set, sym_blend_set,
    sym_bush_set, sym_visible_set, sym_ruby_update_src_rect;

// Sprite_Character#update_src_rect:
//   if @tile_id == 0
//     index = @character.character_index
//     pattern = @character.pattern < 3 ? @character.pattern : 1
//     sx = (index % 4 * 3 + pattern) * @cw
//     sy = (index / 4 * 4 + (@character.direction - 2) / 2) * @ch
//     self.src_rect.set(sx, sy, @cw, @ch)
//   end
static mrb_value update_src_rect(mrb_state *mrb, mrb_value self) {
    mrb_value tile = IVGET(mrb, self, sym_tile_id);
    mrb_value ch = IVGET(mrb, self, sym_character);
    if (mrb_integer_p(tile) && is_original(mrb, ch, A_CHAR_INDEX) && is_original(mrb, ch, A_PATTERN) &&
        is_original(mrb, ch, A_DIRECTION) && is_original(mrb, self, O_SRC_RECT)) {
        if (mrb_integer(tile) != 0) return mrb_nil_value();
        mrb_value index = attr(mrb, ch, A_CHAR_INDEX), pattern = attr(mrb, ch, A_PATTERN);
        mrb_value dir = attr(mrb, ch, A_DIRECTION), cw = IVGET(mrb, self, sym_cw), chh = IVGET(mrb, self, sym_ch);
        if (mrb_integer_p(index) && mrb_integer_p(pattern) && mrb_integer_p(dir) && mrb_integer_p(cw) && mrb_integer_p(chh)) {
            mrb_int i = mrb_integer(index), pt = mrb_integer(pattern) < 3 ? mrb_integer(pattern) : 1;
            mrb_int sx = (floor_mod(i, 4) * 3 + pt) * mrb_integer(cw);
            mrb_int sy = (int_div(i, 4) * 4 + int_div(mrb_integer(dir) - 2, 2)) * mrb_integer(chh);
            mrb_value rect = mrb_funcall_argv(mrb, self, orig_mid[O_SRC_RECT], 0, NULL);
            RRect *r = rgss_sprite_src_rect(mrb, self);
            if (r && is_original(mrb, rect, O_RECT_SET)) { // Rect#set, done in place
                *r = (RRect){ (int)sx, (int)sy, (int)mrb_integer(cw), (int)mrb_integer(chh) };
                return rect;
            }
            mrb_value args[4] = { mrb_int_value(mrb, sx), mrb_int_value(mrb, sy), cw, chh };
            return mrb_funcall_argv(mrb, rect, sym_set, 4, args);
        }
    }
    return mrb_funcall_argv(mrb, self, sym_ruby_update_src_rect, 0, NULL);
}

// Sprite_Character#update_other:
//   self.opacity = @character.opacity
//   self.blend_type = @character.blend_type
//   self.bush_depth = @character.bush_depth
//   self.visible = !@character.transparent
// self.<setter> = v: straight into the sprite if the setter is the engine's
// own and v is a number it would accept.
static void set_field(mrb_state *mrb, mrb_value self, int slot, int field, mrb_sym setter, mrb_value v) {
    if (is_original(mrb, self, slot)) {
        if (mrb_integer_p(v) && rgss_sprite_set(mrb, self, field, mrb_integer(v))) return;
        if (mrb_float_p(v) && rgss_sprite_set(mrb, self, field, (mrb_int)mrb_float(v))) return; // (to_i)
    }
    mrb_funcall_argv(mrb, self, setter, 1, &v);
}

static void update_other_in(mrb_state *mrb, mrb_value self) {
    mrb_value ch = IVGET(mrb, self, sym_character);
    set_field(mrb, self, O_SET_OPACITY, RGSS_SPR_OPACITY, sym_opacity_set, attr(mrb, ch, A_OPACITY));
    set_field(mrb, self, O_SET_BLEND, RGSS_SPR_BLEND, sym_blend_set, attr(mrb, ch, A_BLEND));
    set_field(mrb, self, O_SET_BUSH, RGSS_SPR_BUSH, sym_bush_set, attr(mrb, ch, A_BUSH));
    mrb_value v = mrb_bool_value(!mrb_test(attr(mrb, ch, A_TRANSPARENT)));
    if (is_original(mrb, self, O_SET_VISIBLE)) rgss_sprite_set(mrb, self, RGSS_SPR_VISIBLE, mrb_test(v));
    else mrb_funcall_argv(mrb, self, sym_visible_set, 1, &v);
}

static mrb_value update_other(mrb_state *mrb, mrb_value self) {
    update_other_in(mrb, self);
    return mrb_true_value(); // (visible= returns its argument)
}

// Sprite_Character#graphic_changed?:
//   @tile_id != @character.tile_id ||
//   @character_name != @character.character_name ||
//   @character_index != @character.character_index
static mrb_value graphic_changed_fast(mrb_state *mrb, mrb_value self) {
    mrb_value ch = IVGET(mrb, self, sym_character);
    if (!mrb_equal(mrb, IVGET(mrb, self, sym_tile_id), attr(mrb, ch, A_TILE_ID))) return mrb_true_value();
    if (!mrb_equal(mrb, IVGET(mrb, self, sym_character_name), attr(mrb, ch, A_CHAR_NAME))) return mrb_true_value();
    return mrb_bool_value(!mrb_equal(mrb, IVGET(mrb, self, sym_character_index), attr(mrb, ch, A_CHAR_INDEX)));
}
static mrb_value graphic_changed(mrb_state *mrb, mrb_value self) {
    return checked(mrb, self, graphic_changed_fast(mrb, self), TRUE, mrb_intern_lit(mrb, "__rgss_ruby_graphic_changed?"), 0, NULL);
}

// Remembered answers (per call site) for the checks below, valid for one
// class until any method changes (see is_original).
typedef struct { struct RClass *k; uint32_t gen; mrb_bool r; } Memo;
#define MEMO_HIT(m, cls) ((m)->k == (cls) && (m)->gen == mrb_method_gen)
#define MEMO_SET(m, kk, rr) ((m)->k = (kk), (m)->gen = mrb_method_gen, (m)->r = (rr))

// True if obj's method `mid` is the native C function f.
static mrb_bool is_native_m(Memo *memo, mrb_state *mrb, mrb_value obj, mrb_sym mid, mrb_func_t f) {
    if (mrb_immediate_p(obj)) return FALSE;
    struct RClass *c = mrb_class(mrb, obj), *k = c;
    if (MEMO_HIT(memo, k)) return memo->r;
    mrb_method_t m = mrb_method_search_vm(mrb, &c, mid);
    mrb_bool r = FALSE;
    if (!MRB_METHOD_UNDEF_P(m)) {
        if (MRB_METHOD_FUNC_P(m)) r = MRB_METHOD_FUNC(m) == f;
        else {
            const struct RProc *p = resolve(m);
            r = p && MRB_PROC_CFUNC_P(p) && MRB_PROC_CFUNC(p) == f;
        }
    }
    MEMO_SET(memo, k, r);
    return r;
}
#define is_native(mrb, obj, mid, f) ({ static Memo memo_; is_native_m(&memo_, mrb, obj, mid, f); })

// True if obj's method `mid` (another name, e.g. an alias) is slot's original.
static mrb_bool is_method_m(Memo *memo, mrb_state *mrb, mrb_value obj, mrb_sym mid, int slot) {
    if (!have[slot] || mrb_immediate_p(obj)) return FALSE;
    struct RClass *c = mrb_class(mrb, obj), *k = c;
    if (MEMO_HIT(memo, k)) return memo->r;
    mrb_bool r = same_method(mrb_method_search_vm(mrb, &c, mid), orig[slot]);
    MEMO_SET(memo, k, r);
    return r;
}
#define is_method(mrb, obj, mid, slot) ({ static Memo memo_; is_method_m(&memo_, mrb, obj, mid, slot); })

static mrb_sym sym_screen_x, sym_screen_y, sym_screen_z, sym_x_get, sym_y_get, sym_x_set, sym_y_set, sym_z_set,
    sym_animation, sym_sp1_inner, sym_update_bitmap, sym_update_balloon, sym_setup_new_effect, sym_update_position,
    sym_update_animation, sym_balloon_duration, sym_balloon_sprite, sym_region_z_pos, sym_first_z_pos,
    sym_priority_type, sym_ani_checker, sym_ani_spr_checker, sym_ruby_update, sym_update_src_rect_m,
    sym_update_other_m, sym_graphic_changed_m;

// character.screen_x / screen_y / screen_z, natively where possible.
static mrb_value char_screen_x(mrb_state *mrb, mrb_value ch) {
    if (is_native(mrb, ch, sym_screen_x, screen_x)) return screen_x(mrb, ch);
    return mrb_funcall_argv(mrb, ch, sym_screen_x, 0, NULL);
}
static mrb_value char_screen_y(mrb_state *mrb, mrb_value ch) {
    if (is_native(mrb, ch, sym_screen_y, screen_y)) return screen_y(mrb, ch);
    return mrb_funcall_argv(mrb, ch, sym_screen_y, 0, NULL);
}
// Default: @priority_type * 100. The region-Z script's version first returns
// @region_z_pos or @first_z_pos when set.
static mrb_value char_screen_z(mrb_state *mrb, mrb_value ch) {
    mrb_bool region = is_original(mrb, ch, O_SCREEN_Z_REGION);
    if (region || is_original(mrb, ch, O_SCREEN_Z)) {
        if (region) {
            mrb_value v = IVGET(mrb, ch, sym_region_z_pos);
            if (mrb_test(v)) return v;
            v = IVGET(mrb, ch, sym_first_z_pos);
            if (mrb_test(v)) return v;
        }
        mrb_value pt = IVGET(mrb, ch, sym_priority_type);
        if (mrb_integer_p(pt)) return mrb_int_value(mrb, mrb_integer(pt) * 100);
    }
    return mrb_funcall_argv(mrb, ch, sym_screen_z, 0, NULL);
}

static mrb_value sub(mrb_state *mrb, mrb_value a, mrb_value b) { // a - b
    Num x, y;
    if (to_num(a, &x) && to_num(b, &y)) return num_value(mrb, num_sub(x, y));
    return mrb_funcall_argv(mrb, a, mrb_intern_lit(mrb, "-"), 1, &b);
}

static mrb_value sprite_x(mrb_state *mrb, mrb_value self, int field, mrb_sym getter) {
    mrb_int v;
    // (Sprite#x/#y are plain readers; a script overriding them is honoured)
    static Memo memo[2];
    Memo *mm = &memo[field == RGSS_SPR_Y];
    struct RClass *c = mrb_class(mrb, self), *k = c;
    if (!MEMO_HIT(mm, k)) {
        mrb_method_t m = mrb_method_search_vm(mrb, &c, getter);
        MEMO_SET(mm, k, !MRB_METHOD_UNDEF_P(m) && !MRB_METHOD_FUNC_P(m) && resolve(m) && MRB_PROC_CFUNC_P(resolve(m)) &&
                            c == mrb_class_get(mrb, "Sprite"));
    }
    if (mm->r && rgss_sprite_get(mrb, self, field, &v)) return mrb_int_value(mrb, v);
    return mrb_funcall_argv(mrb, self, getter, 0, NULL);
}

// The default Sprite_Character#update_position:
//   self.x = @character.screen_x; self.y = @character.screen_y; self.z = @character.screen_z
static void default_update_position(mrb_state *mrb, mrb_value self, mrb_value ch) {
    set_field(mrb, self, O_SET_X, RGSS_SPR_X, sym_x_set, char_screen_x(mrb, ch));
    set_field(mrb, self, O_SET_Y, RGSS_SPR_Y, sym_y_set, char_screen_y(mrb, ch));
    set_field(mrb, self, O_SET_Z, RGSS_SPR_Z, sym_z_set, char_screen_z(mrb, ch));
}

// update_position: the default one, or VXAce_SP1's:
//   move_animation(@character.screen_x - x, @character.screen_y - y)
//   vxace_sp1_update_position   # (the default one)
// SP1's move_animation does nothing without an animation: not called then.
static void update_position_in(mrb_state *mrb, mrb_value self) {
    mrb_value ch = IVGET(mrb, self, sym_character);
    if (is_original(mrb, self, O_SC_UPDATE_POS)) {
        default_update_position(mrb, self, ch);
        return;
    }
    if (!is_original(mrb, self, O_SP1_UPDATE_POS)) {
        mrb_funcall_argv(mrb, self, sym_update_position, 0, NULL);
        return;
    }
    mrb_value d[2];
    d[0] = sub(mrb, char_screen_x(mrb, ch), sprite_x(mrb, self, RGSS_SPR_X, sym_x_get));
    d[1] = sub(mrb, char_screen_y(mrb, ch), sprite_x(mrb, self, RGSS_SPR_Y, sym_y_get));
    if (!is_original(mrb, self, O_MOVE_ANIM) || mrb_test(IVGET(mrb, self, sym_animation)))
        mrb_funcall_argv(mrb, self, orig_mid[O_MOVE_ANIM], 2, d);
    if (is_method(mrb, self, sym_sp1_inner, O_SC_UPDATE_POS)) default_update_position(mrb, self, ch);
    else mrb_funcall_argv(mrb, self, sym_sp1_inner, 0, NULL);
}

static void clear_class_array(mrb_state *mrb, struct RClass *c, mrb_sym cv) {
    mrb_value a = mrb_cv_get(mrb, mrb_obj_value(c), cv);
    if (mrb_array_p(a) && RARRAY_LEN(a) == 0) return; // clearing an empty array changes nothing
    mrb_funcall_argv(mrb, a, mrb_intern_lit(mrb, "clear"), 0, NULL);
}

// Sprite_Character#update (default), all in one go:
//   super                # Sprite_Base#update: super; update_animation; @@ani_checker.clear; @@ani_spr_checker.clear
//   update_bitmap; update_src_rect; update_position; update_other; update_balloon; setup_new_effect
// Each step that a script changed is called as a method instead.
static mrb_value sc_update(mrb_state *mrb, mrb_value self) {
    static struct RClass *sb, *spr;
    if (!sb) { sb = mrb_class_get(mrb, "Sprite_Base"); spr = mrb_class_get(mrb, "Sprite"); }
    // super: Sprite_Base#update must be the original (and Sprite#update the engine's).
    static Memo super_ok;
    if (!MEMO_HIT(&super_ok, sb)) {
        struct RClass *c = sb, *c2 = spr;
        mrb_sym upd = mrb_intern_lit(mrb, "update");
        mrb_bool r = have[O_SB_UPDATE] && have[O_SPR_UPDATE] &&
                     same_method(mrb_method_search_vm(mrb, &c, upd), orig[O_SB_UPDATE]) &&
                     same_method(mrb_method_search_vm(mrb, &c2, upd), orig[O_SPR_UPDATE]);
        MEMO_SET(&super_ok, sb, r);
    }
    if (!super_ok.r) return mrb_funcall_argv(mrb, self, sym_ruby_update, 0, NULL);
    // update_animation: returns at once unless animation? (= @animation != nil)
    if (!(is_original(mrb, self, O_SB_UPDATE_ANIM) && is_original(mrb, self, O_SB_ANIM_P) &&
          mrb_nil_p(IVGET(mrb, self, sym_animation))))
        mrb_funcall_argv(mrb, self, sym_update_animation, 0, NULL);
    clear_class_array(mrb, sb, sym_ani_checker);
    clear_class_array(mrb, sb, sym_ani_spr_checker);

    // update_bitmap: only does something when graphic_changed?
    if (is_original(mrb, self, O_SC_UPDATE_BITMAP) && is_native(mrb, self, sym_graphic_changed_m, graphic_changed)) {
        if (mrb_test(graphic_changed_fast(mrb, self))) mrb_funcall_argv(mrb, self, sym_update_bitmap, 0, NULL);
    } else {
        mrb_funcall_argv(mrb, self, sym_update_bitmap, 0, NULL);
    }
    if (is_native(mrb, self, sym_update_src_rect_m, update_src_rect)) update_src_rect(mrb, self);
    else mrb_funcall_argv(mrb, self, sym_update_src_rect_m, 0, NULL);
    update_position_in(mrb, self);
    if (is_native(mrb, self, sym_update_other_m, update_other)) update_other_in(mrb, self);
    else mrb_funcall_argv(mrb, self, sym_update_other_m, 0, NULL);
    // update_balloon: only while @balloon_duration > 0
    mrb_value bd = IVGET(mrb, self, sym_balloon_duration);
    if (!(is_original(mrb, self, O_SC_UPDATE_BALLOON) && mrb_integer_p(bd) && mrb_integer(bd) <= 0))
        mrb_funcall_argv(mrb, self, sym_update_balloon, 0, NULL);
    // setup_new_effect: only when an animation or balloon is about to start
    mrb_value ch = IVGET(mrb, self, sym_character);
    if (is_original(mrb, self, O_SC_SETUP_EFFECT) && is_original(mrb, self, O_SB_ANIM_P)) {
        mrb_value aid = attr(mrb, ch, A_ANIM_ID);
        mrb_bool start_anim = !(mrb_integer_p(aid) && mrb_integer(aid) <= 0) && mrb_nil_p(IVGET(mrb, self, sym_animation));
        mrb_bool start_balloon = FALSE;
        if (!mrb_test(IVGET(mrb, self, sym_balloon_sprite))) {
            mrb_value bid = attr(mrb, ch, A_BALLOON_ID);
            start_balloon = !(mrb_integer_p(bid) && mrb_integer(bid) <= 0);
        }
        if (start_anim || start_balloon) mrb_funcall_argv(mrb, self, sym_setup_new_effect, 0, NULL);
    } else {
        mrb_funcall_argv(mrb, self, sym_setup_new_effect, 0, NULL);
    }
    return mrb_nil_value();
}

// --- Game_CharacterBase#update ---------------------------------------------

static mrb_sym sym_anime_count, sym_walk_anime, sym_step_anime, sym_pattern, sym_original_pattern,
    sym_move_speed, sym_jump_count_iv, sym_locked, sym_stop_count, sym_move_route_forcing, sym_data,
    sym_update_anime_pattern, sym_update_jump, sym_update_move, sym_update_routine_move, sym_update_self_movement,
    sym_rms_inner, sym_game_variables, sym_ruby_moving, sym_dash_plus;

// Ruby's a == b for two numbers (3.0 == 3 is true); 0 if not both numbers.
static mrb_bool num_eq(mrb_value a, mrb_value b, mrb_bool *ok) {
    Num x, y;
    if (!to_num(a, &x) || !to_num(b, &y)) { *ok = FALSE; return FALSE; }
    *ok = TRUE;
    return (x.is_int && y.is_int) ? x.i == y.i : x.f == y.f;
}

// moving?: @real_x != @x || @real_y != @y
static mrb_bool moving_fast(mrb_state *mrb, mrb_value self, mrb_bool *ok) {
    mrb_bool eq = num_eq(IVGET(mrb, self, sym_real_x), IVGET(mrb, self, sym_x), ok);
    if (!*ok) return FALSE;
    if (!eq) return TRUE;
    eq = num_eq(IVGET(mrb, self, sym_real_y), IVGET(mrb, self, sym_y), ok);
    return *ok && !eq;
}

static mrb_value moving_m(mrb_state *mrb, mrb_value self) {
    mrb_bool ok;
    mrb_bool r = moving_fast(mrb, self, &ok);
    if (ok) return checked(mrb, self, mrb_bool_value(r), TRUE, sym_ruby_moving, 0, NULL);
    return mrb_funcall_argv(mrb, self, sym_ruby_moving, 0, NULL);
}

static mrb_bool char_moving(mrb_state *mrb, mrb_value self) {
    if (is_original(mrb, self, O_MOVING) || is_native(mrb, self, orig_mid[O_MOVING], moving_m)) {
        mrb_bool ok;
        mrb_bool r = moving_fast(mrb, self, &ok);
        if (ok) return r;
    }
    return mrb_test(mrb_funcall_argv(mrb, self, orig_mid[O_MOVING], 0, NULL));
}

// $game_variables[id] (Game_Variables#[]: @data[id] || 0)
static mrb_value variable(mrb_state *mrb, mrb_int id) {
    mrb_value gv = mrb_gv_get(mrb, sym_game_variables);
    if (is_original(mrb, gv, O_VAR_GET)) {
        mrb_value data = IVGET(mrb, gv, sym_data);
        if (mrb_array_p(data)) {
            mrb_value v = (id >= 0 && id < RARRAY_LEN(data)) ? RARRAY_PTR(data)[id] : mrb_nil_value();
            return mrb_test(v) ? v : mrb_fixnum_value(0);
        }
    }
    mrb_value a = mrb_int_value(mrb, id);
    return mrb_funcall_argv(mrb, gv, orig_mid[O_VAR_GET], 1, &a);
}

// The default real_move_speed: @move_speed + (dash? ? 1 : 0)
static mrb_value default_rms(mrb_state *mrb, mrb_value self) {
    mrb_bool dash = is_original(mrb, self, O_DASH) ? FALSE : mrb_test(mrb_funcall_argv(mrb, self, orig_mid[O_DASH], 0, NULL));
    Num ms;
    if (iv_num(mrb, self, sym_move_speed, &ms)) return num_value(mrb, num_add(ms, num_int(dash ? 1 : 0)));
    return mrb_funcall_argv(mrb, self, orig_mid[O_RMS], 0, NULL); // (not a number: let Ruby deal with it)
}

// real_move_speed: the default, or the 8-direction script's, which uses the
// default unless its dash bonus variable is set.
static mrb_value char_rms(mrb_state *mrb, mrb_value self) {
    if (is_original(mrb, self, O_RMS)) return default_rms(mrb, self);
    if (is_original(mrb, self, O_RMS_8DIR)) {
        static struct RClass *mc;
        if (!mc) mc = mrb_module_get(mrb, "MOVE_CONTROL");
        mrb_value dp = mrb_const_get(mrb, mrb_obj_value(mc), sym_dash_plus);
        if (mrb_integer_p(dp)) {
            mrb_value v = variable(mrb, mrb_integer(dp));
            if (mrb_integer_p(v) && mrb_integer(v) <= 0) {
                if (is_method(mrb, self, sym_rms_inner, O_RMS)) return default_rms(mrb, self);
                return mrb_funcall_argv(mrb, self, sym_rms_inner, 0, NULL);
            }
        }
    }
    return mrb_funcall_argv(mrb, self, orig_mid[O_RMS], 0, NULL);
}

// update_animation:
//   update_anime_count   # moving? && @walk_anime ? +1.5 : (@step_anime || @pattern != @original_pattern ? +1)
//   if @anime_count > 18 - real_move_speed * 2 then update_anime_pattern; @anime_count = 0 end
static void char_update_animation(mrb_state *mrb, mrb_value self) {
    if (is_original(mrb, self, O_GCB_UPDATE_ANIM) && is_original(mrb, self, O_GCB_ANIME_COUNT)) {
        Num ac;
        if (iv_num(mrb, self, sym_anime_count, &ac)) {
            if (char_moving(mrb, self) && mrb_test(IVGET(mrb, self, sym_walk_anime))) {
                Num inc = { FALSE, 0, 1.5 };
                ac = num_add(ac, inc);
                mrb_iv_set(mrb, self, sym_anime_count, num_value(mrb, ac));
            } else if (mrb_test(IVGET(mrb, self, sym_step_anime)) ||
                       !mrb_equal(mrb, IVGET(mrb, self, sym_pattern), IVGET(mrb, self, sym_original_pattern))) {
                ac = num_add(ac, num_int(1));
                mrb_iv_set(mrb, self, sym_anime_count, num_value(mrb, ac));
            }
            Num rms;
            if (to_num(char_rms(mrb, self), &rms)) {
                Num thr = num_sub(num_int(18), num_mul(rms, num_int(2)));
                if (num_lt(thr, ac)) {
                    mrb_funcall_argv(mrb, self, sym_update_anime_pattern, 0, NULL);
                    mrb_iv_set(mrb, self, sym_anime_count, mrb_fixnum_value(0));
                }
                return;
            }
            // real_move_speed wasn't a number: Ruby raises; so do we, via the method
            mrb_value r = char_rms(mrb, self);
            mrb_value two = mrb_fixnum_value(2);
            mrb_value m = mrb_funcall_argv(mrb, r, mrb_intern_lit(mrb, "*"), 1, &two);
            (void)m;
            return;
        }
    }
    mrb_funcall_argv(mrb, self, orig_mid[O_GCB_UPDATE_ANIM], 0, NULL);
}

// update_stop, natively through the default chain:
//   Game_Event:     super; update_self_movement unless @move_route_forcing
//   Game_Character: super; update_routine_move if @move_route_forcing
//   Game_CharacterBase: @stop_count += 1 unless @locked
static void char_update_stop(mrb_state *mrb, mrb_value self) {
    static struct RClass *ge, *gc;
    if (!ge) { ge = mrb_class_get(mrb, "Game_Event"); gc = mrb_class_get(mrb, "Game_Character"); }
    int level = is_original(mrb, self, O_GE_UPDATE_STOP) ? 3 : is_original(mrb, self, O_GC_UPDATE_STOP) ? 2
              : is_original(mrb, self, O_GCB_UPDATE_STOP) ? 1 : 0;
    // the supers reached from each level must be the defaults too
    static Memo chain;
    if (!MEMO_HIT(&chain, ge)) {
        struct RClass *c1 = ge->super, *c2 = gc->super;
        mrb_sym us = orig_mid[O_GCB_UPDATE_STOP];
        MEMO_SET(&chain, ge, have[O_GC_UPDATE_STOP] && have[O_GCB_UPDATE_STOP] &&
                                 same_method(mrb_method_search_vm(mrb, &c1, us), orig[O_GC_UPDATE_STOP]) &&
                                 same_method(mrb_method_search_vm(mrb, &c2, us), orig[O_GCB_UPDATE_STOP]));
    }
    Num sc;
    if (level == 0 || (level >= 2 && !chain.r) || !iv_num(mrb, self, sym_stop_count, &sc)) {
        mrb_funcall_argv(mrb, self, orig_mid[O_GCB_UPDATE_STOP], 0, NULL);
        return;
    }
    if (!mrb_test(IVGET(mrb, self, sym_locked))) mrb_iv_set(mrb, self, sym_stop_count, num_value(mrb, num_add(sc, num_int(1))));
    if (level >= 2 && mrb_test(IVGET(mrb, self, sym_move_route_forcing)))
        mrb_funcall_argv(mrb, self, sym_update_routine_move, 0, NULL);
    if (level == 3 && !mrb_test(IVGET(mrb, self, sym_move_route_forcing)))
        mrb_funcall_argv(mrb, self, sym_update_self_movement, 0, NULL);
}

// Game_CharacterBase#update:
//   update_animation
//   return update_jump if jumping?     # @jump_count > 0
//   return update_move if moving?
//   return update_stop
static mrb_value gcb_update(mrb_state *mrb, mrb_value self) {
    char_update_animation(mrb, self);
    mrb_bool jumping;
    mrb_value jc = IVGET(mrb, self, sym_jump_count_iv);
    if (is_original(mrb, self, O_JUMPING) && mrb_integer_p(jc)) jumping = mrb_integer(jc) > 0;
    else jumping = mrb_test(mrb_funcall_argv(mrb, self, orig_mid[O_JUMPING], 0, NULL));
    if (jumping) return mrb_funcall_argv(mrb, self, sym_update_jump, 0, NULL);
    if (char_moving(mrb, self)) return mrb_funcall_argv(mrb, self, sym_update_move, 0, NULL);
    char_update_stop(mrb, self);
    return mrb_nil_value();
}

// --- Event searches ---------------------------------------------------------

static mrb_bool same(mrb_state *mrb, mrb_value a, mrb_value b) {
    if (mrb_integer_p(a) && mrb_integer_p(b)) return mrb_integer(a) == mrb_integer(b);
    return mrb_equal(mrb, a, b); // what @x == x does for other values
}

// event.pos?(x, y) / event.pos_nt?(x, y)
static mrb_bool event_at(mrb_state *mrb, mrb_value ev, mrb_value x, mrb_value y, mrb_bool nt) {
    if (is_original(mrb, ev, nt ? O_POS_NT : O_POS) && (!nt || is_original(mrb, ev, O_POS))) {
        return same(mrb, IVGET(mrb, ev, sym_x), x) && same(mrb, IVGET(mrb, ev, sym_y), y) &&
               (!nt || !mrb_test(IVGET(mrb, ev, sym_through)));
    }
    mrb_value args[2] = { x, y };
    return mrb_test(mrb_funcall_argv(mrb, ev, orig_mid[nt ? O_POS_NT : O_POS], 2, args));
}

// event.starting
static mrb_bool event_starting(mrb_state *mrb, mrb_value ev) {
    if (is_original(mrb, ev, O_STARTING)) return mrb_test(IVGET(mrb, ev, sym_starting_iv));
    return mrb_test(mrb_funcall_argv(mrb, ev, mrb_intern_lit(mrb, "starting"), 0, NULL));
}

// The events, in hash order, copied first (a called method may change the hash).
static mrb_value events_of(mrb_state *mrb, mrb_value hash) {
    if (!mrb_hash_p(hash)) mrb_raise(mrb, E_TYPE_ERROR, "events must be a Hash");
    return mrb_hash_values(mrb, hash);
}

// __rgss_events_at(events, x, y, nt) == events.values.select {|e| e.pos?(x, y) }
// (or pos_nt? when nt is true)
static mrb_value events_at(mrb_state *mrb, mrb_value self) {
    mrb_value hash, x, y;
    mrb_bool nt;
    mrb_get_args(mrb, "ooob", &hash, &x, &y, &nt);
    mrb_value list = events_of(mrb, hash), out = mrb_ary_new(mrb);
    for (mrb_int i = 0; i < RARRAY_LEN(list); i++) {
        mrb_value ev = RARRAY_PTR(list)[i];
        if (event_at(mrb, ev, x, y, nt)) mrb_ary_push(mrb, out, ev);
    }
    return out;
}

// __rgss_events_starting(events) == events.values.find {|e| e.starting }
static mrb_value events_starting(mrb_state *mrb, mrb_value self) {
    mrb_value hash;
    mrb_get_args(mrb, "o", &hash);
    mrb_value list = events_of(mrb, hash);
    for (mrb_int i = 0; i < RARRAY_LEN(list); i++) {
        mrb_value ev = RARRAY_PTR(list)[i];
        if (event_starting(mrb, ev)) return ev;
    }
    return mrb_nil_value();
}

// __rgss_alloc_counts -> array of objects allocated so far, by type (dev)
extern uint32_t mrb_alloc_count[32];
static mrb_value alloc_counts(mrb_state *mrb, mrb_value self) {
    mrb_value a = mrb_ary_new_capa(mrb, 32);
    for (int i = 0; i < 32; i++) mrb_ary_push(mrb, a, mrb_int_value(mrb, (mrb_int)mrb_alloc_count[i]));
    return a;
}

// __rgss_shape_info(obj) -> [shape address, ivar count] (dev diagnostics)
static mrb_value shape_info(mrb_state *mrb, mrb_value self) {
    mrb_value obj;
    mrb_get_args(mrb, "o", &obj);
    if (mrb_type(obj) != MRB_TT_OBJECT) return mrb_nil_value();
    struct RObject *o = mrb_obj_ptr(obj);
    if (!MRB_OBJ_SHAPED_P(o) || !o->iv) return mrb_nil_value();
    mrb_shaped_iv *siv = (mrb_shaped_iv *)o->iv;
    mrb_value v[2] = { mrb_int_value(mrb, (mrb_int)(uintptr_t)siv->shape), mrb_int_value(mrb, siv->shape->count) };
    return mrb_ary_new_from_values(mrb, 2, v);
}

// __rgss_original?(obj, "slot"): obj's method for that slot is the recorded one.
static mrb_value original_p(mrb_state *mrb, mrb_value self) {
    mrb_value obj;
    const char *slot;
    mrb_get_args(mrb, "oz", &obj, &slot);
    for (int i = 0; i < O_COUNT; i++)
        if (!strcmp(slot, slot_names[i])) return mrb_bool_value(is_original(mrb, obj, i));
    mrb_raisef(mrb, E_ARGUMENT_ERROR, "unknown speedup slot %s", slot);
    return mrb_nil_value();
}

// __rgss_install_native(klass, :name): replaces klass#name with the native
// version above, keeping the Ruby one as __rgss_ruby_<name> for fallback.
static mrb_value install_native(mrb_state *mrb, mrb_value self) {
    struct RClass *c;
    mrb_sym name;
    const char *key = NULL; // which native, when the method name is ambiguous
    mrb_get_args(mrb, "cn|z", &c, &name, &key);
    static const struct { const char *name; mrb_func_t f; mrb_aspec spec; } natives[] = {
        { "screen_x", screen_x, MRB_ARGS_NONE() },
        { "screen_y", screen_y, MRB_ARGS_NONE() },
        { "near_the_screen?", near_the_screen, MRB_ARGS_OPT(2) },
        { "update_src_rect", update_src_rect, MRB_ARGS_NONE() },
        { "update_other", update_other, MRB_ARGS_NONE() },
        { "graphic_changed?", graphic_changed, MRB_ARGS_NONE() },
        { "update", sc_update, MRB_ARGS_NONE() },
        { "gcb_update", gcb_update, MRB_ARGS_NONE() },
        { "moving?", moving_m, MRB_ARGS_NONE() },
    };
    const char *n = mrb_sym_name(mrb, name);
    if (!key) key = n;
    for (size_t i = 0; i < sizeof natives / sizeof natives[0]; i++) {
        if (strcmp(key, natives[i].name) != 0) continue;
        char alias[64];
        snprintf(alias, sizeof alias, "__rgss_ruby_%s", n);
        mrb_define_alias_id(mrb, c, mrb_intern_cstr(mrb, alias), name);
        mrb_define_method(mrb, c, n, natives[i].f, natives[i].spec);
        return mrb_true_value();
    }
    mrb_raisef(mrb, E_ARGUMENT_ERROR, "no native %s", key);
    return mrb_nil_value();
}

void rgss_init_speedups(mrb_state *mrb) {
    static const char *const real_names[O_COUNT] = {
        "pos?", "pos_nt?", "starting", "adjust_x", "adjust_y", "loop_horizontal?", "loop_vertical?",
        "width", "height", "screen_tile_x", "screen_tile_y", "shift_y", "jump_height",
        "object_character?", "width", "height", "scroll_type", "width", "height",
        "tile_id", "character_name", "character_index", "pattern", "direction", "opacity", "blend_type",
        "bush_depth", "transparent", "src_rect",
        "update", "update", "update_animation", "animation?",
        "update_bitmap", "update_balloon", "setup_new_effect", "update_position", "update_position", "move_animation",
        "screen_z", "screen_z", "animation_id", "balloon_id",
        "x=", "y=", "z=", "opacity=", "blend_type=", "bush_depth=", "visible=", "set",
        "update_animation", "update_anime_count", "moving?", "jumping?", "real_move_speed", "real_move_speed", "dash?",
        "update_stop", "update_stop", "update_stop", "[]",
        "alive_members",
    };
    for (int i = 0; i < O_COUNT; i++) orig_mid[i] = mrb_intern_cstr(mrb, real_names[i]);
    for (int i = 0; i < O_COUNT; i++) {
        if (!((i >= A_TILE_ID && i <= A_TRANSPARENT) || i == A_ANIM_ID || i == A_BALLOON_ID)) continue;
        char iv[40];
        snprintf(iv, sizeof iv, "@%s", real_names[i]);
        attr_iv[i] = mrb_intern_cstr(mrb, iv);
    }
#define S(v, s) v = mrb_intern_lit(mrb, s)
    S(sym_x, "@x"); S(sym_y, "@y"); S(sym_through, "@through"); S(sym_starting_iv, "@starting");
    S(sym_real_x, "@real_x"); S(sym_real_y, "@real_y"); S(sym_display_x, "@display_x");
    S(sym_display_y, "@display_y"); S(sym_map, "@map"); S(sym_width, "@width"); S(sym_height, "@height");
    S(sym_scroll_type, "@scroll_type"); S(sym_tile_id, "@tile_id"); S(sym_character_name, "@character_name");
    S(sym_jump_count, "@jump_count"); S(sym_jump_peak, "@jump_peak"); S(sym_game_map, "$game_map");
    S(sym_ruby_screen_x, "__rgss_ruby_screen_x"); S(sym_ruby_screen_y, "__rgss_ruby_screen_y");
    S(sym_ruby_near_the_screen, "__rgss_ruby_near_the_screen?");
    S(sym_character, "@character"); S(sym_cw, "@cw"); S(sym_ch, "@ch"); S(sym_character_index, "@character_index");
    S(sym_set, "set"); S(sym_opacity_set, "opacity="); S(sym_blend_set, "blend_type="); S(sym_bush_set, "bush_depth=");
    S(sym_visible_set, "visible="); S(sym_ruby_update_src_rect, "__rgss_ruby_update_src_rect");
    S(sym_screen_x, "screen_x"); S(sym_screen_y, "screen_y"); S(sym_screen_z, "screen_z");
    S(sym_x_get, "x"); S(sym_y_get, "y"); S(sym_x_set, "x="); S(sym_y_set, "y="); S(sym_z_set, "z=");
    S(sym_animation, "@animation"); S(sym_sp1_inner, "vxace_sp1_update_position");
    S(sym_update_bitmap, "update_bitmap"); S(sym_update_balloon, "update_balloon");
    S(sym_setup_new_effect, "setup_new_effect"); S(sym_update_position, "update_position");
    S(sym_update_animation, "update_animation"); S(sym_balloon_duration, "@balloon_duration");
    S(sym_balloon_sprite, "@balloon_sprite"); S(sym_region_z_pos, "@region_z_pos"); S(sym_first_z_pos, "@first_z_pos");
    S(sym_priority_type, "@priority_type"); S(sym_ani_checker, "@@ani_checker"); S(sym_ani_spr_checker, "@@ani_spr_checker");
    S(sym_ruby_update, "__rgss_ruby_update"); S(sym_update_src_rect_m, "update_src_rect");
    S(sym_update_other_m, "update_other"); S(sym_graphic_changed_m, "graphic_changed?");
    S(sym_anime_count, "@anime_count"); S(sym_walk_anime, "@walk_anime"); S(sym_step_anime, "@step_anime");
    S(sym_pattern, "@pattern"); S(sym_original_pattern, "@original_pattern"); S(sym_move_speed, "@move_speed");
    S(sym_jump_count_iv, "@jump_count"); S(sym_locked, "@locked"); S(sym_stop_count, "@stop_count");
    S(sym_move_route_forcing, "@move_route_forcing"); S(sym_data, "@data");
    S(sym_update_anime_pattern, "update_anime_pattern"); S(sym_update_jump, "update_jump"); S(sym_update_move, "update_move");
    S(sym_update_routine_move, "update_routine_move"); S(sym_update_self_movement, "update_self_movement");
    S(sym_rms_inner, "real_move_speed_8direction"); S(sym_game_variables, "$game_variables");
    S(sym_ruby_moving, "__rgss_ruby_moving?"); S(sym_dash_plus, "DASH_PLUS");
#undef S
    struct RClass *k = mrb->kernel_module;
    mrb_define_method(mrb, k, "__rgss_note_original", note_original, MRB_ARGS_ARG(2, 1));
    mrb_define_method(mrb, k, "__rgss_install_native", install_native, MRB_ARGS_ARG(2, 1));
    mrb_define_method(mrb, k, "__rgss_original?", original_p, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, k, "__rgss_shape_info", shape_info, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__rgss_alloc_counts", alloc_counts, MRB_ARGS_NONE());
    mrb_define_method(mrb, k, "__rgss_events_at", events_at, MRB_ARGS_REQ(4));
    mrb_define_method(mrb, k, "__rgss_events_starting", events_starting, MRB_ARGS_REQ(1));
}
