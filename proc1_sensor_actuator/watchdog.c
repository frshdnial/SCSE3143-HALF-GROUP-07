/* watchdog.c - Member 2: liveness monitor (highest priority, SCHED_FIFO 62).
 * Every 100 ms it checks that the sensor thread, the hydraulic thread and the actuator thread keep
 * making progress (counters / heartbeat).  If any of them goes stale it forces the FAIL-SAFE state
 * directly in the output registers (motor off, sprayers off, relief valve open) WITHOUT going through
 * the actuator thread - that thread may be exactly what is stuck.  FAIL-SAFE is released after five
 * consecutive healthy periods. */
#include "actuator_ctrl.h"
#include "sensor_node.h"
#include "hydraulic_sim.h"
#include "ispray_util.h"
#include <unistd.h>

static pthread_t th; static volatile int run;
static long trips_s, trips_a, trips_h; static double failsafe_ms;
static uint64_t t_start;

typedef struct { long last; uint64_t changed; int stale; } mon_t;

static int check(mon_t *m, long cnt, int timeout_ms, const char *name, long *trips, uint64_t now) {
    if (cnt != m->last) {
        m->last = cnt; m->changed = now;
        if (m->stale) { m->stale = 0; printf("[watchdog] t=+%7.1f ms %s alive again\n", (double)(now - t_start) / 1e6, name); }
    } else if (!m->stale && (now - m->changed) / 1000000ull > (uint64_t)timeout_ms) {
        m->stale = 1; (*trips)++;
        printf("[watchdog] t=+%7.1f ms %s STALE for %.0f ms (limit %d ms)\n", (double)(now - t_start) / 1e6, name, (double)(now - m->changed) / 1e6, timeout_ms);
    }
    return m->stale;
}

static void *wd_thread(void *a) {
    (void)a;
    ispray_set_name("watchdog");
    ispray_set_prio(PRIO_WATCHDOG);
    mon_t ms = {0}, ma = {0}, mh = {0};
    uint64_t now = ispray_now_ns(); ms.changed = ma.changed = mh.changed = now; t_start = now;
    struct timespec next; clock_gettime(CLOCK_MONOTONIC, &next);
    int healthy = 0, engaged = 0; uint64_t engaged_at = 0;
    while (run) {
        next.tv_nsec += WDOG_PERIOD_MS * 1000000L; while (next.tv_nsec >= 1000000000L) { next.tv_sec++; next.tv_nsec -= 1000000000L; }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        now = ispray_now_ns();
        sensor_stats_t s; sensor_get_stats(&s); hyd_stats_t h; hyd_get_stats(&h);
        int bad = 0;
        bad |= check(&ms, s.samples, WDOG_SENSOR_TIMEOUT_MS, "sensor_node thread", &trips_s, now);
        bad |= check(&mh, h.samples, WDOG_HYD_TIMEOUT_MS, "hydraulic thread", &trips_h, now);
        bad |= check(&ma, actuator_get_heartbeat(), WDOG_ACT_TIMEOUT_MS, "actuator_ctrl thread", &trips_a, now);
        if (bad) {
            healthy = 0;
            if (!engaged) {                                  /* hard cut-off, lock-free */
                engaged = 1; engaged_at = now;
                ATOMIC_SET(&g_act_out.failsafe, 1); ATOMIC_SET(&g_act_out.motor_on, 0); ATOMIC_SET(&g_act_out.sprayer_mask, 0u);
                printf("[watchdog] t=+%7.1f ms FAIL-SAFE ENGAGED: motor off, sprayers off, relief valve open\n", (double)(now - t_start) / 1e6);
                TRACE_MARK(3, "watchdog failsafe engaged");
            }
        } else if (engaged && ++healthy >= 5) {
            engaged = 0; ATOMIC_SET(&g_act_out.failsafe, 0); failsafe_ms += (double)(now - engaged_at) / 1e6;
            printf("[watchdog] t=+%7.1f ms FAIL-SAFE released after %.0f ms\n", (double)(now - t_start) / 1e6, (double)(now - engaged_at) / 1e6);
            TRACE_MARK(6, "watchdog failsafe released");
        }
    }
    if (engaged) { failsafe_ms += (double)(ispray_now_ns() - engaged_at) / 1e6; ATOMIC_SET(&g_act_out.failsafe, 0); }
    return NULL;
}
int  watchdog_start(int prio) { run = 1; trips_s = trips_a = trips_h = 0; failsafe_ms = 0; return ispray_spawn(&th, wd_thread, NULL, prio > 0 ? prio : PRIO_WATCHDOG); }
void watchdog_stop(void) { run = 0; pthread_join(th, NULL); }
void watchdog_get(long *s, long *a, long *h, double *fs) { *s = trips_s; *a = trips_a; *h = trips_h; *fs = failsafe_ms; }
void watchdog_print(FILE *f) {
    fprintf(f, "---- watchdog ----\ntrips: sensor=%ld actuator=%ld hydraulic=%ld   time in FAIL-SAFE: %.0f ms\n", trips_s, trips_a, trips_h, failsafe_ms);
}
