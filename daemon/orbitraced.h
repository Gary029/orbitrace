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
#define OTD_TXT        200

/* ---------- per-task detection state (sampler) ---------- */
/* A timing baseline, learned separately for each mission mode: imaging legitimately
 * costs the attitude loop more CPU than nominal, and that is not drift. */
typedef struct {
    int      n, ok;
    double   resp_mean, resp_m2, run_mean, run_m2;
} base_t;

typedef struct {
    int      active;
    char     name[OT_NAME_LEN];
    int      pid, tid, critical;
    uint64_t period_ns, deadline_ns;
    uint64_t last_head;
    double   resp_ms[OTD_WIN], run_ms[OTD_WIN];
    int      n, pos;
    uint64_t jobs, misses;
    /* baseline (Welford) of the CURRENT mode; other modes are parked in base[] */
    int      base_n, baselined;
    double   b_resp_mean, b_resp_m2, b_run_mean, b_run_m2;
    base_t   base[2 * OT_MAX_MODES];
    int      mode;                /* baseline key the fields above belong to: mode + 8 x eclipse */
    int      ever_baselined;      /* deadline checks run from the first baseline on */
    uint64_t settle_until_ns;     /* statistical tests pause briefly after a mode change */
    int      prio;                /* current real priority, refreshed by the reporter */
    /* extreme value statistics (sampler.c): maxima of blocks of EVT_BLOCK jobs, this mode */
#define EVT_BLOCK  50
#define EVT_KEEP   64
    double   evt_max[EVT_KEEP], evt_cur;
    int      evt_nb, evt_pos, evt_cnt;
    double   cusum;
    /* Drift is confirmed only when the CPU time per job stays high AND keeps rising:
     * a busy VM host makes it bump up and stop, a growing workload keeps climbing. */
    uint64_t drift_since_ns;     /* when the 10-job ratio first went above DRIFT_RATIO */
    double   drift_r0;           /* the ratio at that moment */
    int      drift_ok;           /* confirmed drift, read by blame */
    int      at_risk;
    char     risk_reason[48];
    uint64_t last_blame_ns;
    uint64_t start_head;          /* ring head when this process registered */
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
    CAUSE_LOCK_HOLDER, CAUSE_SELF_DRIFT, CAUSE_PLATFORM_STALL,
    CAUSE_HUNG,      /* stuck mid-job, using no CPU, waiting on nothing anyone will deliver */
    CAUSE_RUNAWAY,   /* stuck mid-job, using the CPU: a job that never ends */
    CAUSE_COUNT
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
    int      rm_fix;                /* culprit outranks a shorter-period task: reorder */
    int      rm_prio;               /* the priority rate-monotonic order gives the culprit */
    char     mode[OT_MODE_NAME];    /* mission mode at detection */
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
    /* platform stalls seen by the sampler (ring) */
#define OTD_STALLS 32
    uint64_t        stall_end_ns[OTD_STALLS], stall_len_ns[OTD_STALLS];
    int             nstall;
    /* watchdog: longest time without a kick since the last report */
    uint64_t        wdt_worst_ns;
    uint64_t        wdt_worst_pass_ns;   /* the same, since the last ground pass */
    int             escalations;
    /* space link: pass every dl_period_s, lasting dl_pass_s, at dl_rate bytes/s */
    int             dl_period_s, dl_pass_s, dl_rate;
} g_t;

typedef struct {
    int    in_pass, queued, queued_bytes, sent, dropped, passes;
    long   sent_bytes;
    double pass_left_s, next_in_s;
} dl_state_t;
extern g_t g;

/* sampler.c */
void *sampler_main(void *arg);
void  task_stats(task_state_t *t, double *p50, double *p95, double *max, double *last);
double task_run_recent(task_state_t *t, int k);
/* Probabilistic worst-case response (measurement-based, Gumbel fit of block maxima): the
 * response time exceeded with probability p per job, and the per-job deadline-miss
 * probability. Returns 0 when there are too few blocks yet. */
int    task_pwcet(task_state_t *t, double p, double *pwcet_ms, double *p_miss);

/* procinfo.c */
int   snap_take(snap_t *s);
int   thr_status(int pid, int tid, thr_t *out, void *raw_status);
int   proc_name(int pid, char *buf, int len);
void  thr_label(int pid, int tid, char *buf, int len);
uint64_t thr_cpu_ns(int pid, int tid);

/* downlink.c */
void  downlink_config(int period_s, int pass_s, int rate);
/* event IDs in PUS service 5 reports: 0x0100 + cause for findings, 0x0200 for escalations */
#define EVT_FINDING    0x0100
#define EVT_ESCALATION 0x0200
void  downlink_queue(int sev, int incident, int event_id, const char *json_body);
void  downlink_step(uint64_t now, dl_state_t *st, void (*send)(const char *));
void  downlink_note_finding(const verdict_t *v);   /* counted for the next pass summary */
void  downlink_note_escalation(void);
void  downlink_queue_tm(int sev, int svc, int sub, const uint8_t *data, int len);

/* telecmd.c: CCSDS/PUS telecommands from the ground (ST[1], ST[8], ST[9], ST[17], ST[19]) */
extern int g_ea_enabled[CAUSE_COUNT];   /* ST[19] event-action definition per cause */
extern int g_time_rate_exp, g_tc_count, g_tc_rejected;
void  telecmd_handle(const char *hex);
void  telecmd_tick(uint64_t now, int in_pass);

/* blame.c */
void *blamer_main(void *arg);

/* actuate.c */
void  actuate(verdict_t *v);
uint64_t actuate_last_restart_ns(void);
void  escalate(int incident, const char *why);   /* ask the mode manager for safe mode */
void *undo_main(void *arg);
int   undo_all(void);

/* report.c */
void  report_init(void);
void  report_verdict(verdict_t *v);
void  report_escalation(int incident, const char *why, int requested);
void *reporter_main(void *arg);
void *blackbox_main(void *arg);
void  blackbox_request(int incident, char *name_out, int len);
void *command_main(void *arg);
void  verdict_json(verdict_t *v, char *buf, int len);

#endif
