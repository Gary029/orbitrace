/*
 * fsw_launch - starts the demo flight software and restarts any process that dies.
 * It is the restart supervisor orbitraced relies on to contain a slow server
 * (QNX 8.0 images built by mkqnximage do not include the High Availability Manager).
 *
 * Usage: fsw_launch [telemetry.csv]
 */
#include "fsw.h"

#include <libgen.h>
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
    { "bus_server", 0, 0 }, { "attitude_ctl", 0, 0 }, { "telemetry_replay", 0, 0 },
    { "ai_detector", 0, 0 }, { "hk_logger", 0, 0 },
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

int main(int argc, char **argv)
{
    char self[PATH_MAX];
    strncpy(self, argv[0], sizeof(self) - 1);
    strncpy(bindir, dirname(self), sizeof(bindir) - 1);
    csv = argc > 1 ? argv[1] : NULL;

    if (!fsw_map(1)) { perror("fsw_map"); return 1; }
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);

    for (int i = 0; i < NKIDS; i++) {
        kids[i].pid = start(&kids[i]);
        if (i == 0) usleep(200000); /* bus first */
    }
    printf("fsw_launch: flight software started (%d processes)\n", NKIDS);
    fflush(stdout);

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
