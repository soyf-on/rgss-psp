// Desktop-only Ruby sampling profiler (see profiler.c). No-ops on PSP.
#ifndef PROFILER_H
#define PROFILER_H
#include <mruby.h>
#ifndef PSP
void profiler_start(mrb_state *mrb);
void profiler_report(mrb_state *mrb);
#else
static inline void profiler_start(mrb_state *mrb) { (void)mrb; }
static inline void profiler_report(mrb_state *mrb) { (void)mrb; }
#endif
#endif
