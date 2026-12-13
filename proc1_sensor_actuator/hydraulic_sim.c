/* hydraulic_sim.c - Member 1: hydraulic plant + electromechanical fault detection (FR1/FR2).
 * Periodic activation = POSIX timer (CLOCK_MONOTONIC) -> QNX pulse, exactly like sensor_node. */
#include "hydraulic_sim.h"
#include "actuator_ctrl.h"
#include "ispray_util.h"
#include <stdlib.h>
#include <math.h>
#include <errno.h>
#include <unistd.h>

static pthread_t th;
static int chid = -1, self_coid = -1, act_coid = -1;
static timer_t tid;
static volatile int running;
static pthread_mutex_t rdy_m = PTHREAD_MUTEX_INITIALIZER, mtx;
static pthread_cond_t  rdy_c = PTHREAD_COND_INITIALIZER;
static int ready;
static hyd_sample_t latest;
static hyd_stats_t st;
static volatile int fault_code, fault_left;
static unsigned rng = 777;

static float urand(void) { return (float)rand_r(&rng) / (float)RAND_MAX; }
static float gauss(void) { float a = 0; for (int i = 0; i < 12; i++) a += urand(); return a - 6.0f; }

static void *hyd_thread(void *arg) {
    (void)arg;
    ispray_set_name("hydraulic_sim");
    ispray_set_prio(PRIO_HYDRAULIC);
    chid = ChannelCreate(0);
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev; memset(&ev, 0, sizeof ev);
    SIGEV_PULSE_INIT(&ev, self_coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_TIMER, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) != 0) { perror("hyd timer_create"); return NULL; }
    long long per_ns = (long long)HYD_PERIOD_MS * 1000000LL;
    struct itimerspec its;
    its.it_value.tv_sec = per_ns / 1000000000LL; its.it_value.tv_nsec = per_ns % 1000000000LL; its.it_interval = its.it_value;
    uint64_t t0 = ispray_now_ns();
    timer_settime(tid, 0, &its, NULL);
    pthread_mutex_lock(&rdy_m); ready = 1; pthread_cond_signal(&rdy_c); pthread_mutex_unlock(&rdy_m);

    float p = 2.0f, tank = 80.0f, cur = 0.3f;
    int bad = 0, ok = 0, latched = 0; long k = 0;

    for (;;) {
        struct _pulse pl;
        int rc = MsgReceive(chid, &pl, sizeof pl, NULL);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (rc != 0) continue;
        if (pl.code == PULSE_STOP || !running) break;
        if (pl.code != PULSE_TIMER) continue;
        uint64_t tw = ispray_now_ns();
        double late_us = ((double)tw - (double)(t0 + (uint64_t)(k + 1) * (uint64_t)per_ns)) / 1000.0;
        if (late_us < 0) late_us = 0;

        /* ---- plant: reacts to the actuator outputs (written lock-free by actuator/watchdog) ---- */
        int fs     = ATOMIC_GET(&g_act_out.failsafe);
        int motor  = ATOMIC_GET(&g_act_out.motor_on) && !fs;
        int relief = ATOMIC_GET(&g_act_out.relief_open) || fs;
        int spray  = motor && ATOMIC_GET(&g_act_out.sprayer_mask) != 0;
        float target = motor ? 70.0f : 2.0f, kk = 0.15f;
        if (relief) { target = 0.0f; kk = 0.6f; }
        p += (target - p) * kk + 0.3f * gauss();
        tank += spray ? -0.05f : 0.3f; if (tank > 95.0f) tank = 95.0f;
        cur = (motor ? 6.0f + 0.04f * p : 0.3f) + 0.1f * gauss();
        if (fault_left > 0) {                                  /* injected electromechanical fault */
            switch (fault_code) {
            case HYD_OVERPRESSURE: p += 25.0f;   break;       /* blocked nozzle / stuck valve */
            case HYD_TANK_LOW:     tank -= 8.0f; break;       /* leak / dry run */
            case HYD_OVERCURRENT:  cur += 16.0f; break;       /* winding short / seized pump */
            default: break;
            }
            fault_left--;
        }
        if (p < 0) { p = 0; }
        if (tank < 0) { tank = 0; }
        if (cur < 0) { cur = 0; }

        pthread_mutex_lock(&mtx);
        latest.t_ns = tw; latest.pressure_bar = p; latest.tank_pct = tank; latest.current_a = cur;
        latest.motor = (uint8_t)motor; latest.relief = (uint8_t)relief; latest.spraying = (uint8_t)spray;
        pthread_mutex_unlock(&mtx);

        /* ---- FR2 detection: debounced (2 samples), latched until 3 clean samples ---- */
        int breach = p > HYD_PRESSURE_MAX_BAR ? HYD_OVERPRESSURE : tank < HYD_TANK_MIN_PCT ? HYD_TANK_LOW :
                     cur > HYD_CURRENT_MAX_A ? HYD_OVERCURRENT : HYD_OK;
        if (breach) { bad++; ok = 0; } else { ok++; bad = 0; }
        if (!latched && bad >= 2) {
            latched = 1; st.last_fault_ns = ispray_now_ns(); st.last_fault_code = breach;
            if (act_coid >= 0 && MsgSendPulse(act_coid, PRIO_ACTUATOR, PULSE_FAULT, breach) == 0) st.faults_sent++;
            TRACE_MARK(1, "hyd fault pulse sent");
        }
        if (latched && ok >= 3) latched = 0;

        double exec_us = (double)(ispray_now_ns() - tw) / 1000.0;
        st.samples++;
        if (exec_us > st.exec_max_us) st.exec_max_us = exec_us;
        if (late_us > st.late_max_us) st.late_max_us = late_us;
        if ((late_us + exec_us) / 1000.0 > HYD_DEADLINE_MS) st.deadline_misses++;
        k++;
    }
    timer_delete(tid);
    ConnectDetach(self_coid);
    ChannelDestroy(chid);
    return NULL;
}

int hyd_init(unsigned seed) {
    memset(&st, 0, sizeof st); memset(&latest, 0, sizeof latest);
    latest.pressure_bar = 2.0f; latest.tank_pct = 80.0f; latest.current_a = 0.3f;
    fault_left = 0; ready = 0; rng = seed ? seed : 777;
    return ispray_mutex_init(&mtx, 1);
}
int hyd_set_fault_target(int coid) { act_coid = coid; return 0; }
int hyd_start(void) {
    running = 1;
    if (ispray_spawn(&th, hyd_thread, NULL, PRIO_HYDRAULIC) != 0) return -1;
    pthread_mutex_lock(&rdy_m); while (!ready) pthread_cond_wait(&rdy_c, &rdy_m); pthread_mutex_unlock(&rdy_m);
    return 0;
}
void hyd_stop(void) {
    running = 0;
    if (self_coid >= 0) MsgSendPulse(self_coid, PRIO_HYDRAULIC, PULSE_STOP, 0);
    pthread_join(th, NULL);
}
void hyd_get_latest(hyd_sample_t *o) { pthread_mutex_lock(&mtx); *o = latest; pthread_mutex_unlock(&mtx); }
void hyd_inject_fault(int code, int n) { fault_code = code; fault_left = n; }
void hyd_get_stats(hyd_stats_t *o) { *o = st; }
void hyd_print_stats(FILE *f) {
    fprintf(f, "---- hydraulic_sim statistics ----\n");
    fprintf(f, "samples=%ld faults_sent=%ld exec max=%.1f us wake lateness max=%.1f us deadline misses (D=%d ms)=%ld\n",
            st.samples, st.faults_sent, st.exec_max_us, st.late_max_us, HYD_DEADLINE_MS, st.deadline_misses);
}
