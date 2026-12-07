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
// Two (shape, name) -> position entries per site: a few helpers read
// different variables, or objects of two classes, through one site.
typedef struct { const mrb_iv_shape *shape; mrb_sym sym; int idx; } IvEntry;
typedef struct { IvEntry e[2]; int hint; } IvSite;

static inline mrb_value ivget_site(mrb_state *mrb, mrb_value obj, mrb_sym sym, IvSite *site) {
    if (mrb_type(obj) == MRB_TT_OBJECT) {
        struct RObject *o = mrb_obj_ptr(obj);
        if (MRB_OBJ_SHAPED_P(o) && o->iv) {
            mrb_shaped_iv *siv = (mrb_shaped_iv *)o->iv;
            int idx;
            if (site->e[0].shape == siv->shape && site->e[0].sym == sym) {
                idx = site->e[0].idx;
            } else if (site->e[1].shape == siv->shape && site->e[1].sym == sym) {
                idx = site->e[1].idx;
            } else {
                idx = mrb_shape_lookup(mrb, siv->shape, sym);
                site->e[1] = site->e[0];
                site->e[0].shape = siv->shape;
                site->e[0].sym = sym;
                site->e[0].idx = idx;
            }
            if (idx < 0) return mrb_nil_value();
            mrb_value v = siv->values[idx];
            return mrb_undef_p(v) ? mrb_nil_value() : v;
        }
    }
    // variables in a table (C-backed objects like Sprite): try where it was last time
    if (mrb_type(obj) == MRB_TT_OBJECT || mrb_type(obj) == MRB_TT_CDATA) {
        mrb_value v;
        if (mrb_obj_iv_get_hint(mrb, mrb_obj_ptr(obj), sym, &site->hint, &v)) return v;
    }
    return mrb_iv_get(mrb, obj, sym);
}
#define IVGET(mrb, obj, sym) ({ static IvSite site_; ivget_site(mrb, obj, sym, &site_); })
// $global, the same way
#define GVGET(mrb, sym) ({ static int hint_ = -1; mrb_gv_get_hint(mrb, sym, &hint_); })
// Module::CONST defined in the module itself (else the normal lookup)
static mrb_value const_hint(mrb_state *mrb, struct RClass *m, mrb_sym sym, int *hint) {
    mrb_value v;
    if (mrb_obj_iv_get_hint(mrb, (struct RObject *)m, sym, hint, &v)) return v;
    return mrb_const_get(mrb, mrb_obj_value(m), sym);
}
#define CONSTGET(mrb, m, sym) ({ static int hint_ = -1; const_hint(mrb, m, sym, &hint_); })

// obj.@sym = v, the same way (falls back to mrb_iv_set for new variables,
// frozen objects and anything unusual, which raise or reshape as usual).
static inline void ivset_site(mrb_state *mrb, mrb_value obj, mrb_sym sym, mrb_value v, IvSite *site) {
    if (mrb_type(obj) == MRB_TT_OBJECT) {
        struct RObject *o = mrb_obj_ptr(obj);
        if (MRB_OBJ_SHAPED_P(o) && o->iv && !mrb_frozen_p(o)) {
            mrb_shaped_iv *siv = (mrb_shaped_iv *)o->iv;
            int idx;
            if (site->e[0].shape == siv->shape && site->e[0].sym == sym) {
                idx = site->e[0].idx;
            } else {
                idx = mrb_shape_lookup(mrb, siv->shape, sym);
                site->e[0].shape = siv->shape;
                site->e[0].sym = sym;
                site->e[0].idx = idx;
            }
            if (idx >= 0) {
                siv->values[idx] = v;
                mrb_field_write_barrier_value(mrb, (struct RBasic *)o, v);
                return;
            }
        }
    }
    mrb_iv_set(mrb, obj, sym, v);
}
#define IVSET(mrb, obj, sym, v) do { static IvSite site_; ivset_site(mrb, obj, sym, v, &site_); } while (0)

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
    // for the enemy-symbol script (Game_CharacterBase, Game_Map, Game_Interpreter, Game_Event, Game_Player)
    O_DIST_X, O_DIST_Y, A_X, A_Y, O_GM_INTERP, O_RUNNING, O_SCT, O_REACT_DIST, O_STEALTH,
    // Game_Player#dash? (the default one and the 8-direction script's) and what it uses
    O_GP_DASH, O_GP_DASH_8DIR, O_SW_GET, O_GM_DISABLE_DASH, O_MAP_DISABLE_DASH, O_GP_VEHICLE, O_GM_VEHICLE,
    // Game_Event#update (default), Game_Character#update (the symbol script's), check_event_trigger_auto
    O_GE_UPDATE, O_GC_UPDATE_SYM, O_CETA,
    O_EV_WRAPPER, // Game_Event#update as ruby/speedups.rb makes it (__rgss_event_update + interpreter)
    // Game_Map#refresh: Game_Event#refresh and what it calls, Game_SelfSwitches#[], tile? (both versions)
    O_GE_REFRESH, O_GE_FPP, O_GE_COND, O_SS_GET, O_TILE, O_TILE_C,
    O_GE_REFRESH_RG, O_REAL_FIRST_Z, // the region-passage script's Game_Event#refresh (+ real_first_z)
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
    "distance_x_from", "distance_y_from", "x", "y", "interpreter", "running?", "stop_count_threshold",
    "reaction_distance", "stealth?",
    "gp_dash", "gp_dash_8dir", "switches_get", "disable_dash?", "map_disable_dashing", "gp_vehicle", "gm_vehicle",
    "ge_update", "gc_update_sym", "check_event_trigger_auto",
    "ev_wrapper",
    "ge_refresh", "find_proper_page", "conditions_met?", "self_switches_get", "tile?", "tile_c",
    "ge_refresh_region", "real_first_z",
};
static mrb_method_t orig[O_COUNT];
static uint32_t notes_gen; // bumped when an original is recorded (cached answers depend on them)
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
        notes_gen++;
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

#define iv_num(mrb, obj, iv, n) to_num(IVGET(mrb, obj, iv), n) // (a site per use)

// Graphics.width / height (the C functions' values).
static mrb_bool graphics_size(mrb_state *mrb, int slot, mrb_int *out) {
    static struct RClass *graphics;
    if (!graphics) graphics = mrb_module_get(mrb, "Graphics");
    mrb_value g = mrb_obj_value(graphics);
    if (!is_original(mrb, g, slot)) return FALSE;
    *out = slot == O_GFX_W ? plat_game_w : plat_game_h;
    return TRUE;
}

// What adjust_x/y (and near_the_screen?, screen_x/y) rely on being original,
// checked once per (class of $game_map, class of its RPG::Map, method change)
// instead of on every call: the answers only depend on those.
typedef struct {
    struct RClass *gmc, *mapc;
    uint32_t gen, notes;
    mrb_bool valid;
    mrb_bool ok[2];      // adjust_x/y + loop_horizontal?/vertical? + scroll_type
    mrb_bool ok_loop[2]; // + width/height (both), screen_tile_x/y, Graphics.width/height
} MapCtx;
static MapCtx mctx;

static mrb_bool map_ctx(mrb_state *mrb, mrb_value gm, mrb_value *map) {
    if (mrb_immediate_p(gm)) return FALSE;
    *map = IVGET(mrb, gm, sym_map);
    if (mrb_immediate_p(*map)) return FALSE;
    struct RClass *gmc = mrb_class(mrb, gm), *mapc = mrb_class(mrb, *map);
    if (!mctx.valid || mctx.gmc != gmc || mctx.mapc != mapc || mctx.gen != mrb_method_gen || mctx.notes != notes_gen) {
        mrb_int g;
        for (int v = 0; v < 2; v++) {
            mctx.ok[v] = is_original(mrb, gm, v ? O_ADJ_Y : O_ADJ_X) && is_original(mrb, gm, v ? O_LOOP_V : O_LOOP_H) &&
                         is_original(mrb, *map, O_MAP_SCROLL);
            mctx.ok_loop[v] = mctx.ok[v] && is_original(mrb, gm, v ? O_GM_H : O_GM_W) &&
                              is_original(mrb, *map, v ? O_MAP_H : O_MAP_W) && is_original(mrb, gm, v ? O_TILE_Y : O_TILE_X) &&
                              graphics_size(mrb, v ? O_GFX_H : O_GFX_W, &g);
        }
        mctx.gmc = gmc;
        mctx.mapc = mapc;
        mctx.gen = mrb_method_gen;
        mctx.notes = notes_gen;
        mctx.valid = TRUE;
    }
    return TRUE;
}

// $game_map.adjust_x(x) / adjust_y(y), if everything it uses is original.
static mrb_bool adjust(mrb_state *mrb, mrb_value gm, Num x, int vertical, Num *out) {
    mrb_value map;
    if (!map_ctx(mrb, gm, &map) || !mctx.ok[vertical]) return FALSE;
    mrb_value st = IVGET(mrb, map, sym_scroll_type);
    Num d;
    if (!mrb_integer_p(st) || !iv_num(mrb, gm, vertical ? sym_display_y : sym_display_x, &d)) return FALSE;
    mrb_int s = mrb_integer(st);
    mrb_bool loop = vertical ? (s == 1 || s == 3) : (s == 2 || s == 3);
    if (loop) {
        // x < @display_x - (width - screen_tile_x) / 2  ?  x - @display_x + @map.width
        mrb_value mw = IVGET(mrb, map, vertical ? sym_height : sym_width);
        if (!mctx.ok_loop[vertical] || !mrb_integer_p(mw)) return FALSE;
        mrb_int tiles = int_div(vertical ? plat_game_h : plat_game_w, 32);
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
    mrb_value gm = GVGET(mrb, sym_game_map);
    Num rx, a;
    if (iv_num(mrb, self, sym_real_x, &rx) && adjust(mrb, gm, rx, 0, &a))
        return checked(mrb, self, num_value(mrb, num_add(num_mul(a, num_int(32)), num_int(16))), TRUE,
                       sym_ruby_screen_x, 0, NULL);
    return mrb_funcall_argv(mrb, self, sym_ruby_screen_x, 0, NULL);
}

// Game_CharacterBase#screen_y:
//   $game_map.adjust_y(@real_y) * 32 + 32 - shift_y - jump_height
static mrb_value screen_y(mrb_state *mrb, mrb_value self) {
    mrb_value gm = GVGET(mrb, sym_game_map);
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
static mrb_bool near_fast(mrb_state *mrb, mrb_value self, mrb_value dxv, mrb_value dyv, mrb_bool *out) {
    mrb_value gm = GVGET(mrb, sym_game_map);
    Num rx, ry, ax, ay;
    mrb_int gw, gh;
    if (mrb_integer_p(dxv) && mrb_integer_p(dyv) && iv_num(mrb, self, sym_real_x, &rx) &&
        iv_num(mrb, self, sym_real_y, &ry) && graphics_size(mrb, O_GFX_W, &gw) &&
        graphics_size(mrb, O_GFX_H, &gh) && adjust(mrb, gm, rx, 0, &ax) && adjust(mrb, gm, ry, 1, &ay)) {
        ax = num_sub(ax, num_int(int_div(int_div(gw, 2), 32)));
        ay = num_sub(ay, num_int(int_div(int_div(gh, 2), 32)));
        Num dx = num_int(mrb_integer(dxv)), dy = num_int(mrb_integer(dyv));
        Num ndx = num_int(-dx.i), ndy = num_int(-dy.i);
        *out = num_le(ndx, ax) && num_le(ax, dx) && num_le(ndy, ay) && num_le(ay, dy);
        return TRUE;
    }
    return FALSE;
}

static mrb_value near_the_screen(mrb_state *mrb, mrb_value self) {
    mrb_value dxv = mrb_fixnum_value(12), dyv = mrb_fixnum_value(8);
    mrb_int argc = mrb_get_args(mrb, "|oo", &dxv, &dyv);
    mrb_value args[2] = { dxv, dyv };
    mrb_bool r;
    if (near_fast(mrb, self, dxv, dyv, &r)) return checked(mrb, self, mrb_bool_value(r), TRUE, sym_ruby_near_the_screen, argc, args);
    return mrb_funcall_argv(mrb, self, sym_ruby_near_the_screen, argc, args);
}

// --- Sprite_Character -------------------------------------------------------

// character.<attribute>: the instance variable if the reader is the original.
static mrb_sym attr_iv[O_COUNT]; // "@name" for the attribute slots
static mrb_value attr(mrb_state *mrb, mrb_value obj, int slot) {
    static IvSite sites[O_COUNT];
    if (is_original(mrb, obj, slot)) return ivget_site(mrb, obj, attr_iv[slot], &sites[slot]);
    return mrb_funcall_argv(mrb, obj, orig_mid[slot], 0, NULL);
}

// What Sprite_Character's native updates rely on being original, checked
// once per (sprite class, character class, method change) instead of on
// every call (dozens per sprite per frame).
typedef struct {
    struct RClass *sc, *cc;
    uint32_t gen, notes;
    mrb_bool valid;
    mrb_bool attr_ok[O_COUNT];     // the character's attribute readers (A_*)
    mrb_bool set_ok[O_COUNT];      // the sprite's setters (O_SET_*)
    mrb_bool src_rect_ok;          // Sprite#src_rect (the engine's: @src_rect)
} SprCtx;
static SprCtx sctx;
static mrb_sym sym_src_rect_iv;

static const SprCtx *spr_ctx(mrb_state *mrb, mrb_value self, mrb_value ch) {
    if (mrb_immediate_p(self) || mrb_immediate_p(ch)) return NULL;
    struct RClass *sc = mrb_class(mrb, self), *cc = mrb_class(mrb, ch);
    if (sctx.valid && sctx.sc == sc && sctx.cc == cc && sctx.gen == mrb_method_gen && sctx.notes == notes_gen) return &sctx;
    static const int attrs[] = { A_TILE_ID, A_CHAR_NAME, A_CHAR_INDEX, A_PATTERN, A_DIRECTION, A_OPACITY, A_BLEND,
                                 A_BUSH, A_TRANSPARENT, A_ANIM_ID, A_BALLOON_ID };
    static const int sets[] = { O_SET_X, O_SET_Y, O_SET_Z, O_SET_OPACITY, O_SET_BLEND, O_SET_BUSH, O_SET_VISIBLE };
    memset(sctx.attr_ok, 0, sizeof sctx.attr_ok);
    memset(sctx.set_ok, 0, sizeof sctx.set_ok);
    for (unsigned i = 0; i < sizeof attrs / sizeof attrs[0]; i++) sctx.attr_ok[attrs[i]] = is_original(mrb, ch, attrs[i]);
    for (unsigned i = 0; i < sizeof sets / sizeof sets[0]; i++) sctx.set_ok[sets[i]] = is_original(mrb, self, sets[i]);
    sctx.src_rect_ok = is_original(mrb, self, O_SRC_RECT);
    sctx.sc = sc;
    sctx.cc = cc;
    sctx.gen = mrb_method_gen;
    sctx.notes = notes_gen;
    sctx.valid = TRUE;
    return &sctx;
}

// character.<attribute> with the reader known to be the original (ctx)
static mrb_value attr_c(mrb_state *mrb, const SprCtx *c, mrb_value obj, int slot) {
    static IvSite sites[O_COUNT];
    if (c && c->attr_ok[slot]) return ivget_site(mrb, obj, attr_iv[slot], &sites[slot]);
    return mrb_funcall_argv(mrb, obj, orig_mid[slot], 0, NULL);
}

// sprite.<field> = v, the engine's setter known (ctx) to be in place
static void set_field_c(mrb_state *mrb, const SprCtx *c, mrb_value self, int slot, int field, mrb_sym setter, mrb_value v) {
    if (c && c->set_ok[slot]) {
        if (mrb_integer_p(v) && rgss_sprite_set(mrb, self, field, mrb_integer(v))) return;
        if (mrb_float_p(v) && rgss_sprite_set(mrb, self, field, (mrb_int)mrb_float(v))) return; // (to_i)
    }
    mrb_funcall_argv(mrb, self, setter, 1, &v);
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
    const SprCtx *c = spr_ctx(mrb, self, ch);
    if (mrb_integer_p(tile) && c && c->attr_ok[A_CHAR_INDEX] && c->attr_ok[A_PATTERN] && c->attr_ok[A_DIRECTION] &&
        c->src_rect_ok) {
        if (mrb_integer(tile) != 0) return mrb_nil_value();
        mrb_value index = attr_c(mrb, c, ch, A_CHAR_INDEX), pattern = attr_c(mrb, c, ch, A_PATTERN);
        mrb_value dir = attr_c(mrb, c, ch, A_DIRECTION), cw = IVGET(mrb, self, sym_cw), chh = IVGET(mrb, self, sym_ch);
        if (mrb_integer_p(index) && mrb_integer_p(pattern) && mrb_integer_p(dir) && mrb_integer_p(cw) && mrb_integer_p(chh)) {
            mrb_int i = mrb_integer(index), pt = mrb_integer(pattern) < 3 ? mrb_integer(pattern) : 1;
            mrb_int sx = (floor_mod(i, 4) * 3 + pt) * mrb_integer(cw);
            mrb_int sy = (int_div(i, 4) * 4 + int_div(mrb_integer(dir) - 2, 2)) * mrb_integer(chh);
            mrb_value rect = IVGET(mrb, self, sym_src_rect_iv); // (the engine's src_rect reader returns it)
            if (mrb_nil_p(rect)) rect = mrb_funcall_argv(mrb, self, orig_mid[O_SRC_RECT], 0, NULL);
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
    const SprCtx *c = spr_ctx(mrb, self, ch);
    set_field_c(mrb, c, self, O_SET_OPACITY, RGSS_SPR_OPACITY, sym_opacity_set, attr_c(mrb, c, ch, A_OPACITY));
    set_field_c(mrb, c, self, O_SET_BLEND, RGSS_SPR_BLEND, sym_blend_set, attr_c(mrb, c, ch, A_BLEND));
    set_field_c(mrb, c, self, O_SET_BUSH, RGSS_SPR_BUSH, sym_bush_set, attr_c(mrb, c, ch, A_BUSH));
    mrb_value v = mrb_bool_value(!mrb_test(attr_c(mrb, c, ch, A_TRANSPARENT)));
    if (c && c->set_ok[O_SET_VISIBLE]) rgss_sprite_set(mrb, self, RGSS_SPR_VISIBLE, mrb_test(v));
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
    const SprCtx *c = spr_ctx(mrb, self, ch);
    if (!mrb_equal(mrb, IVGET(mrb, self, sym_tile_id), attr_c(mrb, c, ch, A_TILE_ID))) return mrb_true_value();
    if (!mrb_equal(mrb, IVGET(mrb, self, sym_character_name), attr_c(mrb, c, ch, A_CHAR_NAME))) return mrb_true_value();
    return mrb_bool_value(!mrb_equal(mrb, IVGET(mrb, self, sym_character_index), attr_c(mrb, c, ch, A_CHAR_INDEX)));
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
        // (the engine's reader: a C function defined on Sprite itself)
        MEMO_SET(mm, k, !MRB_METHOD_UNDEF_P(m) &&
                            (MRB_METHOD_FUNC_P(m) || (resolve(m) && MRB_PROC_CFUNC_P(resolve(m)))) &&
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

static void clear_class_array(mrb_state *mrb, struct RClass *c, mrb_sym cv, int *hint) {
    mrb_value a;
    // (defined in c itself: its own table, where a class variable lookup looks first)
    if (!mrb_obj_iv_get_hint(mrb, (struct RObject *)c, cv, hint, &a)) a = mrb_cv_get(mrb, mrb_obj_value(c), cv);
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
    static int h1 = -1, h2 = -1;
    clear_class_array(mrb, sb, sym_ani_checker, &h1);
    clear_class_array(mrb, sb, sym_ani_spr_checker, &h2);

    // A character whose picture is well outside the part of the map the PSP
    // shows (the 480x272 camera around the player, plus 2 tiles: the camera
    // is from the last frame), not jumping, its sprite not zoomed/rotated and
    // with no animation or balloon on it, can't be seen: its picture,
    // position and look aren't worth working out (~100 such sprites per frame
    // on big maps). It's fully updated again before it can come into view.
    // New animations/balloons still start below.
    mrb_value bd = IVGET(mrb, self, sym_balloon_duration);
    mrb_value ch = IVGET(mrb, self, sym_character);
    mrb_bool far = FALSE;
    if (mrb_nil_p(IVGET(mrb, self, sym_animation)) && mrb_integer_p(bd) && mrb_integer(bd) <= 0 &&
        !mrb_test(IVGET(mrb, self, sym_balloon_sprite)) && !mrb_immediate_p(ch) && rgss_sprite_untransformed(mrb, self)) {
        mrb_value cw = IVGET(mrb, self, sym_cw), chh = IVGET(mrb, self, sym_ch), jc = IVGET(mrb, ch, sym_jump_count);
        mrb_value gm = GVGET(mrb, sym_game_map);
        Num rx, ry, ax, ay;
        if (mrb_integer_p(cw) && mrb_integer_p(chh) && mrb_integer_p(jc) && mrb_integer(jc) == 0 &&
            iv_num(mrb, ch, sym_real_x, &rx) && iv_num(mrb, ch, sym_real_y, &ry) && adjust(mrb, gm, rx, 0, &ax) &&
            adjust(mrb, gm, ry, 1, &ay)) {
            // the picture: cw x ch, its bottom center at the character's screen position
            float sx = ax.f * 32 + 16, sy = ay.f * 32 + 32, hw = mrb_integer(cw) / 2.0f, h = (float)mrb_integer(chh);
            int cx, cy, cwid, chei;
            rgss_camera_rect(&cx, &cy, &cwid, &chei);
            const float m = 64;
            far = sx + hw + m < cx || sx - hw - m > cx + cwid || sy + m < cy || sy - h - m > cy + chei;
        }
    }
    if (!far) {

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
    }
    // update_balloon: only while @balloon_duration > 0
    if (!(is_original(mrb, self, O_SC_UPDATE_BALLOON) && mrb_integer_p(bd) && mrb_integer(bd) <= 0))
        mrb_funcall_argv(mrb, self, sym_update_balloon, 0, NULL);
    // setup_new_effect: only when an animation or balloon is about to start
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

static mrb_bool call_dash(mrb_state *mrb, mrb_value ch);

// $game_variables[id] (Game_Variables#[]: @data[id] || 0)
static mrb_value variable(mrb_state *mrb, mrb_int id) {
    mrb_value gv = GVGET(mrb, sym_game_variables);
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
    mrb_bool dash = is_original(mrb, self, O_DASH) ? FALSE : call_dash(mrb, self);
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
        mrb_value dp = CONSTGET(mrb, mc, sym_dash_plus);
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
mrb_value rgss_cao_self_movement(mrb_state *mrb, mrb_value self); // (the symbol scripts' natives, below)
mrb_value rgss_sym_self_movement(mrb_state *mrb, mrb_value self);

// The supers Game_Event#update_stop reaches must be the defaults too.
static mrb_bool stop_chain_ok(mrb_state *mrb) {
    static struct RClass *ge, *gc;
    if (!ge) { ge = mrb_class_get(mrb, "Game_Event"); gc = mrb_class_get(mrb, "Game_Character"); }
    static Memo chain;
    if (!MEMO_HIT(&chain, ge)) {
        struct RClass *c1 = ge->super, *c2 = gc->super;
        mrb_sym us = orig_mid[O_GCB_UPDATE_STOP];
        MEMO_SET(&chain, ge, have[O_GC_UPDATE_STOP] && have[O_GCB_UPDATE_STOP] &&
                                 same_method(mrb_method_search_vm(mrb, &c1, us), orig[O_GC_UPDATE_STOP]) &&
                                 same_method(mrb_method_search_vm(mrb, &c2, us), orig[O_GCB_UPDATE_STOP]));
    }
    return chain.r;
}

static void char_update_stop(mrb_state *mrb, mrb_value self) {
    int level = is_original(mrb, self, O_GE_UPDATE_STOP) ? 3 : is_original(mrb, self, O_GC_UPDATE_STOP) ? 2
              : is_original(mrb, self, O_GCB_UPDATE_STOP) ? 1 : 0;
    struct { mrb_bool r; } chain = { stop_chain_ok(mrb) };
    Num sc;
    if (level == 0 || (level >= 2 && !chain.r) || !iv_num(mrb, self, sym_stop_count, &sc)) {
        mrb_funcall_argv(mrb, self, orig_mid[O_GCB_UPDATE_STOP], 0, NULL);
        return;
    }
    if (!mrb_test(IVGET(mrb, self, sym_locked))) mrb_iv_set(mrb, self, sym_stop_count, num_value(mrb, num_add(sc, num_int(1))));
    if (level >= 2 && mrb_test(IVGET(mrb, self, sym_move_route_forcing)))
        mrb_funcall_argv(mrb, self, sym_update_routine_move, 0, NULL);
    if (level == 3 && !mrb_test(IVGET(mrb, self, sym_move_route_forcing))) {
        // (the natives below directly when they're this event's method)
        if (is_native(mrb, self, sym_update_self_movement, rgss_sym_self_movement)) rgss_sym_self_movement(mrb, self);
        else if (is_native(mrb, self, sym_update_self_movement, rgss_cao_self_movement)) rgss_cao_self_movement(mrb, self);
        else mrb_funcall_argv(mrb, self, sym_update_self_movement, 0, NULL);
    }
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


// --- Game_Player#dash? ---------------------------------------------------------
// Asked by every enemy symbol every frame (how far it reacts), and by the
// player's own move speed. Default:
//   return false if @move_route_forcing
//   return false if $game_map.disable_dash?
//   return false if vehicle
//   return Input.press?(:A)
// The 8-direction script's (with the default as dash_rev?):
//   return false if $game_switches[MOVE_CONTROL::DASH_SEAL] == true
//   if $game_switches[MOVE_CONTROL::DASH_REV] == true
//     return false if @move_route_forcing / disable_dash? / vehicle / Input.press?(:A); true
//   else dash_rev? end

static mrb_sym sym_vehicle_type, sym_vehicles, sym_disable_dashing, sym_boat, sym_ship, sym_airship, sym_press,
    sym_dash_rev, sym_dash_seal, sym_dash_rev_c, sym_ruby_dash, sym_game_switches;
static mrb_value gp_dash_m(mrb_state *mrb, mrb_value self);

// $game_switches[id], 0 on success
static mrb_bool switch_get(mrb_state *mrb, mrb_int id, mrb_value *out) {
    mrb_value gs = GVGET(mrb, sym_game_switches);
    if (!is_original(mrb, gs, O_SW_GET)) return FALSE;
    mrb_value data = IVGET(mrb, gs, sym_data);
    if (!mrb_array_p(data)) return FALSE;
    mrb_value v = (id >= 0 && id < RARRAY_LEN(data)) ? RARRAY_PTR(data)[id] : mrb_nil_value();
    *out = mrb_test(v) ? v : mrb_false_value();
    return TRUE;
}

// The checks both versions share: @move_route_forcing, $game_map.disable_dash?,
// vehicle (Game_Map#vehicle: @vehicles[0/1/2] for :boat/:ship/:airship).
static mrb_bool dash_blocked(mrb_state *mrb, mrb_value pl, mrb_bool *blocked) {
    *blocked = TRUE;
    if (mrb_test(IVGET(mrb, pl, sym_move_route_forcing))) return TRUE;
    mrb_value gm = GVGET(mrb, sym_game_map);
    if (!is_original(mrb, gm, O_GM_DISABLE_DASH)) return FALSE;
    mrb_value map = IVGET(mrb, gm, sym_map);
    if (!is_original(mrb, map, O_MAP_DISABLE_DASH)) return FALSE;
    if (mrb_test(IVGET(mrb, map, sym_disable_dashing))) return TRUE;
    if (!is_original(mrb, pl, O_GP_VEHICLE) || !is_original(mrb, gm, O_GM_VEHICLE)) return FALSE;
    mrb_value vt = IVGET(mrb, pl, sym_vehicle_type);
    if (mrb_symbol_p(vt)) {
        mrb_sym t = mrb_symbol(vt);
        int i = t == sym_boat ? 0 : t == sym_ship ? 1 : t == sym_airship ? 2 : -1;
        if (i >= 0) {
            mrb_value vs = IVGET(mrb, gm, sym_vehicles);
            if (!mrb_array_p(vs)) return FALSE;
            if (i < RARRAY_LEN(vs) && mrb_test(RARRAY_PTR(vs)[i])) return TRUE;
        }
    } else if (!mrb_nil_p(vt)) {
        return FALSE; // (`type == :boat` on something unusual: let Ruby decide)
    }
    *blocked = FALSE;
    return TRUE;
}

static mrb_bool press_a(mrb_state *mrb) {
    static struct RClass *input;
    if (!input) input = mrb_module_get(mrb, "Input");
    mrb_value a = mrb_symbol_value(mrb_intern_lit(mrb, "A"));
    return mrb_test(mrb_funcall_argv(mrb, mrb_obj_value(input), sym_press, 1, &a)); // (a C function)
}

static mrb_bool gp_dash_fast(mrb_state *mrb, mrb_value pl, mrb_bool *out) {
    mrb_bool blocked;
    if (is_original(mrb, pl, O_GP_DASH)) {
        if (!dash_blocked(mrb, pl, &blocked)) return FALSE;
        *out = !blocked && press_a(mrb);
        return TRUE;
    }
    // (once ours is installed, the 8-direction one is kept as __rgss_ruby_dash?)
    if (!is_original(mrb, pl, O_GP_DASH_8DIR) && !is_method(mrb, pl, sym_ruby_dash, O_GP_DASH_8DIR)) return FALSE;
    static struct RClass *mc;
    if (!mc) mc = mrb_module_get(mrb, "MOVE_CONTROL");
    mrb_value seal = CONSTGET(mrb, mc, sym_dash_seal);
    mrb_value rev = CONSTGET(mrb, mc, sym_dash_rev_c);
    mrb_value sv, rv;
    if (!mrb_integer_p(seal) || !mrb_integer_p(rev) || !switch_get(mrb, mrb_integer(seal), &sv)) return FALSE;
    if (mrb_true_p(sv)) { *out = FALSE; return TRUE; } // (`== true`: only true itself)
    if (!switch_get(mrb, mrb_integer(rev), &rv)) return FALSE;
    if (!mrb_true_p(rv) && !is_method(mrb, pl, sym_dash_rev, O_GP_DASH)) return FALSE;
    if (!dash_blocked(mrb, pl, &blocked)) return FALSE;
    if (blocked) { *out = FALSE; return TRUE; }
    *out = mrb_true_p(rv) ? !press_a(mrb) : press_a(mrb);
    return TRUE;
}
static mrb_value gp_dash_m(mrb_state *mrb, mrb_value self) {
    mrb_bool d;
    if (gp_dash_fast(mrb, self, &d)) return checked(mrb, self, mrb_bool_value(d), TRUE, sym_ruby_dash, 0, NULL);
    return mrb_funcall_argv(mrb, self, sym_ruby_dash, 0, NULL);
}
// character.dash?, natively when it's ours
static mrb_bool call_dash(mrb_state *mrb, mrb_value ch) {
    static mrb_sym dash;
    if (!dash) dash = mrb_intern_lit(mrb, "dash?");
    mrb_bool d;
    if (is_native(mrb, ch, dash, gp_dash_m) && gp_dash_fast(mrb, ch, &d)) return d;
    return mrb_test(mrb_funcall_argv(mrb, ch, dash, 0, NULL));
}

// --- The enemy-symbol script (シンボルエンカウント) --------------------------
// Each map has up to ~100 enemy symbols that check every frame how far the
// player is (several times), whether to chase, how see-through to be, and
// whether to move. These are those methods, natively. A method that calls
// another goes through it natively only while that one is still ours (is_native),
// else calls it; values that aren't plain Integers use the Ruby code.

static mrb_sym sym_trigger;
static mrb_sym sym_game_player, sym_symbol_encount, sym_wait_count, sym_forming, sym_rdist, sym_rdist_dash,
    sym_visibility_distance, sym_origin_opacity, sym_opacity_iv, sym_erased, sym_stealth_count, sym_fiber,
    sym_interpreter_iv, sym_move_frequency, sym_move_type, sym_uninhibited, sym_dash_m, sym_start_forming,
    sym_end_forming, sym_reaction_movement, sym_nonreaction_movement, sym_move_type_random,
    sym_move_type_toward_player, sym_move_type_custom, sym_update_with_symbol, sym_near_m, sym_dfp_m,
    sym_reaction_m, sym_active_m, sym_usr_m, sym_usm_m, sym_self_movable_m, sym_cao_usm_m, sym_le, sym_gt,
    sym_next, sym_ruby_dfp, sym_ruby_reaction, sym_ruby_active, sym_ruby_usr, sym_ruby_uso, sym_ruby_usm,
    sym_ruby_sym_usm, sym_ruby_self_movable, sym_ruby_sym_update;

static mrb_value dfp_m(mrb_state *mrb, mrb_value self);
static mrb_value reaction_m(mrb_state *mrb, mrb_value self);
static mrb_value active_m(mrb_state *mrb, mrb_value self);
static mrb_value usr_m(mrb_state *mrb, mrb_value self);
static mrb_value sym_usm_m_(mrb_state *mrb, mrb_value self);
static mrb_value self_movable_m(mrb_state *mrb, mrb_value self);

// distance_x_from(x) / distance_y_from(y) (Game_CharacterBase), for Integers:
//   result = @x - x
//   if $game_map.loop_horizontal? && result.abs > $game_map.width / 2
//     result += result < 0 ? $game_map.width : -$game_map.width
static mrb_bool dist_axis(mrb_state *mrb, mrb_value self, mrb_value gm, mrb_int other, int vertical, mrb_int *out) {
    if (!is_original(mrb, self, vertical ? O_DIST_Y : O_DIST_X) || !is_original(mrb, gm, vertical ? O_LOOP_V : O_LOOP_H))
        return FALSE;
    mrb_value mine = IVGET(mrb, self, vertical ? sym_y : sym_x), map = IVGET(mrb, gm, sym_map);
    if (!mrb_integer_p(mine) || !is_original(mrb, map, O_MAP_SCROLL)) return FALSE;
    mrb_value st = IVGET(mrb, map, sym_scroll_type);
    if (!mrb_integer_p(st)) return FALSE;
    mrb_int t = mrb_integer(st), r = mrb_integer(mine) - other;
    if (vertical ? (t == 1 || t == 3) : (t == 2 || t == 3)) {
        mrb_value mw = IVGET(mrb, map, vertical ? sym_height : sym_width);
        if (!is_original(mrb, gm, vertical ? O_GM_H : O_GM_W) || !is_original(mrb, map, vertical ? O_MAP_H : O_MAP_W) ||
            !mrb_integer_p(mw))
            return FALSE;
        mrb_int w = mrb_integer(mw);
        if ((r < 0 ? -r : r) > int_div(w, 2)) r += r < 0 ? w : -w;
    }
    *out = r;
    return TRUE;
}

// distance_from_player:
//   distance_x_from($game_player.x).abs + distance_y_from($game_player.y).abs
static mrb_bool dfp_fast(mrb_state *mrb, mrb_value self, mrb_int *out) {
    mrb_value pl = GVGET(mrb, sym_game_player), gm = GVGET(mrb, sym_game_map);
    if (!is_original(mrb, pl, A_X) || !is_original(mrb, pl, A_Y)) return FALSE;
    mrb_value px = IVGET(mrb, pl, sym_x), py = IVGET(mrb, pl, sym_y);
    mrb_int dx, dy;
    if (!mrb_integer_p(px) || !mrb_integer_p(py) || !dist_axis(mrb, self, gm, mrb_integer(px), 0, &dx) ||
        !dist_axis(mrb, self, gm, mrb_integer(py), 1, &dy))
        return FALSE;
    *out = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    return TRUE;
}
static mrb_value dfp_m(mrb_state *mrb, mrb_value self) {
    mrb_int d;
    if (dfp_fast(mrb, self, &d)) return checked(mrb, self, mrb_int_value(mrb, d), TRUE, sym_ruby_dfp, 0, NULL);
    return mrb_funcall_argv(mrb, self, sym_ruby_dfp, 0, NULL);
}
static mrb_value call_dfp(mrb_state *mrb, mrb_value self) {
    mrb_int d;
    if (is_native(mrb, self, sym_dfp_m, dfp_m) && dfp_fast(mrb, self, &d)) return mrb_int_value(mrb, d);
    return mrb_funcall_argv(mrb, self, sym_dfp_m, 0, NULL);
}

// a <= b / a > b with Ruby's rules (the method when not both numbers)
static mrb_bool rb_le(mrb_state *mrb, mrb_value a, mrb_value b) {
    Num x, y;
    if (to_num(a, &x) && to_num(b, &y)) return num_le(x, y);
    return mrb_test(mrb_funcall_argv(mrb, a, sym_le, 1, &b));
}
static mrb_bool rb_gt(mrb_state *mrb, mrb_value a, mrb_value b) {
    Num x, y;
    if (to_num(a, &x) && to_num(b, &y)) return num_lt(y, x);
    return mrb_test(mrb_funcall_argv(mrb, a, sym_gt, 1, &b));
}

// reaction_distance:
//   if @forming then @reaction_distance_with_dash.next
//   elsif $game_player.dash? && $game_player.moving? then @reaction_distance_with_dash
//   else @reaction_distance end
static mrb_value call_reaction_distance(mrb_state *mrb, mrb_value self) {
    if (!is_original(mrb, self, O_REACT_DIST)) return mrb_funcall_argv(mrb, self, orig_mid[O_REACT_DIST], 0, NULL);
    if (mrb_test(IVGET(mrb, self, sym_forming))) {
        mrb_value v = IVGET(mrb, self, sym_rdist_dash);
        if (mrb_integer_p(v)) return mrb_int_value(mrb, mrb_integer(v) + 1);
        return mrb_funcall_argv(mrb, v, sym_next, 0, NULL);
    }
    mrb_value pl = GVGET(mrb, sym_game_player);
    if (call_dash(mrb, pl) && char_moving(mrb, pl))
        return IVGET(mrb, self, sym_rdist_dash);
    return IVGET(mrb, self, sym_rdist);
}

// reaction?: distance_from_player <= reaction_distance
static mrb_bool reaction_fast(mrb_state *mrb, mrb_value self) {
    mrb_value d = call_dfp(mrb, self);
    return rb_le(mrb, d, call_reaction_distance(mrb, self));
}
static mrb_value reaction_m(mrb_state *mrb, mrb_value self) {
    return checked(mrb, self, mrb_bool_value(reaction_fast(mrb, self)), TRUE, sym_ruby_reaction, 0, NULL);
}
static mrb_value call_reaction(mrb_state *mrb, mrb_value self) {
    if (is_native(mrb, self, sym_reaction_m, reaction_m)) return mrb_bool_value(reaction_fast(mrb, self));
    return mrb_funcall_argv(mrb, self, sym_reaction_m, 0, NULL);
}

// active_symbol_encount?:
//   if $game_map.interpreter.running? then false
//   elsif @erased || $game_player.stealth? then @forming = false; false
//   else true end
static mrb_bool active_fast(mrb_state *mrb, mrb_value self) {
    mrb_value gm = GVGET(mrb, sym_game_map);
    mrb_value in = is_original(mrb, gm, O_GM_INTERP) ? IVGET(mrb, gm, sym_interpreter_iv)
                                                     : mrb_funcall_argv(mrb, gm, orig_mid[O_GM_INTERP], 0, NULL);
    mrb_bool running = is_original(mrb, in, O_RUNNING) ? !mrb_nil_p(IVGET(mrb, in, sym_fiber))
                                                       : mrb_test(mrb_funcall_argv(mrb, in, orig_mid[O_RUNNING], 0, NULL));
    if (running) return FALSE;
    mrb_bool off = mrb_test(IVGET(mrb, self, sym_erased));
    if (!off) {
        mrb_value pl = GVGET(mrb, sym_game_player), sc;
        if (is_original(mrb, pl, O_STEALTH) && mrb_integer_p(sc = IVGET(mrb, pl, sym_stealth_count)))
            off = mrb_integer(sc) != 0;
        else
            off = mrb_test(mrb_funcall_argv(mrb, pl, orig_mid[O_STEALTH], 0, NULL));
    }
    if (off) {
        IVSET(mrb, self, sym_forming, mrb_false_value());
        return FALSE;
    }
    return TRUE;
}
static mrb_value active_m(mrb_state *mrb, mrb_value self) {
    return mrb_bool_value(active_fast(mrb, self)); // (not checked: it has a side effect)
}
static mrb_bool call_active(mrb_state *mrb, mrb_value self) {
    if (is_native(mrb, self, sym_active_m, active_m)) return active_fast(mrb, self);
    return mrb_test(mrb_funcall_argv(mrb, self, sym_active_m, 0, NULL));
}

// update_symbol_reaction:
//   if active_symbol_encount?
//     if !@forming && reaction? then start_forming
//     elsif @forming && !reaction? then end_forming end
//     @forming = reaction?
//   end
static void usr_fast(mrb_state *mrb, mrb_value self) {
    if (!call_active(mrb, self)) return;
    if (!mrb_test(IVGET(mrb, self, sym_forming))) {
        if (mrb_test(call_reaction(mrb, self))) mrb_funcall_argv(mrb, self, sym_start_forming, 0, NULL);
    } else if (!mrb_test(call_reaction(mrb, self))) {
        mrb_funcall_argv(mrb, self, sym_end_forming, 0, NULL);
    }
    IVSET(mrb, self, sym_forming, call_reaction(mrb, self));
}
static mrb_value usr_m(mrb_state *mrb, mrb_value self) {
    usr_fast(mrb, self);
    return mrb_nil_value(); // (the Ruby method's value isn't used by the script)
}

// Game_Event#update (the script's):
//   update_symbol_reaction if @symbol_encount && @wait_count <= 0 && !@move_route_forcing
//   _update_with_symbol
static mrb_value sym_update_m(mrb_state *mrb, mrb_value self) {
    if (mrb_test(IVGET(mrb, self, sym_symbol_encount)) &&
        rb_le(mrb, IVGET(mrb, self, sym_wait_count), mrb_fixnum_value(0)) &&
        !mrb_test(IVGET(mrb, self, sym_move_route_forcing))) {
        if (is_native(mrb, self, sym_usr_m, usr_m)) usr_fast(mrb, self);
        else mrb_funcall_argv(mrb, self, sym_usr_m, 0, NULL);
    }
    return mrb_funcall_argv(mrb, self, sym_update_with_symbol, 0, NULL);
}

// update_symbol_opacity (Game_Event's):
//   if @visibility_distance.zero? then @opacity = @origin_opacity
//   else @opacity = @origin_opacity - 50 * (distance_from_player - @visibility_distance) end
static mrb_value uso_m(mrb_state *mrb, mrb_value self) {
    mrb_value vd = IVGET(mrb, self, sym_visibility_distance);
    if (mrb_integer_p(vd)) {
        if (mrb_integer(vd) == 0) {
            mrb_value o = IVGET(mrb, self, sym_origin_opacity);
            IVSET(mrb, self, sym_opacity_iv, o);
            return o;
        }
        mrb_value oo = IVGET(mrb, self, sym_origin_opacity);
        if (mrb_integer_p(oo)) {
            mrb_value d = call_dfp(mrb, self);
            if (mrb_integer_p(d)) {
                mrb_value o = mrb_int_value(mrb, mrb_integer(oo) - 50 * (mrb_integer(d) - mrb_integer(vd)));
                IVSET(mrb, self, sym_opacity_iv, o);
                return o;
            }
        }
    }
    return mrb_funcall_argv(mrb, self, sym_ruby_uso, 0, NULL);
}

// near_the_screen? (no arguments)
static mrb_bool call_near(mrb_state *mrb, mrb_value self) {
    mrb_bool r;
    if (is_native(mrb, self, sym_near_m, near_the_screen) &&
        near_fast(mrb, self, mrb_fixnum_value(12), mrb_fixnum_value(8), &r))
        return r;
    return mrb_test(mrb_funcall_argv(mrb, self, sym_near_m, 0, NULL));
}

// @stop_count > stop_count_threshold   (30 * (5 - @move_frequency))
static mrb_bool stop_due(mrb_state *mrb, mrb_value self) {
    mrb_value sc = IVGET(mrb, self, sym_stop_count), thr, mf;
    if (is_original(mrb, self, O_SCT) && mrb_integer_p(mf = IVGET(mrb, self, sym_move_frequency)))
        thr = mrb_int_value(mrb, 30 * (5 - mrb_integer(mf)));
    else
        thr = mrb_funcall_argv(mrb, self, orig_mid[O_SCT], 0, NULL);
    return rb_gt(mrb, sc, thr);
}

// update_symbol_movement:
//   if near_the_screen? && @stop_count > stop_count_threshold
//     if active_symbol_encount? then @forming ? reaction_movement : nonreaction_movement
//     else nonreaction_movement end
//   end
static void sym_usm_fast(mrb_state *mrb, mrb_value self) {
    if (!call_near(mrb, self) || !stop_due(mrb, self)) return;
    if (call_active(mrb, self) && mrb_test(IVGET(mrb, self, sym_forming)))
        mrb_funcall_argv(mrb, self, sym_reaction_movement, 0, NULL);
    else
        mrb_funcall_argv(mrb, self, sym_nonreaction_movement, 0, NULL);
}
static mrb_value sym_usm_m_(mrb_state *mrb, mrb_value self) {
    sym_usm_fast(mrb, self);
    return mrb_nil_value();
}

// self_movable? (the off-screen movement script's):
//   return false unless @uninhibited_movement || near_the_screen?
//   return false unless @stop_count > stop_count_threshold
//   return true
static mrb_bool self_movable_fast(mrb_state *mrb, mrb_value self) {
    if (!mrb_test(IVGET(mrb, self, sym_uninhibited)) && !call_near(mrb, self)) return FALSE;
    return stop_due(mrb, self);
}
static mrb_value self_movable_m(mrb_state *mrb, mrb_value self) {
    return checked(mrb, self, mrb_bool_value(self_movable_fast(mrb, self)), TRUE, sym_ruby_self_movable, 0, NULL);
}

// update_self_movement (the off-screen movement script's):
//   if self_movable?
//     case @move_type when 1 then move_type_random when 2 then move_type_toward_player
//                     when 3 then move_type_custom end
//   end
static void cao_usm_fast(mrb_state *mrb, mrb_value self) {
    mrb_bool movable = is_native(mrb, self, sym_self_movable_m, self_movable_m)
                           ? self_movable_fast(mrb, self)
                           : mrb_test(mrb_funcall_argv(mrb, self, sym_self_movable_m, 0, NULL));
    if (!movable) return;
    mrb_value mt = IVGET(mrb, self, sym_move_type);
    Num n;
    mrb_int k = 0;
    if (to_num(mt, &n)) k = n.is_int ? n.i : (n.f == 1 ? 1 : n.f == 2 ? 2 : n.f == 3 ? 3 : 0);
    else if (!mrb_nil_p(mt)) { // (something unusual: let `case` decide)
        mrb_value one = mrb_fixnum_value(1), two = mrb_fixnum_value(2), three = mrb_fixnum_value(3);
        mrb_sym eqq = mrb_intern_lit(mrb, "===");
        k = mrb_test(mrb_funcall_argv(mrb, one, eqq, 1, &mt)) ? 1 : mrb_test(mrb_funcall_argv(mrb, two, eqq, 1, &mt)) ? 2
          : mrb_test(mrb_funcall_argv(mrb, three, eqq, 1, &mt)) ? 3 : 0;
    }
    if (k == 1) mrb_funcall_argv(mrb, self, sym_move_type_random, 0, NULL);
    else if (k == 2) mrb_funcall_argv(mrb, self, sym_move_type_toward_player, 0, NULL);
    else if (k == 3) mrb_funcall_argv(mrb, self, sym_move_type_custom, 0, NULL);
}
static mrb_value cao_usm_m(mrb_state *mrb, mrb_value self) {
    cao_usm_fast(mrb, self);
    return mrb_nil_value();
}
mrb_value rgss_cao_self_movement(mrb_state *mrb, mrb_value self) { return cao_usm_m(mrb, self); }

// update_self_movement (the symbol script's):
//   if @symbol_encount
//     update_symbol_movement if near_the_screen? && @stop_count > stop_count_threshold
//   else _update_self_movement_with_symbol end
static mrb_value sym_self_movement_m(mrb_state *mrb, mrb_value self) {
    if (mrb_test(IVGET(mrb, self, sym_symbol_encount))) {
        if (call_near(mrb, self) && stop_due(mrb, self)) {
            if (is_native(mrb, self, sym_usm_m, sym_usm_m_)) sym_usm_fast(mrb, self);
            else mrb_funcall_argv(mrb, self, sym_usm_m, 0, NULL);
        }
        return mrb_nil_value();
    }
    static mrb_sym inner;
    if (!inner) inner = mrb_intern_lit(mrb, "_update_self_movement_with_symbol");
    if (is_native(mrb, self, inner, rgss_cao_self_movement)) {
        cao_usm_fast(mrb, self);
        return mrb_nil_value();
    }
    return mrb_funcall_argv(mrb, self, inner, 0, NULL);
}
mrb_value rgss_sym_self_movement(mrb_state *mrb, mrb_value self) { return sym_self_movement_m(mrb, self); }

// --- A whole event's frame update ------------------------------------------
// __rgss_event_update: Game_Event#update as the symbol script and the
// default scripts make it, except running the event's own interpreter:
//   update_symbol_reaction if @symbol_encount && @wait_count <= 0 && !@move_route_forcing
//   # _update_with_symbol (the default Game_Event#update):
//   super                       # Game_Character#update: _symbol_opacity_update (the
//                               #   default character update); update_symbol_opacity
//   check_event_trigger_auto    # start if @trigger == 3
// and returns @interpreter, for the Ruby side (ruby/speedups.rb) to run --
// a Fiber, which shouldn't be resumed from under a C function. Returns
// :__rgss_slow, having done nothing, if any of that isn't the original.

// An event far off the screen and idle, whose whole update provably comes
// down to `@stop_count += 1 unless @locked` (and its symbol opacity, which
// depends on the distance): not moving or jumping, no move route, no
// interpreter, not autorun, no step animation running, beyond 14 x 10 tiles
// from the screen center (near_the_screen? looks at 12 x 8, so it can't move
// by itself; its sprite isn't updated either) and, for an enemy symbol, too
// far from the player to react. Big maps have dozens of these. Everything
// the full update would call must be the original (checked here).

// What an event's fast paths need to be original, worked out once per
// (class, method change) instead of on every event every frame.
typedef struct {
    struct RClass *c;
    uint32_t gen, notes;
    mrb_bool valid;
    mrb_bool update;     // __rgss_event_update can do the whole update
    mrb_bool usr, uso;   // update_symbol_reaction / update_symbol_opacity are ours
    mrb_bool far_sym, far_plain; // event_far_idle's method conditions (symbol / other events)
} EvCtx;
static EvCtx evc;

static const EvCtx *ev_ctx(mrb_state *mrb, mrb_value self) {
    struct RClass *c = mrb_class(mrb, self);
    if (evc.valid && evc.c == c && evc.gen == mrb_method_gen && evc.notes == notes_gen) return &evc;
    static mrb_sym inner, sou, uso, upd, near_m, usm_inner, movable;
    static struct RClass *ge;
    if (!inner) {
        inner = mrb_intern_lit(mrb, "_update_with_symbol");
        sou = mrb_intern_lit(mrb, "_symbol_opacity_update");
        uso = mrb_intern_lit(mrb, "update_symbol_opacity");
        upd = mrb_intern_lit(mrb, "update");
        near_m = mrb_intern_lit(mrb, "near_the_screen?");
        usm_inner = mrb_intern_lit(mrb, "_update_self_movement_with_symbol");
        movable = mrb_intern_lit(mrb, "self_movable?");
        ge = mrb_class_get(mrb, "Game_Event");
    }
    struct RClass *gc = ge->super; // `super` from Game_Event#update
    mrb_bool chain = have[O_GC_UPDATE_SYM] && same_method(mrb_method_search_vm(mrb, &gc, upd), orig[O_GC_UPDATE_SYM]);
    evc.update = chain && is_method(mrb, self, inner, O_GE_UPDATE) && is_original(mrb, self, O_CETA) &&
                 is_native(mrb, self, sou, gcb_update) && mrb_obj_is_kind_of(mrb, self, ge);
    evc.usr = is_native(mrb, self, sym_usr_m, usr_m);
    evc.uso = is_native(mrb, self, uso, uso_m);
    mrb_bool base = evc.usr && evc.uso && is_original(mrb, self, O_JUMPING) &&
                    (is_original(mrb, self, O_MOVING) || is_native(mrb, self, orig_mid[O_MOVING], moving_m)) &&
                    is_original(mrb, self, O_DASH) && is_original(mrb, self, O_GCB_UPDATE_ANIM) &&
                    is_original(mrb, self, O_GCB_ANIME_COUNT) && is_original(mrb, self, O_GE_UPDATE_STOP) &&
                    stop_chain_ok(mrb) && is_native(mrb, self, near_m, near_the_screen) &&
                    // real_move_speed is @move_speed for a character that doesn't dash (both versions)
                    (is_original(mrb, self, O_RMS) || (is_original(mrb, self, O_RMS_8DIR) && is_method(mrb, self, sym_rms_inner, O_RMS)));
    // update_self_movement: the symbol script's (needs near_the_screen? for a symbol; else the
    // off-screen script's, whose self_movable? needs near_the_screen? without <uninhibited>)
    mrb_bool sym_usm = is_native(mrb, self, sym_update_self_movement, rgss_sym_self_movement);
    mrb_bool cao = sym_usm ? is_native(mrb, self, usm_inner, rgss_cao_self_movement)
                           : is_native(mrb, self, sym_update_self_movement, rgss_cao_self_movement);
    evc.far_sym = base && sym_usm;
    evc.far_plain = base && cao && is_native(mrb, self, movable, self_movable_m);
    evc.c = c;
    evc.gen = mrb_method_gen;
    evc.notes = notes_gen;
    evc.valid = TRUE;
    return &evc;
}

static mrb_bool event_far_idle(mrb_state *mrb, mrb_value self, const EvCtx *ctx) {
    if (!mrb_nil_p(IVGET(mrb, self, sym_interpreter_iv)) || mrb_test(IVGET(mrb, self, sym_move_route_forcing)) ||
        mrb_test(IVGET(mrb, self, sym_uninhibited)) || mrb_test(IVGET(mrb, self, sym_step_anime)))
        return FALSE;
    mrb_value trig = IVGET(mrb, self, sym_trigger);
    if (!(mrb_nil_p(trig) || (mrb_integer_p(trig) && mrb_integer(trig) != 3))) return FALSE;
    mrb_value x = IVGET(mrb, self, sym_x), y = IVGET(mrb, self, sym_y);
    mrb_value rx = IVGET(mrb, self, sym_real_x), ry = IVGET(mrb, self, sym_real_y), jc = IVGET(mrb, self, sym_jump_count_iv);
    if (!mrb_integer_p(x) || !mrb_integer_p(y) || !mrb_integer_p(rx) || !mrb_integer_p(ry) || !mrb_integer_p(jc) ||
        mrb_integer(rx) != mrb_integer(x) || mrb_integer(ry) != mrb_integer(y) || mrb_integer(jc) != 0)
        return FALSE; // (moving or jumping, or something unusual)
    if (!mrb_equal(mrb, IVGET(mrb, self, sym_pattern), IVGET(mrb, self, sym_original_pattern))) return FALSE;
    // the methods the full update goes through (checked once per class: ev_ctx)
    if (!(mrb_test(IVGET(mrb, self, sym_symbol_encount)) ? ctx->far_sym : ctx->far_plain)) return FALSE;
    Num ac, ms;
    if (!iv_num(mrb, self, sym_anime_count, &ac) || !iv_num(mrb, self, sym_move_speed, &ms) || !ms.is_int) return FALSE;
    if (num_lt(num_int(18 - ms.i * 2), ac)) return FALSE; // (would change the pattern this frame)
    // far from the screen center (the camera, which can be away from the player)
    mrb_value gm = GVGET(mrb, sym_game_map), map;
    if (!map_ctx(mrb, gm, &map) || !mctx.ok[0] || !mctx.ok[1]) return FALSE;
    mrb_value st = IVGET(mrb, map, sym_scroll_type);
    if (!mrb_integer_p(st) || mrb_integer(st) != 0) return FALSE; // (looping maps: the full way)
    Num dx, dy;
    if (!iv_num(mrb, gm, sym_display_x, &dx) || !iv_num(mrb, gm, sym_display_y, &dy)) return FALSE;
    mrb_float ax = (mrb_float)mrb_integer(x) - dx.f - (mrb_float)(plat_game_w / 2 / 32);
    mrb_float ay = (mrb_float)mrb_integer(y) - dy.f - (mrb_float)(plat_game_h / 2 / 32);
    if (ax >= -14 && ax <= 14 && ay >= -10 && ay <= 10) return FALSE;
    // an enemy symbol: not chasing, and out of its reaction distance
    if (mrb_test(IVGET(mrb, self, sym_symbol_encount))) {
        if (mrb_test(IVGET(mrb, self, sym_forming))) return FALSE;
        mrb_value pl = GVGET(mrb, sym_game_player);
        if (!is_original(mrb, pl, A_X) || !is_original(mrb, pl, A_Y)) return FALSE;
        mrb_value px = IVGET(mrb, pl, sym_x), py = IVGET(mrb, pl, sym_y);
        mrb_value r1 = IVGET(mrb, self, sym_rdist), r2 = IVGET(mrb, self, sym_rdist_dash);
        if (!mrb_integer_p(px) || !mrb_integer_p(py) || !mrb_integer_p(r1) || !mrb_integer_p(r2)) return FALSE;
        mrb_int ddx = mrb_integer(x) - mrb_integer(px), ddy = mrb_integer(y) - mrb_integer(py);
        mrb_int dist = (ddx < 0 ? -ddx : ddx) + (ddy < 0 ? -ddy : ddy);
        mrb_int rmax = mrb_integer(r1) > mrb_integer(r2) + 1 ? mrb_integer(r1) : mrb_integer(r2) + 1;
        if (dist <= rmax) return FALSE;
    }
    return TRUE;
}

static mrb_value event_update_m(mrb_state *mrb, mrb_value self) {
    static mrb_sym uso, start, slow;
    if (!uso) {
        uso = mrb_intern_lit(mrb, "update_symbol_opacity");
        start = mrb_intern_lit(mrb, "start");
        slow = mrb_intern_lit(mrb, "__rgss_slow");
    }
    if (mrb_immediate_p(self)) return mrb_symbol_value(slow);
    const EvCtx *ctx = ev_ctx(mrb, self);
    if (!ctx->update) return mrb_symbol_value(slow);
    if (event_far_idle(mrb, self, ctx)) {
        if (!mrb_test(IVGET(mrb, self, sym_locked))) {
            Num sc;
            if (iv_num(mrb, self, sym_stop_count, &sc)) IVSET(mrb, self, sym_stop_count, num_value(mrb, num_add(sc, num_int(1))));
            else mrb_funcall_argv(mrb, self, mrb_intern_lit(mrb, "update_stop"), 0, NULL); // (raises as Ruby would)
        }
        uso_m(mrb, self);
        return mrb_nil_value(); // (no interpreter, not autorun)
    }
    if (mrb_test(IVGET(mrb, self, sym_symbol_encount)) &&
        rb_le(mrb, IVGET(mrb, self, sym_wait_count), mrb_fixnum_value(0)) &&
        !mrb_test(IVGET(mrb, self, sym_move_route_forcing))) {
        if (ctx->usr) usr_fast(mrb, self);
        else mrb_funcall_argv(mrb, self, sym_usr_m, 0, NULL);
    }
    gcb_update(mrb, self);
    if (ctx->uso) uso_m(mrb, self);
    else mrb_funcall_argv(mrb, self, uso, 0, NULL);
    mrb_value trig = IVGET(mrb, self, sym_trigger);
    mrb_bool ok = TRUE;
    // (nil: an event without a page; nil == 3 is false)
    mrb_bool three = mrb_integer_p(trig) ? mrb_integer(trig) == 3 : mrb_nil_p(trig) ? FALSE : num_eq(trig, mrb_fixnum_value(3), &ok);
    if (!mrb_integer_p(trig) && !mrb_nil_p(trig) && !ok) { // (@trigger not a number: `==` decides)
        mrb_value t3 = mrb_fixnum_value(3);
        three = mrb_test(mrb_funcall_argv(mrb, trig, mrb_intern_lit(mrb, "=="), 1, &t3));
    }
    if (three) mrb_funcall_argv(mrb, self, start, 0, NULL);
    return IVGET(mrb, self, sym_interpreter_iv);
}

// __rgss_update_events(events, i): updates events[i], events[i+1], ... (the
// array Game_Map#update_events loops over) in order, natively, as far as it
// can: returns 2*j+1 when events[j] was updated except its interpreter (for
// Ruby to run: a Fiber), 2*j when events[j] must be updated from Ruby (its
// update isn't the usual one), 2*n when all are done.
static mrb_value update_events_m(mrb_state *mrb, mrb_value self) {
    mrb_value list;
    mrb_int i;
    mrb_get_args(mrb, "Ai", &list, &i);
    for (; i < RARRAY_LEN(list); i++) {
        mrb_value ev = RARRAY_PTR(list)[i];
        if (mrb_immediate_p(ev) || !is_original(mrb, ev, O_EV_WRAPPER)) return mrb_int_value(mrb, 2 * i);
        mrb_value it = event_update_m(mrb, ev);
        if (mrb_symbol_p(it)) return mrb_int_value(mrb, 2 * i); // (slow: from Ruby)
        if (mrb_test(it)) return mrb_int_value(mrb, 2 * i + 1);
    }
    return mrb_int_value(mrb, 2 * i);
}

// __rgss_update_sprites(sprites): sprites.each {|s| s.update } for the
// character sprites, calling the native Sprite_Character#update directly.
// (Like Array#each: re-reads the length, so changes during the loop count.)
static mrb_value update_sprites_m(mrb_state *mrb, mrb_value self) {
    mrb_value list;
    mrb_get_args(mrb, "A", &list);
    static mrb_sym upd;
    if (!upd) upd = mrb_intern_lit(mrb, "update");
    for (mrb_int i = 0; i < RARRAY_LEN(list); i++) {
        mrb_value sp = RARRAY_PTR(list)[i];
        if (!mrb_immediate_p(sp) && is_native(mrb, sp, upd, sc_update)) sc_update(mrb, sp);
        else mrb_funcall_argv(mrb, sp, upd, 0, NULL);
    }
    return list;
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

// --- Game_Map#refresh ---------------------------------------------------------

static mrb_sym sym_event_iv, sym_pages, sym_condition, sym_page_iv, sym_map_id_iv, sym_id_iv, sym_setup_page,
    sym_game_self_switches, sym_neq, sym_lt, sym_c_sw1v, sym_c_sw2v, sym_c_varv, sym_c_ssv, sym_c_itemv,
    sym_c_actorv, sym_c_sw1, sym_c_sw2, sym_c_var, sym_c_val, sym_c_ssch;

// $game_switches[id], truthy or not (Game_Switches#[] is `@data[id] || false`)
static mrb_bool switch_on(mrb_state *mrb, mrb_value id) {
    mrb_value v;
    if (mrb_integer_p(id) && switch_get(mrb, mrb_integer(id), &v)) return mrb_test(v);
    return mrb_test(mrb_funcall_argv(mrb, GVGET(mrb, sym_game_switches), orig_mid[O_SW_GET], 1, &id));
}

// conditions_met?(page) as Game_Event's original does it. Pages with an item or
// actor condition are left to the Ruby method.
static mrb_bool page_ok(mrb_state *mrb, mrb_value ev, mrb_value page) {
    mrb_value c = IVGET(mrb, page, sym_condition);
    if (mrb_immediate_p(c) || mrb_test(IVGET(mrb, c, sym_c_itemv)) || mrb_test(IVGET(mrb, c, sym_c_actorv)))
        return mrb_test(mrb_funcall_argv(mrb, ev, orig_mid[O_GE_COND], 1, &page));
    if (mrb_test(IVGET(mrb, c, sym_c_sw1v)) && !switch_on(mrb, IVGET(mrb, c, sym_c_sw1))) return FALSE;
    if (mrb_test(IVGET(mrb, c, sym_c_sw2v)) && !switch_on(mrb, IVGET(mrb, c, sym_c_sw2))) return FALSE;
    if (mrb_test(IVGET(mrb, c, sym_c_varv))) {
        mrb_value id = IVGET(mrb, c, sym_c_var), want = IVGET(mrb, c, sym_c_val), v;
        if (mrb_integer_p(id)) v = variable(mrb, mrb_integer(id));
        else v = mrb_funcall_argv(mrb, GVGET(mrb, sym_game_variables), orig_mid[O_VAR_GET], 1, &id);
        Num a, b;
        mrb_bool less = (to_num(v, &a) && to_num(want, &b)) ? num_lt(a, b)
                                                            : mrb_test(mrb_funcall_argv(mrb, v, sym_lt, 1, &want));
        if (less) return FALSE;
    }
    if (mrb_test(IVGET(mrb, c, sym_c_ssv))) {
        mrb_value key = mrb_ary_new_capa(mrb, 3);
        mrb_ary_push(mrb, key, IVGET(mrb, ev, sym_map_id_iv));
        mrb_ary_push(mrb, key, IVGET(mrb, IVGET(mrb, ev, sym_event_iv), sym_id_iv));
        mrb_ary_push(mrb, key, IVGET(mrb, c, sym_c_ssch));
        mrb_value ss = GVGET(mrb, sym_game_self_switches), v;
        if (is_original(mrb, ss, O_SS_GET) && mrb_hash_p(IVGET(mrb, ss, sym_data))) {
            v = mrb_hash_get(mrb, IVGET(mrb, ss, sym_data), key);
            v = mrb_bool_value(mrb_obj_eq(mrb, v, mrb_true_value()) || (!mrb_immediate_p(v) && mrb_equal(mrb, v, mrb_true_value())));
        } else {
            v = mrb_funcall_argv(mrb, ss, orig_mid[O_SS_GET], 1, &key);
        }
        mrb_value t = mrb_true_value();
        if (mrb_true_p(v)) return TRUE; // (true != true; false/nil != true: a boolean's != is fixed)
        if (mrb_false_p(v) || mrb_test(mrb_funcall_argv(mrb, v, sym_neq, 1, &t))) return FALSE;
    }
    return TRUE;
}

// The region-passage script's real_first_z (its regexp match only sets $~
// inside that method, so leaving it out changes nothing):
//   unless @event.name
//     (sets @first_z_pos; then @event.name.match raises: left to Ruby)
//   end
//   @event.name.match(/<Z座標\s?(\d+)\s?>/)
//   @first_z_pos = 90 + @priority_type * 10 if KURE::RegionPass::PRIORITY_TYPE == 0
//   @first_z_pos = @priority_type * 100 if KURE::RegionPass::PRIORITY_TYPE == 1
//   return unless $1
//   @first_z_pos = $1.to_i
static mrb_sym sym_first_z_iv, sym_name_iv, sym_k_before_refresh, sym_kure, sym_region_pass, sym_priority_type_c;
static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
static mrb_bool real_first_z(mrb_state *mrb, mrb_value ev) {
    mrb_value e = IVGET(mrb, ev, sym_event_iv);
    if (mrb_immediate_p(e)) return FALSE;
    mrb_value name = IVGET(mrb, e, sym_name_iv), pr = IVGET(mrb, ev, sym_priority_type);
    if (!mrb_string_p(name) || !mrb_integer_p(pr)) return FALSE;
    mrb_value kure = mrb_const_get(mrb, mrb_obj_value(mrb->object_class), sym_kure);
    if (!mrb_class_p(kure) && !mrb_module_p(kure)) return FALSE;
    mrb_value rp = mrb_const_get(mrb, kure, sym_region_pass);
    if (!mrb_class_p(rp) && !mrb_module_p(rp)) return FALSE;
    mrb_value type = mrb_const_get(mrb, rp, sym_priority_type_c);
    // the first match of <Z座標\s?(\d+)\s?> (no backtracking can change it)
    const char *str = RSTRING_PTR(name), *tag = "<Z\xe5\xba\xa7\xe6\xa8\x99"; // "<Z座標"
    mrb_int len = RSTRING_LEN(name), tl = 7, num = -1;
    for (mrb_int i = 0; i + tl <= len && num < 0; i++) {
        if (memcmp(str + i, tag, (size_t)tl) != 0) continue;
        mrb_int j = i + tl;
        if (j < len && is_space(str[j])) j++;
        mrb_int d0 = j;
        while (j < len && str[j] >= '0' && str[j] <= '9') j++;
        if (j == d0) continue;
        if (j - d0 > 9) return FALSE; // (a huge number: left to Ruby)
        mrb_int k = j;
        if (k < len && is_space(str[k])) k++;
        if (k < len && str[k] == '>') {
            num = 0;
            for (mrb_int q = d0; q < j; q++) num = num * 10 + (str[q] - '0');
        }
    }
    mrb_int p = mrb_integer(pr);
    if (mrb_integer_p(type) && mrb_integer(type) == 0) IVSET(mrb, ev, sym_first_z_iv, mrb_int_value(mrb, 90 + p * 10));
    else if (mrb_integer_p(type) && mrb_integer(type) == 1) IVSET(mrb, ev, sym_first_z_iv, mrb_int_value(mrb, p * 100));
    else if (!mrb_integer_p(type) && !mrb_float_p(type)) return FALSE; // (== 0 of something else: left to Ruby)
    else if (mrb_float_p(type) && (mrb_float(type) == 0 || mrb_float(type) == 1)) return FALSE;
    if (num >= 0) IVSET(mrb, ev, sym_first_z_iv, mrb_int_value(mrb, num));
    return TRUE;
}

// Game_Event#refresh:
//   new_page = @erased ? nil : find_proper_page   (@event.pages.reverse.find {|page| conditions_met?(page) })
//   setup_page(new_page) if !new_page || new_page != @page
// or the region-passage script's: that (as k_before_refresh), then real_first_z.
static void event_refresh(mrb_state *mrb, mrb_value ev) {
    mrb_bool region = FALSE;
    if (!is_original(mrb, ev, O_GE_REFRESH)) {
        region = is_original(mrb, ev, O_GE_REFRESH_RG) && is_method(mrb, ev, sym_k_before_refresh, O_GE_REFRESH);
        if (!region) {
            mrb_funcall_argv(mrb, ev, orig_mid[O_GE_REFRESH], 0, NULL);
            return;
        }
    }
    if (!(is_original(mrb, ev, O_GE_FPP) && is_original(mrb, ev, O_GE_COND))) {
        mrb_funcall_argv(mrb, ev, orig_mid[O_GE_REFRESH], 0, NULL);
        return;
    }
    mrb_value page = mrb_nil_value();
    if (!mrb_test(IVGET(mrb, ev, sym_erased))) {
        mrb_value e = IVGET(mrb, ev, sym_event_iv), pages = mrb_immediate_p(e) ? e : IVGET(mrb, e, sym_pages);
        if (!mrb_array_p(pages)) { // (not as expected: all of it from Ruby)
            mrb_funcall_argv(mrb, ev, orig_mid[O_GE_REFRESH], 0, NULL);
            return;
        }
        pages = mrb_ary_new_from_values(mrb, RARRAY_LEN(pages), RARRAY_PTR(pages)); // (`reverse` copies too)
        for (mrb_int i = RARRAY_LEN(pages) - 1; i >= 0; i--) {
            mrb_value p = RARRAY_PTR(pages)[i];
            if (page_ok(mrb, ev, p)) { page = p; break; }
        }
    }
    mrb_value cur = IVGET(mrb, ev, sym_page_iv);
    if (!(mrb_test(page) && (mrb_obj_eq(mrb, page, cur) || !mrb_test(mrb_funcall_argv(mrb, page, sym_neq, 1, &cur)))))
        mrb_funcall_argv(mrb, ev, sym_setup_page, 1, &page);
    if (region && !(is_original(mrb, ev, O_REAL_FIRST_Z) && real_first_z(mrb, ev)))
        mrb_funcall_argv(mrb, ev, orig_mid[O_REAL_FIRST_Z], 0, NULL);
}

// __rgss_refresh_events(events) == events.each_value {|event| event.refresh }
static mrb_value refresh_events_m(mrb_state *mrb, mrb_value self) {
    mrb_value hash;
    mrb_get_args(mrb, "o", &hash);
    mrb_value list = events_of(mrb, hash);
    int ai = mrb_gc_arena_save(mrb);
    for (mrb_int i = 0; i < RARRAY_LEN(list); i++) {
        event_refresh(mrb, RARRAY_PTR(list)[i]);
        mrb_gc_arena_restore(mrb, ai);
    }
    return mrb_nil_value();
}

// __rgss_tile_events(events) == events.values.select {|event| event.tile? }
// (tile?: @tile_id > 0 && @priority_type == 0)
static mrb_value tile_events_m(mrb_state *mrb, mrb_value self) {
    mrb_value hash;
    mrb_get_args(mrb, "o", &hash);
    mrb_value list = events_of(mrb, hash), out = mrb_ary_new(mrb);
    for (mrb_int i = 0; i < RARRAY_LEN(list); i++) {
        mrb_value ev = RARRAY_PTR(list)[i], t = IVGET(mrb, ev, sym_tile_id), pr = IVGET(mrb, ev, sym_priority_type);
        mrb_bool tile;
        if ((is_original(mrb, ev, O_TILE) || is_original(mrb, ev, O_TILE_C)) && mrb_integer_p(t) && mrb_integer_p(pr))
            tile = mrb_integer(t) > 0 && mrb_integer(pr) == 0;
        else
            tile = mrb_test(mrb_funcall_argv(mrb, ev, orig_mid[O_TILE], 0, NULL));
        if (tile) mrb_ary_push(mrb, out, ev);
    }
    return out;
}

// --- Game_Interpreter ------------------------------------------------------------

static mrb_sym sym_list_iv, sym_index_iv, sym_indent_iv2, sym_params_iv, sym_branch_iv, sym_command_skip,
    sym_ruby_command_skip;
static struct RClass *event_command_class;

// command_skip: @index += 1 while @list[@index + 1].indent > @indent
// FALSE (with @index where the loop got to) when something isn't as expected:
// the Ruby original then carries on from there (and raises the same way).
static mrb_bool command_skip_fast(mrb_state *mrb, mrb_value self) {
    mrb_value list = IVGET(mrb, self, sym_list_iv), idxv = IVGET(mrb, self, sym_index_iv),
              indv = IVGET(mrb, self, sym_indent_iv2);
    if (!mrb_array_p(list) || !mrb_integer_p(idxv) || !mrb_integer_p(indv)) return FALSE;
    if (!event_command_class) event_command_class = mrb_class_get_under(mrb, mrb_module_get(mrb, "RPG"), "EventCommand");
    mrb_int idx = mrb_integer(idxv), ind = mrb_integer(indv);
    mrb_bool ok = TRUE;
    for (;;) {
        mrb_int j = idx + 1;
        mrb_value e = j >= 0 && j < RARRAY_LEN(list) ? RARRAY_PTR(list)[j] : mrb_nil_value();
        if (mrb_immediate_p(e) || mrb_class(mrb, e) != event_command_class) { ok = FALSE; break; }
        mrb_value ei = IVGET(mrb, e, sym_indent_iv2);
        if (!mrb_integer_p(ei)) { ok = FALSE; break; }
        if (mrb_integer(ei) <= ind) break;
        idx = j;
    }
    if (idx != mrb_integer(idxv)) IVSET(mrb, self, sym_index_iv, mrb_int_value(mrb, idx));
    return ok;
}

static mrb_value command_skip_m(mrb_state *mrb, mrb_value self) {
    if (!command_skip_fast(mrb, self)) return mrb_funcall_argv(mrb, self, sym_ruby_command_skip, 0, NULL);
    return mrb_nil_value();
}

// __rgss_command_111_fast: command_111 for switch and variable conditions
// (@params[0] 0 and 1); nil, having changed nothing, for anything else.
static mrb_value command_111_fast(mrb_state *mrb, mrb_value self) {
    mrb_value params = IVGET(mrb, self, sym_params_iv), branch = IVGET(mrb, self, sym_branch_iv),
              indent = IVGET(mrb, self, sym_indent_iv2);
    if (!mrb_array_p(params) || RARRAY_LEN(params) < 3 || !mrb_hash_p(branch) || !mrb_integer_p(indent))
        return mrb_nil_value();
    mrb_value *pp = RARRAY_PTR(params);
    mrb_bool result = FALSE;
    if (mrb_integer_p(pp[0]) && mrb_integer(pp[0]) == 0) { // switch: $game_switches[id] == (@params[2] == 0)
        mrb_value v;
        if (!mrb_integer_p(pp[1]) || !mrb_integer_p(pp[2]) || !switch_get(mrb, mrb_integer(pp[1]), &v))
            return mrb_nil_value();
        mrb_bool want = mrb_integer(pp[2]) == 0;
        if (mrb_true_p(v)) result = want;
        else if (mrb_false_p(v)) result = !want;
        else return mrb_nil_value(); // (some other value: its == decides)
    } else if (mrb_integer_p(pp[0]) && mrb_integer(pp[0]) == 1) { // variable
        if (RARRAY_LEN(params) < 5 || !mrb_integer_p(pp[1]) || !mrb_integer_p(pp[2]) || !mrb_integer_p(pp[4]))
            return mrb_nil_value();
        if (mrb_integer(pp[2]) != 0 && !mrb_integer_p(pp[3])) return mrb_nil_value();
        mrb_value gv = GVGET(mrb, sym_game_variables);
        if (!is_original(mrb, gv, O_VAR_GET)) return mrb_nil_value();
        mrb_value v1 = variable(mrb, mrb_integer(pp[1]));
        mrb_value v2 = mrb_integer(pp[2]) == 0 ? pp[3] : variable(mrb, mrb_integer(pp[3]));
        Num a, b;
        if (!to_num(v1, &a) || !to_num(v2, &b)) return mrb_nil_value();
        mrb_bool eq = (a.is_int && b.is_int) ? a.i == b.i : a.f == b.f;
        switch (mrb_integer(pp[4])) {
        case 0: result = eq; break;
        case 1: result = !num_lt(a, b); break;
        case 2: result = num_le(a, b); break;
        case 3: result = !num_le(a, b); break;
        case 4: result = num_lt(a, b); break;
        case 5: result = !eq; break;
        default: result = FALSE;
        }
        if (!a.is_int || !b.is_int) { // (NaN compares false every way: leave floats' >= / > to Ruby)
            mrb_int op = mrb_integer(pp[4]);
            if (op == 1 || op == 3) return mrb_nil_value();
        }
    } else {
        return mrb_nil_value();
    }
    mrb_hash_set(mrb, branch, indent, mrb_bool_value(result)); // @branch[@indent] = result
    if (!result) { // command_skip if !@branch[@indent]
        if (is_native(mrb, self, sym_command_skip, command_skip_m)) command_skip_m(mrb, self);
        else mrb_funcall_argv(mrb, self, sym_command_skip, 0, NULL);
    }
    return mrb_true_value();
}

// __rgss_command_name(code) -> :"command_#{code}" (send/respond_to? take either)
static mrb_value command_name(mrb_state *mrb, mrb_value self) {
    mrb_value code;
    mrb_get_args(mrb, "o", &code);
    static mrb_sym cache[1000];
    if (mrb_integer_p(code) && mrb_integer(code) >= 0 && mrb_integer(code) < 1000) {
        mrb_int c = mrb_integer(code);
        if (!cache[c]) {
            char buf[24];
            snprintf(buf, sizeof buf, "command_%d", (int)c);
            cache[c] = mrb_intern_cstr(mrb, buf);
        }
        return mrb_symbol_value(cache[c]);
    }
    mrb_value str = mrb_str_new_lit(mrb, "command_");
    mrb_str_concat(mrb, str, mrb_obj_as_string(mrb, code));
    return str;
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
        { "distance_from_player", dfp_m, MRB_ARGS_NONE() },
        { "reaction?", reaction_m, MRB_ARGS_NONE() },
        { "active_symbol_encount?", active_m, MRB_ARGS_NONE() },
        { "update_symbol_reaction", usr_m, MRB_ARGS_NONE() },
        { "sym_update", sym_update_m, MRB_ARGS_NONE() },
        { "update_symbol_opacity", uso_m, MRB_ARGS_NONE() },
        { "update_symbol_movement", sym_usm_m_, MRB_ARGS_NONE() },
        { "self_movable?", self_movable_m, MRB_ARGS_NONE() },
        { "cao_update_self_movement", rgss_cao_self_movement, MRB_ARGS_NONE() },
        { "sym_update_self_movement", rgss_sym_self_movement, MRB_ARGS_NONE() },
        { "dash?", gp_dash_m, MRB_ARGS_NONE() },
        { "command_skip", command_skip_m, MRB_ARGS_NONE() },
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
        "distance_x_from", "distance_y_from", "x", "y", "interpreter", "running?", "stop_count_threshold",
        "reaction_distance", "stealth?",
        "dash?", "dash?", "[]", "disable_dash?", "disable_dashing", "vehicle", "vehicle",
        "update", "update", "check_event_trigger_auto",
        "update",
        "refresh", "find_proper_page", "conditions_met?", "[]", "tile?", "tile?",
        "refresh", "real_first_z",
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
    S(sym_game_player, "$game_player"); S(sym_symbol_encount, "@symbol_encount"); S(sym_wait_count, "@wait_count");
    S(sym_forming, "@forming"); S(sym_rdist, "@reaction_distance"); S(sym_rdist_dash, "@reaction_distance_with_dash");
    S(sym_visibility_distance, "@visibility_distance"); S(sym_origin_opacity, "@origin_opacity");
    S(sym_opacity_iv, "@opacity"); S(sym_erased, "@erased"); S(sym_stealth_count, "@stealth_count");
    S(sym_fiber, "@fiber"); S(sym_interpreter_iv, "@interpreter"); S(sym_move_frequency, "@move_frequency");
    S(sym_move_type, "@move_type"); S(sym_uninhibited, "@uninhibited_movement"); S(sym_dash_m, "dash?");
    S(sym_start_forming, "start_forming"); S(sym_end_forming, "end_forming");
    S(sym_reaction_movement, "reaction_movement"); S(sym_nonreaction_movement, "nonreaction_movement");
    S(sym_move_type_random, "move_type_random"); S(sym_move_type_toward_player, "move_type_toward_player");
    S(sym_move_type_custom, "move_type_custom"); S(sym_update_with_symbol, "_update_with_symbol");
    S(sym_near_m, "near_the_screen?"); S(sym_dfp_m, "distance_from_player"); S(sym_reaction_m, "reaction?");
    S(sym_active_m, "active_symbol_encount?"); S(sym_usr_m, "update_symbol_reaction");
    S(sym_usm_m, "update_symbol_movement"); S(sym_self_movable_m, "self_movable?");
    S(sym_cao_usm_m, "update_self_movement"); S(sym_le, "<="); S(sym_gt, ">"); S(sym_next, "next");
    S(sym_ruby_dfp, "__rgss_ruby_distance_from_player"); S(sym_ruby_reaction, "__rgss_ruby_reaction?");
    S(sym_ruby_active, "__rgss_ruby_active_symbol_encount?"); S(sym_ruby_usr, "__rgss_ruby_update_symbol_reaction");
    S(sym_ruby_uso, "__rgss_ruby_update_symbol_opacity"); S(sym_ruby_usm, "__rgss_ruby_update_symbol_movement");
    S(sym_ruby_sym_usm, "__rgss_ruby_update_self_movement"); S(sym_ruby_self_movable, "__rgss_ruby_self_movable?");
    S(sym_ruby_sym_update, "__rgss_ruby_update");
    S(sym_trigger, "@trigger"); S(sym_src_rect_iv, "@src_rect");
    S(sym_vehicle_type, "@vehicle_type"); S(sym_vehicles, "@vehicles"); S(sym_disable_dashing, "@disable_dashing");
    S(sym_boat, "boat"); S(sym_ship, "ship"); S(sym_airship, "airship"); S(sym_press, "press?");
    S(sym_dash_rev, "dash_rev?"); S(sym_dash_seal, "DASH_SEAL"); S(sym_dash_rev_c, "DASH_REV");
    S(sym_ruby_dash, "__rgss_ruby_dash?"); S(sym_game_switches, "$game_switches");
    S(sym_event_iv, "@event"); S(sym_pages, "@pages"); S(sym_condition, "@condition"); S(sym_page_iv, "@page");
    S(sym_map_id_iv, "@map_id"); S(sym_id_iv, "@id"); S(sym_setup_page, "setup_page");
    S(sym_game_self_switches, "$game_self_switches"); S(sym_neq, "!="); S(sym_lt, "<");
    S(sym_c_sw1v, "@switch1_valid"); S(sym_c_sw2v, "@switch2_valid"); S(sym_c_varv, "@variable_valid");
    S(sym_c_ssv, "@self_switch_valid"); S(sym_c_itemv, "@item_valid"); S(sym_c_actorv, "@actor_valid");
    S(sym_c_sw1, "@switch1_id"); S(sym_c_sw2, "@switch2_id"); S(sym_c_var, "@variable_id");
    S(sym_c_val, "@variable_value"); S(sym_c_ssch, "@self_switch_ch");
    S(sym_first_z_iv, "@first_z_pos"); S(sym_name_iv, "@name"); S(sym_k_before_refresh, "k_before_refresh");
    S(sym_list_iv, "@list"); S(sym_index_iv, "@index"); S(sym_indent_iv2, "@indent"); S(sym_params_iv, "@params");
    S(sym_branch_iv, "@branch"); S(sym_command_skip, "command_skip"); S(sym_ruby_command_skip, "__rgss_ruby_command_skip");
    S(sym_kure, "KURE"); S(sym_region_pass, "RegionPass"); S(sym_priority_type_c, "PRIORITY_TYPE");
#undef S
    struct RClass *k = mrb->kernel_module;
    mrb_define_method(mrb, k, "__rgss_note_original", note_original, MRB_ARGS_ARG(2, 1));
    mrb_define_method(mrb, k, "__rgss_install_native", install_native, MRB_ARGS_ARG(2, 1));
    mrb_define_method(mrb, k, "__rgss_original?", original_p, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, k, "__rgss_shape_info", shape_info, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__rgss_alloc_counts", alloc_counts, MRB_ARGS_NONE());
    mrb_define_method(mrb, k, "__rgss_events_at", events_at, MRB_ARGS_REQ(4));
    mrb_define_method(mrb, k, "__rgss_events_starting", events_starting, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__rgss_event_update", event_update_m, MRB_ARGS_NONE());
    mrb_define_method(mrb, k, "__rgss_update_events", update_events_m, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, k, "__rgss_update_sprites", update_sprites_m, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__rgss_refresh_events", refresh_events_m, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__rgss_tile_events", tile_events_m, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__rgss_command_111_fast", command_111_fast, MRB_ARGS_NONE());
    mrb_define_method(mrb, k, "__rgss_command_name", command_name, MRB_ARGS_REQ(1));
}
