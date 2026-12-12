/* verify stub: single-threaded model of the few pthread pieces actuate.c touches.
 * pthread_mutex_lock asserts the mutex is not already held (a self-deadlock check). */
#ifndef VSTUB_PTHREAD_H
#define VSTUB_PTHREAD_H
#include <stddef.h>
#include "sched.h"
#include "time.h"
typedef struct { int locked; } pthread_mutex_t;
typedef struct { int unused; } pthread_cond_t;
typedef unsigned long pthread_t;
#define PTHREAD_MUTEX_INITIALIZER { 0 }
int pthread_mutex_lock(pthread_mutex_t *m);
int pthread_mutex_unlock(pthread_mutex_t *m);
/* CBMC 5.12 has no model of the GCC __atomic builtins; the model is single-threaded. */
#define __atomic_add_fetch(p, v, o) (*(p) += (v))
#endif
