/*
 * telemetry_replay - feeds satellite telemetry to bus_server every 100 ms.
 * Source: a CSV of real OPS-SAT telemetry (one row per sample, up to 8 numeric
 * columns) given as argv[1]; without one, a synthetic orbit-like signal is used.
 */
#include "fsw.h"
#include "orbitrace.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

static int read_row(FILE *f, double *v)
{
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        int n = 0;
        char *save = NULL;
        for (char *tok = strtok_r(line, ",;\t\n", &save); tok && n < FSW_NVALS;
             tok = strtok_r(NULL, ",;\t\n", &save)) {
            char *end;
            double d = strtod(tok, &end);
            if (end != tok) v[n++] = d;
        }
        if (n > 0) { for (int i = n; i < FSW_NVALS; i++) v[i] = 0; return 1; }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (fsw_task_setup("telemetry_replay", 35, SCHED_RR) == -1) return 1;
    FILE *f = argc > 1 ? fopen(argv[1], "r") : NULL;
    printf("telemetry_replay: source %s\n", f ? argv[1] : "synthetic");

    int coid = -1;
    uint32_t row = 0;
    for (;;) {
        if (coid == -1) coid = name_open(FSW_BUS_NAME, 0);
        bus_msg_t m;
        memset(&m, 0, sizeof(m));
        m.type = BUS_PUT_TELEM;
        if (f) {
            if (!read_row(f, m.v)) { rewind(f); read_row(f, m.v); }
        } else {
            double t = row * 0.1;
            for (int i = 0; i < FSW_NVALS; i++)
                m.v[i] = sin(t * (0.05 + 0.01 * i)) + 0.05 * ((double)rand() / RAND_MAX - 0.5);
        }
        m.row = row++;
        if (coid != -1) {
            bus_reply_t r;
            if (MsgSend(coid, &m, sizeof(m), &r, sizeof(r)) == -1) { ConnectDetach(coid); coid = -1; }
        }
        struct timespec ts = { 0, 100000000L };
        nanosleep(&ts, NULL);
    }
}
