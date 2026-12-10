/*
 * orbitraced - live timing forensics for QNX 8.0.
 * Usage: orbitraced [-g ground_ip[:port]] [-a] [-v] [-P period_s:pass_s[:bytes_per_s]]
 *   -a advise only, -v log every investigation, -P space-link pass schedule (default 90:25:1200)
 * Runs as root, pinned to CPU 0, at priorities above the flight software.
 */
#include "orbitraced.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

g_t g;

static void start(void *(*fn)(void *), const char *name)
{
    pthread_t th;
    if (pthread_create(&th, NULL, fn, NULL) == 0) pthread_setname_np(th, name);
}

int main(int argc, char **argv)
{
    snprintf(g.ground_ip, sizeof(g.ground_ip), "192.168.122.1");
    g.ground_port = 5555;
    downlink_config(90, 25, 1200);
    int opt;
    while ((opt = getopt(argc, argv, "g:avP:")) != -1) {
        if (opt == 'a') g.advise_only = 1;
        else if (opt == 'v') g.verbose = 1;
        else if (opt == 'P') {          /* -P period_s:pass_s[:bytes_per_s] */
            int per = 0, pass = 0, rate = 0;
            sscanf(optarg, "%d:%d:%d", &per, &pass, &rate);
            downlink_config(per, pass, rate);
        }
        else if (opt == 'g') {
            char *colon = strchr(optarg, ':');
            if (colon) { *colon = 0; g.ground_port = atoi(colon + 1); }
            snprintf(g.ground_ip, sizeof(g.ground_ip), "%s", optarg);
        } else {
            fprintf(stderr, "usage: orbitraced [-g ip[:port]] [-a] [-v] [-P pass_period_s:pass_s[:bytes_per_s]]\n");
            return 2;
        }
    }
    signal(SIGPIPE, SIG_IGN);

    if (ot_pin_cpu(0) == -1) perror("runmask");
    g.shm = ot_map(1, 0);
    if (!g.shm) { perror("orbitrace shm"); return 1; }
    g.my_pid = getpid();
    g.start_ns = ot_now_ns();
    g.blame_task = -1;
    pthread_mutex_init(&g.lock, NULL);
    pthread_cond_init(&g.blame_cv, NULL);
    report_init();

    printf("orbitraced: started (pid %d), ground %s:%d, mode %s\n", g.my_pid, g.ground_ip,
           g.ground_port, g.advise_only ? "advise only" : "active");
    fflush(stdout);

    start(blackbox_main, "ot_blackbox");
    start(command_main, "ot_command");
    start(reporter_main, "ot_reporter");
    start(undo_main, "ot_undo");
    start(blamer_main, "ot_blamer");
    start(sampler_main, "ot_sampler");
    for (;;) pause();
}
