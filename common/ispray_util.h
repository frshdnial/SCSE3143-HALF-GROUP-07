/* ispray_util.h - small helpers shared by every module (header-only). */
#ifndef ISPRAY_UTIL_H
#define ISPRAY_UTIL_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <sched.h>
#include "ispray_common.h"

static inline uint64_t ispray_now_ns(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
static inline void ispray_sleep_ms(int ms) {
    struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&t, NULL);
}
static inline int ispray_set_prio(int prio) {
    struct sched_param sp = { .sched_priority = prio };
    return pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
}
/* Set OS thread name so QNX System Profiler / View Profiler and pidin display exact thread names */
static inline void ispray_set_name(const char *name) {
    if (!name) return;
#ifdef __QNXNTO__
    (void)pthread_setname_np(pthread_self(), name);
#else
    char buf[16];
    snprintf(buf, sizeof buf, "%.15s", name);
    (void)pthread_setname_np(pthread_self(), buf);
#endif
}
/* create a SCHED_FIFO thread; falls back to the default policy (with a warning) if not permitted */
static inline int ispray_spawn(pthread_t *t, void *(*fn)(void *), void *arg, int prio) {
    pthread_attr_t at; struct sched_param sp = { .sched_priority = prio };
    pthread_attr_init(&at);
    pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&at, SCHED_FIFO); pthread_attr_setschedparam(&at, &sp);
    int rc = pthread_create(t, &at, fn, arg);
    pthread_attr_destroy(&at);
    if (rc != 0) {
        static volatile int warned;
        if (!warned) { warned = 1; fprintf(stderr, "ispray: warning: SCHED_FIFO not granted (run as root); using default policy\n"); }
        rc = pthread_create(t, NULL, fn, arg);
    }
    return rc;
}
/* mutex with optional priority inheritance (the QNX resolution for priority inversion) */
static inline int ispray_mutex_init(pthread_mutex_t *m, int use_pi) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a);
    pthread_mutexattr_setprotocol(&a, use_pi ? PTHREAD_PRIO_INHERIT : PTHREAD_PRIO_NONE);
    int rc = pthread_mutex_init(m, &a); pthread_mutexattr_destroy(&a); return rc;
}
#define ATOMIC_SET(p, v)  __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
#define ATOMIC_GET(p)     __atomic_load_n((p), __ATOMIC_SEQ_CST)

/* System Profiler user markers -> they show up as user events inside the .kev trace (QNX only).
 * ON by default in common.mk (build with `make ISPRAY_TRACE=0` to switch off). If <sys/trace.h> is missing the
 * macros silently become no-ops, so the build can never break because of tracing.
 *
 * Marker codes (so you can find them in the profiler's event list):
 *    0 process / mode banner      1 hydraulic fault pulse     2 actuator output applied   3 watchdog FAIL-SAFE engaged
 *    4 sensor blocked on mutex    5 TORN READ (race)          6 watchdog FAIL-SAFE released
 *   10 demo timeline step         11 cpu_hog start            12 cpu_hog end              13 selftest step
 *   20 broker REJECT              21 broker client disconnect */
#if defined(__QNXNTO__) && defined(ISPRAY_TRACE)
#  if defined(__has_include)
#    if __has_include(<sys/trace.h>)
#      define ISPRAY_HAVE_TRACE 1
#    endif
#  else
#    define ISPRAY_HAVE_TRACE 1
#  endif
#endif
#ifdef ISPRAY_HAVE_TRACE
#include <sys/trace.h>
#define TRACE_MARK(n, s)  TraceEvent(_NTO_TRACE_INSERTUSRSTREVENT, _NTO_TRACE_USERFIRST + (n), (s))
#define TRACE_MARKF(n, ...) do { char tm_buf_[72]; snprintf(tm_buf_, sizeof tm_buf_, __VA_ARGS__); TRACE_MARK((n), tm_buf_); } while (0)
#else
#define TRACE_MARK(n, s)    ((void)0)
#define TRACE_MARKF(n, ...) ((void)0)
#endif

/* running min / mean / max */
typedef struct { double min, max, sum; long n; } lat_t;
static inline void lat_reset(lat_t *l) { l->min = 1e18; l->max = 0; l->sum = 0; l->n = 0; }
static inline void lat_add(lat_t *l, double v) { if (v < l->min) l->min = v; if (v > l->max) l->max = v; l->sum += v; l->n++; }
static inline double lat_mean(const lat_t *l) { return l->n ? l->sum / l->n : 0.0; }
#endif
