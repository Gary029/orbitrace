/*
 * sampler.c - F2 Detect. Every 2 ms: read new jobs from each task's ring, update
 * statistics, and raise "deadline at risk" before a deadline is missed:
 *   - in-flight: the current job has run past 70% of its deadline
 *   - slack:     the last job's response time passed 70% of the deadline
 *   - shift:     one-sided CUSUM on response time against the learned baseline
 *   - drift:     the task's own CPU time per job grew 30% over its baseline
 */
#include "orbitraced.h"

#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>

#define SAMPLE_NS        2000000L
#define RISK_SHARE       0.70
/* Self drift: the 10-job CPU-time ratio to baseline must stay above 1.3 for 400 ms and rise
 * by another 0.25 in that time. The demo's drift fault climbs ~1.0 per second; host noise
 * on the QEMU guest lifts it to 1.3-1.6 and then stops (campaigns 20261214-16). */
#define DRIFT_RATIO      1.3
#define DRIFT_RESET      1.15
#define DRIFT_RISE       0.25
#define DRIFT_HOLD_NS    400000000ull
#define BASELINE_JOBS    800
#define BLAME_COOLDOWN   300000000ull   /* an investigation takes ~60 ms */
#define CUSUM_SD_FLOOR   0.5            /* ms: QEMU jitter below this is noise */
#define CUSUM_K          1.0            /* allowance, in standard deviations */
#define CUSUM_H          10.0           /* alarm threshold, in standard deviations */

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

void task_stats(task_state_t *t, double *p50, double *p95, double *max, double *last)
{
    double tmp[OTD_WIN];
    int n = t->n;
    *p50 = *p95 = *max = *last = 0;
    if (!n) return;
    memcpy(tmp, t->resp_ms, sizeof(double) * n);
    qsort(tmp, n, sizeof(double), cmp_d);
    *p50 = tmp[n / 2];
    *p95 = tmp[(int)(n * 0.95) < n ? (int)(n * 0.95) : n - 1];
    *max = tmp[n - 1];
    *last = t->resp_ms[(t->pos + OTD_WIN - 1) % OTD_WIN];
}

/* Measurement-based probabilistic timing analysis, in its simplest form: the maxima of blocks
 * of EVT_BLOCK response times are fitted with a Gumbel distribution by the method of moments
 * (beta = s*sqrt(6)/pi, mu = mean - 0.5772*beta). A block's maximum exceeds x with
 * probability 1 - exp(-exp(-(x-mu)/beta)); for a single job that is about 1/EVT_BLOCK of it.
 * Not checked here: the independence and identical distribution the method assumes, which a
 * certification-grade analysis must test (see README). */
int task_pwcet(task_state_t *t, double p, double *pwcet_ms, double *p_miss)
{
    int n = t->evt_nb;
    if (n < 20) return 0;
    double m = 0, s2 = 0;
    for (int i = 0; i < n; i++) m += t->evt_max[i];
    m /= n;
    for (int i = 0; i < n; i++) s2 += (t->evt_max[i] - m) * (t->evt_max[i] - m);
    double sd = sqrt(s2 / (n - 1));
    double beta = sd * sqrt(6.0) / M_PI;
    if (beta < 1e-6) beta = 1e-6;
    double mu = m - 0.5772156649 * beta;
    double pb = 1.0 - pow(1.0 - p, EVT_BLOCK);          /* per-block exceedance */
    *pwcet_ms = mu - beta * log(-log(1.0 - pb));
    double D = t->deadline_ns / 1e6;
    *p_miss = (1.0 - exp(-exp(-(D - mu) / beta))) / EVT_BLOCK;
    return 1;
}

double task_run_recent(task_state_t *t, int k)
{
    if (t->n == 0) return 0;
    if (k > t->n) k = t->n;
    double s = 0;
    for (int i = 1; i <= k; i++) s += t->run_ms[(t->pos + OTD_WIN - i) % OTD_WIN];
    return s / k;
}

/* urgent = the deadline itself is threatened (in-flight overrun or slow response):
 * it skips the cooldown that rate-limits the softer statistical triggers. */
static void request_blame(int idx, const char *reason, uint64_t now, int urgent)
{
    task_state_t *t = &g.tasks[idx];
    t->at_risk = 1;
    snprintf(t->risk_reason, sizeof(t->risk_reason), "%s", reason);
    if (g.blame_busy || (!urgent && now - t->last_blame_ns < BLAME_COOLDOWN)) return;
    t->last_blame_ns = now;
    g.blame_task = idx;
    g.blame_detect_ns = now;
    snprintf(g.blame_reason, sizeof(g.blame_reason), "%s", reason);
    g.blame_busy = 1;
    pthread_cond_signal(&g.blame_cv);
}

/* Track the CPU-time clock of every thread registered with liborbitrace, slot by slot:
 * this is the data behind the ground station's schedule figure. */
static void watch_threads(uint64_t now)
{
    static uint64_t last_scan;
    if (now - last_scan > 500000000ull) {
        last_scan = now;
        for (int i = 0; i < OT_MAX_THREADS && i < OTD_WATCH; i++) {
            ot_thread_t *th = &g.shm->threads[i];
            watch_t *w = &g.watch[i];
            int live = th->active == 1 && strcmp(th->name, "otbench") != 0;
            if (!live) { w->active = 0; continue; }
            if (!w->active || w->pid != th->pid || w->tid != th->tid) {
                memset(w, 0, sizeof(*w));
                snprintf(w->name, sizeof(w->name), "%s", th->name);
                w->pid = th->pid; w->tid = th->tid;
                w->cid = ClockId(w->pid, w->tid);
                w->active = w->cid != -1;
            }
        }
    }
    for (int i = 0; i < OTD_WATCH; i++) {
        watch_t *w = &g.watch[i];
        if (!w->active) continue;
        struct timespec ts;
        if (clock_gettime(w->cid, &ts) == -1) { w->active = 0; continue; }
        uint64_t cpu = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        if (w->last_t && now > w->last_t && w->n < OTD_SLOTS) {
            double share = (double)(cpu - w->last_cpu) / (double)(now - w->last_t);
            w->share[w->n] = (float)(share > 1 ? 1 : share);
            w->t_ms[w->n] = (float)((now - g.start_ns) / 1e6);
            w->n++;
        }
        w->last_cpu = cpu;
        w->last_t = now;
    }
}

static void add_job(task_state_t *t, double resp, double run, uint64_t rel_ns, uint64_t fin_ns)
{
    t->resp_ms[t->pos] = resp;
    t->run_ms[t->pos] = run;
    t->pos = (t->pos + 1) % OTD_WIN;
    if (t->n < OTD_WIN) t->n++;
    t->jobs++;
    if (resp > t->deadline_ns / 1e6) t->misses++;
    if (t->nfresh < 64) {
        t->fresh_rel_ms[t->nfresh] = (double)(rel_ns - g.start_ns) / 1e6;
        t->fresh_fin_ms[t->nfresh] = (double)(fin_ns - g.start_ns) / 1e6;
        t->fresh_ms[t->nfresh++] = resp;
    }

    if (fin_ns >= t->settle_until_ns) {                  /* block maxima for the EVT fit */
        if (resp > t->evt_cur) t->evt_cur = resp;
        if (++t->evt_cnt == EVT_BLOCK) {
            t->evt_max[t->evt_pos] = t->evt_cur;
            t->evt_pos = (t->evt_pos + 1) % EVT_KEEP;
            if (t->evt_nb < EVT_KEEP) t->evt_nb++;
            t->evt_cur = 0; t->evt_cnt = 0;
        }
    }
    if (fin_ns < t->settle_until_ns) {
        /* a job straddling a mode change belongs to neither baseline */
    } else if (!t->baselined) {
        t->base_n++;
        double d = resp - t->b_resp_mean;
        t->b_resp_mean += d / t->base_n;
        t->b_resp_m2 += d * (resp - t->b_resp_mean);
        double e = run - t->b_run_mean;
        t->b_run_mean += e / t->base_n;
        t->b_run_m2 += e * (run - t->b_run_mean);
        /* ~8 s of jobs: 800 for a 100 Hz task, 80 at 10 Hz, at least 30 */
        uint64_t want = t->period_ns ? 8000000000ull / t->period_ns : BASELINE_JOBS;
        if (want > BASELINE_JOBS) want = BASELINE_JOBS;
        if (want < 30) want = 30;
        if ((uint64_t)t->base_n >= want) {
            t->baselined = 1;
            t->ever_baselined = 1;
            int mk = t->mode % OT_MAX_MODES;
            const char *mn = g.shm->mode.names[mk][0] ? g.shm->mode.names[mk] : "default";
            printf("orbitraced: baseline %s [%s%s] resp %.2f ms (sd %.2f) run %.2f ms\n", t->name, mn,
                   t->mode >= OT_MAX_MODES ? ", eclipse" : "", t->b_resp_mean, sqrt(t->b_resp_m2 / t->base_n), t->b_run_mean);
            fflush(stdout);
        }
    } else {
        double sd = sqrt(t->b_resp_m2 / t->base_n);
        if (sd < CUSUM_SD_FLOOR) sd = CUSUM_SD_FLOOR;
        t->cusum = fmax(0.0, t->cusum + (resp - t->b_resp_mean - CUSUM_K * sd));
    }
}

/* Park the current mode's baseline and load the new mode's (empty if never seen). */
static void switch_mode(task_state_t *t, int mode, uint64_t now)
{
    base_t *b = &t->base[t->mode];
    b->n = t->base_n; b->ok = t->baselined;
    b->resp_mean = t->b_resp_mean; b->resp_m2 = t->b_resp_m2;
    b->run_mean = t->b_run_mean; b->run_m2 = t->b_run_m2;
    b = &t->base[mode];
    t->base_n = b->n; t->baselined = b->ok;
    t->b_resp_mean = b->resp_mean; t->b_resp_m2 = b->resp_m2;
    t->b_run_mean = b->run_mean; t->b_run_m2 = b->run_m2;
    t->mode = mode;
    t->cusum = 0;
    t->drift_since_ns = 0; t->drift_ok = 0;
    t->n = 0; t->pos = 0;                      /* the recent-jobs window restarts in the new mode */
    t->evt_nb = t->evt_pos = t->evt_cnt = 0; t->evt_cur = 0;   /* and so does the EVT sample */
    t->settle_until_ns = now + 500000000ull;   /* jobs straddling the switch are not evidence */
}

/* Platform stalls: the sampler wakes every 2 ms on CPU 0. If it wakes much later, the
 * whole machine was held up (a hypervisor descheduling the VM, a firmware SMI): every CPU
 * lost that time, so a deadline missed then has no culprit among the flight tasks. */
#define STALL_NS 5000000ull
static void note_stall(uint64_t now)
{
    static uint64_t last;
    if (last && now - last > STALL_NS) {
        int k = g.nstall++ % OTD_STALLS;
        g.stall_end_ns[k] = now;
        g.stall_len_ns[k] = now - last - SAMPLE_NS;
    }
    last = now;
}

/* Watchdog margin. The mission names the task that kicks its hardware watchdog; that
 * task's last finished job is the last kick. Past 75% of the timeout with no kick, a reset
 * is close: skip the ladder and ask for safe mode now. Called with g.lock held. */
static void check_watchdog(uint64_t now)
{
    int h = __atomic_load_n(&g.shm->mode.wdt_task, __ATOMIC_ACQUIRE);
    uint64_t to = g.shm->mode.wdt_timeout_ns;
    if (h < 0 || h >= OT_MAX_TASKS || !to) return;
    ot_task_t *st = &g.shm->tasks[h];
    uint64_t head = __atomic_load_n(&st->head, __ATOMIC_ACQUIRE);
    if (st->active != 1 || head == 0) return;
    uint64_t kick = st->ring[(head - 1) % OT_RING].finish_ns;
    if (now <= kick) return;
    uint64_t since = now - kick;
    if (since > g.wdt_worst_ns) g.wdt_worst_ns = since;
    if (since > g.wdt_worst_pass_ns) g.wdt_worst_pass_ns = since;
    static uint64_t warned_kick;
    if (since > to * 3 / 4 && warned_kick != kick) {
        warned_kick = kick;
        char why[160];
        snprintf(why, sizeof(why), "watchdog: %s has not kicked for %.0f ms of %.0f ms, reset imminent",
                 st->name, since / 1e6, to / 1e6);
        escalate(0, why);
    }
}

static uint64_t last_alive_check[OT_MAX_TASKS];

static void sample_once(void)
{
    uint64_t now = ot_now_ns();
    note_stall(now);
    pthread_mutex_lock(&g.lock);
    watch_threads(now);
    for (int i = 0; i < OT_MAX_TASKS; i++) {
        ot_task_t *st = &g.shm->tasks[i];
        task_state_t *t = &g.tasks[i];
        if (__atomic_load_n(&st->active, __ATOMIC_ACQUIRE) != 1) continue;
        /* A task whose process has died is retired: it will never release another job, and
         * waiting for one produced findings like "SCH_LAB late 130 s" after cFS stopped.
         * Checked every 500 ms; a restarted process re-registers into the freed slot. */
        if (now - last_alive_check[i] > 500000000ull) {
            last_alive_check[i] = now;
            if (st->pid > 0 && kill(st->pid, 0) == -1 && errno == ESRCH) {
                __atomic_store_n(&st->active, 0, __ATOMIC_RELEASE);
                t->active = 0;
                printf("orbitraced: %s (pid %d) exited; no longer watched\n", st->name, st->pid);
                fflush(stdout);
                continue;
            }
        }
        if (!t->active || t->pid != st->pid) {         /* new task or restarted */
            /* Same name in the same slot: a restart (also after the slot was retired above). */
            int keep_base = t->name[0] && strcmp(t->name, st->name) == 0;
            task_state_t old = *t;
            memset(t, 0, sizeof(*t));
            if (keep_base) {                           /* a restart keeps its baselines */
                t->base_n = old.base_n; t->baselined = old.baselined;
                t->b_resp_mean = old.b_resp_mean; t->b_resp_m2 = old.b_resp_m2;
                t->b_run_mean = old.b_run_mean; t->b_run_m2 = old.b_run_m2;
                memcpy(t->base, old.base, sizeof(t->base));
                t->mode = old.mode; t->ever_baselined = old.ever_baselined;
                t->jobs = old.jobs; t->misses = old.misses;
            }
            t->active = 1;
            snprintf(t->name, sizeof(t->name), "%s", st->name);
            t->pid = st->pid; t->tid = st->tid; t->critical = st->critical;
            t->period_ns = st->period_ns; t->deadline_ns = st->deadline_ns;
            t->last_head = __atomic_load_n(&st->head, __ATOMIC_ACQUIRE);
            t->start_head = t->last_head;
        }
        int mode = (int)__atomic_load_n(&g.shm->mode.mode, __ATOMIC_ACQUIRE);
        if (mode < 0 || mode >= OT_MAX_MODES) mode = 0;
        if (__atomic_load_n(&g.shm->mode.power, __ATOMIC_ACQUIRE) == 1) mode += OT_MAX_MODES;
        if (mode != t->mode) switch_mode(t, mode, now);
        uint64_t head = __atomic_load_n(&st->head, __ATOMIC_ACQUIRE);
        if (head - t->last_head > OT_RING) t->last_head = head - OT_RING;
        double last_resp = -1;
        for (; t->last_head < head; t->last_head++) {
            ot_job_t *j = &st->ring[t->last_head % OT_RING];
            double resp = (double)(j->finish_ns - j->release_ns) / 1e6;
            double run = (double)j->cpu_ns / 1e6;
            add_job(t, resp, run, j->release_ns, j->finish_ns);
            last_resp = resp;
        }

        int settled = now >= t->settle_until_ns;
        /* Drift is measured against this mode's baseline, or, while that is still being
         * learned, against the costliest mode learned so far: a mode that legitimately costs
         * more is a step, and a step does not keep rising, so it cannot confirm as drift. */
        double fb = 0;
        if (!t->baselined)
            for (int m = 0; m < 2 * OT_MAX_MODES; m++)
                if (t->base[m].ok && t->base[m].run_mean > fb) fb = t->base[m].run_mean;
        if ((t->baselined || fb > 0) && settled && t->n >= 10) {
            double b = t->baselined ? t->b_run_mean : fb;
            if (b < 0.05) b = 0.05;
            double r = task_run_recent(t, 10) / b;
            if (r < DRIFT_RESET) {
                t->drift_since_ns = 0; t->drift_ok = 0;
            } else if (r > DRIFT_RATIO) {
                if (!t->drift_since_ns) { t->drift_since_ns = now; t->drift_r0 = r; }
                else if (!t->drift_ok && now - t->drift_since_ns >= DRIFT_HOLD_NS &&
                         r >= t->drift_r0 + DRIFT_RISE)
                    t->drift_ok = 1;
            }
        }

        double dl = t->deadline_ns / 1e6;
        int risk = 0, urgent = 0;
        const char *why = "";
        int in_job = __atomic_load_n(&st->in_job, __ATOMIC_ACQUIRE);
        /* The next release of a periodic task is due one period after the last one. */
        uint64_t next_rel = 0;
        if (head > 0) next_rel = st->ring[(head - 1) % OT_RING].release_ns + t->period_ns;
        uint64_t cur_rel = __atomic_load_n(&st->cur_release_ns, __ATOMIC_ACQUIRE);
        if (in_job && now > cur_rel && (double)(now - cur_rel) / 1e6 > RISK_SHARE * dl) {
            risk = urgent = 1; why = "in-flight job past 70% of deadline";
        } else if (!in_job && next_rel && now > next_rel && head != t->start_head &&
                   (double)(now - next_rel) / 1e6 > RISK_SHARE * dl) {
            /* Released but not started: the task is being held off the CPU (or its
             * release never arrived). Investigate while it is still waiting. Not before the
             * process's own first job: a restarted task picks its own first release. */
            risk = urgent = 1; why = "job not started 70% into its deadline";
        } else if (last_resp > RISK_SHARE * dl) {
            risk = urgent = 1; why = "response past 70% of deadline";
        } else if (t->baselined && settled &&
                   t->cusum > CUSUM_H * fmax(sqrt(t->b_resp_m2 / t->base_n), CUSUM_SD_FLOOR)) {
            risk = 1; why = "CUSUM shift in response time";
            t->cusum = 0;                           /* restart the test after each alarm */
        } else if (t->drift_ok && settled) {
            risk = 1; why = "own CPU time per job drifting up";
        }
        if (risk) {
            /* Only critical tasks are investigated; the others are monitored and counted.
             * Deadline checks need no baseline in the current mode, only a first one. */
            if (t->critical && (t->baselined || (t->ever_baselined && (urgent || t->drift_ok))))
                request_blame(i, why, now, urgent);
        } else if (last_resp >= 0) {
            t->at_risk = 0;
            if (t->cusum > 0 && last_resp < t->b_resp_mean) t->cusum *= 0.5;
        }
    }
    check_watchdog(now);
    pthread_mutex_unlock(&g.lock);
}

void *sampler_main(void *arg)
{
    (void)arg;
    ot_set_prio(SCHED_FIFO, 60);
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (;;) {
        sample_once();
        next.tv_nsec += SAMPLE_NS;
        if (next.tv_nsec >= 1000000000L) { next.tv_sec++; next.tv_nsec -= 1000000000L; }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
    }
    return NULL;
}
