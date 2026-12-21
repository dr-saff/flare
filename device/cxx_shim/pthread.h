/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* A minimal, single-threaded stand-in for <pthread.h>: the JieLi AC79 SDK's bundled libc++ (include_lib/c++)
 * is a real, otherwise-complete LLVM libc++, but it's configured (__config's baked-in _LIBCPP_HAS_THREAD_API_
 * PTHREAD, not overridable from the command line: it's an unconditional #define, not an #ifndef) to route
 * <atomic>'s (pulled in by <memory>, pulled in by <algorithm> -- needed unconditionally for std::min/max/sort
 * etc. regardless of whether shared_ptr is ever used) internal locking through real pthreads. The SDK's own
 * pthread.h (include_lib/c++/simple_pthread/) is a FreeRTOS-backed implementation -- real concurrency support
 * this app has no use for and doesn't want the dependency weight of. This app is single-threaded (one core,
 * no RTOS, no actual thread/mutex/condvar/once use anywhere in the vendored Mutable Instruments sources or
 * this app's own code -- grepped for); these are trivial, correct-for-one-thread bodies for the functions
 * __threading_support's non-template wrapper functions need to type-check and link, not a real implementation.
 *
 * newlib's own sys/types.h (pulled in ahead of this file via <chrono>'s transitive includes) already declares
 * the real pthread_mutex_t/pthread_cond_t/pthread_once_t/pthread_t/pthread_key_t/pthread_mutexattr_t types and
 * PTHREAD_MUTEX_RECURSIVE once _POSIX_THREADS is defined (passed on the compiler command line, not here --
 * command-line defines land before the first header is ever parsed, which matters because <chrono> pulls in
 * these headers before this file gets a turn). Don't redeclare any of that; just fill in what's missing: the
 * two INITIALIZER constants (newlib doesn't define either) and the function surface.
 *
 * -D_LIBCPP_NO_NATIVE_SEMAPHORES (passed alongside this) skips needing a <semaphore.h> shim too.
 * -D_POSIX_THREADS=1 -D_POSIX_TIMERS=1 (passed alongside this) unlock sys/types.h's pthread_* types above and
 * sched.h/time.h's sched_yield()/nanosleep() declarations, which __threading_support also calls directly. */
#pragma once

#define PTHREAD_MUTEX_INITIALIZER 0
#define PTHREAD_COND_INITIALIZER 0
#define PTHREAD_ONCE_INIT { 0, 0 }

#ifdef __cplusplus
extern "C" {
#endif

static inline int pthread_mutexattr_init(pthread_mutexattr_t *a) { (void)a; return 0; }
static inline int pthread_mutexattr_settype(pthread_mutexattr_t *a, int t) { (void)a; (void)t; return 0; }
static inline int pthread_mutexattr_destroy(pthread_mutexattr_t *a) { (void)a; return 0; }
static inline int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) { (void)m; (void)a; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m) { (void)m; return 0; } /* one thread: never contended */
static inline int pthread_mutex_trylock(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }

static inline int pthread_cond_signal(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { (void)c; (void)m; return 0; }
static inline int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const void *ts) { (void)c; (void)m; (void)ts; return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }

static inline int pthread_once(pthread_once_t *flag, void (*init_routine)(void)) {
    if (!flag->init_executed) { flag->init_executed = 1; init_routine(); }
    return 0;
}

static inline int pthread_create(pthread_t *t, const void *attr, void *(*fn)(void *), void *arg) {
    (void)t; (void)attr; (void)fn; (void)arg; return -1; /* never actually called: no code here spawns threads */
}
static inline pthread_t pthread_self(void) { return 0; }
static inline int pthread_join(pthread_t t, void **ret) { (void)t; (void)ret; return 0; }
static inline int pthread_detach(pthread_t t) { (void)t; return 0; }

static inline int pthread_key_create(pthread_key_t *key, void (*destructor)(void *)) { (void)key; (void)destructor; return 0; }
static inline void *pthread_getspecific(pthread_key_t key) { (void)key; return 0; }
static inline int pthread_setspecific(pthread_key_t key, const void *val) { (void)key; (void)val; return 0; }

#ifdef __cplusplus
}
#endif
