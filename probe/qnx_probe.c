/*
 * qnx_probe.c - Orbitrace day-1 capability probe for QNX SDP 8.0
 *
 * Run on the target as root. Each check prints one line:
 *   [PASS] / [FAIL] / [INFO]  <check>: <detail>
 *
 * It answers the PRD's day-1 questions on the real target:
 *   1. ClockCycles() and cycles_per_sec work, and what a heartbeat costs
 *   2. A thread's CPU-time clock can be read through ClockId()
 *   3. procfs DCMD_PROC_TIDSTATUS reports STATE_MUTEX / STATE_SEM
 *   4. Default mutexes boost the holder (priority vs real_priority)
 *   5. SchedSet(SCHED_SPORADIC) caps a thread's CPU share
 *   6. Runmask pinning works; tracelogger / ham are present
 *
 * Build (on the host, after sourcing qnxsdp-env.sh):
 *   qcc -Vgcc_ntox86_64 -Wall -O2 -o qnx_probe qnx_probe.c
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

static int g_pass, g_fail;

static void report(int ok, const char *name, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static void report(int ok, const char *name, const char *fmt, ...)
{
    va_list ap;
    printf("[%s] %s: ", ok < 0 ? "INFO" : (ok ? "PASS" : "FAIL"), name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    if (ok > 0) g_pass++;
    else if (ok == 0) g_fail++;
}

/* On QNX a pthread_t is the kernel thread id. */
static int my_tid(void) { return (int)pthread_self(); }

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void sleep_ms(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static uint64_t thread_cpu_ns(int tid)
{
    clockid_t id = ClockId(getpid(), tid);
    struct timespec ts;
    if (id == -1 || clock_gettime(id, &ts) == -1) return UINT64_MAX;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* procfs: QNX 7.1+ may expose /proc/<pid>/ctl; older layouts use /as. */
static int open_self_proc(void)
{
    int fd = open("/proc/self/ctl", O_RDONLY);
    if (fd == -1) fd = open("/proc/self/as", O_RDONLY);
    return fd;
}

static int tid_status(int fd, int tid, procfs_status *st)
{
    memset(st, 0, sizeof(*st));
    st->tid = tid;
    int rc = devctl(fd, DCMD_PROC_TIDSTATUS, st, sizeof(*st), NULL);
    if (rc != EOK) return rc;
    return st->tid == tid ? EOK : ESRCH;
}

/* ---------- 1. ClockCycles and heartbeat cost ---------- */
static void check_clockcycles(void)
{
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    uint64_t c0 = ClockCycles();
    sleep_ms(10);
    uint64_t c1 = ClockCycles();
    double us = (double)(c1 - c0) * 1e6 / (double)cps;
    report(us > 9000 && us < 30000, "clockcycles",
           "cycles_per_sec=%llu, 10 ms sleep measured %.0f us",
           (unsigned long long)cps, us);

    enum { N = 1000000 };
    static volatile uint64_t sink[256];
    uint64_t t0 = now_ns();
    for (int i = 0; i < N; i++) sink[i & 255] = ClockCycles();
    double ns = (double)(now_ns() - t0) / N;
    (void)sink[0];
    report(ns < 1000.0, "heartbeat_cost",
           "%.1f ns per ClockCycles()+store (target < 1000 ns)", ns);
}

/* ---------- 2. Thread CPU-time clock ---------- */
static volatile int g_tid_spin;
static volatile int g_stop;

static void *spin_for_50ms(void *arg)
{
    (void)arg;
    g_tid_spin = my_tid();
    uint64_t end = now_ns() + 50000000ull;
    while (now_ns() < end) { }
    while (!g_stop) sleep_ms(1);
    return NULL;
}

static void check_cpu_clock(void)
{
    pthread_t th;
    g_stop = 0; g_tid_spin = 0;
    pthread_create(&th, NULL, spin_for_50ms, NULL);
    sleep_ms(120);
    uint64_t ns = thread_cpu_ns(g_tid_spin);
    report(ns != UINT64_MAX && ns >= 40000000ull, "thread_cpu_clock",
           "ClockId(pid, tid=%d) read %.1f ms of CPU (expected ~50)",
           g_tid_spin, ns == UINT64_MAX ? -1.0 : ns / 1e6);
    g_stop = 1;
    pthread_join(th, NULL);
}

/* ---------- 3. Blocked state through procfs ---------- */
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static sem_t g_sem;
static volatile int g_tid_blocked;

static void *block_on_mutex(void *arg)
{
    (void)arg;
    g_tid_blocked = my_tid();
    pthread_mutex_lock(&g_mtx);
    pthread_mutex_unlock(&g_mtx);
    return NULL;
}

static void *block_on_sem(void *arg)
{
    (void)arg;
    g_tid_blocked = my_tid();
    sem_wait(&g_sem);
    return NULL;
}

static void check_blocked_states(int fd)
{
    procfs_status st;
    pthread_t th;

    pthread_mutex_lock(&g_mtx);
    g_tid_blocked = 0;
    pthread_create(&th, NULL, block_on_mutex, NULL);
    sleep_ms(50);
    int rc = tid_status(fd, g_tid_blocked, &st);
    report(rc == EOK && st.state == STATE_MUTEX, "procfs_state_mutex",
           "rc=%d state=%d (STATE_MUTEX=%d)", rc, rc == EOK ? st.state : -1,
           STATE_MUTEX);
    pthread_mutex_unlock(&g_mtx);
    pthread_join(th, NULL);

    sem_init(&g_sem, 0, 0);
    g_tid_blocked = 0;
    pthread_create(&th, NULL, block_on_sem, NULL);
    sleep_ms(50);
    rc = tid_status(fd, g_tid_blocked, &st);
    report(rc == EOK && st.state == STATE_SEM, "procfs_state_sem",
           "rc=%d state=%d (STATE_SEM=%d)", rc, rc == EOK ? st.state : -1,
           STATE_SEM);
    sem_post(&g_sem);
    pthread_join(th, NULL);
    sem_destroy(&g_sem);
}

/* ---------- 4. Priority inheritance is visible ---------- */
static pthread_mutex_t g_pi_mtx = PTHREAD_MUTEX_INITIALIZER;

static void *high_prio_waiter(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_pi_mtx);
    pthread_mutex_unlock(&g_pi_mtx);
    return NULL;
}

static void check_priority_inheritance(int fd)
{
    struct sched_param sp = { .sched_priority = 10 };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    pthread_mutex_lock(&g_pi_mtx);

    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&at, SCHED_FIFO);
    sp.sched_priority = 30;
    pthread_attr_setschedparam(&at, &sp);
    pthread_t th;
    pthread_create(&th, &at, high_prio_waiter, NULL);
    sleep_ms(50);

    procfs_status st;
    int rc = tid_status(fd, my_tid(), &st);
    report(rc == EOK && st.priority == 30 && st.real_priority == 10,
           "priority_inheritance",
           "holder priority=%d real_priority=%d (expected 30 / 10)",
           rc == EOK ? st.priority : -1, rc == EOK ? st.real_priority : -1);

    pthread_mutex_unlock(&g_pi_mtx);
    pthread_join(th, NULL);
    pthread_attr_destroy(&at);
}

/* ---------- 5. Sporadic budget caps a CPU hog ---------- */
static void *spinner_cpu0(void *arg)
{
    volatile int *tid_out = arg;
    ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)0x1);
    *tid_out = my_tid();
    while (!g_stop) { }
    return NULL;
}

static pthread_t start_spinner(int prio, volatile int *tid_out)
{
    pthread_attr_t at;
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_init(&at);
    pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&at, SCHED_FIFO);
    pthread_attr_setschedparam(&at, &sp);
    pthread_t th;
    pthread_create(&th, &at, spinner_cpu0, (void *)tid_out);
    pthread_attr_destroy(&at);
    return th;
}

static void check_sporadic(void)
{
    /* Main thread must outrank both spinners so it can measure and stop them. */
    struct sched_param me = { .sched_priority = 40 };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &me);

    volatile int tid_hog = 0, tid_bg = 0;
    g_stop = 0;
    pthread_t hog = start_spinner(20, &tid_hog);   /* the "AI task" */
    pthread_t bg = start_spinner(10, &tid_bg);     /* competitor between L and N */
    sleep_ms(20);

    struct sched_param p;
    memset(&p, 0, sizeof(p));
    p.sched_priority = 20;                          /* N: normal priority */
    p.sched_ss_low_priority = 5;                    /* L: below the competitor */
    p.sched_ss_max_repl = 4;
    p.sched_ss_init_budget.tv_sec = 0;
    p.sched_ss_init_budget.tv_nsec = 2000000;       /* C = 2 ms */
    p.sched_ss_repl_period.tv_sec = 0;
    p.sched_ss_repl_period.tv_nsec = 10000000;      /* T = 10 ms */
    int rc = SchedSet(getpid(), tid_hog, SCHED_SPORADIC, &p);
    if (rc == -1) {
        report(0, "sporadic_schedset", "SchedSet failed: %s", strerror(errno));
    } else {
        uint64_t c0 = thread_cpu_ns(tid_hog), t0 = now_ns();
        sleep_ms(500);
        uint64_t c1 = thread_cpu_ns(tid_hog), t1 = now_ns();
        double share = 100.0 * (double)(c1 - c0) / (double)(t1 - t0);
        report(share > 10.0 && share < 35.0, "sporadic_cap",
               "capped thread used %.1f%% of CPU 0 (budget 2/10 ms = 20%%)",
               share);
    }
    g_stop = 1;
    pthread_join(hog, NULL);
    pthread_join(bg, NULL);
}

/* ---------- 6. Platform facts and tools ---------- */
static int have_cmd(const char *name)
{
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "command -v %s >/dev/null 2>&1", name);
    return system(cmd) == 0;
}

static void check_platform(void)
{
    report(-1, "cpus", "%d CPU(s) in syspage", _syspage_ptr->num_cpu);
    int rc = ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)0x1);
    report(rc != -1, "runmask", "pin to CPU 0: %s",
           rc == -1 ? strerror(errno) : "ok");
    ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)~0u);
    report(have_cmd("tracelogger"), "tracelogger", "present in PATH");
    report(-1, "ham", "%s", have_cmd("ham") ? "present in PATH"
                                            : "not found (use own supervisor)");
    report(-1, "uid", "%s", getuid() == 0 ? "running as root"
                                          : "NOT root: SchedSet checks may fail");
}

int main(void)
{
    printf("Orbitrace QNX probe\n");
    check_platform();
    check_clockcycles();
    check_cpu_clock();

    int fd = open_self_proc();
    if (fd == -1) {
        report(0, "procfs_open", "cannot open /proc/self/ctl or /as: %s",
               strerror(errno));
    } else {
        check_blocked_states(fd);
        check_priority_inheritance(fd);
        close(fd);
    }
    check_sporadic();

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
