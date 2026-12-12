/*
 * report.c - F5 Black box, F6 telemetry out, and the command channel.
 *   - 10 Hz UDP JSON "tick" to the ground with per-task timing
 *   - one UDP JSON "verdict" per incident, also appended to verdicts.jsonl
 *   - black box: tracelogger runs in ring mode; on an incident it is stopped with
 *     SIGINT, which makes it write the ring, and restarted
 *   - QNX named channel "orbitrace" for orbictl; UDP commands from the ground
 */
#include "orbitraced.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static int sock = -1;
static struct sockaddr_in ground;
static pthread_mutex_t out_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *vlog;

/* black box state */
static pthread_mutex_t bb_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t bb_cv = PTHREAD_COND_INITIALIZER;
static int bb_pending;           /* incident number waiting for a save, 0 if none */
static pid_t tl_pid;

static void send_line(const char *s)
{
    pthread_mutex_lock(&out_lock);
    if (sock != -1) sendto(sock, s, strlen(s), 0, (struct sockaddr *)&ground, sizeof(ground));
    pthread_mutex_unlock(&out_lock);
}

void report_init(void)
{
    mkdir(OTD_DIR, 0755);
    char path[128];
    snprintf(path, sizeof(path), "%s/verdicts.jsonl", OTD_DIR);
    vlog = fopen(path, "a");
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&ground, 0, sizeof(ground));
    ground.sin_family = AF_INET;
    ground.sin_port = htons(g.ground_port);
    inet_pton(AF_INET, g.ground_ip, &ground.sin_addr);
    /* Commands from the ground arrive on port 5556. */
    struct sockaddr_in me;
    memset(&me, 0, sizeof(me));
    me.sin_family = AF_INET;
    me.sin_port = htons(5556);
    me.sin_addr.s_addr = htonl(INADDR_ANY);
    bind(sock, (struct sockaddr *)&me, sizeof(me));
    fcntl(sock, F_SETFL, O_NONBLOCK);
}

static void json_str(char *dst, int len, const char *s)
{
    int j = 0;
    for (int i = 0; s[i] && j < len - 2; i++) {
        if (s[i] == '"' || s[i] == '\\') dst[j++] = '\\';
        dst[j++] = s[i];
    }
    dst[j] = 0;
}

void verdict_json(verdict_t *v, char *buf, int len)
{
    char chain[OTD_CHAIN * (OTD_TXT + 4)] = "";
    for (int i = 0; i < v->nchain; i++) {
        char e[OTD_TXT * 2];
        json_str(e, sizeof(e), v->chain[i]);
        strcat(chain, i ? ",\"" : "\"");
        strcat(chain, e);
        strcat(chain, "\"");
    }
    char act[OTD_TXT * 2], reason[96];
    json_str(act, sizeof(act), v->action);
    json_str(reason, sizeof(reason), v->reason);
    snprintf(buf, len,
             "{\"type\":\"verdict\",\"incident\":%d,\"detect_ms\":%.1f,\"detect_ns\":%llu,\"verdict_ns\":%llu,"
             "\"blame_ms\":%.1f,\"late_task\":\"%s\",\"late_ms\":%.2f,\"deadline_ms\":%.1f,"
             "\"reason\":\"%s\",\"cause\":\"%s\",\"culprit\":\"%s\",\"culprit_pid\":%d,"
             "\"culprit_tid\":%d,\"culprit_prio\":%d,\"culprit_cpu_pct\":%.0f,\"second\":\"%s\","
             "\"second_prio\":%d,\"lock\":\"%s\",\"samples\":%d,\"agree\":%d,\"chain\":[%s],"
             "\"action\":\"%s\",\"blackbox\":\"%s\",\"mode\":\"%s\",\"sat_mode\":\"%s\",\"rm_fix\":%d}",
             v->incident, (v->detect_ns - g.start_ns) / 1e6, (unsigned long long)v->detect_ns,
             (unsigned long long)v->verdict_ns,
             (v->verdict_ns - v->detect_ns) / 1e6, v->late_task, v->late_ms, v->deadline_ms,
             reason, cause_names[v->cause], v->culprit, v->culprit_pid, v->culprit_tid,
             v->culprit_prio, v->culprit_cpu_pct, v->second, v->second_prio, v->lock, v->samples,
             v->agree, chain, act, v->blackbox, g.advise_only ? "advise" : "active", v->mode, v->rm_fix);
}

/* An escalation: orbitraced asked the mission's mode manager for safe mode. */
void report_escalation(int incident, const char *why, int requested)
{
    static FILE *elog;
    if (!elog) {
        char path[128];
        snprintf(path, sizeof(path), "%s/escalations.jsonl", OTD_DIR);
        elog = fopen(path, "a");
    }
    char w[256], buf[512];
    json_str(w, sizeof(w), why);
    uint64_t now = ot_now_ns();
    snprintf(buf, sizeof(buf),
             "{\"type\":\"escalation\",\"t_ms\":%.1f,\"t_ns\":%llu,\"incident\":%d,\"why\":\"%s\",\"requested\":%d}",
             (now - g.start_ns) / 1e6, (unsigned long long)now, incident, w, requested);
    send_line(buf);
    if (elog) { fprintf(elog, "%s\n", buf); fflush(elog); }
    char rec[360];
    snprintf(rec, sizeof(rec), "{\"kind\":\"escalation\",\"i\":%d,\"t\":%.1f,\"why\":\"%.200s\",\"req\":%d}",
             incident, (now - g.start_ns) / 1e6, w, requested);
    downlink_queue(0, incident, EVT_ESCALATION, rec);
    downlink_note_escalation();
    printf("orbitraced: ESCALATION%s: %s\n", requested ? " (safe mode requested)" : " (advise only)", why);
    fflush(stdout);
}

void report_verdict(verdict_t *v)
{
    blackbox_request(v->incident, v->blackbox, sizeof(v->blackbox));
    char buf[4096];
    verdict_json(v, buf, sizeof(buf));
    send_line(buf);
    if (vlog) { fprintf(vlog, "%s\n", buf); fflush(vlog); }
    /* the compact form that waits for a pass: enough for an operator to act on */
    char act[100], rec[360];
    json_str(act, sizeof(act), v->action);
    snprintf(rec, sizeof(rec),
             "{\"kind\":\"finding\",\"i\":%d,\"t\":%.1f,\"m\":\"%s\",\"task\":\"%s\",\"late\":%.1f,"
             "\"cause\":\"%s\",\"culprit\":\"%s\",\"act\":\"%s\",\"bb\":\"%s\"}",
             v->incident, (v->detect_ns - g.start_ns) / 1e6, v->mode, v->late_task, v->late_ms,
             cause_names[v->cause], v->culprit, act, v->blackbox);
    downlink_queue(v->late_ms > v->deadline_ms ? 1 : 2, v->incident, EVT_FINDING + v->cause, rec);
    downlink_note_finding(v);
}

/* ---------- schedulability ----------
 * Utilisation of the registered periodic tasks (measured CPU per job / period) against the
 * Liu & Layland rate-monotonic bound n(2^(1/n) - 1), and whether priorities follow
 * rate-monotonic order (shorter period, higher priority). Called with g.lock held. */
typedef struct { double u, bound; int n, order_ok; char note[160]; } sched_t;

static void sched_check(sched_t *s)
{
    memset(s, 0, sizeof(*s));
    s->order_ok = 1;
    for (int i = 0; i < OT_MAX_TASKS; i++) {
        task_state_t *t = &g.tasks[i];
        if (!t->active || !t->period_ns) continue;
        thr_t th;
        if (thr_status(t->pid, t->tid, &th, NULL) == 0) t->prio = th.real_prio;
        double run = t->baselined ? t->b_run_mean : task_run_recent(t, 50);
        s->u += run / (t->period_ns / 1e6);
        s->n++;
    }
    if (s->n) s->bound = s->n * (pow(2.0, 1.0 / s->n) - 1.0);
    for (int i = 0; i < OT_MAX_TASKS && s->order_ok; i++)
        for (int j = 0; j < OT_MAX_TASKS; j++) {
            task_state_t *a = &g.tasks[i], *b = &g.tasks[j];
            if (!a->active || !b->active || !a->period_ns || !b->period_ns) continue;
            /* background work (scrubbing, housekeeping) is placed low on purpose: the
             * ordering rule applies among the critical rate groups */
            if (!a->critical || !b->critical) continue;
            if (a->period_ns > b->period_ns && a->prio > b->prio) {
                s->order_ok = 0;
                snprintf(s->note, sizeof(s->note), "%s (%.0f ms, prio %d) outranks %s (%.0f ms, prio %d)",
                         a->name, a->period_ns / 1e6, a->prio, b->name, b->period_ns / 1e6, b->prio);
                break;
            }
        }
}

/* ---------- 10 Hz tick ---------- */
void *reporter_main(void *arg)
{
    (void)arg;
    ot_set_prio(SCHED_RR, 20);
    clockid_t me = ClockId(getpid(), 0);
    uint64_t cpu0 = 0, t0 = ot_now_ns();
    struct timespec ts;
    if (clock_gettime(me, &ts) == 0) cpu0 = ts.tv_sec * 1000000000ull + ts.tv_nsec;
    static char buf[49152];
    for (;;) {
        struct timespec d = { 0, 100000000L };
        nanosleep(&d, NULL);

        /* commands from the ground */
        char cmd[640];
        ssize_t n;
        while ((n = recv(sock, cmd, sizeof(cmd) - 1, 0)) > 0) {
            cmd[n] = 0;
            if (!strncmp(cmd, "advise on", 9)) g.advise_only = 1;
            else if (!strncmp(cmd, "advise off", 10)) g.advise_only = 0;
            else if (!strncmp(cmd, "undo", 4)) undo_all();
            else if (!strncmp(cmd, "tc ", 3)) telecmd_handle(cmd + 3);
        }

        uint64_t now = ot_now_ns(), cpu = cpu0;
        if (clock_gettime(me, &ts) == 0) cpu = ts.tv_sec * 1000000000ull + ts.tv_nsec;
        double daemon_pct = now > t0 ? 100.0 * (double)(cpu - cpu0) / (double)(now - t0) : 0;
        cpu0 = cpu; t0 = now;

        /* mission mode, watchdog and schedulability */
        ot_mode_t *md = &g.shm->mode;
        uint32_t mi = md->mode < OT_MAX_MODES ? md->mode : 0;
        pthread_mutex_lock(&g.lock);
        double wdt_worst = g.wdt_worst_ns / 1e6;
        g.wdt_worst_ns = 0;
        sched_t sc;
        sched_check(&sc);
        pthread_mutex_unlock(&g.lock);
        char note[160];
        json_str(note, sizeof(note), sc.note);
        dl_state_t dl;
        downlink_step(now, &dl, send_line);
        telecmd_tick(now, dl.in_pass);
        int o = snprintf(buf, sizeof(buf), "{\"type\":\"tick\",\"t\":%.3f,\"mode\":\"%s\",\"daemon_cpu\":%.2f,"
                         "\"incidents\":%d,\"escalations\":%d,"
                         "\"sat\":{\"mode\":\"%s\",\"since_s\":%.1f,\"safe\":%d,\"eclipse\":%d,\"power_since_s\":%.1f,"
                         "\"orbit_s\":%.1f,\"orbit_phase_s\":%.2f},"
                         "\"wdt\":{\"timeout_ms\":%.0f,\"worst_ms\":%.1f},"
                         "\"sched\":{\"u\":%.3f,\"bound\":%.3f,\"n\":%d,\"order_ok\":%d,\"note\":\"%s\"},"
                         "\"dl\":{\"in_pass\":%d,\"pass_left_s\":%.1f,\"next_in_s\":%.1f,\"queued\":%d,"
                         "\"queued_bytes\":%d,\"sent\":%d,\"dropped\":%d,\"passes\":%d,\"sent_bytes\":%ld,"
                         "\"period_s\":%d,\"pass_s\":%d,\"rate\":%d},", (now - g.start_ns) / 1e9,
                         g.advise_only ? "advise" : "active", daemon_pct, g.incidents, g.escalations,
                         md->names[mi], md->since_ns && now > md->since_ns ? (now - md->since_ns) / 1e9 : 0.0,
                         md->names[mi][0] && mi == md->safe_mode, md->power == 1,
                         md->power_since_ns && now > md->power_since_ns ? (now - md->power_since_ns) / 1e9 : 0.0,
                         md->orbit_period_ns / 1e9,
                         md->orbit_period_ns ? fmod(((double)now - (double)md->orbit_epoch_ns) / 1e9, md->orbit_period_ns / 1e9) : 0.0,
                         md->wdt_timeout_ns / 1e6, wdt_worst, sc.u, sc.bound, sc.n, sc.order_ok, note,
                         dl.in_pass, dl.pass_left_s, dl.next_in_s, dl.queued, dl.queued_bytes, dl.sent,
                         dl.dropped, dl.passes, dl.sent_bytes, g.dl_period_s, g.dl_pass_s, g.dl_rate);
        /* PUS ST[19] event-action table and telecommand counters */
        o += snprintf(buf + o, sizeof(buf) - o, "\"tc\":{\"count\":%d,\"rejected\":%d,\"time_exp\":%d,\"ea\":{",
                      g_tc_count, g_tc_rejected, g_time_rate_exp);
        for (int c = 1, k = 0; c < CAUSE_COUNT; c++) {
            if (c == CAUSE_PLATFORM_STALL || c == CAUSE_SELF_DRIFT || c == CAUSE_LOCK_HOLDER) continue;
            o += snprintf(buf + o, sizeof(buf) - o, "%s\"%s\":%d", k++ ? "," : "", cause_names[c], g_ea_enabled[c]);
        }
        o += snprintf(buf + o, sizeof(buf) - o, "}},\"tasks\":[");
        pthread_mutex_lock(&g.lock);
        int first = 1;
        for (int i = 0; i < OT_MAX_TASKS && o < (int)sizeof(buf) - 600; i++) {
            task_state_t *t = &g.tasks[i];
            if (!t->active) continue;
            double p50, p95, max, last, pw = -1, pmiss = -1;
            task_stats(t, &p50, &p95, &max, &last);
            if (!task_pwcet(t, 1e-9, &pw, &pmiss)) { pw = -1; pmiss = -1; }
            o += snprintf(buf + o, sizeof(buf) - o,
                          "%s{\"name\":\"%s\",\"pwcet_ms\":%.2f,\"p_miss\":%.3g,\"evt_blocks\":%d,"
                          "\"deadline_ms\":%.1f,\"period_ms\":%.1f,\"critical\":%d,"
                          "\"prio\":%d,\"run_ms\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"max\":%.2f,"
                          "\"jobs\":%llu,\"misses\":%llu,\"risk\":%d,\"baselined\":%d,\"fresh\":[",
                          first ? "" : ",", t->name, pw, pmiss, t->evt_nb, t->deadline_ns / 1e6, t->period_ns / 1e6, t->critical,
                          t->prio, task_run_recent(t, 50), p50, p95, max,
                          (unsigned long long)t->jobs, (unsigned long long)t->misses, t->at_risk,
                          t->baselined);
            for (int k = 0; k < t->nfresh && o < (int)sizeof(buf) - 64; k++)
                o += snprintf(buf + o, sizeof(buf) - o, "%s%.2f", k ? "," : "", t->fresh_ms[k]);
            /* each job as [release, finish] in ms since daemon start, for the schedule figure */
            o += snprintf(buf + o, sizeof(buf) - o, "],\"spans\":[");
            for (int k = 0; k < t->nfresh && o < (int)sizeof(buf) - 64; k++)
                o += snprintf(buf + o, sizeof(buf) - o, "%s[%.2f,%.2f]", k ? "," : "",
                              t->fresh_rel_ms[k], t->fresh_fin_ms[k]);
            t->nfresh = 0;
            o += snprintf(buf + o, sizeof(buf) - o, "]}");
            first = 0;
        }
        /* per-thread execution slots: [end_ms, cpu share 0..100] */
        o += snprintf(buf + o, sizeof(buf) - o, "],\"lanes\":[");
        first = 1;
        for (int i = 0; i < OTD_WATCH && o < (int)sizeof(buf) - 2048; i++) {
            watch_t *w = &g.watch[i];
            if (!w->active) continue;
            thr_t ti;
            int prio = thr_status(w->pid, w->tid, &ti, NULL) == 0 ? ti.prio : -1;
            int real = prio >= 0 ? ti.real_prio : -1, pol = prio >= 0 ? ti.policy : 0;
            o += snprintf(buf + o, sizeof(buf) - o,
                          "%s{\"name\":\"%s\",\"prio\":%d,\"real_prio\":%d,\"policy\":%d,\"s\":[",
                          first ? "" : ",", w->name, prio, real, pol);
            for (int k = 0; k < w->n && o < (int)sizeof(buf) - 64; k++)
                o += snprintf(buf + o, sizeof(buf) - o, "%s[%.1f,%.0f]", k ? "," : "",
                              w->t_ms[k], 100.0f * w->share[k]);
            w->n = 0;
            o += snprintf(buf + o, sizeof(buf) - o, "]}");
            first = 0;
        }
        pthread_mutex_unlock(&g.lock);
        o += snprintf(buf + o, sizeof(buf) - o, "],\"locks\":[");
        first = 1;
        for (int i = 0; i < OT_MAX_LOCKS; i++) {
            ot_lock_t *l = &g.shm->locks[i];
            if (l->active != 1) continue;
            char holder[OT_NAME_LEN] = "";
            if (l->holder_pid) thr_label(l->holder_pid, l->holder_tid, holder, sizeof(holder));
            o += snprintf(buf + o, sizeof(buf) - o, "%s{\"name\":\"%s\",\"holder\":\"%s\"}",
                          first ? "" : ",", l->name, holder);
            first = 0;
        }
        snprintf(buf + o, sizeof(buf) - o, "]}");
        send_line(buf);
    }
    return NULL;
}

/* ---------- black box ---------- */
#define RING_PATH "/dev/shmem/orbitrace-ring.kev"   /* RAM, not the small /data disk */
#define KEEP_BOXES 8

static pid_t start_tracelogger(void)
{
    unlink(RING_PATH);
    char *argv[] = { "tracelogger", "-r", "-w", "-k", "8", "-f", RING_PATH, NULL };
    pid_t pid;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    if (posix_spawnp(&pid, "tracelogger", &fa, NULL, argv, environ) != 0) pid = 0;
    posix_spawn_file_actions_destroy(&fa);
    return pid;
}

void blackbox_request(int incident, char *name_out, int len)
{
    pthread_mutex_lock(&bb_lock);
    if (tl_pid > 0 && !bb_pending) {
        bb_pending = incident;
        snprintf(name_out, len, "incident-%d.kev", incident);
        pthread_cond_signal(&bb_cv);
    } else {
        snprintf(name_out, len, "%s", tl_pid > 0 ? "(busy saving the previous one)" : "(tracelogger unavailable)");
    }
    pthread_mutex_unlock(&bb_lock);
}

void *blackbox_main(void *arg)
{
    (void)arg;
    ot_set_prio(SCHED_RR, 15);
    tl_pid = start_tracelogger();
    printf("orbitraced: black box %s\n", tl_pid > 0 ? "recording (tracelogger ring mode)" : "unavailable");
    fflush(stdout);
    for (;;) {
        pthread_mutex_lock(&bb_lock);
        while (!bb_pending) pthread_cond_wait(&bb_cv, &bb_lock);
        int inc = bb_pending;
        pthread_mutex_unlock(&bb_lock);

        /* Let the ring capture a little after the verdict, then freeze it. */
        struct timespec d = { 0, 200000000L };
        nanosleep(&d, NULL);
        kill(tl_pid, SIGINT);
        int st;
        waitpid(tl_pid, &st, 0);
        char to[128];
        if (inc > KEEP_BOXES) {               /* keep the last KEEP_BOXES black boxes */
            snprintf(to, sizeof(to), "%s/incident-%d.kev", OTD_DIR, inc - KEEP_BOXES);
            unlink(to);
        }
        snprintf(to, sizeof(to), "%s/incident-%d.kev", OTD_DIR, inc);
        /* Copy from RAM to disk (rename cannot cross filesystems). */
        FILE *in = fopen(RING_PATH, "rb"), *out = in ? fopen(to, "wb") : NULL;
        long long bytes = 0;
        if (in && out) {
            static char blk[65536];
            size_t n;
            while ((n = fread(blk, 1, sizeof(blk), in)) > 0) bytes += (long long)fwrite(blk, 1, n, out);
        }
        if (in) fclose(in);
        if (out) fclose(out);
        printf("orbitraced: black box saved %s (%lld bytes)\n", to, bytes);
        fflush(stdout);
        tl_pid = start_tracelogger();

        pthread_mutex_lock(&bb_lock);
        bb_pending = 0;
        pthread_mutex_unlock(&bb_lock);
    }
    return NULL;
}

/* ---------- orbictl command channel ---------- */
typedef struct {
    uint16_t type;
    uint16_t sub;
    char     arg[64];
} ctl_msg_t;
enum { CTL_STATUS = _IO_MAX + 10, CTL_ADVISE, CTL_UNDO };

void *command_main(void *arg)
{
    (void)arg;
    name_attach_t *att = name_attach(NULL, "orbitrace", 0);
    if (!att) { perror("name_attach orbitrace"); return NULL; }
    static char out[8192];
    for (;;) {
        union { struct _pulse p; uint16_t type; ctl_msg_t m; } msg;
        int rcvid = MsgReceive(att->chid, &msg, sizeof(msg), NULL);
        if (rcvid == -1) continue;
        if (rcvid == 0) {
            if (msg.p.code == _PULSE_CODE_DISCONNECT) ConnectDetach(msg.p.scoid);
            continue;
        }
        if (msg.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
        int o = 0;
        switch (msg.type) {
        case CTL_ADVISE:
            g.advise_only = msg.m.sub ? 1 : 0;
            o = snprintf(out, sizeof(out), "mode: %s\n", g.advise_only ? "advise only" : "active (contain)");
            break;
        case CTL_UNDO:
            o = snprintf(out, sizeof(out), "undid %d action(s)\n", undo_all());
            break;
        case CTL_STATUS:
        default: {
            struct timespec pc;
            double up = (ot_now_ns() - g.start_ns) / 1e9, cpu = 0;
            if (clock_gettime(ClockId(getpid(), 0), &pc) == 0) cpu = pc.tv_sec + pc.tv_nsec / 1e9;
            o = snprintf(out, sizeof(out), "orbitraced: %s, %d incident(s), up %.0f s, monitor CPU %.2f%% of one core\n",
                         g.advise_only ? "advise only" : "active", g.incidents, up,
                         up > 0 ? 100.0 * cpu / up : 0);
            o += snprintf(out + o, sizeof(out) - o, "%-18s %8s %8s %8s %8s %8s  %s\n",
                          "task", "deadline", "p50", "p95", "max", "misses", "state");
            pthread_mutex_lock(&g.lock);
            for (int i = 0; i < OT_MAX_TASKS; i++) {
                task_state_t *t = &g.tasks[i];
                if (!t->active) continue;
                double p50, p95, max, last;
                task_stats(t, &p50, &p95, &max, &last);
                o += snprintf(out + o, sizeof(out) - o, "%-18s %6.1fms %6.2fms %6.2fms %6.2fms %8llu  %s\n",
                              t->name, t->deadline_ns / 1e6, p50, p95, max,
                              (unsigned long long)t->misses,
                              !t->baselined ? "learning baseline" : t->at_risk ? t->risk_reason : "ok");
            }
            pthread_mutex_unlock(&g.lock);
            break;
        }
        }
        MsgReply(rcvid, EOK, out, o + 1);
    }
    return NULL;
}
