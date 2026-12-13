/* actuator_ctrl.c - Member 2: hard real-time actuator controller (FR3).
 *
 * Why two threads?  A QNX pulse can only be received with MsgReceive().  The dispatch thread (prio 61,
 * above the actuator) does nothing but timestamp the pulse and hand it over through a bounded event queue
 * (priority-inheritance mutex + condition variable).  The actuator_ctrl thread (prio 60) sleeps in
 * pthread_cond_timedwait() (50 ms timeout = heartbeat for the watchdog), runs the control law, logs the
 * Worst-Case Execution Time (WCET) and the end-to-end response time, and writes the output registers
 * with atomics - the safety path never takes a lock that a lower-priority thread could hold.
 * The ONLY lock on the anomaly path is the sensor mutex inside sensor_read_latest_win(): that is the
 * priority-inversion victim in the baseline run (use_pi = 0) and is protected by PTHREAD_PRIO_INHERIT
 * in the QNX resolution run (use_pi = 1). */
#include "actuator_ctrl.h"
#include "sensor_node.h"
#include "hydraulic_sim.h"
#include "ispray_util.h"
#include <stdlib.h>
#include <errno.h>
#include <unistd.h>

actuator_out_t g_act_out;

enum { EV_ANOMALY = 1, EV_FAULT, EV_CMD, EV_STOP };
typedef struct { int kind, a, b, c; uint64_t t_irq, t_origin; } aevent_t;
#define EQ 64
#define LOGMAX 4096

static actuator_cfg_t cfg;
static actuator_stats_t st;
static aevent_t evq[EQ]; static int eq_h, eq_t;
static pthread_mutex_t evm; static pthread_cond_t evc;
static pthread_t th_disp, th_act;
static int chid = -1, self_coid = -1;
static pthread_mutex_t rdy_m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t rdy_c = PTHREAD_COND_INITIALIZER; static int ready;
static uint64_t spray_until_ns, clear_since_ns, t_start_ns;
static double exec_sum, resp_sum; static long resp_n;
static struct { int kind; float exec_us, resp_us; } alog[LOGMAX]; static long alog_n;
static int printed;

static double since_ms(uint64_t t) { return (double)(t - t_start_ns) / 1e6; }

static void post(const aevent_t *e) {
    pthread_mutex_lock(&evm);
    int n = (eq_t + 1) % EQ;
    if (n != eq_h) { evq[eq_t] = *e; eq_t = n; } else st.dropped++;
    pthread_cond_signal(&evc);
    pthread_mutex_unlock(&evm);
}

/* ---------- dispatch thread: pulse -> event ---------- */
static void *dispatch_thread(void *a) {
    (void)a;
    ispray_set_name("act_dispatch");
    ispray_set_prio(cfg.dispatch_prio);
    chid = ChannelCreate(0);
    pthread_mutex_lock(&rdy_m); ready = 1; pthread_cond_signal(&rdy_c); pthread_mutex_unlock(&rdy_m);
    for (;;) {
        struct _pulse p;
        int rc = MsgReceive(chid, &p, sizeof p, NULL);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (rc != 0) continue;
        aevent_t e; memset(&e, 0, sizeof e);
        e.t_irq = ispray_now_ns();
        switch (p.code) {
        case PULSE_ANOMALY: { sensor_stats_t s; sensor_get_stats(&s); e.kind = EV_ANOMALY; e.a = p.value.sival_int; e.t_origin = s.last_anomaly_origin_ns; break; }
        case PULSE_FAULT:   { hyd_stats_t h;   hyd_get_stats(&h);     e.kind = EV_FAULT;   e.a = p.value.sival_int; e.t_origin = h.last_fault_ns; break; }
        case PULSE_STOP:    e.kind = EV_STOP; break;
        default: continue;
        }
        post(&e);
        if (e.kind == EV_STOP) break;
    }
    ChannelDestroy(chid);
    return NULL;
}

/* ---------- control law ---------- */
static void out_all_off(void) { ATOMIC_SET(&g_act_out.sprayer_mask, 0u); ATOMIC_SET(&g_act_out.motor_on, 0); }

static void handle(const aevent_t *e) {
    uint64_t tw = ispray_now_ns();
    int allowed = !ATOMIC_GET(&g_act_out.estop) && !ATOMIC_GET(&g_act_out.failsafe);
    const char *what = "?";
    switch (e->kind) {
    case EV_ANOMALY: {                                   /* PM threshold breach: start spraying */
        sensor_sample_t s; uint64_t t0 = ispray_now_ns();
        int torn = sensor_read_latest_win(&s, 0);        /* context read: takes the sensor mutex */
        double w = (double)(ispray_now_ns() - t0) / 1000.0; if (w > st.ctx_wait_max_us) st.ctx_wait_max_us = w;
        if (torn) st.torn_ctx++;
        if (allowed) {
            ATOMIC_SET(&g_act_out.motor_on, 1); ATOMIC_SET(&g_act_out.sprayer_mask, 1u);
            spray_until_ns = ispray_now_ns() + (uint64_t)cfg.spray_ms * 1000000ull;
        }
        st.anomalies++; what = allowed ? "ANOMALY -> SPRAY ON" : "ANOMALY (blocked by E-STOP/FAILSAFE)";
        break; }
    case EV_FAULT:                                       /* FR3: emergency motor shut-off + pressure relief */
        ATOMIC_SET(&g_act_out.motor_on, 0); ATOMIC_SET(&g_act_out.sprayer_mask, 0u);
        ATOMIC_SET(&g_act_out.relief_open, 1); ATOMIC_SET(&g_act_out.estop, 1);
        spray_until_ns = 0; clear_since_ns = 0; st.faults++; st.estops++; st.last_fault = e->a;
        what = e->a == HYD_OVERPRESSURE ? "FAULT overpressure -> E-STOP + relief valve open" :
               e->a == HYD_TANK_LOW ? "FAULT tank low -> E-STOP (dry-run protection)" : "FAULT over-current -> E-STOP";
        break;
    case EV_CMD:                                         /* authorised command that came through the broker */
        st.cmds++;
        if (e->a == CMD_SPRAY_ON && allowed) {
            ATOMIC_SET(&g_act_out.motor_on, 1); ATOMIC_SET(&g_act_out.sprayer_mask, e->b ? (unsigned)e->b : 1u);
            spray_until_ns = ispray_now_ns() + (uint64_t)(e->c > 0 ? e->c : cfg.spray_ms) * 1000000ull; what = "CMD spray on (planner)";
        } else if (e->a == CMD_SPRAY_OFF) { out_all_off(); spray_until_ns = 0; what = "CMD spray off"; }
        else if (e->a == CMD_RESET_ESTOP) { what = "CMD reset e-stop (handled by auto-recovery)"; }
        else { st.cmd_rejected++; what = "CMD rejected (E-STOP/FAILSAFE active)"; }
        break;
    }
    uint64_t td = ispray_now_ns();
    double exec = (double)(td - tw) / 1000.0;
    double resp = (double)(td - (e->t_origin ? e->t_origin : e->t_irq)) / 1000.0;
    double wake = (double)(tw - e->t_irq) / 1000.0;
    st.events++; exec_sum += exec; st.exec_mean_us = exec_sum / st.events;
    if (exec > st.exec_max_us) st.exec_max_us = exec;
    if (wake > st.wake_max_us) st.wake_max_us = wake;
    if (e->kind == EV_ANOMALY || e->kind == EV_FAULT) {
        resp_sum += resp; resp_n++; st.resp_mean_us = resp_sum / resp_n;
        if (e->kind == EV_ANOMALY && resp > st.anomaly_resp_max_us) st.anomaly_resp_max_us = resp;
        if (e->kind == EV_FAULT && resp > st.fault_resp_max_us) st.fault_resp_max_us = resp;
        int miss = resp > ACTUATOR_DEADLINE_MS * 1000.0;
        if (miss) st.deadline_misses++;
        if (printed < 40) { printed++; printf("[actuator] t=+%7.1f ms %-48s exec=%6.0f us  resp=%8.0f us%s\n", since_ms(tw), what, exec, resp, miss ? "  ** DEADLINE MISS **" : ""); }
    } else if (printed < 40) { printed++; printf("[actuator] t=+%7.1f ms %s\n", since_ms(tw), what); }
    if (alog_n < LOGMAX) { alog[alog_n].kind = e->kind; alog[alog_n].exec_us = (float)exec; alog[alog_n].resp_us = (float)resp; alog_n++; }
    TRACE_MARK(2, "actuator output applied");
}

static void housekeeping(void) {
    uint64_t t = ispray_now_ns();
    if (spray_until_ns && t > spray_until_ns) {
        ATOMIC_SET(&g_act_out.sprayer_mask, 0u); if (!ATOMIC_GET(&g_act_out.estop)) ATOMIC_SET(&g_act_out.motor_on, 0);
        spray_until_ns = 0;
    }
    if (ATOMIC_GET(&g_act_out.failsafe)) spray_until_ns = 0;
    if (ATOMIC_GET(&g_act_out.estop)) {                  /* auto-clear once the plant is back inside its limits */
        hyd_sample_t h; hyd_get_latest(&h);
        int ok = h.pressure_bar < 0.8f * HYD_PRESSURE_MAX_BAR && h.tank_pct > 1.2f * HYD_TANK_MIN_PCT && h.current_a < 0.8f * HYD_CURRENT_MAX_A;
        if (!ok) clear_since_ns = 0;
        else if (!clear_since_ns) clear_since_ns = t;
        else if (t - clear_since_ns > (uint64_t)cfg.recover_ms * 1000000ull) {
            ATOMIC_SET(&g_act_out.estop, 0); ATOMIC_SET(&g_act_out.relief_open, 0); clear_since_ns = 0; st.recoveries++;
            if (printed < 40) { printed++; printf("[actuator] t=+%7.1f ms E-STOP cleared: hydraulics inside limits for %d ms\n", since_ms(t), cfg.recover_ms); }
        }
    }
}

/* ---------- actuator_ctrl thread ---------- */
static void *actuator_thread(void *a) {
    (void)a;
    ispray_set_name("actuator_ctrl");
    ispray_set_prio(cfg.prio);
    for (;;) {
        aevent_t e; int have = 0;
        pthread_mutex_lock(&evm);
        if (eq_h == eq_t) {                              /* wait for work, wake at least every 50 ms (heartbeat) */
            struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
            ts.tv_nsec += 50 * 1000000L; if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&evc, &evm, &ts);
        }
        if (eq_h != eq_t) { e = evq[eq_h]; eq_h = (eq_h + 1) % EQ; have = 1; }
        pthread_mutex_unlock(&evm);
        __atomic_add_fetch(&st.heartbeat, 1, __ATOMIC_SEQ_CST);
        if (have) { if (e.kind == EV_STOP) break; handle(&e); }
        housekeeping();
    }
    return NULL;
}

/* ---------- public API ---------- */
int actuator_init(const actuator_cfg_t *c) {
    memset(&st, 0, sizeof st); memset((void *)&g_act_out, 0, sizeof g_act_out);
    cfg = *c;
    if (cfg.prio <= 0) cfg.prio = PRIO_ACTUATOR;
    if (cfg.dispatch_prio <= 0) cfg.dispatch_prio = PRIO_DISPATCH;
    if (cfg.spray_ms <= 0) cfg.spray_ms = 2000;
    if (cfg.recover_ms <= 0) cfg.recover_ms = 1000;
    eq_h = eq_t = 0; ready = 0; alog_n = 0; printed = 0; spray_until_ns = clear_since_ns = 0; exec_sum = resp_sum = 0; resp_n = 0;
    t_start_ns = ispray_now_ns();
    pthread_condattr_t ca; pthread_condattr_init(&ca); pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&evc, &ca); pthread_condattr_destroy(&ca);
    return ispray_mutex_init(&evm, cfg.use_pi);
}
int actuator_start(void) {
    if (ispray_spawn(&th_disp, dispatch_thread, NULL, cfg.dispatch_prio) != 0) return -1;
    pthread_mutex_lock(&rdy_m); while (!ready) pthread_cond_wait(&rdy_c, &rdy_m); pthread_mutex_unlock(&rdy_m);
    if (ispray_spawn(&th_act, actuator_thread, NULL, cfg.prio) != 0) return -1;
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    return self_coid;
}
void actuator_stop(void) {
    if (self_coid >= 0) MsgSendPulse(self_coid, cfg.dispatch_prio, PULSE_STOP, 0);
    pthread_join(th_disp, NULL); pthread_join(th_act, NULL);
}
void actuator_post_cmd(int cmd, int mask, int duration_ms) {
    aevent_t e; memset(&e, 0, sizeof e); e.kind = EV_CMD; e.a = cmd; e.b = mask; e.c = duration_ms; e.t_irq = ispray_now_ns();
    post(&e);
}
long actuator_get_heartbeat(void) { return __atomic_load_n(&st.heartbeat, __ATOMIC_SEQ_CST); }
void actuator_get_stats(actuator_stats_t *o) { *o = st; }
void actuator_print_stats(FILE *f) {
    fprintf(f, "---- actuator_ctrl statistics ----\n");
    fprintf(f, "config      : priority_inheritance=%d prio=%d (dispatch %d)  deadline D=%d ms (end-to-end)\n", cfg.use_pi, cfg.prio, cfg.dispatch_prio, ACTUATOR_DEADLINE_MS);
    fprintf(f, "events      : %ld (anomalies=%ld faults=%ld cmds=%ld rejected=%ld) e-stops=%ld recoveries=%ld dropped=%ld\n",
            st.events, st.anomalies, st.faults, st.cmds, st.cmd_rejected, st.estops, st.recoveries, st.dropped);
    fprintf(f, "WCET (exec) : mean=%.1f max=%.1f us   dispatch->wake latency max=%.1f us\n", st.exec_mean_us, st.exec_max_us, st.wake_max_us);
    fprintf(f, "response    : anomaly max=%.1f us  fault max=%.1f us  mean=%.1f us   DEADLINE MISSES=%ld\n",
            st.anomaly_resp_max_us, st.fault_resp_max_us, st.resp_mean_us, st.deadline_misses);
    fprintf(f, "context read: max wait on sensor mutex=%.1f us  torn context reads=%ld  heartbeat=%ld\n", st.ctx_wait_max_us, st.torn_ctx, st.heartbeat);
}
int actuator_dump_csv(const char *path) {
    FILE *f = fopen(path, "w"); if (!f) return -1;
    fprintf(f, "idx,kind,exec_us,resp_us\n");
    for (long i = 0; i < alog_n; i++) fprintf(f, "%ld,%s,%.1f,%.1f\n", i, alog[i].kind == EV_ANOMALY ? "anomaly" : alog[i].kind == EV_FAULT ? "fault" : "cmd", alog[i].exec_us, alog[i].resp_us);
    fclose(f); return 0;
}
