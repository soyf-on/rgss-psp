// Fills gaps in the PSP's C library that mruby expects.
#include <time.h>
#include <sys/time.h>

// newlib declares timespec_get (C11) but the PSP port doesn't implement it;
// mruby-time uses it for Time.now.
int timespec_get(struct timespec *ts, int base) {
    if (base != TIME_UTC) return 0;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    ts->tv_sec = tv.tv_sec;
    ts->tv_nsec = tv.tv_usec * 1000;
    return base;
}
