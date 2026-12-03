// Desktop-only sampling profiler for the Ruby side (RGSS_PROFILE=1).
// 1000 times a second (CPU time) a signal handler records which method is
// running and which ones are on the call stack; at exit the hottest are
// printed, named by script file and method ("Game_Character#update_move", or
// "[C]#draw_text" for engine functions). Time inside Graphics.update (frame
// drawing) is left out: this measures the game's script time.
#ifndef PSP
#include "profiler.h"

#include <mruby.h>
#include <mruby/debug.h>
#include <mruby/proc.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#define SLOTS 16384
#define C_FUNC_MARKER ((const struct RProc *)1)
typedef struct { const struct RProc *proc; mrb_sym mid; unsigned self, total; } Entry;
static Entry table[SLOTS];
static mrb_state *prof_mrb;
static unsigned samples, native_samples, frame_samples;
static mrb_sym sym_update, sym_boot_update; // Graphics.update and its alias

static Entry *slot(const struct RProc *proc, mrb_sym mid) {
    unsigned h = (unsigned)(((uintptr_t)proc >> 4) * 2654435761u) ^ (mid * 40503u);
    for (unsigned i = 0; i < SLOTS; i++) {
        Entry *e = &table[(h + i) & (SLOTS - 1)];
        if (e->proc == proc && e->mid == mid) return e;
        if (!e->proc) { e->proc = proc; e->mid = mid; return e; }
    }
    return NULL;
}

static void on_sample(int sig) {
    (void)sig;
    mrb_state *mrb = prof_mrb;
    if (!mrb || !mrb->c || !mrb->c->ci) return;
    mrb_callinfo *ci = mrb->c->ci, *base = mrb->c->cibase;
    // Frame drawing (Graphics.update, a C function) isn't script time: skip.
    // (C methods often have no proc in their frame in mruby 4.)
    if ((!ci->proc || MRB_PROC_CFUNC_P(ci->proc)) && (ci->mid == sym_update || ci->mid == sym_boot_update)) {
        frame_samples++;
        return;
    }
    samples++;
    if (!ci->proc || MRB_PROC_CFUNC_P(ci->proc)) native_samples++;
    Entry *seen[48];
    int nseen = 0, top = 1;
    for (; ci >= base && nseen < 48; ci--) {
        // C methods without a proc get a shared marker, told apart by name.
        const struct RProc *key = ci->proc ? ci->proc : C_FUNC_MARKER;
        Entry *e = slot(key, ci->mid);
        if (!e) continue;
        if (top) { e->self++; top = 0; }
        int dup = 0;
        for (int i = 0; i < nseen; i++) if (seen[i] == e) dup = 1;
        if (!dup) { e->total++; seen[nseen++] = e; }
    }
}

void profiler_start(mrb_state *mrb) {
    if (!getenv("RGSS_PROFILE")) return;
    prof_mrb = mrb;
    sym_update = mrb_intern_lit(mrb, "update");
    sym_boot_update = mrb_intern_lit(mrb, "__psp_boot_update");
    signal(SIGPROF, on_sample);
    struct itimerval t = { { 0, 1000 }, { 0, 1000 } };
    setitimer(ITIMER_PROF, &t, NULL);
}

static int by_self(const void *a, const void *b) { return (int)((const Entry *)b)->self - (int)((const Entry *)a)->self; }
static int by_total(const void *a, const void *b) { return (int)((const Entry *)b)->total - (int)((const Entry *)a)->total; }

static void name_of(mrb_state *mrb, const Entry *e, char *buf, size_t n) {
    const char *file = "?";
    if (e->proc == C_FUNC_MARKER || MRB_PROC_CFUNC_P(e->proc)) file = "[C]";
    else if (e->proc->body.irep) {
        const char *f = mrb_debug_get_filename(mrb, e->proc->body.irep, 0);
        if (f) file = f;
    }
    snprintf(buf, n, "%s#%s", file, e->mid ? mrb_sym_name(mrb, e->mid) : "(block)");
}

void profiler_report(mrb_state *mrb) {
    if (!prof_mrb) return;
    struct itimerval off = { { 0, 0 }, { 0, 0 } };
    setitimer(ITIMER_PROF, &off, NULL);
    prof_mrb = NULL;
    static Entry copy[SLOTS];
    int n = 0;
    for (int i = 0; i < SLOTS; i++) if (table[i].proc) copy[n++] = table[i];
    char name[256];
    printf("\n[profile] %u script samples (+%u in frame drawing, not shown), %.0f%% in C functions\n",
           samples, frame_samples, samples ? 100.0 * native_samples / samples : 0);
    qsort(copy, n, sizeof *copy, by_self);
    printf("[profile] top by own time (method itself, excluding calls):\n");
    for (int i = 0; i < n && i < 30; i++) {
        name_of(mrb, &copy[i], name, sizeof name);
        printf("  %5.1f%%  %s\n", 100.0 * copy[i].self / samples, name);
    }
    qsort(copy, n, sizeof *copy, by_total);
    printf("[profile] top by total time (including what it calls):\n");
    for (int i = 0; i < n && i < 30; i++) {
        name_of(mrb, &copy[i], name, sizeof name);
        printf("  %5.1f%%  %s\n", 100.0 * copy[i].total / samples, name);
    }
}
#endif
