/* inversion.c - the codelab program: a Mars Pathfinder-style priority inversion on QNX 8.0.
 * Build: qcc -Vgcc_ntox86_64 -O2 -o inversion inversion.c
 * Run:   ./inversion          (PTHREAD_PRIO_NONE: deadline misses)
 *        ./inversion fixed    (PTHREAD_PRIO_INHERIT: none) */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>

static pthread_mutex_t lock;
static volatile int stop;
static volatile int misses, jobs;

static uint64_t now_ns(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000ull + ts.tv_nsec;
}
static void spin_cpu_ms(int ms) {                 /* burn CPU time, not wall time */
    struct timespec t0, t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t0);
    do clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    while ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000 < ms);
}
static void pin_and_prio(int prio) {
    ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)0x1);   /* everyone on CPU 0 */
    struct sched_param sp = { .sched_priority = prio };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
}

static void *high(void *a) {                      /* the "bus" task: 1 ms of work in a 10 ms period */
    (void)a; pin_and_prio(50);
    while (!stop) {
        uint64_t t0 = now_ns();
        pthread_mutex_lock(&lock); spin_cpu_ms(1); pthread_mutex_unlock(&lock);
        double ms = (now_ns() - t0) / 1e6;
        jobs++;
        if (ms > 10) { misses++; printf("high: DEADLINE MISS, job took %.1f ms\n", ms); }
        usleep(10000);
    }
    return NULL;
}
static void *low(void *a) {                       /* the "weather" task: a 6 ms critical section */
    (void)a; pin_and_prio(10);
    while (!stop) { pthread_mutex_lock(&lock); spin_cpu_ms(6); pthread_mutex_unlock(&lock); usleep(100000); }
    return NULL;
}
static void *medium(void *a) {                    /* the "communications" task: 20 ms bursts, 4 ms gaps */
    (void)a; pin_and_prio(30);
    while (!stop) { spin_cpu_ms(20); usleep(4000); }
    return NULL;
}

int main(int argc, char **argv) {
    pthread_mutexattr_t at; pthread_mutexattr_init(&at);
    int inherit = argc > 1 && strcmp(argv[1], "fixed") == 0;
    pthread_mutexattr_setprotocol(&at, inherit ? PTHREAD_PRIO_INHERIT : PTHREAD_PRIO_NONE);
    pthread_mutex_init(&lock, &at);
    printf("mutex protocol: %s\n", inherit ? "PTHREAD_PRIO_INHERIT" : "PTHREAD_PRIO_NONE (Pathfinder)");
    pthread_t h, l, m;
    pthread_create(&l, NULL, low, NULL); usleep(5000);
    pthread_create(&h, NULL, high, NULL);
    pthread_create(&m, NULL, medium, NULL);
    sleep(10); stop = 1;
    pthread_join(h, NULL); pthread_join(l, NULL); pthread_join(m, NULL);
    printf("%d jobs, %d deadline misses\n", jobs, misses);
    return 0;
}
