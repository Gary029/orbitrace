/*
 * telecmd.c - ground commands as CCSDS telecommands with ECSS PUS-C services.
 *
 * The ground uplinks CCSDS Space Packets (type TC, APID 200) with a PUS-C TC secondary header
 * (PUS version 2, acknowledgement flags, service, subtype, source ID) and a CRC-16-CCITT
 * packet error control field. Each one is checked and answered with ST[1] request
 * verification reports, then executed:
 *
 *   TC[17,1]  are-you-alive                       -> TM[17,2]
 *   TC[19,4]  enable event-action definitions     (one per cause: 0x0100 + cause, the same
 *   TC[19,5]  disable event-action definitions     event IDs the TM[5,x] findings carry)
 *   TC[19,6]  report event-action status          -> TM[19,7]
 *   TC[19,8]  enable the event-action function    (containment on)
 *   TC[19,9]  disable the event-action function   (advise only)
 *   TC[8,1]   perform function: 1 = undo every active containment action
 *   TC[9,1]   set the time report rate: TM[9,2] CUC time every 2^n s during passes
 *
 * ST[19] is the PUS service that maps a detected on-board event to a response. Orbitrace's
 * containment (cap, boost, restart, reorder) is exactly that, so the ground controls it the
 * way a mission controls its FDIR: per event, or the whole function, by telecommand.
 *
 * Verification (ST[1]): TM[1,1]/[1,2] acceptance success/failure, TM[1,3] start, TM[1,7]/[1,8]
 * completion success/failure, each carrying the request ID (packet ID and sequence control of
 * the telecommand) and, on failure, a failure code. Reports are sent when the TC asks for
 * them in its acknowledgement flags; failures are always reported.
 */
#include "orbitraced.h"

#include <stdio.h>
#include <string.h>

#define APID_ORBITRACE 200

/* failure codes (mission-defined enumeration) */
enum { FC_CRC = 1, FC_LENGTH = 2, FC_APID = 3, FC_SERVICE = 4, FC_DATA = 5, FC_ID = 6 };

int g_ea_enabled[CAUSE_COUNT] = { [0 ... CAUSE_COUNT - 1] = 1 };
int g_time_rate_exp = -1;        /* TM[9,2] every 2^n s; -1 = off */
int g_tc_count, g_tc_rejected;

static uint16_t crc16(const uint8_t *p, int n)
{
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*p++) << 8;
        for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

/* TM[1,x]: request ID (4 octets), then the failure code (2 octets) for a failure. */
static void verify(int sub, const uint8_t *req_id, int code)
{
    uint8_t d[8];
    memcpy(d, req_id, 4);
    int n = 4;
    if (code) { d[4] = code >> 8; d[5] = code & 0xFF; n = 6; }
    downlink_queue_tm(0, 1, sub, d, n);
}

static int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* TM[19,7]: N, then N x (event definition ID, status 1 = enabled). */
static void report_ea(void)
{
    uint8_t d[1 + 3 * CAUSE_COUNT];
    int n = 0;
    d[n++] = 0;
    for (int c = 0; c < CAUSE_COUNT; c++) {
        if (c == CAUSE_UNKNOWN || c == CAUSE_PLATFORM_STALL || c == CAUSE_SELF_DRIFT || c == CAUSE_LOCK_HOLDER)
            continue;  /* no action defined */
        uint16_t id = EVT_FINDING + c;
        d[n++] = id >> 8; d[n++] = id & 0xFF; d[n++] = (uint8_t)g_ea_enabled[c];
        d[0]++;
    }
    downlink_queue_tm(0, 19, 7, d, n);
}

/* Handle one uplinked telecommand, hex-encoded. */
void telecmd_handle(const char *hex)
{
    uint8_t p[256];
    int n = 0;
    while (hex[0] && hex[1] && n < (int)sizeof(p)) {
        int a = hexval(hex[0]), b = hexval(hex[1]);
        if (a < 0 || b < 0) break;
        p[n++] = (uint8_t)(a << 4 | b);
        hex += 2;
    }
    g_tc_count++;
    uint8_t req[4] = { 0, 0, 0, 0 };
    if (n >= 4) memcpy(req, p, 4);
    int code = 0;
    if (n < 6 + 5 + 2) code = FC_LENGTH;
    else if (((p[4] << 8 | p[5]) + 7) != n) code = FC_LENGTH;
    else if (crc16(p, n - 2) != (uint16_t)(p[n - 2] << 8 | p[n - 1])) code = FC_CRC;
    else if (((p[0] >> 4) & 1) != 1 || !((p[0] >> 3) & 1) || ((p[0] & 7) << 8 | p[1]) != APID_ORBITRACE) code = FC_APID;
    if (code) {
        g_tc_rejected++;
        verify(2, req, code);                           /* acceptance failure, always reported */
        printf("orbitraced: telecommand rejected (failure code %d)\n", code);
        fflush(stdout);
        return;
    }
    int ack = p[6] & 0x0F, svc = p[7], sub = p[8];
    const uint8_t *d = p + 11;
    int dn = n - 11 - 2;
    if (ack & 8) verify(1, req, 0);                     /* accepted */

    int fail = 0;
    char what[96] = "";
    if (svc == 17 && sub == 1) {
        downlink_queue_tm(0, 17, 2, NULL, 0);
        snprintf(what, sizeof(what), "are-you-alive");
    } else if (svc == 19 && (sub == 4 || sub == 5)) {
        if (dn < 1 || dn != 1 + 2 * d[0]) fail = FC_DATA;
        for (int i = 0; !fail && i < d[0]; i++) {
            int id = d[1 + 2 * i] << 8 | d[2 + 2 * i], c = id - EVT_FINDING;
            if (c <= CAUSE_UNKNOWN || c >= CAUSE_COUNT) fail = FC_ID;
        }
        for (int i = 0; !fail && i < d[0]; i++) {
            int c = (d[1 + 2 * i] << 8 | d[2 + 2 * i]) - EVT_FINDING;
            g_ea_enabled[c] = sub == 4;
        }
        snprintf(what, sizeof(what), "%s %d event-action definition(s)", sub == 4 ? "enabled" : "disabled", dn ? d[0] : 0);
    } else if (svc == 19 && sub == 6) {
        report_ea();
        snprintf(what, sizeof(what), "event-action status report");
    } else if (svc == 19 && (sub == 8 || sub == 9)) {
        g.advise_only = sub == 9;
        snprintf(what, sizeof(what), "event-action function %s", sub == 8 ? "enabled (contain)" : "disabled (advise only)");
    } else if (svc == 8 && sub == 1) {
        if (dn != 1 || d[0] != 1) fail = FC_ID;
        else snprintf(what, sizeof(what), "undo: %d action(s) restored", undo_all());
    } else if (svc == 9 && sub == 1) {
        if (dn != 1 || d[0] > 8) fail = FC_DATA;
        else { g_time_rate_exp = d[0]; snprintf(what, sizeof(what), "time report every %d s", 1 << d[0]); }
    } else {
        fail = FC_SERVICE;
    }
    if (fail) {
        g_tc_rejected++;
        verify(8, req, fail);                           /* completion failure, always reported */
    } else {
        if (ack & 4) verify(3, req, 0);                 /* start of execution */
        if (ack & 1) verify(7, req, 0);                 /* completed */
    }
    printf("orbitraced: TC[%d,%d] %s%s\n", svc, sub, fail ? "failed" : what, fail ? "" : "");
    fflush(stdout);
}

/* Called every 100 ms by the reporter: TM[9,2] time reports at the commanded rate, in passes. */
void telecmd_tick(uint64_t now, int in_pass)
{
    static uint64_t last;
    if (g_time_rate_exp < 0 || !in_pass) return;
    uint64_t every = (1ull << g_time_rate_exp) * 1000000000ull;
    if (last && now - last < every) return;
    last = now;
    /* the data field repeats the on-board time (CUC 4+2) sampled at generation */
    uint64_t t = now - g.start_ns;
    uint32_t s = (uint32_t)(t / 1000000000ull);
    uint16_t f = (uint16_t)(((t % 1000000000ull) * 65536ull) / 1000000000ull);
    uint8_t d[7] = { 0x2E, s >> 24, s >> 16, s >> 8, s, f >> 8, f & 0xFF };   /* P-field: CUC 4+2 */
    downlink_queue_tm(0, 9, 2, d, 7);
}
