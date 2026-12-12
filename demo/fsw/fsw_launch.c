/*
 * fsw_launch - starts the demo flight software and restarts any process that dies.
 * It is the restart supervisor orbitraced relies on to contain a slow server
 * (QNX 8.0 images built by mkqnximage do not include the High Availability Manager).
 *
 * Usage: fsw_launch [telemetry.csv]
 */
#include "fsw.h"

#include <libgen.h>
#include <pthread.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

typedef struct { const char *name; pid_t pid; int restarts; } child_t;
static child_t kids[] = {
    { "bus_server", 0, 0 }, { "mode_mgr", 0, 0 }, { "attitude_ctl", 0, 0 },
    { "nav_filter", 0, 0 }, { "telemetry_replay", 0, 0 }, { "ai_detector", 0, 0 },
    { "hk_logger", 0, 0 }, { "mem_scrub", 0, 0 },
};
#define NKIDS (int)(sizeof(kids) / sizeof(kids[0]))

static char bindir[PATH_MAX];
static const char *csv;
static volatile sig_atomic_t stopping;

static pid_t start(child_t *k)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", bindir, k->name);
    char *argv[3] = { (char *)k->name, NULL, NULL };
    if (csv && strcmp(k->name, "telemetry_replay") == 0) argv[1] = (char *)csv;
    pid_t pid;
    if (posix_spawn(&pid, path, NULL, NULL, argv, environ) != 0) { perror(path); return 0; }
    return pid;
}

static void on_term(int s) { (void)s; stopping = 1; }

/* Simulated hardware watchdog: if attitude_ctl does not kick it within FSW_WDT_TIMEOUT_NS,
 * the flight computer resets. Here a "reset" kills every flight process; the supervisor
 * loop below starts them again (orbitraced, standing in for a separate monitor, survives). */
static fsw_ctl_t *ctl;
static void *watchdog(void *arg)
{
    (void)arg;
    for (;;) {
        struct timespec d = { 0, 10000000L };
        nanosleep(&d, NULL);
        uint64_t kick = ctl->wdt_kick_ns, now;
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        if (!kick || stopping || now < kick || now - kick < FSW_WDT_TIMEOUT_NS) continue;
        ctl->wdt_resets++;
        printf("fsw_launch: WATCHDOG RESET #%u: no kick for %.0f ms\n", ctl->wdt_resets, (now - kick) / 1e6);
        fflush(stdout);
        ctl->wdt_kick_ns = now + 2000000000ull;   /* boot grace before the next check */
        for (int i = 0; i < NKIDS; i++) if (kids[i].pid > 0) kill(kids[i].pid, SIGKILL);
        /* A real reset reboots the computer and clears RAM, including any lock a killed process
         * was holding. Re-create the shared store lock the way boot does; without this, a lock
         * held by a killed hk_logger stays locked forever and the "reset" loops (campaign
         * 20261222, advise-only run: 216 resets). */
        struct timespec settle = { 0, 50000000L };
        nanosleep(&settle, NULL);
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_setpshared(&a, PTHREAD_PROCESS_SHARED);
        pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_NONE);
        memset(&ctl->store_lock, 0, sizeof(ctl->store_lock));
        pthread_mutex_init(&ctl->store_lock, &a);
        pthread_mutexattr_destroy(&a);
        ctl->logger_holding = 0;
    }
    return NULL;
}

int main(int argc, char **argv)
{
    char self[PATH_MAX];
    strncpy(self, argv[0], sizeof(self) - 1);
    strncpy(bindir, dirname(self), sizeof(bindir) - 1);
    csv = argc > 1 ? argv[1] : NULL;

    if (!(ctl = fsw_map(1))) { perror("fsw_map"); return 1; }
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);

    for (int i = 0; i < NKIDS; i++) {
        kids[i].pid = start(&kids[i]);
        if (i == 0) usleep(200000); /* bus first */
    }
    printf("fsw_launch: flight software started (%d processes)\n", NKIDS);
    fflush(stdout);
    pthread_t wd;
    pthread_create(&wd, NULL, watchdog, NULL);

    while (!stopping) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);
        if (pid <= 0) continue;
        for (int i = 0; i < NKIDS; i++) {
            if (kids[i].pid != pid) continue;
            kids[i].restarts++;
            printf("fsw_launch: %s (pid %d) exited, restart #%d\n", kids[i].name, pid, kids[i].restarts);
            fflush(stdout);
            if (stopping) break;
            usleep(100000);
            kids[i].pid = start(&kids[i]);
        }
    }
    for (int i = 0; i < NKIDS; i++) if (kids[i].pid > 0) kill(kids[i].pid, SIGTERM);
    return 0;
}
