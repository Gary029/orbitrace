/*
 * orbitrace.h - heartbeat and lock-registry library for QNX 8.0 periodic tasks.
 *
 * A periodic task calls ot_job_begin() at each release and ot_job_end() when the
 * job's output is written. Timing goes into the shared-memory region "/orbitrace"
 * (created by orbitraced), lock-free and never blocking the task.
 *
 * Locks: semaphores and PTHREAD_PRIO_NONE mutexes have no owner the kernel can
 * report, so wrapped locks record waiter and holder threads in the same region.
 * That is what lets orbitraced follow a wait chain to the thread holding a lock.
 */
#ifndef ORBITRACE_H
#define ORBITRACE_H

#include <pthread.h>
#include <stdint.h>

#define OT_SHM_NAME     "/orbitrace"
#define OT_MAGIC        0x4f524254u /* "ORBT" */
#define OT_VERSION      2u
#define OT_MAX_TASKS    16
#define OT_RING         256
#define OT_MAX_LOCKS    8
#define OT_MAX_WAITERS  8
#define OT_MAX_THREADS  32
#define OT_NAME_LEN     32

typedef struct {
    uint64_t release_ns; /* when the job should have started (ideal release) */
    uint64_t start_ns;   /* when ot_job_begin() ran */
    uint64_t finish_ns;  /* when ot_job_end() ran */
    uint64_t cpu_ns;     /* CPU time the task's thread used during the job */
} ot_job_t;

typedef struct {
    volatile uint32_t active;
    char              name[OT_NAME_LEN];
    volatile int32_t  pid, tid;
    uint64_t          period_ns, deadline_ns;
    uint32_t          critical;           /* never contained by orbitraced */
    volatile uint32_t in_job;             /* 1 between begin and end */
    volatile uint64_t cur_release_ns;     /* release of the job in flight */
    volatile uint64_t cur_cpu0_ns;        /* thread CPU time at job begin */
    volatile uint64_t head;               /* jobs completed; ring[head % OT_RING] is next */
    ot_job_t          ring[OT_RING];
} ot_task_t;

typedef struct {
    volatile uint32_t active;
    char              name[OT_NAME_LEN];
    volatile int32_t  holder_pid, holder_tid; /* 0 when free */
    volatile uint64_t since_ns;
    volatile int32_t  waiter_pid[OT_MAX_WAITERS];
    volatile int32_t  waiter_tid[OT_MAX_WAITERS];
} ot_lock_t;

typedef struct {
    volatile uint32_t active;
    char              name[OT_NAME_LEN];
    volatile int32_t  pid, tid;
} ot_thread_t;

/* Mission modes (safe, nominal, imaging, ...) are defined by the flight software's mode
 * manager. orbitraced keeps a separate timing baseline per mode, and may ask the mode
 * manager for its safe mode when containment fails; the mode manager decides. */
#define OT_MAX_MODES    8
#define OT_MODE_NAME    16

typedef struct {
    volatile uint32_t mode;                  /* current mode index */
    volatile uint32_t seq;                   /* bumped on every change */
    volatile uint64_t since_ns;
    volatile uint32_t safe_mode;             /* index the mission calls safe */
    volatile uint32_t request_seq;           /* orbitraced bumps this to ask for safe mode */
    char              request_why[96];
    volatile uint32_t ack_seq;               /* the mode manager echoes request_seq */
    char              names[OT_MAX_MODES][OT_MODE_NAME];
    /* Watchdog: the mission's hardware watchdog timeout, and which task kicks it. */
    volatile uint64_t wdt_timeout_ns;
    volatile int32_t  wdt_task;              /* task handle, -1 if none */
    /* Power state and orbit, published by the flight software: in eclipse a satellite runs
     * on battery and saves power (payload off, slower processor), so its timing changes for
     * a reason that is not a fault. orbitraced keeps one baseline per mode and power state,
     * and times its ground passes from the orbit (epoch = the centre of a ground pass). */
    volatile int32_t  power;                 /* 0 sunlight, 1 eclipse (power saving) */
    volatile uint64_t power_since_ns;
    volatile uint64_t orbit_epoch_ns, orbit_period_ns;
} ot_mode_t;

typedef struct {
    uint32_t    magic, version;
    ot_task_t   tasks[OT_MAX_TASKS];
    ot_lock_t   locks[OT_MAX_LOCKS];
    ot_thread_t threads[OT_MAX_THREADS];
    ot_mode_t   mode;
} ot_shm_t;

/* Map the region; create=1 creates and zeroes it (orbitraced), else waits up to wait_ms. */
ot_shm_t *ot_map(int create, int wait_ms);

/* Task side. Each returns -1 on error. */
int  ot_attach(void);                                    /* ot_map(0, 5000) */
int  ot_task_register(const char *name, uint64_t period_ns,
                      uint64_t deadline_ns, int critical); /* returns handle */
void ot_job_begin(int h, uint64_t release_ns);
void ot_job_end(int h);
void ot_thread_name(const char *name);                   /* label this thread */

int  ot_lock_register(const char *name);                 /* returns lock id */
void ot_lock_wait(int id);                               /* before blocking */
void ot_lock_acquired(int id);
void ot_lock_released(int id);
int  ot_mutex_lock(int id, pthread_mutex_t *m);          /* wait + lock + acquired */
int  ot_mutex_unlock(int id, pthread_mutex_t *m);

/* Mode manager side. */
void ot_mode_define(int mode, const char *name, int is_safe);   /* once per mode */
void ot_mode_set(int mode);
void ot_power_set(int eclipse);                           /* 0 sunlight, 1 eclipse */
void ot_orbit_define(uint64_t pass_centre_ns, uint64_t period_ns);
int  ot_mode_request(char *why, int len);   /* 1 if orbitraced asked for safe mode (and acks it) */
void ot_wdt_define(int task_handle, uint64_t timeout_ns);       /* who kicks the watchdog */

/* Helpers. */
uint64_t ot_now_ns(void);                 /* CLOCK_MONOTONIC */
uint64_t ot_thread_cpu_ns(void);          /* this thread's CPU time */
void     ot_spin_cpu_ns(uint64_t ns);     /* burn this much CPU time (not wall time) */
int      ot_pin_cpu(int cpu);             /* runmask this thread (and its children) */
int      ot_set_prio(int policy, int prio);
int      ot_my_tid(void);

#endif
