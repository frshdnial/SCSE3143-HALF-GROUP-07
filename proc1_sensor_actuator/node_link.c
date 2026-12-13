/* node_link.c - see node_link.h */
#include "node_link.h"
#include "actuator_ctrl.h"
#include "hydraulic_sim.h"
#include "sensor_node.h"
#include "broker_client.h"
#include "ispray_util.h"
#include <errno.h>
#include <unistd.h>

static pthread_t th_status, th_ctl;
static volatile int run;
static int ctl_chid = -1, ctl_self = -1;
static bc_t bc_status, bc_ctl;
static long st_sent, st_fail, n_cmd, n_ctrl, n_resub;

/* ---------- status uplink ---------- */
static void *status_thread(void *a) {
    (void)a;
    ispray_set_name("node_link_stat");
    ispray_set_prio(PRIO_UPLINK);
    while (run) {
        if (bc_status.coid < 0 && bc_connect(&bc_status, 0, 0) < 0) { ispray_sleep_ms(500); continue; }
        hyd_sample_t h; hyd_get_latest(&h);
        actuator_stats_t as; actuator_get_stats(&as);
        float f[4] = { h.pressure_bar, h.tank_pct, h.current_a, (float)(as.anomaly_resp_max_us > as.fault_resp_max_us ? as.anomaly_resp_max_us : as.fault_resp_max_us) };
        int flags = (h.motor ? 1 : 0) | (h.relief ? 2 : 0) | (ATOMIC_GET(&g_act_out.estop) ? 4 : 0) | (ATOMIC_GET(&g_act_out.failsafe) ? 8 : 0) | (h.spraying ? 16 : 0);
        reply_t r;
        if (bc_post(&bc_status, MSG_ACT_STATUS, flags, (int)ATOMIC_GET(&g_act_out.sprayer_mask), (int)as.deadline_misses, f, &r) < 0) st_fail++;
        else { st_sent++; if (r.status != ST_OK) st_fail++; }
        ispray_sleep_ms(200);
    }
    bc_close(&bc_status);
    return NULL;
}

/* ---------- command / control receiver ---------- */
static int subscribe_all(void) {
    struct sigevent ev; reply_t r;
    SIGEV_PULSE_INIT(&ev, ctl_self, SIGEV_PULSE_PRIO_INHERIT, PULSE_CMD, 0);
    if (bc_subscribe(&bc_ctl, TOPIC_CMD, &ev, &r) < 0 || r.status != ST_OK) return -1;
    SIGEV_PULSE_INIT(&ev, ctl_self, SIGEV_PULSE_PRIO_INHERIT, PULSE_CTRL, 0);
    if (bc_subscribe(&bc_ctl, TOPIC_CTRL, &ev, &r) < 0 || r.status != ST_OK) return -1;
    return 0;
}
static void apply_ctrl(const reply_t *r) {
    n_ctrl++;
    switch (r->kind) {
    case CTRL_SENSOR_FAULT: sensor_inject_fault((fault_t)r->a, r->b); printf("[node_link] CTRL sensor fault %d x%d\n", r->a, r->b); break;
    case CTRL_HYD_FAULT:    hyd_inject_fault(r->a, r->b);             printf("[node_link] CTRL hydraulic fault %d x%d\n", r->a, r->b); break;
    case CTRL_SENSOR_STALL: sensor_inject_stall(r->a);                printf("[node_link] CTRL sensor stall %d ms\n", r->a); break;
    default: break;
    }
}
static int drain(int topic) {
    for (int i = 0; i < 16; i++) {
        reply_t r;
        if (bc_fetch(&bc_ctl, topic, &r) < 0) return -1;
        if (r.status != ST_OK) return 0;
        if (topic == TOPIC_CMD) { n_cmd++; actuator_post_cmd((int)r.kind, r.a, r.b); }
        else apply_ctrl(&r);
    }
    return 0;
}
static void *ctl_thread(void *a) {
    (void)a;
    ispray_set_name("node_link_ctl");
    ispray_set_prio(PRIO_CTLRX);
    ctl_chid = ChannelCreate(0);
    ctl_self = ConnectAttach(0, 0, ctl_chid, _NTO_SIDE_CHANNEL, 0);
    timer_t tid; struct sigevent tev; memset(&tev, 0, sizeof tev);
    SIGEV_PULSE_INIT(&tev, ctl_self, SIGEV_PULSE_PRIO_INHERIT, PULSE_TICK, 0);       /* 1 s: (re)connect + (re)subscribe */
    timer_create(CLOCK_MONOTONIC, &tev, &tid);
    struct itimerspec its = { { 1, 0 }, { 1, 0 } }; timer_settime(tid, 0, &its, NULL);

    int subscribed = 0;
    if (bc_connect(&bc_ctl, 0, 0) == 0 && subscribe_all() == 0) subscribed = 1;
    for (;;) {
        struct _pulse p;
        int rc = MsgReceive(ctl_chid, &p, sizeof p, NULL);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (rc != 0) continue;
        if (p.code == PULSE_STOP || !run) break;
        if (p.code == PULSE_TICK) {
            if (!subscribed && bc_connect(&bc_ctl, 0, 0) == 0 && subscribe_all() == 0) { subscribed = 1; n_resub++; }
        } else if (p.code == PULSE_CMD)  { if (drain(TOPIC_CMD)  < 0) subscribed = 0; }
        else if (p.code == PULSE_CTRL)   { if (drain(TOPIC_CTRL) < 0) subscribed = 0; }
    }
    timer_delete(tid);
    bc_close(&bc_ctl);
    ConnectDetach(ctl_self); ChannelDestroy(ctl_chid);
    return NULL;
}

int node_link_start(void) {
    run = 1; st_sent = st_fail = n_cmd = n_ctrl = n_resub = 0;
    bc_init(&bc_status, ROLE_ACTUATOR); bc_init(&bc_ctl, ROLE_ACTUATOR);
    if (ispray_spawn(&th_ctl, ctl_thread, NULL, PRIO_CTLRX) != 0) return -1;
    return ispray_spawn(&th_status, status_thread, NULL, PRIO_UPLINK);
}
void node_link_stop(void) {
    run = 0;
    if (ctl_self >= 0) MsgSendPulse(ctl_self, PRIO_CTLRX, PULSE_STOP, 0);
    pthread_join(th_ctl, NULL); pthread_join(th_status, NULL);
}
void node_link_print(FILE *f) {
    fprintf(f, "---- node_link ----\nstatus msgs sent=%ld failed/rejected=%ld   commands received=%ld  control received=%ld  resubscribes=%ld\n",
            st_sent, st_fail, n_cmd, n_ctrl, n_resub);
}
