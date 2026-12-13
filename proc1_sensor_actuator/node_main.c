/* node_main.c - Process 1 ("node"): sensor_node + hydraulic plant + actuator_ctrl + watchdog
 *               + local aggregator + node_link, integrated.   Role "node" of the single binary.
 *
 *   node [--mode baseline-race|baseline-inversion|resolution] [-t secs] [--window us]
 *        [--selftest] [--no-broker] [--out prefix] [--seed n]
 *
 *   baseline-race      Problem A : shared sample NOT protected (use_lock=0)            -> torn reads / integrity loss
 *   baseline-inversion Problem B : mutex WITHOUT priority inheritance + CPU hog       -> blocked sensor/actuator, missed deadlines
 *   resolution                   : mutex WITH PTHREAD_PRIO_INHERIT (QNX resolution)  -> bounded blocking, deadlines met
 */
#include "sensor_node.h"
#include "hydraulic_sim.h"
#include "actuator_ctrl.h"
#include "node_link.h"
#include "local_aggregator.h"
#include "demo_timeline.h"
#include "ispray_hog.h"
#include "ispray_util.h"
#include <stdlib.h>
#include <unistd.h>

int node_main(int argc, char **argv);
static volatile int g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }

static void *selftest_thread(void *a) {      /* replays the demo timeline locally (no broker): the steps Process 1 can do itself */
    (void)a;
    ispray_set_name("selftest");
    uint64_t t0 = ispray_now_ns();
    for (int i = 0; i < DEMO_N && !g_stop; i++) {
        const demo_step_t *s = &DEMO[i];
        while (!g_stop && (ispray_now_ns() - t0) / 1000000ull < (uint64_t)s->t_ms) ispray_sleep_ms(5);
        if (g_stop) break;
        switch (s->act) {
        case DA_PLUME:  sensor_inject_fault(FAULT_PLUME, s->a); break;
        case DA_HOG:    hog_run_async(s->a); break;
        case DA_HYD:    hyd_inject_fault(s->a, s->b); break;
        case DA_STALL:  sensor_inject_stall(s->a); break;
        case DA_SFAULT: sensor_inject_fault((fault_t)(s->a == 1 ? FAULT_DROPOUT : s->a == 3 ? FAULT_SPIKE : FAULT_NOISE), s->b); break;
        default: continue;
        }
        printf("[selftest] t=+%5d ms  %s\n", s->t_ms, s->label);
        TRACE_MARKF(13, "selftest +%dms %s", s->t_ms, s->label);
    }
    return NULL;
}

int node_main(int argc, char **argv) {
    const char *mode = "resolution", *prefix = "node";
    int secs = 30, window = 2000, selftest = 0, use_broker = 1; unsigned seed = 12345;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = argv[++i];
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--window") && i + 1 < argc) window = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) prefix = argv[++i];
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--selftest")) selftest = 1;
        else if (!strcmp(argv[i], "--no-broker")) use_broker = 0;
        else { fprintf(stderr, "node: unknown option %s\nusage: node [--mode baseline-race|baseline-inversion|resolution] [-t s] [--window us] [--selftest] [--no-broker] [--out prefix]\n", argv[i]); return 1; }
    }
    int lock = 1, pi = 1;
    if (!strcmp(mode, "baseline-race")) { lock = 0; pi = 0; }
    else if (!strcmp(mode, "baseline-inversion")) { lock = 1; pi = 0; }
    else if (strcmp(mode, "resolution")) { fprintf(stderr, "node: bad --mode %s\n", mode); return 1; }

    g_stop = 0; signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
    ispray_set_name("node_main");
    ispray_set_prio(90);                      /* setup thread outranks everything, drops nothing until exit */

    sensor_cfg_t sc; memset(&sc, 0, sizeof sc); sc.use_lock = lock; sc.use_pi = pi; sc.race_window_us = window; sc.seed = seed;
    actuator_cfg_t ac; memset(&ac, 0, sizeof ac); ac.use_pi = pi;
    if (sensor_init(&sc) || hyd_init(seed) || actuator_init(&ac)) { fprintf(stderr, "node: init failed\n"); return 1; }

    printf("[node] mode=%s  use_lock=%d priority_inheritance=%d  test-hook window=%d us  run=%d s  %s%s\n",
           mode, lock, pi, window, secs, selftest ? "selftest " : "", use_broker ? "broker-link" : "no-broker");
    TRACE_MARKF(0, "sensor_node MODE=%s lock=%d pi=%d", mode, lock, pi);
    int act = actuator_start();
    if (act < 0) { fprintf(stderr, "node: actuator_start failed\n"); return 1; }
    sensor_set_anomaly_target(act); hyd_set_fault_target(act);
    sensor_start(); hyd_start(); watchdog_start(PRIO_WATCHDOG);
    local_aggregator_start();
    if (use_broker) { sensor_uplink_start(); node_link_start(); }
    pthread_t tself = 0;
    if (selftest) ispray_spawn(&tself, selftest_thread, NULL, 25);

    for (int i = 0; i < secs * 10 && !g_stop; i++) ispray_sleep_ms(100);

    /* ---- orderly shutdown: monitor first (no false trips), producers last ---- */
    g_stop = 1;
    if (selftest) pthread_join(tself, NULL);
    hog_wait_all();
    watchdog_stop();
    local_aggregator_stop();
    if (use_broker) { node_link_stop(); sensor_uplink_stop(); }
    hyd_stop(); sensor_stop(); actuator_stop();

    printf("\n================ iSpray node summary (mode=%s) ================\n", mode);
    sensor_print_stats(stdout); hyd_print_stats(stdout); actuator_print_stats(stdout);
    watchdog_print(stdout); local_aggregator_print(stdout);
    if (use_broker) { node_link_print(stdout); long s, r; sensor_uplink_stats(&s, &r); printf("sensor uplink: sent=%ld rejected by broker=%ld\n", s, r); }

    char path[256];
    snprintf(path, sizeof path, "%s_%s_sensor_timing.csv", prefix, mode);   sensor_dump_csv(path);
    snprintf(path, sizeof path, "%s_%s_actuator_timing.csv", prefix, mode); actuator_dump_csv(path);

    /* one machine-readable line per run: scripts/summarize.py builds the Baseline-vs-Resolution table from it */
    sensor_stats_t ss; sensor_get_stats(&ss); actuator_stats_t as; actuator_get_stats(&as);
    long ar, at; double am; local_aggregator_stats(&ar, &at, &am);
    long ts, ta, th; double fs; watchdog_get(&ts, &ta, &th, &fs);
    printf("RESULT mode=%s agg_reads=%ld agg_torn=%ld agg_torn_pct=%.2f sensor_exec_max_us=%.0f sensor_late_max_us=%.0f sensor_lockwait_max_us=%.0f "
           "sensor_misses=%ld act_anomaly_resp_max_us=%.0f act_fault_resp_max_us=%.0f act_wcet_us=%.0f act_wake_max_us=%.0f act_misses=%ld "
           "anomalies=%ld faults=%ld wdog_trips=%ld failsafe_ms=%.0f\n",
           mode, ar, at, ar ? 100.0 * at / ar : 0.0, ss.exec_max_us, ss.late_max_us, ss.lockwait_max_us, ss.deadline_misses,
           as.anomaly_resp_max_us, as.fault_resp_max_us, as.exec_max_us, as.wake_max_us, as.deadline_misses,
           as.anomalies, as.faults, ts + ta + th, fs);
    return 0;
}
