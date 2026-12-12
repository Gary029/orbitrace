/*
 * orbitrace_cfs.h - Orbitrace hooks for NASA cFS (cFE performance markers + OSAL mutexes).
 *
 * Compiled in only when the cFS arch build defines ORBITRACE (see orbitrace_cfs.cmake).
 * Every hook is a no-op unless the Orbitrace shared-memory region already exists when
 * the hook first runs, so a cFS image built with -DORBITRACE still runs without orbitraced.
 */
#ifndef ORBITRACE_CFS_H
#define ORBITRACE_CFS_H

#include <pthread.h>
#include <stdint.h>

/* Called at the top of CFE_ES_PerfLogAdd(): exit_flag 0 = PerfLogEntry, 1 = PerfLogExit. */
void OT_CFS_PerfHook(uint32_t marker, uint32_t exit_flag);

/* OSAL posix mutex hooks. slot is the OSAL mutex table index (0..OS_MAX_MUTEXES-1). */
void OT_CFS_MutexCreated(uint32_t slot, const char *name);
void OT_CFS_MutexDeleted(uint32_t slot);
int  OT_CFS_MutexLock(uint32_t slot, pthread_mutex_t *m);   /* returns pthread_mutex_lock rc */
int  OT_CFS_MutexUnlock(uint32_t slot, pthread_mutex_t *m); /* returns pthread_mutex_unlock rc */

#endif
