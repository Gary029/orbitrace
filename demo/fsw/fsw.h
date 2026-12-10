/*
 * fsw.h - shared definitions for the Orbitrace demo flight software.
 *
 * Five processes model a small satellite's flight software, pinned to CPU 1:
 *   attitude_ctl      prio 50 FIFO  10 ms period, the protected critical task
 *   bus_server        prio 48 FIFO  message-passing server owning the telemetry store
 *   telemetry_replay  prio 35 RR    feeds OPS-SAT (or synthetic) telemetry every 100 ms
 *   ai_detector       prio 30 RR    anomaly model; a preproc thread at prio 52
 *   hk_logger         prio 10 RR    housekeeping log once a second; shares the store lock
 *
 * The store lock is a process-shared mutex created with PTHREAD_PRIO_NONE: like the
 * Mars Pathfinder bus mutex, it gives no priority inheritance.
 */
#ifndef FSW_H
#define FSW_H

#include <pthread.h>
#include <stdint.h>
#include <sys/iomsg.h>

#define FSW_SHM_NAME   "/fsw_ctl"
#define FSW_MAGIC      0x46535731u /* "FSW1" */
#define FSW_BUS_NAME   "fsw_bus"
#define FSW_LOCK_NAME  "telemetry_lock"
#define FSW_CPU        1
#define FSW_NVALS      8

enum fsw_fault {
    FAULT_NONE = 0,
    FAULT_AI_SPIKE,     /* ai preproc thread (prio 52) runs 14 ms bursts */
    FAULT_INVERSION,    /* logger holds the store lock while the AI worker runs flat out */
    FAULT_SLOW_SERVER,  /* bus_server stalls 15 ms inside each request */
    FAULT_DRIFT,        /* attitude_ctl's own computation grows 100% per second */
    FAULT_COUNT
};

static const char *const fsw_fault_names[FAULT_COUNT] = {
    "none", "ai-spike", "inversion", "slow-server", "drift"
};

typedef struct {
    uint32_t          magic;
    pthread_mutex_t   store_lock;       /* PTHREAD_PRIO_NONE, process-shared */
    volatile int32_t  fault;            /* enum fsw_fault */
    volatile uint64_t fault_start_ns;
    volatile uint64_t fault_until_ns;
    volatile uint32_t fault_seq;
    volatile uint32_t logger_holding;   /* inversion fault: logger has the lock */
    /* telemetry store (guarded by store_lock) */
    double            telem[FSW_NVALS];
    double            cmd[3];
    uint32_t          telem_row;
    float             anomaly_score;
    uint32_t          jobs_done;
} fsw_ctl_t;

/* Bus protocol (message types above the QNX I/O range). */
enum { BUS_GET = _IO_MAX + 1, BUS_PUT_CMD, BUS_PUT_TELEM };
typedef struct {
    uint16_t type;
    uint16_t pad;
    uint32_t row;
    double   v[FSW_NVALS];
} bus_msg_t;
typedef struct {
    double   v[FSW_NVALS];
    uint32_t row;
} bus_reply_t;

fsw_ctl_t *fsw_map(int create);
int        fsw_fault_active(fsw_ctl_t *c, int fault);  /* 1 if this fault is on now */
int        fsw_task_setup(const char *name, int prio, int policy); /* pin + prio + ot_attach */

#endif
