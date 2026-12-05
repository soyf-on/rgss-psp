// Sampling profiler for script time (see profiler.c).
#ifndef PROFILER_H
#define PROFILER_H
#include <mruby.h>
void profiler_start(mrb_state *mrb);
int profiler_active(void);
int profiler_manual(void);
void profiler_reset(void);
void profiler_report(mrb_state *mrb, int reset);
// PSP: logs where the game is stuck if frames stop for 5 s.
void watchdog_start(mrb_state *mrb);
#endif
