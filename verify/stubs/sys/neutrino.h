/* verify stub: QNX kernel call used by actuate.c. Body is in model.c. */
#ifndef VSTUB_NEUTRINO_H
#define VSTUB_NEUTRINO_H
#include "../sched.h"
int SchedSet(int pid, int tid, int policy, const struct sched_param *param);
int SchedGet(int pid, int tid, struct sched_param *param);
#endif
