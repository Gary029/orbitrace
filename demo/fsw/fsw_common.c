#include "fsw.h"
#include "orbitrace.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

fsw_ctl_t *fsw_map(int create)
{
    int fd = shm_open(FSW_SHM_NAME, O_RDWR | (create ? O_CREAT : 0), 0666);
    if (fd == -1) return NULL;
    if (create && ftruncate(fd, sizeof(fsw_ctl_t)) == -1) { close(fd); return NULL; }
    void *p = mmap(NULL, sizeof(fsw_ctl_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return NULL;
    fsw_ctl_t *c = p;
    if (create) {
        memset(c, 0, sizeof(*c));
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_setpshared(&a, PTHREAD_PROCESS_SHARED);
        /* No priority inheritance, on purpose: the Pathfinder configuration. */
        pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_NONE);
        pthread_mutex_init(&c->store_lock, &a);
        pthread_mutexattr_destroy(&a);
        c->mode = MODE_NOMINAL;
        __atomic_store_n(&c->magic, FSW_MAGIC, __ATOMIC_RELEASE);
    }
    return c;
}

int fsw_fault_active(fsw_ctl_t *c, int fault)
{
    if (c->fault != fault) return 0;
    uint64_t now = ot_now_ns();
    return now >= c->fault_start_ns && now < c->fault_until_ns;
}

int fsw_task_setup(const char *name, int prio, int policy)
{
    if (ot_pin_cpu(FSW_CPU) == -1) perror("runmask");
    if (ot_set_prio(policy, prio) == -1) perror("setprio");
    if (ot_attach() == -1) { fprintf(stderr, "%s: orbitraced not running\n", name); return -1; }
    ot_thread_name(name);
    return 0;
}
