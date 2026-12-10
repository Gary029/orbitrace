/*
 * downlink.c - store and forward over a pass-limited space link.
 *
 * On orbit the ground sees a low-Earth-orbit satellite only during passes (a few per day,
 * ~10 minutes each) over a slow link. Everything orbitraced finds between passes waits
 * on board. Records are queued by severity and sent during a pass within a byte budget:
 *   0 escalation (safe mode requested)  1 missed deadline  2 deadline at risk only
 * Oldest first within a severity. A full queue drops the least severe, newest record
 * first, and counts what it dropped (the count itself is downlinked).
 *
 * The demo compresses the orbit: a pass every DL_PERIOD seconds lasting DL_PASS seconds
 * at DL_RATE bytes/s (a 9.6 kbit/s UHF link). The 10 Hz lab stream to the ground station
 * still carries everything; downlink records are what an operator would really get.
 */
#include "orbitraced.h"

#include <stdio.h>
#include <string.h>

#define DL_QUEUE  64
#define DL_REC    360

typedef struct {
    int      used, sev, incident;
    uint64_t t_ns;
    int      len;
    char     rec[DL_REC];
} dl_item_t;

static dl_item_t q[DL_QUEUE];
static pthread_mutex_t dl_lock = PTHREAD_MUTEX_INITIALIZER;
static int dropped, sent, passes;
static long sent_bytes;
static double budget;          /* bytes left in this 100 ms slice */
static int was_in_pass;

void downlink_config(int period_s, int pass_s, int rate)
{
    g.dl_period_s = period_s > 0 ? period_s : 90;
    g.dl_pass_s = pass_s > 0 && pass_s < g.dl_period_s ? pass_s : 25;
    g.dl_rate = rate > 0 ? rate : 1200;
}

/* Pass windows are counted from DL_FIRST seconds after start. */
#define DL_FIRST 45.0
static int in_pass(uint64_t now, double *pass_left, double *next_in)
{
    double t = (now - g.start_ns) / 1e9 - DL_FIRST;
    if (t < 0) { *next_in = -t; *pass_left = 0; return 0; }
    double ph = t - (double)g.dl_period_s * (long)(t / g.dl_period_s);
    if (ph < g.dl_pass_s) { *pass_left = g.dl_pass_s - ph; *next_in = 0; return 1; }
    *pass_left = 0;
    *next_in = g.dl_period_s - ph;
    return 0;
}

void downlink_queue(int sev, int incident, const char *json_body)
{
    pthread_mutex_lock(&dl_lock);
    int slot = -1;
    for (int i = 0; i < DL_QUEUE; i++) if (!q[i].used) { slot = i; break; }
    if (slot < 0) {
        /* full: evict the least severe, newest record, if it is less severe than this one */
        int worst = -1;
        for (int i = 0; i < DL_QUEUE; i++)
            if (worst < 0 || q[i].sev > q[worst].sev || (q[i].sev == q[worst].sev && q[i].t_ns > q[worst].t_ns))
                worst = i;
        if (q[worst].sev <= sev) { dropped++; pthread_mutex_unlock(&dl_lock); return; }
        slot = worst;
        dropped++;
    }
    dl_item_t *it = &q[slot];
    it->used = 1; it->sev = sev; it->incident = incident; it->t_ns = ot_now_ns();
    it->len = snprintf(it->rec, sizeof(it->rec), "%s", json_body);
    if (it->len >= (int)sizeof(it->rec)) it->len = sizeof(it->rec) - 1;
    pthread_mutex_unlock(&dl_lock);
}

/* Called by the reporter every 100 ms. Sends what fits; returns the state for the tick. */
void downlink_step(uint64_t now, dl_state_t *st, void (*send)(const char *))
{
    double left, next;
    int on = in_pass(now, &left, &next);
    pthread_mutex_lock(&dl_lock);
    if (on && !was_in_pass) { passes++; budget = 0; }
    was_in_pass = on;
    if (on) {
        budget += g.dl_rate / 10.0;
        for (;;) {
            int best = -1;
            for (int i = 0; i < DL_QUEUE; i++)
                if (q[i].used && (best < 0 || q[i].sev < q[best].sev ||
                                  (q[i].sev == q[best].sev && q[i].t_ns < q[best].t_ns)))
                    best = i;
            if (best < 0 || q[best].len > budget) break;
            char out[DL_REC + 160];
            snprintf(out, sizeof(out),
                     "{\"type\":\"downlink\",\"pass\":%d,\"sev\":%d,\"incident\":%d,\"bytes\":%d,"
                     "\"waited_s\":%.1f,\"rec\":%s}",
                     passes, q[best].sev, q[best].incident, q[best].len,
                     (now - q[best].t_ns) / 1e9, q[best].rec);
            send(out);
            budget -= q[best].len;
            sent++;
            sent_bytes += q[best].len;
            q[best].used = 0;
        }
        if (budget > g.dl_rate) budget = g.dl_rate;      /* unused capacity does not bank */
    }
    int n = 0, bytes = 0;
    for (int i = 0; i < DL_QUEUE; i++) if (q[i].used) { n++; bytes += q[i].len; }
    st->in_pass = on; st->pass_left_s = left; st->next_in_s = next;
    st->queued = n; st->queued_bytes = bytes; st->sent = sent; st->dropped = dropped;
    st->passes = passes; st->sent_bytes = sent_bytes;
    pthread_mutex_unlock(&dl_lock);
}
