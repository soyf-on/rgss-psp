// Sampling profiler for the Ruby side. Desktop: RGSS_PROFILE=1 (report at
// exit). PSP: a file rgss_profile.txt in the game folder (report in the log
// every 1200 frames).
// 1000 times a second (CPU time) a signal handler records which method is
// running and which ones are on the call stack; at exit the hottest are
// printed, named by script file and method ("Game_Character#update_move", or
// "[C]#draw_text" for engine functions). Time inside Graphics.update (frame
// drawing) is left out: this measures the game's script time.
#include "profiler.h"
#include "platform.h"

#include <mruby.h>
#include <mruby/debug.h>
#include <mruby/proc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef PSP
#include <pspkernel.h>
#else
#include <signal.h>
#include <sys/time.h>
#endif

#define SLOTS 16384
#define C_FUNC_MARKER ((const struct RProc *)1)
#define NEW_CALLER_MARKER ((const struct RProc *)3) // object creation, keyed by new's caller
#define C_ANON_MARKER ((const struct RProc *)2) // nameless C frame, keyed by its caller's name
// file: the script's name, taken when first seen (blocks' procs may be freed by the report).
typedef struct { const struct RProc *proc; mrb_sym mid, file; unsigned char cfunc; unsigned self, total; } Entry;
static Entry table[SLOTS];
static mrb_state *prof_mrb;
unsigned rgss_frames_total(void);
static int report_lines = 40;
static unsigned start_frame; // desktop: RGSS_PROFILE=<frame> samples from that frame on
static unsigned samples, native_samples, frame_samples;
static mrb_sym sym_update, sym_boot_update, sym_initialize, sym_new; // Graphics.update and its alias

static Entry *slot(const struct RProc *proc, mrb_sym mid) {
    unsigned h = (unsigned)(((uintptr_t)proc >> 4) * 2654435761u) ^ (mid * 40503u);
    for (unsigned i = 0; i < SLOTS; i++) {
        Entry *e = &table[(h + i) & (SLOTS - 1)];
        if (e->proc == proc && e->mid == mid) return e;
        if (!e->proc) {
            e->proc = proc; e->mid = mid;
            if ((uintptr_t)proc <= 3 || MRB_PROC_CFUNC_P(proc)) e->cfunc = 1;
            else if (proc->body.irep && proc->body.irep->debug_info && proc->body.irep->debug_info->flen > 0)
                e->file = proc->body.irep->debug_info->files[0]->filename_sym;
            return e;
        }
    }
    return NULL;
}

static void take_sample(void) {
    mrb_state *mrb = prof_mrb;
    if (!mrb || !mrb->c || !mrb->c->ci) return;
    if (rgss_frames_total() < start_frame) return;
    mrb_callinfo *ci = mrb->c->ci, *base = mrb->c->cibase;
    // Frame drawing (Graphics.update, a C function) isn't script time: skip.
    if (plat_waiting) { frame_samples++; return; } // waiting for GPU/vsync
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
        mrb_sym mid = ci->mid;
        if (!ci->proc && !mid && ci > base) { key = C_ANON_MARKER; mid = ci[-1].mid; }
        Entry *e = slot(key, mid);
        if (!e) continue;
        if (top) {
            e->self++; top = 0;
            // Who creates objects: [C]#initialize credited to new's caller.
            if (ci->mid == sym_new && ci - 1 >= base) { // allocation itself (Class#new)
                Entry *w = slot(NEW_CALLER_MARKER, ci[-1].mid);
                if (w) w->self++;
            } else if (!ci->proc && ci->mid == sym_initialize && ci - 2 >= base) {
                Entry *w = slot(NEW_CALLER_MARKER, ci[-2].mid);
                if (w) w->self++;
            }
        }
        int dup = 0;
        for (int i = 0; i < nseen; i++) if (seen[i] == e) dup = 1;
        if (!dup) { e->total++; seen[nseen++] = e; }
    }
}

#ifdef PSP
// A higher-priority thread wakes every ~1 ms and samples the main thread.
static int sampler_thread(SceSize args, void *argp) {
    for (;;) {
        // ~1 ms, varied so the samples don't lock onto the 60 Hz frame rhythm
        static unsigned seed = 12345;
        seed = seed * 1103515245u + 12345u;
        sceKernelDelayThread(600 + (seed >> 16) % 800);
        if (prof_mrb) take_sample();
    }
    return 0;
}
#else
static void on_sample(int sig) {
    (void)sig;
    take_sample();
}
#endif

void profiler_start(mrb_state *mrb) {
#ifdef PSP
    FILE *f = fopen("rgss_profile.txt", "r");
    if (!f) return;
    fclose(f);
#else
    if (!getenv("RGSS_PROFILE")) return;
    start_frame = (unsigned)atoi(getenv("RGSS_PROFILE"));
    if (getenv("RGSS_PROFILE_LINES")) report_lines = atoi(getenv("RGSS_PROFILE_LINES"));
#endif
    sym_update = mrb_intern_lit(mrb, "update");
    sym_initialize = mrb_intern_lit(mrb, "initialize");
    sym_new = mrb_intern_lit(mrb, "new");
    sym_boot_update = mrb_intern_lit(mrb, "__psp_boot_update");
    prof_mrb = mrb;
#ifdef PSP
    int th = sceKernelCreateThread("profiler", sampler_thread, 0x10, 0x1000, 0, 0);
    if (th >= 0) sceKernelStartThread(th, 0, 0);
#else
    signal(SIGPROF, on_sample);
    struct itimerval t = { { 0, 1000 }, { 0, 1000 } };
    setitimer(ITIMER_PROF, &t, NULL);
#endif
}

int profiler_active(void) { return prof_mrb != NULL; }

// Dev scripts (e.g. tools/profbench_dev.rb) take over reporting: counts are
// cleared and printed on request instead of every 1200 frames.
static int manual;
int profiler_manual(void) { return manual; }

void profiler_reset(void) {
    if (!prof_mrb) return;
    manual = 1;
    mrb_state *saved = prof_mrb;
    prof_mrb = NULL;
    memset(table, 0, sizeof table);
    samples = native_samples = frame_samples = 0;
    prof_mrb = saved;
}

#ifdef PSP
// --- Watchdog (PSP) ----------------------------------------------------------
// If no frame completes for 5 s, logs what the main thread is doing: its stage
// (script / draw / gpu wait, see plat_stage) and the Ruby call stack with
// script names and line numbers. Repeats every 10 s while stuck.
#include <mruby/debug.h>

static mrb_state *wd_mrb;
extern volatile const char *plat_stage;
extern volatile unsigned plat_frames;

static void log_ruby_stack(mrb_state *mrb) {
    if (!mrb->c || !mrb->c->ci) return;
    int n = 0;
    for (mrb_callinfo *ci = mrb->c->ci; ci >= mrb->c->cibase && n < 12; ci--, n++) {
        const char *name = ci->mid ? mrb_sym_name(mrb, ci->mid) : "(block)";
        if (ci->proc && !MRB_PROC_CFUNC_P(ci->proc) && ci->proc->body.irep && ci->pc) {
            const mrb_irep *irep = ci->proc->body.irep;
            const char *file = mrb_debug_get_filename(mrb, irep, (uint32_t)(ci->pc - irep->iseq));
            int line = mrb_debug_get_line(mrb, irep, (uint32_t)(ci->pc - irep->iseq));
            printf("    %s:%d in %s\n", file ? file : "?", line, name);
        } else {
            printf("    [C] %s\n", name);
        }
    }
}

static int watchdog_thread(SceSize args, void *argp) {
    unsigned last = plat_frames, stuck = 0;
    for (;;) {
        sceKernelDelayThread(1000000);
        if (plat_frames == 0) continue; // startup is legitimately slow: watch from the first frame
        if (plat_frames != last) {
            last = plat_frames;
            stuck = 0;
            continue;
        }
        if (++stuck == 5 || (stuck > 5 && stuck % 10 == 0)) {
            plat_log_lock();
            printf("[watchdog] no frame for %u s (frame %u), main thread: %s\n", stuck, last,
                   plat_stage ? (const char *)plat_stage : "?");
            log_ruby_stack(wd_mrb);
            plat_report_memory();
            plat_log_unlock();
            plat_log_commit();
        }
    }
    return 0;
}

void watchdog_start(mrb_state *mrb) {
    wd_mrb = mrb;
    int th = sceKernelCreateThread("watchdog", watchdog_thread, 0x11, 0x4000, 0, 0);
    if (th >= 0) sceKernelStartThread(th, 0, 0);
}
#else
void watchdog_start(mrb_state *mrb) { (void)mrb; }
#endif

static int by_self(const void *a, const void *b) { return (int)((const Entry *)b)->self - (int)((const Entry *)a)->self; }
static int by_total(const void *a, const void *b) { return (int)((const Entry *)b)->total - (int)((const Entry *)a)->total; }

static void name_of(mrb_state *mrb, const Entry *e, char *buf, size_t n) {
    const char *file = "?";
    if (e->proc == NEW_CALLER_MARKER) file = "[object creation, in]";
    else if (e->proc == C_ANON_MARKER) file = "[C, nameless, called from]";
    else if (e->cfunc) file = "[C]";
    else if (e->file) file = mrb_sym_name(mrb, e->file);
    snprintf(buf, n, "%s#%s", file, e->mid ? mrb_sym_name(mrb, e->mid) : "(block)");
}

// Prints the hottest methods; `reset` clears the counts afterwards (PSP's
// periodic reports), otherwise sampling stops (desktop, at exit).
void profiler_report(mrb_state *mrb, int reset) {
    if (!prof_mrb) return;
#ifndef PSP
    if (!reset) {
        struct itimerval off = { { 0, 0 }, { 0, 0 } };
        setitimer(ITIMER_PROF, &off, NULL);
    }
#endif
    mrb_state *saved = prof_mrb;
    prof_mrb = NULL; // pause sampling while reading the table
    static Entry copy[SLOTS];
    int n = 0;
    for (int i = 0; i < SLOTS; i++) if (table[i].proc) copy[n++] = table[i];
    char name[256];
    printf("\n[profile] %u script samples (+%u in frame drawing, not shown), %.0f%% in C functions\n",
           samples, frame_samples, samples ? 100.0 * native_samples / samples : 0);
    qsort(copy, n, sizeof *copy, by_self);
    printf("[profile] top by own time (method itself, excluding calls):\n");
    for (int i = 0; i < n && i < report_lines; i++) {
        name_of(mrb, &copy[i], name, sizeof name);
        printf("  %5.1f%%  %s\n", 100.0 * copy[i].self / samples, name);
    }
    qsort(copy, n, sizeof *copy, by_total);
    printf("[profile] top by total time (including what it calls):\n");
    for (int i = 0; i < n && i < report_lines; i++) {
        name_of(mrb, &copy[i], name, sizeof name);
        printf("  %5.1f%%  %s\n", 100.0 * copy[i].total / samples, name);
    }
    fflush(stdout);
    if (reset) {
        memset(table, 0, sizeof table);
        samples = native_samples = frame_samples = 0;
        prof_mrb = saved;
    }
}
