/* bus_server - QNX message-passing server that owns the telemetry store. */
#include "fsw.h"
#include "orbitrace.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

typedef union {
    struct _pulse pulse;
    uint16_t      type;
    bus_msg_t     bus;
} recv_t;

int main(void)
{
    if (fsw_task_setup("bus_server", 48, SCHED_FIFO) == -1) return 1;
    fsw_ctl_t *c = fsw_map(0);
    if (!c) { perror("fsw_map"); return 1; }
    int lock = ot_lock_register(FSW_LOCK_NAME);

    name_attach_t *att = name_attach(NULL, FSW_BUS_NAME, 0);
    if (!att) { perror("name_attach"); return 1; }
    printf("bus_server: ready on '%s'\n", FSW_BUS_NAME);
    uint64_t boot_ns = ot_now_ns();

    for (;;) {
        recv_t msg;
        int rcvid = MsgReceive(att->chid, &msg, sizeof(msg), NULL);
        if (rcvid == -1) continue;
        if (rcvid == 0) {
            if (msg.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(msg.pulse.scoid);
            continue;
        }
        if (msg.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
        if (msg.type > _IO_BASE && msg.type <= _IO_MAX) { MsgError(rcvid, ENOSYS); continue; }

        /* Fault: the server stalls inside each request (a degraded state, e.g. a flash
         * driver stuck in a retry loop). The state belongs to this process instance: a
         * restart clears it, which is what makes "restart the server" a real fix. */
        if (fsw_fault_active(c, FAULT_SLOW_SERVER) && c->fault_start_ns >= boot_ns) {
            struct timespec ts = { 0, 15000000 };
            nanosleep(&ts, NULL);
        }

        bus_reply_t rep;
        memset(&rep, 0, sizeof(rep));
        ot_mutex_lock(lock, &c->store_lock);
        switch (msg.type) {
        case BUS_GET:
            memcpy(rep.v, c->telem, sizeof(rep.v));
            rep.row = c->telem_row;
            break;
        case BUS_PUT_CMD:
            memcpy(c->cmd, msg.bus.v, sizeof(c->cmd));
            c->jobs_done++;
            break;
        case BUS_PUT_TELEM:
            memcpy(c->telem, msg.bus.v, sizeof(c->telem));
            c->telem_row = msg.bus.row;
            break;
        default:
            break;
        }
        ot_mutex_unlock(lock, &c->store_lock);
        MsgReply(rcvid, EOK, &rep, sizeof(rep));
    }
}
