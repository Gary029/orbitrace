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
#define DL_REC    512

typedef struct {
    int      used, sev, incident, event_id;
    int      svc, sub, has_id;        /* PUS service/subtype; event or structure ID first */
    uint64_t t_ns;
    int      len;
    char     rec[DL_REC];
} dl_item_t;

/* ---------- CCSDS Space Packet + ECSS PUS-C telemetry ----------
 * Every downlink record goes out as a CCSDS Space Packet (CCSDS 133.0-B-2): 6-byte primary
 * header, telemetry, secondary header present, APID 200 (Orbitrace), unsegmented, a
 * per-APID sequence count. The secondary header is the PUS-C TM header (ECSS-E-ST-70-41C):
 * PUS version 2, service and subtype, message type counter, destination ID, and CUC time
 * (4 octets of seconds, 2 of fraction; epoch = orbitraced start, a simplification: a
 * mission would use its own epoch). The packet ends with the CRC-16-CCITT packet error
 * control PUS requires.
 *   findings      TM[5,2] low severity (deadline at risk) / TM[5,3] medium (deadline missed)
 *   escalations   TM[5,4] high severity
 *   pass summary  TM[3,25] housekeeping parameter report, structure ID 1
 * Event and housekeeping data are carried as compact JSON text after the event ID or
 * structure ID, not the binary parameter encoding a mission's database would define. */
#define APID_ORBITRACE 200
#define PKT_MAX        (DL_REC + 32)

static uint16_t crc16_ccitt(const uint8_t *p, int n)
{
    uint16_t c = 0xFFFF;                               /* ECSS-E-ST-70-41C annex B, CRC-16 CCITT */
    while (n--) {
        c ^= (uint16_t)(*p++) << 8;
        for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

static int build_packet(const dl_item_t *it, uint16_t seq, uint16_t msg_count, uint64_t now, uint8_t *out)
{
    int svc = it->svc, sub = it->sub;
    uint8_t *p = out + 6;                              /* after the primary header */
    *p++ = 0x20;                                       /* PUS version 2, time reference status 0 */
    *p++ = (uint8_t)svc; *p++ = (uint8_t)sub;
    *p++ = msg_count >> 8; *p++ = msg_count & 0xFF;    /* message type counter */
    *p++ = 0x00; *p++ = 0x01;                          /* destination ID: ground, 1 */
    uint64_t t = now - g.start_ns;
    uint32_t secs = (uint32_t)(t / 1000000000ull);
    uint16_t frac = (uint16_t)(((t % 1000000000ull) * 65536ull) / 1000000000ull);
    *p++ = secs >> 24; *p++ = secs >> 16; *p++ = secs >> 8; *p++ = secs;
    *p++ = frac >> 8; *p++ = frac & 0xFF;
    if (it->has_id) {
        uint16_t id = it->sev < 0 ? 1 : (uint16_t)it->event_id;   /* structure ID or event ID */
        *p++ = id >> 8; *p++ = id & 0xFF;
    }
    memcpy(p, it->rec, it->len); p += it->len;
    int total = (int)(p - out) + 2;                    /* + packet error control */
    uint16_t dlen = (uint16_t)(total - 6 - 1);         /* data field length minus one */
    uint16_t w1 = (0 << 13) | (0 << 12) | (1 << 11) | APID_ORBITRACE;   /* version 0, TM, sec hdr, APID */
    uint16_t w2 = (3 << 14) | (seq & 0x3FFF);          /* unsegmented, sequence count */
    out[0] = w1 >> 8; out[1] = w1 & 0xFF; out[2] = w2 >> 8; out[3] = w2 & 0xFF;
    out[4] = dlen >> 8; out[5] = dlen & 0xFF;
    uint16_t crc = crc16_ccitt(out, total - 2);
    *p++ = crc >> 8; *p++ = crc & 0xFF;
    return total;
}
static uint16_t pkt_seq;
static uint16_t msg_count[32][32];                      /* PUS message type counters by service/subtype */

static dl_item_t q[DL_QUEUE];
static pthread_mutex_t dl_lock = PTHREAD_MUTEX_INITIALIZER;
static int dropped, sent, passes;
static long sent_bytes;
static double budget;          /* bytes left in this 100 ms slice */
static int was_in_pass;

/* ---------- pass summary ----------
 * What an operator needs first in a short contact: everything since the previous pass in
 * one record, sent ahead of the individual findings (severity -1). Built on board from the
 * same counters the findings come from; nothing is inferred. */
static struct {
    int      findings, escalations, by_cause[CAUSE_COUNT];
    double   worst_late;
    int      worst_inc;
    char     worst_task[OT_NAME_LEN], worst_culprit[OT_NAME_LEN], worst_cause[24];
    uint64_t since_ns;
} since;
static uint64_t miss0[OT_MAX_TASKS];

void downlink_note_finding(const verdict_t *v)
{
    pthread_mutex_lock(&dl_lock);
    since.findings++;
    if (v->cause >= 0 && v->cause < CAUSE_COUNT) since.by_cause[v->cause]++;
    if (v->late_ms > since.worst_late) {
        since.worst_late = v->late_ms; since.worst_inc = v->incident;
        snprintf(since.worst_task, sizeof(since.worst_task), "%s", v->late_task);
        snprintf(since.worst_culprit, sizeof(since.worst_culprit), "%s", v->culprit);
        snprintf(since.worst_cause, sizeof(since.worst_cause), "%s", cause_names[v->cause]);
    }
    pthread_mutex_unlock(&dl_lock);
}

void downlink_note_escalation(void)
{
    pthread_mutex_lock(&dl_lock);
    since.escalations++;
    pthread_mutex_unlock(&dl_lock);
}

/* Called at the start of a pass, with dl_lock held; the task counters are read under g.lock
 * by the caller beforehand (lock order: g.lock, then dl_lock). */
static void queue_summary(uint64_t now, const char *tasks_json, const char *mode, double wdt_worst_ms)
{
    char causes[256] = "";
    int o = 0;
    for (int c = 0; c < CAUSE_COUNT; c++)
        if (since.by_cause[c])
            o += snprintf(causes + o, sizeof(causes) - o, "%s\"%s\":%d", o ? "," : "", cause_names[c], since.by_cause[c]);
    dl_item_t *it = NULL;
    for (int i = 0; i < DL_QUEUE && !it; i++) if (!q[i].used) it = &q[i];
    if (!it) {                                       /* make room: the summary matters most */
        int worst = 0;
        for (int i = 1; i < DL_QUEUE; i++) if (q[i].sev > q[worst].sev) worst = i;
        it = &q[worst]; dropped++;
    }
    it->used = 1; it->sev = -1; it->incident = 0; it->event_id = 1; it->t_ns = now;
    it->svc = 3; it->sub = 25; it->has_id = 1;
    it->len = snprintf(it->rec, sizeof(it->rec),
        "{\"kind\":\"summary\",\"since_s\":%.0f,\"findings\":%d,\"causes\":{%s},\"escalations\":%d,"
        "\"worst\":{\"i\":%d,\"task\":\"%s\",\"culprit\":\"%s\",\"cause\":\"%s\",\"late\":%.1f},"
        "\"misses\":{%s},\"wdt_ms\":%.0f,\"mode\":\"%s\"}",
        since.since_ns ? (now - since.since_ns) / 1e9 : (now - g.start_ns) / 1e9,
        since.findings, causes, since.escalations, since.worst_inc, since.worst_task, since.worst_culprit,
        since.worst_cause, since.worst_late, tasks_json, wdt_worst_ms, mode);
    if (it->len >= DL_REC) it->len = DL_REC - 1;
    memset(&since, 0, sizeof(since));
    since.since_ns = now;
}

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
    /* With an orbit published by the flight software, passes are centred on its epoch, one
     * per orbit; otherwise a fixed schedule from orbitraced's own start. */
    uint64_t per = __atomic_load_n(&g.shm->mode.orbit_period_ns, __ATOMIC_ACQUIRE);
    if (per) {
        double T = per / 1e9, half = g.dl_pass_s / 2.0;
        double ph = ((double)now - (double)g.shm->mode.orbit_epoch_ns) / 1e9 + half;   /* 0 = pass start */
        ph -= T * (double)(long long)(ph / T);
        if (ph < 0) ph += T;
        if (ph < g.dl_pass_s) { *pass_left = g.dl_pass_s - ph; *next_in = 0; return 1; }
        *pass_left = 0; *next_in = T - ph;
        return 0;
    }
    double t = (now - g.start_ns) / 1e9 - DL_FIRST;
    if (t < 0) { *next_in = -t; *pass_left = 0; return 0; }
    double ph = t - (double)g.dl_period_s * (long)(t / g.dl_period_s);
    if (ph < g.dl_pass_s) { *pass_left = g.dl_pass_s - ph; *next_in = 0; return 1; }
    *pass_left = 0;
    *next_in = g.dl_period_s - ph;
    return 0;
}

void downlink_queue(int sev, int incident, int event_id, const char *json_body)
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
    it->used = 1; it->sev = sev; it->incident = incident; it->event_id = event_id; it->t_ns = ot_now_ns();
    it->svc = 5; it->sub = sev <= 0 ? 4 : sev == 1 ? 3 : 2; it->has_id = 1;
    it->len = snprintf(it->rec, sizeof(it->rec), "%s", json_body);
    if (it->len >= (int)sizeof(it->rec)) it->len = sizeof(it->rec) - 1;
    pthread_mutex_unlock(&dl_lock);
}

/* Any other PUS telemetry (ST[1] verification, ST[17], ST[19], ST[9]): binary application
 * data as the standard defines it, no event ID. Severity 0: sent first in the next pass. */
void downlink_queue_tm(int sev, int svc, int sub, const uint8_t *data, int len)
{
    if (len < 0 || len > DL_REC) return;
    pthread_mutex_lock(&dl_lock);
    int slot = -1;
    for (int i = 0; i < DL_QUEUE; i++) if (!q[i].used) { slot = i; break; }
    if (slot < 0) {
        int worst = 0;
        for (int i = 1; i < DL_QUEUE; i++) if (q[i].sev > q[worst].sev) worst = i;
        if (q[worst].sev <= sev) { dropped++; pthread_mutex_unlock(&dl_lock); return; }
        slot = worst; dropped++;
    }
    dl_item_t *it = &q[slot];
    it->used = 1; it->sev = sev; it->incident = 0; it->event_id = 0; it->t_ns = ot_now_ns();
    it->svc = svc; it->sub = sub; it->has_id = 0;
    if (len) memcpy(it->rec, data, len);
    it->len = len;
    pthread_mutex_unlock(&dl_lock);
}

/* Called by the reporter every 100 ms. Sends what fits; returns the state for the tick. */
void downlink_step(uint64_t now, dl_state_t *st, void (*send)(const char *))
{
    double left, next;
    int on = in_pass(now, &left, &next);
    /* A pass begins: gather what the summary needs before taking dl_lock (lock order). */
    char tasks_json[512] = "", mode[OT_MODE_NAME] = "";
    double wdt_ms = 0;
    int starting = on && !was_in_pass;                /* only this thread writes was_in_pass */
    if (starting) {
        int o = 0;
        pthread_mutex_lock(&g.lock);
        for (int i = 0; i < OT_MAX_TASKS; i++) {
            task_state_t *t = &g.tasks[i];
            if (!t->active || !t->critical) continue;
            o += snprintf(tasks_json + o, sizeof(tasks_json) - o, "%s\"%s\":%llu", o ? "," : "",
                          t->name, (unsigned long long)(t->misses - miss0[i]));
            miss0[i] = t->misses;
        }
        wdt_ms = g.wdt_worst_pass_ns / 1e6;
        g.wdt_worst_pass_ns = 0;
        pthread_mutex_unlock(&g.lock);
        uint32_t m = g.shm->mode.mode;
        if (m < OT_MAX_MODES) snprintf(mode, sizeof(mode), "%s", g.shm->mode.names[m]);
    }
    pthread_mutex_lock(&dl_lock);
    if (starting) { passes++; budget = 0; queue_summary(now, tasks_json, mode, wdt_ms); }
    was_in_pass = on;
    if (on) {
        budget += g.dl_rate / 10.0;
        for (;;) {
            int best = -1;
            for (int i = 0; i < DL_QUEUE; i++)
                if (q[i].used && (best < 0 || q[i].sev < q[best].sev ||
                                  (q[i].sev == q[best].sev && q[i].t_ns < q[best].t_ns)))
                    best = i;
            if (best < 0 || q[best].len + 24 > budget) break;
            uint8_t pkt[PKT_MAX];
            int svc = q[best].svc & 31, sub = q[best].sub & 31;
            int plen = build_packet(&q[best], pkt_seq++, msg_count[svc][sub]++, now, pkt);
            /* the packet travels hex-encoded inside the ground link's JSON line */
            char out[2 * PKT_MAX + 200];
            int o = snprintf(out, sizeof(out),
                             "{\"type\":\"downlink\",\"pass\":%d,\"waited_s\":%.4f,\"bytes\":%d,\"pkt\":\"",
                             passes, (now - q[best].t_ns) / 1e9, plen);
            for (int i = 0; i < plen && o < (int)sizeof(out) - 4; i++) o += snprintf(out + o, sizeof(out) - o, "%02x", pkt[i]);
            snprintf(out + o, sizeof(out) - o, "\"}");
            send(out);
            budget -= plen;
            sent++;
            sent_bytes += plen;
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
