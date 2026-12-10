/* procinfo.c - thread state and CPU time of any thread, through QNX procfs. */
#include "orbitraced.h"

#include <devctl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <time.h>
#include <unistd.h>

static int open_ctl(int pid)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/ctl", pid);
    int fd = open(path, O_RDONLY);
    if (fd == -1) {
        snprintf(path, sizeof(path), "/proc/%d/as", pid);
        fd = open(path, O_RDONLY);
    }
    return fd;
}

uint64_t thr_cpu_ns(int pid, int tid)
{
    clockid_t id = ClockId(pid, tid);
    struct timespec ts;
    if (id == -1 || clock_gettime(id, &ts) == -1) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

int proc_name(int pid, char *buf, int len)
{
    char path[64], exe[256];
    snprintf(path, sizeof(path), "/proc/%d/exefile", pid);
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(buf, len, "pid%d", pid); return -1; }
    size_t n = fread(exe, 1, sizeof(exe) - 1, f);
    fclose(f);
    exe[n] = 0;
    char *nl = strchr(exe, '\n'); if (nl) *nl = 0;
    char *base = strrchr(exe, '/');
    snprintf(buf, len, "%s", base ? base + 1 : exe);
    return 0;
}

/* Name from the liborbitrace thread table if the thread registered one. */
void thr_label(int pid, int tid, char *buf, int len)
{
    for (int i = 0; i < OT_MAX_THREADS; i++) {
        ot_thread_t *th = &g.shm->threads[i];
        if (th->active == 1 && th->pid == pid && th->tid == tid) {
            snprintf(buf, len, "%s", th->name);
            return;
        }
    }
    char pn[OT_NAME_LEN];
    proc_name(pid, pn, sizeof(pn));
    snprintf(buf, len, "%s/%d", pn, tid);
}

/* raw_status, if given, must point to a procfs_status. */
int thr_status(int pid, int tid, thr_t *out, void *raw_status)
{
    int fd = open_ctl(pid);
    if (fd == -1) return -1;
    procfs_status st;
    memset(&st, 0, sizeof(st));
    st.tid = tid;
    int rc = devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof(st), NULL);
    close(fd);
    if (rc != EOK || (int)st.tid != tid) return -1;
    if (out) {
        out->pid = pid; out->tid = tid;
        out->prio = st.priority; out->real_prio = st.real_priority;
        out->policy = st.policy; out->state = st.state; out->last_cpu = st.last_cpu;
    }
    if (raw_status) memcpy(raw_status, &st, sizeof(st));
    return 0;
}

/* Every thread in the system with its state, priority and CPU time. */
int snap_take(snap_t *s)
{
    s->n = 0;
    DIR *d = opendir("/proc");
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) && s->n < OTD_MAXTHR) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (*end || pid <= 1) continue;          /* skip non-pids and procnto */
        int fd = open_ctl((int)pid);
        if (fd == -1) continue;
        char pname[OT_NAME_LEN];
        proc_name((int)pid, pname, sizeof(pname));
        for (int tid = 1; s->n < OTD_MAXTHR; ) {
            procfs_status st;
            memset(&st, 0, sizeof(st));
            st.tid = tid;
            if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof(st), NULL) != EOK) break;
            thr_t *t = &s->t[s->n++];
            t->pid = (int)pid; t->tid = (int)st.tid;
            t->prio = st.priority; t->real_prio = st.real_priority;
            t->policy = st.policy; t->state = st.state; t->last_cpu = st.last_cpu;
            t->cpu_ns = thr_cpu_ns(t->pid, t->tid);
            snprintf(t->name, sizeof(t->name), "%s", pname);
            tid = (int)st.tid + 1;
        }
        close(fd);
    }
    closedir(d);
    return s->n;
}
