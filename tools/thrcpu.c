/* thrcpu - print a thread's CPU time in ms every interval. Usage: thrcpu pid tid [n=10] [ms=200] */
#include <stdio.h>
#include <stdlib.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: thrcpu pid tid [n] [ms]\n"); return 2; }
    int pid = atoi(argv[1]), tid = atoi(argv[2]);
    int n = argc > 3 ? atoi(argv[3]) : 10, ms = argc > 4 ? atoi(argv[4]) : 200;
    clockid_t id = ClockId(pid, tid);
    if (id == -1) { perror("ClockId"); return 1; }
    double prev = -1;
    for (int i = 0; i < n; i++) {
        struct timespec ts;
        clock_gettime(id, &ts);
        double cur = ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
        if (prev >= 0) printf("%.1f%% ", 100.0 * (cur - prev) / ms);
        prev = cur;
        usleep(ms * 1000);
    }
    printf("\n");
    return 0;
}
