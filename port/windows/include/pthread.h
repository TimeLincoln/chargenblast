#ifndef OS_PTHREAD_H
#define OS_PTHREAD_H
#include <signal.h>
typedef uintptr_t os_thread;
#define pthread_t os_thread
OS int os_thread_create(os_thread *, const void *, void *(*)(void *), void *), os_kill(os_thread, int), os_thread_join(os_thread, void **);
OS os_thread os_self(void);
#define pthread_create os_thread_create
#define pthread_kill os_kill
#define pthread_self os_self
#define pthread_join os_thread_join
/* locks and conditions: Windows' slim ones, which start as zeroes */
typedef struct { void *p; } pthread_mutex_t;
typedef struct { void *p; } pthread_cond_t;
typedef struct { int protocol; } pthread_mutexattr_t;
#define PTHREAD_MUTEX_INITIALIZER {0}
#define PTHREAD_COND_INITIALIZER {0}
#define PTHREAD_PRIO_INHERIT 1
OS int os_mutex_lock(pthread_mutex_t *), os_mutex_unlock(pthread_mutex_t *), os_mutex_trylock(pthread_mutex_t *);
OS int os_cond_wait(pthread_cond_t *, pthread_mutex_t *), os_cond_signal(pthread_cond_t *);
#define pthread_mutex_lock os_mutex_lock
#define pthread_mutex_unlock os_mutex_unlock
#define pthread_mutex_trylock os_mutex_trylock
#define pthread_cond_wait os_cond_wait
#define pthread_cond_signal os_cond_signal
#define pthread_mutex_init(m, a) ((void)(a), (m)->p = 0, 0)
#define pthread_mutexattr_init(a) ((a)->protocol = 0)
#define pthread_mutexattr_setprotocol(a, p) ((a)->protocol = (p))
#define pthread_mutexattr_destroy(a) ((void)(a), 0)
#endif
