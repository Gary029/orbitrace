/* orbitraced.h - internal interfaces of the Orbitrace daemon. */
#ifndef ORBITRACED_H
#define ORBITRACED_H

#include <pthread.h>
#include <stdint.h>
#include <sys/types.h>

#include "orbitrace.h"

#define OTD_DIR        "/data/orbitrace"
#define OTD_WIN        128      /* jobs kept per task for statistics */
#define OTD_MAXTHR     768      /* threads in one system snapshot */
#define OTD_CHAIN      6
#define OTD_TXT        160

/* ---------- per-task detection state (sampler) ---------- */
typedef struct {
    int      active;
    char     name[OT_NAME_LEN];
    int      pid, tid, critical;
    uint64_t period_ns, deadline_ns;
    uint64_t last_head;
    double   resp_ms[OTD_WIN], run_ms[OTD_WIN];
    int      n, pos;
    uint64_t jobs, misses;
    /* baseline (Welford) */
    int      base_n, baselined;
    double   b_resp_mean, b_resp_m2, b_run_mean, b_run_m2;
    double   cusum;
    int      at_risk;
    char     risk_reason[48];
    uint64_t last_blame_ns;
    /* new jobs since the last report (for the ground lanes) */
    double   fresh_ms[64];
    double   fresh_rel_ms[64], fresh_fin_ms[64];  /* since daemon start */
    int      nfresh;
} task_state_t;

/* ---------- per-thread execution slots (schedule figure) ---------- */
#define OTD_WATCH  12
#define OTD_SLOTS  160
typedef struct {
    int      active;
    char     name[OT_NAME_LEN];
    int      pid, tid;
    clockid_t cid;
    uint64_t last_cpu, last_t;
    float    t_ms[OTD_SLOTS];     /* end of each slot, ms since daemon start */
    float    share[OTD_SLOTS];    /* CPU share of the slot, 0..1 */
    int      n;                   /* slots since the last report */
} watch_t;

/* ---------- one thread in a system snapshot ---------- */
typedef struct {
    int      pid, tid;
    int      prio, real_prio, policy, state, last_cpu;
    uint64_t cpu_ns;
    char     name[OT_NAME_LEN];
} thr_t;

typedef struct {
    int   n;
    thr_t t[OTD_MAXTHR];
} snap_t;

/* ---------- verdicts ---------- */
enum cause {
    CAUSE_UNKNOWN = 0, CAUSE_CPU_HOG, CAUSE_PRIORITY_INVERSION, CAUSE_SLOW_SERVER,
    CAUSE_LOCK_HOLDER, CAUSE_SELF_DRIFT, CAUSE_COUNT
};
extern const char *const cause_names[CAUSE_COUNT];

typedef struct {
    int      incident;
    int      task;                  /* index into g.tasks */
    char     late_task[OT_NAME_LEN];
    uint64_t detect_ns, verdict_ns; /* CLOCK_MONOTONIC */
    double   late_ms, deadline_ms;
    char     reason[48];
    int      cause;
    char     culprit[OT_NAME_LEN];
    int      culprit_pid, culprit_tid, culprit_prio;
    char     second[OT_NAME_LEN];   /* inversion: the pre-empting thread */
    int      second_pid, second_tid, second_prio;
    double   culprit_cpu_pct;       /* share of the late window */
    char     lock[OT_NAME_LEN];
    int      samples, agree;
    int      nchain;
    char     chain[OTD_CHAIN][OTD_TXT];
    char     action[OTD_TXT];
    char     blackbox[64];
} verdict_t;

/* ---------- global state ---------- */
typedef struct {
    ot_shm_t       *shm;
    pthread_mutex_t lock;            /* guards tasks[], counters */
    task_state_t    tasks[OT_MAX_TASKS];
    watch_t         watch[OTD_WATCH];
    int             my_pid;
    int             advise_only;
    int             verbose;
    int             incidents;
    uint64_t        start_ns;
    /* blame request (sampler -> blamer) */
    pthread_cond_t  blame_cv;
    int             blame_task;      /* -1 when idle */
    uint64_t        blame_detect_ns;
    char            blame_reason[48];
    int             blame_busy;
    /* ground link */
    char            ground_ip[64];
    int             ground_port;
} g_t;
extern g_t g;

/* sampler.c */
void *sampler_main(void *arg);
void  task_stats(task_state_t *t, double *p50, double *p95, double *max, double *last);
double task_run_recent(task_state_t *t, int k);

/* procinfo.c */
int   snap_take(snap_t *s);
int   thr_status(int pid, int tid, thr_t *out, void *raw_status);
int   proc_name(int pid, char *buf, int len);
void  thr_label(int pid, int tid, char *buf, int len);
uint64_t thr_cpu_ns(int pid, int tid);

/* blame.c */
void *blamer_main(void *arg);

/* actuate.c */
void  actuate(verdict_t *v);
void *undo_main(void *arg);
int   undo_all(void);

/* report.c */
void  report_init(void);
void  report_verdict(verdict_t *v);
void *reporter_main(void *arg);
void *blackbox_main(void *arg);
void  blackbox_request(int incident, char *name_out, int len);
void *command_main(void *arg);
void  verdict_json(verdict_t *v, char *buf, int len);

#endif
