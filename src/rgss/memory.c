// Keeping memory bounded. RPG Maker's Cache module keeps every image it ever
// loaded; on the PSP (~38 MB of heap) that runs out. VX Ace's Cache reloads
// an image whose Bitmap was disposed, so when memory use is over budget we
// dispose cached images that nothing is showing (no sprite, window, plane or
// tilemap uses them) and weren't just loaded (a script may be about to use
// them). ruby/memory.rb walks the cache; this file decides when and marks
// what's in use.
#include "rgss.h"

#include <mruby/class.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef PSP
#include <malloc.h>
#else
#include <malloc.h>
#endif

static unsigned cur_mark = 1;

// Keep images loaded or drawn from (copied into a window: faces, icons)
// within this many frames (10 s): scripts reuse them. When an allocation has
// failed, only those of the last couple of frames (a script may be about to
// use one): a battle right after another kept all of the first one's images
// and a 4 MB animation then had no room.
#define RECENT_FRAMES 600
#define RECENT_FRAMES_FORCED 2
static int forced_free;

// Memory use (bytes) above which unused cached images get freed. PSP: the
// heap is ~38 MB, 14 MB of it the big-texture region (counted as used, empty
// or not); this leaves ~6 MB free for decoding images and Ruby objects. Desktop: no limit
// unless RGSS_MEM_BUDGET_KB is set (for testing eviction).
static long budget(void) {
#ifdef PSP
    return 31L * 1024 * 1024;
#else
    static long b = -1;
    if (b < 0) b = getenv("RGSS_MEM_BUDGET_KB") ? atol(getenv("RGSS_MEM_BUDGET_KB")) * 1024 : 0;
    return b;
#endif
}

static long memory_used(void) {
#ifdef PSP
    return mallinfo().uordblks;
#else
    return (long)mallinfo2().uordblks;
#endif
}

Bitmap *rgss_mark_probe; // (diagnostics: drawable.c asks a drawable for its first bitmap)
int rgss_mark_probing;
void rgss_mark_bitmap(Bitmap *b) {
    if (rgss_mark_probing) { if (!rgss_mark_probe) rgss_mark_probe = b; return; }
    b->use_mark = cur_mark;
}

void rgss_mark_all(mrb_state *mrb) {
    cur_mark++;
    rgss_drawables_mark(mrb);
}

int rgss_free_memory(mrb_state *mrb, int force) {
    static long fruitless_at; // memory use when a periodic check last freed nothing
    long b = budget();
    if (!force && (b == 0 || memory_used() < b)) return 0;
    long before = memory_used();
    // (periodic: not again until memory has grown since a check that found nothing)
    if (!force && fruitless_at && before < fruitless_at + 1024 * 1024) return 0;
    rgss_bitmap_recent_clear();
    rgss_mark_all(mrb);
    forced_free = force;
    mrb_value n = mrb_funcall(mrb, mrb_top_self(mrb), "__rgss_free_cache", 0);
    forced_free = 0;
    if (mrb->exc) { // never let a cleanup problem crash the game
        mrb->exc = NULL;
        return 0;
    }
    int freed = mrb_integer_p(n) ? (int)mrb_integer(n) : 0;
    // Disposing frees the pixels at once. A full collection (a long pause:
    // ~160 ms on a PSP) only when an allocation failed and we're still over
    // budget: for images dropped without dispose, which the incremental
    // collector gets to anyway.
    if (force && b && memory_used() >= b) mrb_full_gc(mrb); // (an allocation failed)
    plat_collect(); // actually release the pixel memory now
    fruitless_at = (!force && !freed) ? memory_used() : 0;
    if (freed)
        printf("[memory] freed %d cached images: %ld KB -> %ld KB\n", freed, before / 1024, memory_used() / 1024);
    return freed;
}

// Bitmap#__in_use?: shown by something at the last marking, or just loaded.
static mrb_value bitmap_in_use(mrb_state *mrb, mrb_value self) {
    Bitmap *b = mrb_data_check_get_ptr(mrb, self, &rgss_bitmap_type);
    if (!b || b->disposed) return mrb_false_value();
    return mrb_bool_value(b->use_mark == cur_mark ||
                          rgss_frames_total() - b->used_frame < (forced_free ? RECENT_FRAMES_FORCED : RECENT_FRAMES));
}

// __rgss_report_memory: the [memory] line now (dev)
static mrb_value report_memory_m(mrb_state *mrb, mrb_value self) {
    plat_report_memory();
    return mrb_nil_value();
}

void rgss_init_memory(mrb_state *mrb) {
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_report_memory", report_memory_m, MRB_ARGS_NONE());
    mrb_define_method(mrb, mrb_class_get(mrb, "Bitmap"), "__in_use?", bitmap_in_use, MRB_ARGS_NONE());
}
