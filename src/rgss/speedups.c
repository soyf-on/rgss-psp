// Native helpers for ruby/speedups.rb: loops over a map's events that the
// default scripts run many times per frame (Game_Map#events_xy and friends).
//
// They read an event's instance variables directly instead of calling its
// methods, but only while the method is still the original from the default
// scripts (recorded with __rgss_note_original when that script ran). For an
// object whose class changed the method, it is called normally.
#include "rgss.h"

#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/hash.h>
#include <mruby/proc.h>
#include <mruby/variable.h>
#include <string.h>

enum { ORIG_POS, ORIG_POS_NT, ORIG_STARTING, ORIG_COUNT };
static const char *const orig_names[ORIG_COUNT] = { "pos?", "pos_nt?", "starting" };
static const struct RProc *orig[ORIG_COUNT];
static mrb_sym orig_syms[ORIG_COUNT];

// __rgss_note_original(klass, :name): remembers klass's current method.
static mrb_value note_original(mrb_state *mrb, mrb_value self) {
    struct RClass *c;
    mrb_sym name;
    mrb_get_args(mrb, "cn", &c, &name);
    for (int i = 0; i < ORIG_COUNT; i++) {
        if (name != orig_syms[i]) continue;
        mrb_method_t m = mrb_method_search_vm(mrb, &c, name);
        if (MRB_METHOD_UNDEF_P(m) || !MRB_METHOD_PROC_P(m)) return mrb_false_value();
        orig[i] = MRB_METHOD_PROC(m);
        // Kept alive, so its address can't be reused by a later method.
        mrb_gc_register(mrb, mrb_obj_value((struct RProc *)orig[i]));
        return mrb_true_value();
    }
    return mrb_false_value();
}

// True if obj's method `which` is still the recorded original.
static int is_original(mrb_state *mrb, mrb_value obj, int which) {
    if (!orig[which] || mrb_immediate_p(obj)) return 0;
    struct RClass *c = mrb_class(mrb, obj);
    mrb_method_t m = mrb_method_search_vm(mrb, &c, orig_syms[which]);
    return !MRB_METHOD_UNDEF_P(m) && MRB_METHOD_PROC_P(m) && MRB_METHOD_PROC(m) == orig[which];
}

static int same(mrb_state *mrb, mrb_value a, mrb_value b) {
    if (mrb_integer_p(a) && mrb_integer_p(b)) return mrb_integer(a) == mrb_integer(b);
    return mrb_equal(mrb, a, b); // what @x == x does for other values
}

static mrb_sym sym_x, sym_y, sym_through, sym_starting_iv;

// event.pos?(x, y) / event.pos_nt?(x, y)
static int event_at(mrb_state *mrb, mrb_value ev, mrb_value x, mrb_value y, int nt) {
    if (is_original(mrb, ev, nt ? ORIG_POS_NT : ORIG_POS) && (!nt || is_original(mrb, ev, ORIG_POS))) {
        return same(mrb, mrb_iv_get(mrb, ev, sym_x), x) && same(mrb, mrb_iv_get(mrb, ev, sym_y), y) &&
               (!nt || !mrb_test(mrb_iv_get(mrb, ev, sym_through)));
    }
    mrb_value args[2] = { x, y };
    return mrb_test(mrb_funcall_argv(mrb, ev, orig_syms[nt ? ORIG_POS_NT : ORIG_POS], 2, args));
}

// event.starting
static int event_starting(mrb_state *mrb, mrb_value ev) {
    if (is_original(mrb, ev, ORIG_STARTING)) return mrb_test(mrb_iv_get(mrb, ev, sym_starting_iv));
    return mrb_test(mrb_funcall_argv(mrb, ev, orig_syms[ORIG_STARTING], 0, NULL));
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

void rgss_init_speedups(mrb_state *mrb) {
    for (int i = 0; i < ORIG_COUNT; i++) orig_syms[i] = mrb_intern_cstr(mrb, orig_names[i]);
    sym_x = mrb_intern_lit(mrb, "@x");
    sym_y = mrb_intern_lit(mrb, "@y");
    sym_through = mrb_intern_lit(mrb, "@through");
    sym_starting_iv = mrb_intern_lit(mrb, "@starting");
    struct RClass *k = mrb->kernel_module;
    mrb_define_method(mrb, k, "__rgss_note_original", note_original, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, k, "__rgss_events_at", events_at, MRB_ARGS_REQ(4));
    mrb_define_method(mrb, k, "__rgss_events_starting", events_starting, MRB_ARGS_REQ(1));
}
