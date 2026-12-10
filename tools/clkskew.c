/*
 * clkskew - is CLOCK_MONOTONIC the same clock on every CPU?
 * Reads the clock on CPU 0, then CPU 1, then CPU 0 again, many times, and prints the
 * offset of CPU 1 against the midpoint of the two CPU 0 readings. On a virtual machine
 * without synchronised TSCs the two CPUs can disagree by milliseconds, which would make
 * timestamps taken on different CPUs (a fault injector and a monitor) incomparable.
 */
#include "orbitrace.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 20;
    double lo = 1e18, hi = -1e18, sum = 0;
    for (int i = 0; i < n; i++) {
        ot_pin_cpu(0); uint64_t a = ot_now_ns();
        ot_pin_cpu(1); uint64_t b = ot_now_ns();
        ot_pin_cpu(0); uint64_t c = ot_now_ns();
        double off = ((double)b - ((double)a + (double)c) / 2.0) / 1e6;   /* ms */
        double rtt = ((double)c - (double)a) / 1e6;
        if (off < lo) lo = off;
        if (off > hi) hi = off;
        sum += off;
        if (i < 5) printf("cpu1 - cpu0 = %+.3f ms (round trip %.3f ms)\n", off, rtt);
    }
    printf("clkskew: %d samples, CPU 1 minus CPU 0: mean %+.3f ms, min %+.3f, max %+.3f\n",
           n, sum / n, lo, hi);
    return 0;
}
