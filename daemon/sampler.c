/*
 * sampler.c - F2 Detect. Every 2 ms: read new jobs from each task's ring, update
 * statistics, and raise "deadline at risk" before a deadline is missed:
 *   - in-flight: the current job has run past 70% of its deadline
 *   - slack:     the last job's response time passed 70% of the deadline
 *   - shift:     one-sided CUSUM on response time against the learned baseline
 *   - drift:     the task's own CPU time per job grew 30% over its baseline
 */
#include "orbitraced.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>

#define SAMPLE_NS        2000000L
#define RISK_SHARE       0.70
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

    if (!t->baselined) {
        t->base_n++;
        double d = resp - t->b_resp_mean;
        t->b_resp_mean += d / t->base_n;
        t->b_resp_m2 += d * (resp - t->b_resp_mean);
        double e = run - t->b_run_mean;
        t->b_run_mean += e / t->base_n;
        t->b_run_m2 += e * (run - t->b_run_mean);
        if (t->base_n >= BASELINE_JOBS) {
            t->baselined = 1;
            printf("orbitraced: baseline %s resp %.2f ms (sd %.2f) run %.2f ms\n", t->name,
                   t->b_resp_mean, sqrt(t->b_resp_m2 / t->base_n), t->b_run_mean);
            fflush(stdout);
        }
    } else {
        double sd = sqrt(t->b_resp_m2 / t->base_n);
        if (sd < CUSUM_SD_FLOOR) sd = CUSUM_SD_FLOOR;
        t->cusum = fmax(0.0, t->cusum + (resp - t->b_resp_mean - CUSUM_K * sd));
    }
}

static void sample_once(void)
{
    uint64_t now = ot_now_ns();
    pthread_mutex_lock(&g.lock);
    watch_threads(now);
    for (int i = 0; i < OT_MAX_TASKS; i++) {
        ot_task_t *st = &g.shm->tasks[i];
        task_state_t *t = &g.tasks[i];
        if (__atomic_load_n(&st->active, __ATOMIC_ACQUIRE) != 1) continue;
        if (!t->active || t->pid != st->pid) {         /* new task or restarted */
            int keep_base = t->active && strcmp(t->name, st->name) == 0;
            task_state_t old = *t;
            memset(t, 0, sizeof(*t));
            if (keep_base) {                           /* a restart keeps its baseline */
                t->base_n = old.base_n; t->baselined = old.baselined;
                t->b_resp_mean = old.b_resp_mean; t->b_resp_m2 = old.b_resp_m2;
                t->b_run_mean = old.b_run_mean; t->b_run_m2 = old.b_run_m2;
                t->jobs = old.jobs; t->misses = old.misses;
            }
            t->active = 1;
            snprintf(t->name, sizeof(t->name), "%s", st->name);
            t->pid = st->pid; t->tid = st->tid; t->critical = st->critical;
            t->period_ns = st->period_ns; t->deadline_ns = st->deadline_ns;
            t->last_head = __atomic_load_n(&st->head, __ATOMIC_ACQUIRE);
        }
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

        double dl = t->deadline_ns / 1e6;
        int risk = 0, urgent = 0;
        const char *why = "";
        int in_job = __atomic_load_n(&st->in_job, __ATOMIC_ACQUIRE);
        /* The next release of a periodic task is due one period after the last one. */
        uint64_t next_rel = 0;
        if (head > 0) next_rel = st->ring[(head - 1) % OT_RING].release_ns + t->period_ns;
        if (in_job && (double)(now - st->cur_release_ns) / 1e6 > RISK_SHARE * dl) {
            risk = urgent = 1; why = "in-flight job past 70% of deadline";
        } else if (!in_job && next_rel && now > next_rel &&
                   (double)(now - next_rel) / 1e6 > RISK_SHARE * dl) {
            /* Released but not started: the task is being held off the CPU (or its
             * release never arrived). Investigate while it is still waiting. */
            risk = urgent = 1; why = "job not started 70% into its deadline";
        } else if (last_resp > RISK_SHARE * dl) {
            risk = urgent = 1; why = "response past 70% of deadline";
        } else if (t->baselined) {
            double sd = sqrt(t->b_resp_m2 / t->base_n);
            if (sd < CUSUM_SD_FLOOR) sd = CUSUM_SD_FLOOR;
            double b_run = t->b_run_mean > 0.05 ? t->b_run_mean : 0.05;
            if (t->cusum > CUSUM_H * sd) {
                risk = 1; why = "CUSUM shift in response time";
                t->cusum = 0;                       /* restart the test after each alarm */
            } else if (t->n >= 10 && task_run_recent(t, 10) > 1.3 * b_run) {
                risk = 1; why = "own CPU time per job drifting up";
            }
        }
        if (risk) {
            if (t->baselined) request_blame(i, why, now, urgent);
        } else if (last_resp >= 0) {
            t->at_risk = 0;
            if (t->cusum > 0 && last_resp < t->b_resp_mean) t->cusum *= 0.5;
        }
    }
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
