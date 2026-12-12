/*
 * fsw_inject - trigger a fault in the demo flight software.
 * Usage: fsw_inject <none|ai-spike|inversion|slow-server|drift|nav-search|seu-hang|seu-runaway> [duration_ms=3000]
 * Prints the injection time (CLOCK_MONOTONIC ns) so detection latency can be measured.
 */
#include "fsw.h"
#include "orbitrace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: fsw_inject <none|ai-spike|inversion|slow-server|drift|nav-search|seu-hang|seu-runaway> [ms]\n");
        return 2;
    }
    int fault = -1;
    for (int i = 0; i < FAULT_COUNT; i++)
        if (strcmp(argv[1], fsw_fault_names[i]) == 0) fault = i;
    if (fault < 0) { fprintf(stderr, "unknown fault '%s'\n", argv[1]); return 2; }
    uint64_t ms = argc > 2 ? strtoull(argv[2], NULL, 10) : 3000;

    fsw_ctl_t *c = fsw_map(0);
    if (!c) { fprintf(stderr, "flight software not running\n"); return 1; }
    uint64_t now = ot_now_ns();
    c->fault = FAULT_NONE;
    c->fault_start_ns = now;
    c->fault_until_ns = now + ms * 1000000ull;
    __atomic_add_fetch(&c->fault_seq, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&c->fault, fault, __ATOMIC_RELEASE);
    printf("inject fault=%s start_ns=%llu duration_ms=%llu\n", fsw_fault_names[fault],
           (unsigned long long)now, (unsigned long long)ms);
    return 0;
}
