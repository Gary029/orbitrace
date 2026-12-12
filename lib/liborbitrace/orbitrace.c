/* orbitrace.c - see orbitrace.h */
#include "orbitrace.h"

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

static ot_shm_t *g_shm;

uint64_t ot_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

uint64_t ot_thread_cpu_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void ot_spin_cpu_ns(uint64_t ns)
{
    uint64_t end = ot_thread_cpu_ns() + ns;
    volatile uint64_t x = 0;
    while (ot_thread_cpu_ns() < end) {
        for (int i = 0; i < 200; i++) x += (uint64_t)i * 2654435761u;
    }
}

int ot_my_tid(void) { return (int)pthread_self(); }

int ot_pin_cpu(int cpu)
{
    /* Set this thread's runmask and the mask inherited by threads/processes it creates. */
    int size = RMSK_SIZE(_syspage_ptr->num_cpu);
    unsigned buf[1 + 2 * 8];
    memset(buf, 0, sizeof(buf));
    buf[0] = (unsigned)size;
    unsigned *run = &buf[1], *inherit = &buf[1 + size];
    RMSK_SET(cpu, run);
    RMSK_SET(cpu, inherit);
    return ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET_INHERIT, buf) == -1 ? -1 : 0;
}

int ot_set_prio(int policy, int prio)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = prio;
    return pthread_setschedparam(pthread_self(), policy, &sp) == 0 ? 0 : -1;
}

ot_shm_t *ot_map(int create, int wait_ms)
{
    int fd = -1;
    if (create) {
        fd = shm_open(OT_SHM_NAME, O_RDWR | O_CREAT, 0666);
        if (fd == -1) return NULL;
        if (ftruncate(fd, sizeof(ot_shm_t)) == -1) { close(fd); return NULL; }
    } else {
        for (int waited = 0; ; waited += 50) {
            fd = shm_open(OT_SHM_NAME, O_RDWR, 0);
            if (fd != -1) break;
            if (waited >= wait_ms) return NULL;
            usleep(50000);
        }
    }
    void *p = mmap(NULL, sizeof(ot_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return NULL;
    ot_shm_t *s = p;
    if (create && (s->magic != OT_MAGIC || s->version != OT_VERSION)) {
        memset(s, 0, sizeof(*s));
        s->version = OT_VERSION;
        s->mode.wdt_task = -1;
        __atomic_store_n(&s->magic, OT_MAGIC, __ATOMIC_RELEASE);
    }
    return s;
}

int ot_attach(void)
{
    if (g_shm) return 0;
    g_shm = ot_map(0, 5000);
    if (!g_shm) return -1;
    for (int i = 0; i < 100 && __atomic_load_n(&g_shm->magic, __ATOMIC_ACQUIRE) != OT_MAGIC; i++)
        usleep(10000);
    return g_shm->magic == OT_MAGIC ? 0 : -1;
}

/* Find a slot by name, or claim a free one. Re-registering after a restart reuses the slot. */
#define CLAIM_SLOT(arr, n, nm, out)                                               \
    do {                                                                          \
        (out) = -1;                                                               \
        for (int i_ = 0; i_ < (n); i_++)                                          \
            if ((arr)[i_].active && strncmp((arr)[i_].name, (nm), OT_NAME_LEN) == 0) \
                { (out) = i_; break; }                                            \
        /* a restarted process takes back its own retired slot first */          \
        for (int i_ = 0; (out) < 0 && i_ < (n); i_++)                             \
            if (strncmp((arr)[i_].name, (nm), OT_NAME_LEN) == 0 &&                \
                __sync_bool_compare_and_swap(&(arr)[i_].active, 0, 2))            \
                (out) = i_;                                                       \
        for (int i_ = 0; (out) < 0 && i_ < (n); i_++)                             \
            if (__sync_bool_compare_and_swap(&(arr)[i_].active, 0, 2)) {          \
                strncpy((arr)[i_].name, (nm), OT_NAME_LEN - 1);                   \
                (out) = i_;                                                       \
            }                                                                     \
    } while (0)

int ot_task_register(const char *name, uint64_t period_ns, uint64_t deadline_ns, int critical)
{
    if (ot_attach() == -1) return -1;
    int h;
    CLAIM_SLOT(g_shm->tasks, OT_MAX_TASKS, name, h);
    if (h < 0) return -1;
    ot_task_t *t = &g_shm->tasks[h];
    t->pid = getpid();
    t->tid = ot_my_tid();
    t->period_ns = period_ns;
    t->deadline_ns = deadline_ns;
    t->critical = critical ? 1 : 0;
    t->in_job = 0;
    __atomic_store_n(&t->active, 1, __ATOMIC_RELEASE);
    ot_thread_name(name);
    return h;
}

void ot_job_begin(int h, uint64_t release_ns)
{
    if (!g_shm || h < 0) return;
    ot_task_t *t = &g_shm->tasks[h];
    t->cur_release_ns = release_ns;
    t->cur_cpu0_ns = ot_thread_cpu_ns();
    __atomic_store_n(&t->in_job, 1, __ATOMIC_RELEASE);
}

void ot_job_end(int h)
{
    if (!g_shm || h < 0) return;
    ot_task_t *t = &g_shm->tasks[h];
    uint64_t now = ot_now_ns();
    uint64_t head = t->head;
    ot_job_t *j = &t->ring[head % OT_RING];
    j->release_ns = t->cur_release_ns < now ? t->cur_release_ns : now;
    j->start_ns = j->release_ns; /* begin is called at release */
    j->finish_ns = now;
    j->cpu_ns = ot_thread_cpu_ns() - t->cur_cpu0_ns;
    __atomic_store_n(&t->in_job, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&t->head, head + 1, __ATOMIC_RELEASE);
}

void ot_thread_name(const char *name)
{
    if (ot_attach() == -1) return;
    pid_t pid = getpid();
    int tid = ot_my_tid();
    pthread_setname_np(pthread_self(), name);
    /* Reuse this thread's slot, or a slot with the same name (process restarted). */
    for (int i = 0; i < OT_MAX_THREADS; i++) {
        ot_thread_t *th = &g_shm->threads[i];
        if (th->active && strncmp(th->name, name, OT_NAME_LEN) == 0) {
            th->pid = pid; th->tid = tid; return;
        }
    }
    for (int i = 0; i < OT_MAX_THREADS; i++) {
        ot_thread_t *th = &g_shm->threads[i];
        if (__sync_bool_compare_and_swap(&th->active, 0, 2)) {
            strncpy(th->name, name, OT_NAME_LEN - 1);
            th->pid = pid; th->tid = tid;
            __atomic_store_n(&th->active, 1, __ATOMIC_RELEASE);
            return;
        }
    }
}

int ot_lock_register(const char *name)
{
    if (ot_attach() == -1) return -1;
    int id;
    CLAIM_SLOT(g_shm->locks, OT_MAX_LOCKS, name, id);
    if (id >= 0) __atomic_store_n(&g_shm->locks[id].active, 1, __ATOMIC_RELEASE);
    return id;
}

void ot_lock_wait(int id)
{
    if (!g_shm || id < 0) return;
    ot_lock_t *l = &g_shm->locks[id];
    int pid = getpid(), tid = ot_my_tid();
    for (int i = 0; i < OT_MAX_WAITERS; i++)
        if (__sync_bool_compare_and_swap(&l->waiter_pid[i], 0, pid)) { l->waiter_tid[i] = tid; return; }
}

static void lock_unwait(ot_lock_t *l, int pid, int tid)
{
    for (int i = 0; i < OT_MAX_WAITERS; i++)
        if (l->waiter_pid[i] == pid && l->waiter_tid[i] == tid) {
            l->waiter_tid[i] = 0;
            __atomic_store_n(&l->waiter_pid[i], 0, __ATOMIC_RELEASE);
        }
}

void ot_lock_acquired(int id)
{
    if (!g_shm || id < 0) return;
    ot_lock_t *l = &g_shm->locks[id];
    int pid = getpid(), tid = ot_my_tid();
    lock_unwait(l, pid, tid);
    l->holder_tid = tid;
    l->since_ns = ot_now_ns();
    __atomic_store_n(&l->holder_pid, pid, __ATOMIC_RELEASE);
}

void ot_lock_released(int id)
{
    if (!g_shm || id < 0) return;
    ot_lock_t *l = &g_shm->locks[id];
    __atomic_store_n(&l->holder_pid, 0, __ATOMIC_RELEASE);
    l->holder_tid = 0;
}

int ot_mutex_lock(int id, pthread_mutex_t *m)
{
    ot_lock_wait(id);
    int rc = pthread_mutex_lock(m);
    if (rc == 0) ot_lock_acquired(id);
    else if (g_shm && id >= 0) lock_unwait(&g_shm->locks[id], getpid(), ot_my_tid());
    return rc;
}

int ot_mutex_unlock(int id, pthread_mutex_t *m)
{
    ot_lock_released(id);
    return pthread_mutex_unlock(m);
}

/* ---------- mode manager side ---------- */

void ot_mode_define(int mode, const char *name, int is_safe)
{
    if (ot_attach() == -1 || mode < 0 || mode >= OT_MAX_MODES) return;
    strncpy(g_shm->mode.names[mode], name, OT_MODE_NAME - 1);
    if (is_safe) g_shm->mode.safe_mode = (uint32_t)mode;
}

void ot_mode_set(int mode)
{
    if (ot_attach() == -1 || mode < 0 || mode >= OT_MAX_MODES) return;
    ot_mode_t *m = &g_shm->mode;
    if (m->mode == (uint32_t)mode && m->seq) return;
    m->since_ns = ot_now_ns();
    __atomic_store_n(&m->mode, (uint32_t)mode, __ATOMIC_RELEASE);
    __atomic_add_fetch(&m->seq, 1, __ATOMIC_RELEASE);
}

void ot_power_set(int eclipse)
{
    if (ot_attach() == -1) return;
    ot_mode_t *m = &g_shm->mode;
    if (m->power == (eclipse ? 1 : 0) && m->power_since_ns) return;
    m->power_since_ns = ot_now_ns();
    __atomic_store_n(&m->power, eclipse ? 1 : 0, __ATOMIC_RELEASE);
}

void ot_orbit_define(uint64_t pass_centre_ns, uint64_t period_ns)
{
    if (ot_attach() == -1) return;
    g_shm->mode.orbit_epoch_ns = pass_centre_ns;
    __atomic_store_n(&g_shm->mode.orbit_period_ns, period_ns, __ATOMIC_RELEASE);
}

int ot_mode_request(char *why, int len)
{
    if (ot_attach() == -1) return 0;
    ot_mode_t *m = &g_shm->mode;
    uint32_t r = __atomic_load_n(&m->request_seq, __ATOMIC_ACQUIRE);
    if (r == m->ack_seq) return 0;
    if (why && len > 0) snprintf(why, (size_t)len, "%s", m->request_why);
    __atomic_store_n(&m->ack_seq, r, __ATOMIC_RELEASE);
    return 1;
}

void ot_wdt_define(int task_handle, uint64_t timeout_ns)
{
    if (ot_attach() == -1) return;
    g_shm->mode.wdt_timeout_ns = timeout_ns;
    __atomic_store_n(&g_shm->mode.wdt_task, task_handle, __ATOMIC_RELEASE);
}
