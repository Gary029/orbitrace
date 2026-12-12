/*
 * orbitrace_cfs.c - Orbitrace hooks for NASA cFS. See orbitrace_cfs.h.
 *
 * 1. cFE performance markers. cFE apps bracket each unit of work with
 *    CFE_ES_PerfLogEntry(id) / CFE_ES_PerfLogExit(id). For the perf IDs listed in
 *    ot_cfs_tasks[] below, Entry becomes ot_job_begin() and Exit becomes ot_job_end() on an
 *    Orbitrace task named after the app. The app's own thread registers the task the first
 *    time it hits its marker, so Orbitrace sees the right pid/tid. The first Entry..Exit pair
 *    (app init, before the run loop) is skipped so it is not reported as an overrun.
 *    This runs whether or not the cFE perf log itself is enabled.
 *
 * 2. OSAL mutexes. OS_MutSemTake/Give in the posix OSAL call OT_CFS_MutexLock/Unlock, which
 *    report waits, holders and releases for the mutexes named in ot_cfs_default_locks[]
 *    (or $ORBITRACE_CFS_LOCKS, a comma-separated list read when cFS creates its mutexes).
 *    Orbitrace has OT_MAX_LOCKS (8) slots shared by every process, so only a few are tracked.
 *    OSAL mutexes are recursive: only the outermost take/give is reported.
 *
 * Nothing here ever waits for orbitraced: if /orbitrace does not exist the first time a hook
 * runs, the hooks stay disabled for the life of the process.
 */
#include "orbitrace_cfs.h"
#include "orbitrace.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* ---------- configuration ---------- */

typedef struct {
    uint32_t    perf_id;     /* cFE perf marker (see each app's *_perfids.h) */
    const char *name;        /* Orbitrace task name */
    uint64_t    period_ns;   /* nominal release period (or expected inter-arrival) */
    uint64_t    deadline_ns; /* relative deadline from release */
    int         critical;    /* never contained by orbitraced */
    int         periodic;    /* 1: releases phase-locked to period; 0: release = Entry time */
} ot_cfs_task_cfg_t;

#define MS(x) ((uint64_t)(x) * 1000000ull)

/* Perf IDs from the cFS bundle defaults (apps/<app>/config/default_<app>_perfids.h);
 * periods from sample_defs/tables/sch_lab_table.c (TickRate 10 => 100 ms). */
static const ot_cfs_task_cfg_t ot_cfs_tasks[] = {
    /* SCH_LAB_MAIN_TASK_PERF_ID: one job per 100 ms timer tick */
    {36, "SCH_LAB", MS(100), MS(100), 1, 1},
    /* SAMPLE_APP_PERF_ID: woken by SAMPLE_APP_SEND_HK every 5.4 s, plus ground commands */
    {91, "SAMPLE_APP", MS(5400), MS(100), 0, 0},
};
#define OT_CFS_NTASKS ((int)(sizeof(ot_cfs_tasks) / sizeof(ot_cfs_tasks[0])))

static const char *const ot_cfs_default_locks[] = {
    "ES_DATA_MUTEX",    /* cFE ES shared data */
    "CFE_SB_DataMutex", /* software bus routing tables, taken on every send/receive */
    "CFE_EVS_DataMutex",
    "TBL_REG_MUT",      /* table registry */
};
#define OT_CFS_NDEFLOCKS ((int)(sizeof(ot_cfs_default_locks) / sizeof(ot_cfs_default_locks[0])))

/* ---------- attach (never blocks) ---------- */

static pthread_once_t ot_cfs_once = PTHREAD_ONCE_INIT;
static int            ot_cfs_enabled;

static void ot_cfs_attach_once(void)
{
    /* ot_attach() waits up to 5 s for the region; probe first so cFS never stalls here. */
    int fd = shm_open(OT_SHM_NAME, O_RDONLY, 0);
    if (fd == -1) return;
    close(fd);
    ot_cfs_enabled = (ot_attach() == 0);
}

static int ot_cfs_ready(void)
{
    pthread_once(&ot_cfs_once, ot_cfs_attach_once);
    return ot_cfs_enabled;
}

/* ---------- perf marker hook ---------- */

enum { ST_UNSEEN = 0, ST_INIT, ST_IDLE, ST_JOB, ST_OFF };

typedef struct {
    int      state;
    int      handle;
    uint64_t next_release_ns; /* periodic tasks: next ideal release, 0 = not anchored */
} ot_cfs_task_state_t;

/* Each entry is only touched by the thread of the app that owns the perf ID. */
static ot_cfs_task_state_t ot_cfs_state[sizeof(ot_cfs_tasks) / sizeof(ot_cfs_tasks[0])];

static uint64_t ot_cfs_release(const ot_cfs_task_cfg_t *c, ot_cfs_task_state_t *s, uint64_t now)
{
    if (!c->periodic || s->next_release_ns == 0 || now < s->next_release_ns) {
        /* Sporadic task, first job, or the tick came earlier than predicted: re-anchor. */
        s->next_release_ns = now + c->period_ns;
        return now;
    }
    /* sch_lab counts timer ticks in a counting semaphore and serves them one job each,
     * so the job now starting serves the oldest unserved ideal release. */
    uint64_t rel = s->next_release_ns;
    if (now - rel > 4 * c->period_ns) /* ticks were lost, not queued: resync */
        rel = now - (now - rel) % c->period_ns;
    s->next_release_ns = rel + c->period_ns;
    return rel;
}

void OT_CFS_PerfHook(uint32_t marker, uint32_t exit_flag)
{
    int i;
    for (i = 0; i < OT_CFS_NTASKS; i++)
        if (ot_cfs_tasks[i].perf_id == marker) break;
    if (i == OT_CFS_NTASKS) return;

    const ot_cfs_task_cfg_t *c = &ot_cfs_tasks[i];
    ot_cfs_task_state_t     *s = &ot_cfs_state[i];

    switch (s->state) {
    case ST_OFF:
        return;
    case ST_UNSEEN: /* first marker of the app: register from the app's own thread */
        if (!ot_cfs_ready()) { s->state = ST_OFF; return; }
        s->handle = ot_task_register(c->name, c->period_ns, c->deadline_ns, c->critical);
        if (s->handle < 0) { s->state = ST_OFF; return; }
        /* Apps start with Entry before init; skip that init "job". */
        s->state = exit_flag ? ST_IDLE : ST_INIT;
        return;
    case ST_INIT:
        if (exit_flag) s->state = ST_IDLE;
        return;
    case ST_IDLE:
        if (!exit_flag) {
            ot_job_begin(s->handle, ot_cfs_release(c, s, ot_now_ns()));
            s->state = ST_JOB;
        }
        return;
    case ST_JOB:
        if (exit_flag) {
            ot_job_end(s->handle);
            s->state = ST_IDLE;
        }
        return;
    }
}

/* ---------- OSAL mutex hooks ---------- */

#define OT_CFS_MAX_MUTEX 256

typedef struct {
    int      lock1;   /* Orbitrace lock id + 1; 0 = not tracked (the zeroed default) */
    uint32_t depth;   /* recursion depth, only touched by the holder */
} ot_cfs_mutex_t;

static ot_cfs_mutex_t ot_cfs_mutex[OT_CFS_MAX_MUTEX];

static int ot_cfs_lock_wanted(const char *name)
{
    const char *env = getenv("ORBITRACE_CFS_LOCKS");
    size_t      n   = strlen(name);
    if (env) {
        const char *p = env;
        while (*p) {
            const char *e = strchr(p, ',');
            size_t      l = e ? (size_t)(e - p) : strlen(p);
            if (l == n && strncmp(p, name, n) == 0) return 1;
            if (!e) break;
            p = e + 1;
        }
        return 0;
    }
    for (int i = 0; i < OT_CFS_NDEFLOCKS; i++)
        if (strcmp(ot_cfs_default_locks[i], name) == 0) return 1;
    return 0;
}

void OT_CFS_MutexCreated(uint32_t slot, const char *name)
{
    if (slot >= OT_CFS_MAX_MUTEX) return;
    ot_cfs_mutex[slot].lock1 = 0;
    ot_cfs_mutex[slot].depth = 0;
    if (name == NULL || !ot_cfs_lock_wanted(name) || !ot_cfs_ready()) return;
    ot_cfs_mutex[slot].lock1 = ot_lock_register(name) + 1; /* -1 (no slot) => 0 */
}

void OT_CFS_MutexDeleted(uint32_t slot)
{
    if (slot < OT_CFS_MAX_MUTEX) ot_cfs_mutex[slot].lock1 = 0;
}

int OT_CFS_MutexLock(uint32_t slot, pthread_mutex_t *m)
{
    if (slot >= OT_CFS_MAX_MUTEX || ot_cfs_mutex[slot].lock1 == 0)
        return pthread_mutex_lock(m);

    ot_cfs_mutex_t *x  = &ot_cfs_mutex[slot];
    int             id = x->lock1 - 1;
    int             rc = pthread_mutex_trylock(m);
    if (rc == 0) {
        /* Free, or already ours (recursive): only the outermost take is a new hold. */
        if (x->depth++ == 0) ot_lock_acquired(id);
        return 0;
    }
    if (rc != EBUSY) return rc;

    ot_lock_wait(id); /* someone else holds it: we are about to block */
    rc = pthread_mutex_lock(m);
    if (rc == 0) {
        x->depth = 1;
        ot_lock_acquired(id); /* also clears our waiter entry */
    }
    return rc;
}

int OT_CFS_MutexUnlock(uint32_t slot, pthread_mutex_t *m)
{
    if (slot < OT_CFS_MAX_MUTEX && ot_cfs_mutex[slot].lock1 != 0) {
        ot_cfs_mutex_t *x = &ot_cfs_mutex[slot];
        if (x->depth > 0 && --x->depth == 0) ot_lock_released(x->lock1 - 1);
    }
    return pthread_mutex_unlock(m);
}
