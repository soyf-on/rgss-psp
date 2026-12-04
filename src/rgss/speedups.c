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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
};
static mrb_method_t orig[O_COUNT];
static mrb_bool have[O_COUNT];
static mrb_sym orig_mid[O_COUNT]; // the method's name

static mrb_bool same_method(mrb_method_t a, mrb_method_t b) {
    if (MRB_METHOD_UNDEF_P(a) || MRB_METHOD_UNDEF_P(b)) return FALSE;
    if (MRB_METHOD_FUNC_P(a) != MRB_METHOD_FUNC_P(b)) return FALSE;
    return MRB_METHOD_FUNC_P(a) ? MRB_METHOD_FUNC(a) == MRB_METHOD_FUNC(b)
                                : MRB_METHOD_PROC(a) == MRB_METHOD_PROC(b);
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

// True if obj's method for `slot` is still the recorded original.
static mrb_bool is_original(mrb_state *mrb, mrb_value obj, int slot) {
    if (!have[slot] || mrb_immediate_p(obj)) return FALSE;
    struct RClass *c = mrb_class(mrb, obj);
    return same_method(mrb_method_search_vm(mrb, &c, orig_mid[slot]), orig[slot]);
}

// --- Numbers with Ruby's Integer/Float rules -------------------------------

typedef struct { mrb_bool is_int; mrb_int i; double f; } Num;

static mrb_bool to_num(mrb_value v, Num *n) {
    if (mrb_integer_p(v)) { n->is_int = TRUE; n->i = mrb_integer(v); n->f = (double)n->i; return TRUE; }
    if (mrb_float_p(v)) { n->is_int = FALSE; n->i = 0; n->f = mrb_float(v); return TRUE; }
    return FALSE;
}
static Num num_int(mrb_int i) { Num n = { TRUE, i, (double)i }; return n; }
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
    return to_num(mrb_iv_get(mrb, obj, iv), n);
}

// Graphics.width / height (the C functions' values).
static mrb_bool graphics_size(mrb_state *mrb, int slot, mrb_int *out) {
    mrb_value g = mrb_obj_value(mrb_module_get(mrb, "Graphics"));
    if (!is_original(mrb, g, slot)) return FALSE;
    *out = slot == O_GFX_W ? plat_game_w : plat_game_h;
    return TRUE;
}

// $game_map.adjust_x(x) / adjust_y(y), if everything it uses is original.
static mrb_bool adjust(mrb_state *mrb, mrb_value gm, Num x, int vertical, Num *out) {
    if (!is_original(mrb, gm, vertical ? O_ADJ_Y : O_ADJ_X) || !is_original(mrb, gm, vertical ? O_LOOP_V : O_LOOP_H))
        return FALSE;
    mrb_value map = mrb_iv_get(mrb, gm, sym_map);
    if (!is_original(mrb, map, O_MAP_SCROLL)) return FALSE;
    mrb_value st = mrb_iv_get(mrb, map, sym_scroll_type);
    Num d;
    if (!mrb_integer_p(st) || !iv_num(mrb, gm, vertical ? sym_display_y : sym_display_x, &d)) return FALSE;
    mrb_int s = mrb_integer(st);
    mrb_bool loop = vertical ? (s == 1 || s == 3) : (s == 2 || s == 3);
    if (loop) {
        // x < @display_x - (width - screen_tile_x) / 2  ?  x - @display_x + @map.width
        int sz = vertical ? O_GM_H : O_GM_W, msz = vertical ? O_MAP_H : O_MAP_W;
        mrb_int g;
        mrb_value mw = mrb_iv_get(mrb, map, vertical ? sym_height : sym_width);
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
        mrb_value tile = mrb_iv_get(mrb, self, sym_tile_id), name = mrb_iv_get(mrb, self, sym_character_name);
        // jump_height: (@jump_peak * @jump_peak - d * d) / 2, d = @jump_count - @jump_peak
        mrb_value jc = mrb_iv_get(mrb, self, sym_jump_count), jp = mrb_iv_get(mrb, self, sym_jump_peak);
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
    if (is_original(mrb, obj, slot)) return mrb_iv_get(mrb, obj, attr_iv[slot]);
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
    mrb_value tile = mrb_iv_get(mrb, self, sym_tile_id);
    mrb_value ch = mrb_iv_get(mrb, self, sym_character);
    if (mrb_integer_p(tile) && is_original(mrb, ch, A_CHAR_INDEX) && is_original(mrb, ch, A_PATTERN) &&
        is_original(mrb, ch, A_DIRECTION) && is_original(mrb, self, O_SRC_RECT)) {
        if (mrb_integer(tile) != 0) return mrb_nil_value();
        mrb_value index = attr(mrb, ch, A_CHAR_INDEX), pattern = attr(mrb, ch, A_PATTERN);
        mrb_value dir = attr(mrb, ch, A_DIRECTION), cw = mrb_iv_get(mrb, self, sym_cw), chh = mrb_iv_get(mrb, self, sym_ch);
        if (mrb_integer_p(index) && mrb_integer_p(pattern) && mrb_integer_p(dir) && mrb_integer_p(cw) && mrb_integer_p(chh)) {
            mrb_int i = mrb_integer(index), pt = mrb_integer(pattern) < 3 ? mrb_integer(pattern) : 1;
            mrb_int sx = (floor_mod(i, 4) * 3 + pt) * mrb_integer(cw);
            mrb_int sy = (int_div(i, 4) * 4 + int_div(mrb_integer(dir) - 2, 2)) * mrb_integer(chh);
            mrb_value rect = mrb_funcall_argv(mrb, self, orig_mid[O_SRC_RECT], 0, NULL);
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
static mrb_value update_other(mrb_state *mrb, mrb_value self) {
    mrb_value ch = mrb_iv_get(mrb, self, sym_character);
    mrb_value v;
    v = attr(mrb, ch, A_OPACITY);
    mrb_funcall_argv(mrb, self, sym_opacity_set, 1, &v);
    v = attr(mrb, ch, A_BLEND);
    mrb_funcall_argv(mrb, self, sym_blend_set, 1, &v);
    v = attr(mrb, ch, A_BUSH);
    mrb_funcall_argv(mrb, self, sym_bush_set, 1, &v);
    v = mrb_bool_value(!mrb_test(attr(mrb, ch, A_TRANSPARENT)));
    return mrb_funcall_argv(mrb, self, sym_visible_set, 1, &v);
}

// Sprite_Character#graphic_changed?:
//   @tile_id != @character.tile_id ||
//   @character_name != @character.character_name ||
//   @character_index != @character.character_index
static mrb_value graphic_changed_fast(mrb_state *mrb, mrb_value self) {
    mrb_value ch = mrb_iv_get(mrb, self, sym_character);
    if (!mrb_equal(mrb, mrb_iv_get(mrb, self, sym_tile_id), attr(mrb, ch, A_TILE_ID))) return mrb_true_value();
    if (!mrb_equal(mrb, mrb_iv_get(mrb, self, sym_character_name), attr(mrb, ch, A_CHAR_NAME))) return mrb_true_value();
    return mrb_bool_value(!mrb_equal(mrb, mrb_iv_get(mrb, self, sym_character_index), attr(mrb, ch, A_CHAR_INDEX)));
}
static mrb_value graphic_changed(mrb_state *mrb, mrb_value self) {
    return checked(mrb, self, graphic_changed_fast(mrb, self), TRUE, mrb_intern_lit(mrb, "__rgss_ruby_graphic_changed?"), 0, NULL);
}

// --- Event searches ---------------------------------------------------------

static mrb_bool same(mrb_state *mrb, mrb_value a, mrb_value b) {
    if (mrb_integer_p(a) && mrb_integer_p(b)) return mrb_integer(a) == mrb_integer(b);
    return mrb_equal(mrb, a, b); // what @x == x does for other values
}

// event.pos?(x, y) / event.pos_nt?(x, y)
static mrb_bool event_at(mrb_state *mrb, mrb_value ev, mrb_value x, mrb_value y, mrb_bool nt) {
    if (is_original(mrb, ev, nt ? O_POS_NT : O_POS) && (!nt || is_original(mrb, ev, O_POS))) {
        return same(mrb, mrb_iv_get(mrb, ev, sym_x), x) && same(mrb, mrb_iv_get(mrb, ev, sym_y), y) &&
               (!nt || !mrb_test(mrb_iv_get(mrb, ev, sym_through)));
    }
    mrb_value args[2] = { x, y };
    return mrb_test(mrb_funcall_argv(mrb, ev, orig_mid[nt ? O_POS_NT : O_POS], 2, args));
}

// event.starting
static mrb_bool event_starting(mrb_state *mrb, mrb_value ev) {
    if (is_original(mrb, ev, O_STARTING)) return mrb_test(mrb_iv_get(mrb, ev, sym_starting_iv));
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

// __rgss_install_native(klass, :name): replaces klass#name with the native
// version above, keeping the Ruby one as __rgss_ruby_<name> for fallback.
static mrb_value install_native(mrb_state *mrb, mrb_value self) {
    struct RClass *c;
    mrb_sym name;
    mrb_get_args(mrb, "cn", &c, &name);
    static const struct { const char *name; mrb_func_t f; mrb_aspec spec; } natives[] = {
        { "screen_x", screen_x, MRB_ARGS_NONE() },
        { "screen_y", screen_y, MRB_ARGS_NONE() },
        { "near_the_screen?", near_the_screen, MRB_ARGS_OPT(2) },
        { "update_src_rect", update_src_rect, MRB_ARGS_NONE() },
        { "update_other", update_other, MRB_ARGS_NONE() },
        { "graphic_changed?", graphic_changed, MRB_ARGS_NONE() },
    };
    const char *n = mrb_sym_name(mrb, name);
    for (size_t i = 0; i < sizeof natives / sizeof natives[0]; i++) {
        if (strcmp(n, natives[i].name) != 0) continue;
        char alias[64];
        snprintf(alias, sizeof alias, "__rgss_ruby_%s", n);
        mrb_define_alias_id(mrb, c, mrb_intern_cstr(mrb, alias), name);
        mrb_define_method(mrb, c, n, natives[i].f, natives[i].spec);
        return mrb_true_value();
    }
    mrb_raisef(mrb, E_ARGUMENT_ERROR, "no native %s", n);
    return mrb_nil_value();
}

void rgss_init_speedups(mrb_state *mrb) {
    static const char *const real_names[O_COUNT] = {
        "pos?", "pos_nt?", "starting", "adjust_x", "adjust_y", "loop_horizontal?", "loop_vertical?",
        "width", "height", "screen_tile_x", "screen_tile_y", "shift_y", "jump_height",
        "object_character?", "width", "height", "scroll_type", "width", "height",
        "tile_id", "character_name", "character_index", "pattern", "direction", "opacity", "blend_type",
        "bush_depth", "transparent", "src_rect",
    };
    for (int i = 0; i < O_COUNT; i++) orig_mid[i] = mrb_intern_cstr(mrb, real_names[i]);
    for (int i = A_TILE_ID; i <= A_TRANSPARENT; i++) {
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
#undef S
    struct RClass *k = mrb->kernel_module;
    mrb_define_method(mrb, k, "__rgss_note_original", note_original, MRB_ARGS_ARG(2, 1));
    mrb_define_method(mrb, k, "__rgss_install_native", install_native, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, k, "__rgss_events_at", events_at, MRB_ARGS_REQ(4));
    mrb_define_method(mrb, k, "__rgss_events_starting", events_starting, MRB_ARGS_REQ(1));
}
