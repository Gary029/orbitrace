/*
 * fsw.h - shared definitions for the Orbitrace demo flight software.
 *
 * Eight processes model a small satellite's flight software, pinned to CPU 1, in three
 * rate groups (100 Hz, 10 Hz, 1 Hz) plus background work, as a cFS-style schedule would:
 *   nav_filter        prio 55 FIFO  10 Hz navigation filter (star tracker + gyro); its
 *                                   priority is ABOVE the 100 Hz loop, a rate-monotonic
 *                                   ordering mistake that only shows when its job grows
 *   attitude_ctl      prio 50 FIFO  100 Hz control loop, the protected critical task;
 *                                   kicks the hardware watchdog
 *   bus_server        prio 48 FIFO  message-passing server owning the telemetry store
 *   telemetry_replay  prio 35 RR    feeds OPS-SAT (or synthetic) telemetry every 100 ms
 *   ai_detector       prio 30 RR    payload anomaly model; a preproc thread at prio 52
 *   hk_logger         prio 10 RR    1 Hz housekeeping; shares the store lock
 *   mem_scrub         prio 5  RR    background EDAC memory scrub, 1 ms every 20 ms
 *   mode_mgr          prio 40 FIFO  mission modes (safe, nominal, imaging, downlink)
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
    FAULT_NAV_SEARCH,   /* star tracker lost lock: nav_filter runs a 25 ms full-sky search */
    FAULT_SEU_HANG,     /* radiation upset in nav_filter's state: it waits for a frame that never comes */
    FAULT_SEU_RUNAWAY,  /* radiation upset in a loop bound: nav_filter's job never ends */
    FAULT_COUNT
};

static const char *const fsw_fault_names[FAULT_COUNT] = {
    "none", "ai-spike", "inversion", "slow-server", "drift", "nav-search", "seu-hang", "seu-runaway"
};

/* Mission modes, defined by mode_mgr. Work per job changes with the mode. */
enum fsw_mode { MODE_SAFE = 0, MODE_NOMINAL, MODE_IMAGING, MODE_DOWNLINK, MODE_COUNT };
static const char *const fsw_mode_names[MODE_COUNT] = { "safe", "nominal", "imaging", "downlink" };

#define FSW_WDT_TIMEOUT_NS 400000000ull

/* Orbit and eclipse (compressed like the rest of the demo: one 90 s orbit per ground pass).
 * Phase is counted from the centre of the ground pass over Svalbard, the orbit's northernmost
 * point. For Landsat 8's sun-synchronous orbit in December (beta angle about 25 degrees, 705 km)
 * the shadow covers about a third of the orbit and ends shortly before the northernmost point;
 * scaled to 90 s that is from 32 s to 2 s before the pass centre (the ground station's SGP4
 * geometry for the same orbit gives 32.2 s to 1.8 s: Figure 3 draws that arc dim). An on-board orbit predictor
 * gives a real satellite the same information. In eclipse the satellite runs on battery: the
 * payload is switched off and the processor runs 25% slower (power saving). */
#define FSW_ORBIT_NS      90000000000ull
#define FSW_FIRST_PASS_NS 57500000000ull       /* first pass centre after mode_mgr starts */
#define FSW_ECL_START_S   (-32.0)
#define FSW_ECL_END_S     (-2.0)
#define FSW_ECL_SLOW_NUM  5                    /* CPU work x 5/4 in eclipse */
#define FSW_ECL_SLOW_DEN  4   /* hardware watchdog: attitude_ctl must kick every 400 ms */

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
    volatile int32_t  mode;             /* enum fsw_mode, written by mode_mgr */
    volatile uint64_t wdt_kick_ns;      /* attitude_ctl's last watchdog kick */
    volatile uint32_t wdt_resets;
    volatile int32_t  eclipse;          /* written by mode_mgr: 1 in Earth's shadow */
} fsw_ctl_t;

/* The same work takes longer on a processor slowed to save power. */
static inline uint64_t fsw_work(const fsw_ctl_t *c, uint64_t ns)
{
    return c && c->eclipse ? ns * FSW_ECL_SLOW_NUM / FSW_ECL_SLOW_DEN : ns;
}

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
