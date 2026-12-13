/* client_main.c - Process 3 "telemetry_genai_client" (Member 4). Role "client" of the single binary.
 *
 *   monitor thread (prio 20): name_open + MSG_SUBSCRIBE(TOPIC_TELEM); the broker's MsgDeliverEvent() wakes it,
 *                             it MSG_FETCHes verified records and aggregates them (EMA, max, counters).
 *   bridge  thread (prio 15): every 1 s builds a JSON packet, sends it by UDP to the host (10.0.2.2:5005 from the
 *                             QNX guest; 127.0.0.1 on Linux), logs it to telemetry.jsonl, polls the same socket for
 *                             a host advisory ("GenAI scheduler"), and issues authorised spray commands as ROLE_PLANNER.
 *                             If no advisory ever arrives a local rule-based fallback does the same job.
 *   harness (scenario)      : see harness.c
 *
 *   client [-H host_ip] [-p port] [-t secs] [--scenario none|demo|corrupt|deadlock|deadlock-fix|hog] [--no-host]
 */
#include "client.h"
#include "sensor_node.h"
#include "ispray_util.h"
#include "ispray_hog.h"
#include "roles.h"
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static volatile int g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }

typedef struct {
    long n_sensor, n_act, anomalies_flagged, polls;
    double pm25, pm10, pm25_ema, pm25_max, pm10_max;
    float press, tank, cur, act_resp_us; unsigned act_flags; int act_mask; long act_misses;
    uint32_t last_seq; long seq_gaps;
} agg_t;
static agg_t A; static pthread_mutex_t am;
static int mon_chid = -1, mon_self = -1;
static bc_t bc_mon, bc_plan;
static pthread_t th_mon, th_bridge;
static long planner_sent, planner_refused, advisories;

/* ---------- monitor ---------- */
static void consume(const reply_t *r) {
    pthread_mutex_lock(&am);
    if (r->kind == REC_SENSOR) {
        if (A.last_seq && r->id > A.last_seq + 1) A.seq_gaps += r->id - A.last_seq - 1;
        A.last_seq = r->id; A.n_sensor++;
        A.pm25 = r->f[0]; A.pm10 = r->f[1];
        A.pm25_ema = A.n_sensor == 1 ? A.pm25 : 0.8 * A.pm25_ema + 0.2 * A.pm25;
        if (A.pm25 > A.pm25_max) A.pm25_max = A.pm25;
        if (A.pm10 > A.pm10_max) A.pm10_max = A.pm10;
        if (r->flags & SF_ANOMALY) A.anomalies_flagged++;
    } else if (r->kind == REC_ACT) {
        A.n_act++; A.press = r->f[0]; A.tank = r->f[1]; A.cur = r->f[2]; A.act_resp_us = r->f[3];
        A.act_flags = r->flags; A.act_mask = (int)r->f[4]; A.act_misses = (long)r->f[5];
    }
    pthread_mutex_unlock(&am);
}
static int drain(void) {
    for (int i = 0; i < 64; i++) {
        reply_t r;
        if (bc_fetch(&bc_mon, TOPIC_TELEM, &r) < 0) return -1;
        if (r.status != ST_OK) return 0;
        consume(&r);
    }
    return 0;
}
static int subscribe(void) {
    struct sigevent ev; reply_t r;
    SIGEV_PULSE_INIT(&ev, mon_self, SIGEV_PULSE_PRIO_INHERIT, PULSE_TELEM, 0);
    return (bc_subscribe(&bc_mon, TOPIC_TELEM, &ev, &r) == 0 && r.status == ST_OK) ? 0 : -1;
}
static void *monitor_thread(void *a) {
    (void)a;
    ispray_set_name("telem_monitor");
    ispray_set_prio(PRIO_MONITOR);
    mon_chid = ChannelCreate(0);
    mon_self = ConnectAttach(0, 0, mon_chid, _NTO_SIDE_CHANNEL, 0);
    timer_t tid; struct sigevent tev; memset(&tev, 0, sizeof tev);
    SIGEV_PULSE_INIT(&tev, mon_self, SIGEV_PULSE_PRIO_INHERIT, PULSE_TICK, 0);       /* 1 s: reconnect + polling fallback */
    timer_create(CLOCK_MONOTONIC, &tev, &tid);
    struct itimerspec its = { { 1, 0 }, { 1, 0 } }; timer_settime(tid, 0, &its, NULL);
    int sub = 0;
    if (bc_connect(&bc_mon, 0, 0) == 0 && subscribe() == 0) sub = 1;
    for (;;) {
        struct _pulse p;
        int rc = MsgReceive(mon_chid, &p, sizeof p, NULL);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (rc != 0) continue;
        if (p.code == PULSE_STOP) break;
        if (p.code == PULSE_TICK) {
            if (!sub) { if (bc_connect(&bc_mon, 0, 0) == 0 && subscribe() == 0) sub = 1; }
            else if (drain() < 0) sub = 0;                                         /* poll in case an event was missed */
        } else if (p.code == PULSE_TELEM) { A.polls++; if (drain() < 0) sub = 0; }
    }
    timer_delete(tid); bc_close(&bc_mon);
    return NULL;
}

/* ---------- planner + bridge ---------- */
static void planner_issue(const char *why) {
    reply_t r;
    if (bc_post(&bc_plan, MSG_SPRAY_CMD, CMD_SPRAY_ON, 1, 2000, NULL, &r) < 0) return;
    if (r.status == ST_OK) { planner_sent++; printf("[client] planner: spray command sent (%s)\n", why); }
    else { planner_refused++; printf("[client] planner: spray command REFUSED by broker: %s (%s)\n", bc_status_str(r.status), why); }
}
static void *bridge_thread(void *arg) {
    const char *host = ((const char **)arg)[0]; int port = atoi(((const char **)arg)[1]); int use_host = ((const char **)arg)[2] != NULL;
    ispray_set_name("host_bridge");
    ispray_set_prio(PRIO_BRIDGE);
    bc_t bc_q; bc_init(&bc_q, ROLE_DASHBOARD);
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in to; memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons((uint16_t)port); inet_pton(AF_INET, host, &to.sin_addr);
    FILE *jl = fopen("telemetry.jsonl", "w");
    uint64_t t0 = ispray_now_ns(), last_plan = 0; long sent = 0, send_fail = 0;
    while (!g_stop) {
        for (int i = 0; i < BRIDGE_PERIOD_MS / 50 && !g_stop; i++) {
            ispray_sleep_ms(50);
            char buf[512]; ssize_t n = (use_host && sock >= 0) ? recv(sock, buf, sizeof buf - 1, MSG_DONTWAIT) : -1;   /* advisory comes back on the same flow */
            if (n > 0) { buf[n] = 0; advisories++;
                if (strstr(buf, "\"advice\":\"spray\"")) planner_issue("host GenAI advisory"); }
        }
        agg_t s; pthread_mutex_lock(&am); s = A; pthread_mutex_unlock(&am);
        reply_t q; long acc = 0, rej = 0;
        if (bc_query(&bc_q, &q) == 0 && q.status == ST_OK) { acc = q.n[0]; rej = q.n[1] + q.n[2] + q.n[3] + q.n[4] + q.n[5] + q.n[6]; }
        char js[768];
        int len = snprintf(js, sizeof js,
            "{\"t_ms\":%llu,\"src\":\"SCSE3143-G07\",\"pm25\":%.1f,\"pm10\":%.1f,\"pm25_ema\":%.1f,\"pm25_max\":%.1f,\"anomaly\":%d,"
            "\"pressure_bar\":%.1f,\"tank_pct\":%.1f,\"current_a\":%.1f,\"estop\":%d,\"failsafe\":%d,\"spraying\":%d,\"act_worst_resp_us\":%.0f,\"act_deadline_misses\":%ld,"
            "\"rx_sensor\":%ld,\"rx_act\":%ld,\"seq_gaps\":%ld,\"broker_accepted\":%ld,\"broker_rejected\":%ld}",
            (unsigned long long)((ispray_now_ns() - t0) / 1000000ull), s.pm25, s.pm10, s.pm25_ema, s.pm25_max, s.pm25 > PM25_THRESHOLD,
            s.press, s.tank, s.cur, (s.act_flags & 4) != 0, (s.act_flags & 8) != 0, (s.act_flags & 16) != 0, s.act_resp_us, s.act_misses,
            s.n_sensor, s.n_act, s.seq_gaps, acc, rej);
        if (jl) { fprintf(jl, "%s\n", js); fflush(jl); }
        if (use_host && sock >= 0) { if (sendto(sock, js, (size_t)len, 0, (struct sockaddr *)&to, sizeof to) < 0) send_fail++; else sent++; }
        /* local fallback scheduler: used when the host GenAI advisory service is not answering */
        if (!advisories && s.pm25_ema > 40.0 && ispray_now_ns() - last_plan > 5000000000ull) { last_plan = ispray_now_ns(); planner_issue("local rule: PM2.5 EMA > 40"); }
    }
    printf("[client] bridge: %ld JSON packets sent to %s:%d (send errors %ld), advisories received %ld, log: telemetry.jsonl\n", sent, host, port, send_fail, advisories);
    if (jl) fclose(jl);
    if (sock >= 0) close(sock);
    bc_close(&bc_q);
    return NULL;
}

int client_main(int argc, char **argv) {
    const char *host = HOST_IP_DEFAULT, *scenario = "none"; char port[16]; snprintf(port, sizeof port, "%d", HOST_PORT);
    int secs = 0, use_host = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-H") && i + 1 < argc) host = argv[++i];
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) snprintf(port, sizeof port, "%s", argv[++i]);
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--scenario") && i + 1 < argc) scenario = argv[++i];
        else if (!strcmp(argv[i], "--no-host")) use_host = 0;
        else { fprintf(stderr, "usage: client [-H host_ip] [-p port] [-t secs] [--scenario none|demo|corrupt|deadlock|deadlock-fix|hog] [--no-host]\n"); return 1; }
    }
    g_stop = 0; memset(&A, 0, sizeof A); planner_sent = planner_refused = advisories = 0;
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
    ispray_set_name("telemetry_genai_client");
    TRACE_MARKF(0, "telemetry_genai_client scenario=%s", scenario);
    pthread_mutex_init(&am, NULL);

    int is_dl = !strcmp(scenario, "deadlock") || !strcmp(scenario, "deadlock-fix");
    int is_corrupt = !strcmp(scenario, "corrupt");
    if (secs <= 0) {
        if (is_dl) return harness_deadlock(!strcmp(scenario, "deadlock-fix")) ? 2 : 0;
        if (is_corrupt) { int bad = harness_corrupt(); return bad > 0 ? 2 : 0; }
    }

    bc_init(&bc_mon, ROLE_DASHBOARD); bc_init(&bc_plan, ROLE_PLANNER);
    printf("[client] up: scenario=%s host=%s:%s %s\n", scenario, host, port, use_host ? "" : "(host bridge off)");
    ispray_spawn(&th_mon, monitor_thread, NULL, PRIO_MONITOR);
    const char *bargs[3] = { host, port, use_host ? "y" : NULL };
    ispray_spawn(&th_bridge, bridge_thread, bargs, PRIO_BRIDGE);

    int exit_rc = 0;
    if (is_dl || is_corrupt) {
        for (int i = 0; i < 10 && !g_stop; i++) ispray_sleep_ms(100);
        if (is_dl) exit_rc = harness_deadlock(!strcmp(scenario, "deadlock-fix")) ? 2 : 0;
        else       exit_rc = harness_corrupt() > 0 ? 2 : 0;
        for (int i = 10; i < secs * 10 && !g_stop; i++) ispray_sleep_ms(100);
    } else if (!strcmp(scenario, "demo")) { harness_demo(&g_stop); }
    else if (!strcmp(scenario, "hog")) { hog_run_async(secs > 0 ? secs * 1000 : 5000); for (int i = 0; (!secs || i < secs * 10) && !g_stop; i++) ispray_sleep_ms(100); }
    else for (int i = 0; (!secs || i < secs * 10) && !g_stop; i++) ispray_sleep_ms(100);

    g_stop = 1; hog_wait_all();
    if (mon_self >= 0) MsgSendPulse(mon_self, PRIO_MONITOR, PULSE_STOP, 0);
    pthread_join(th_mon, NULL); pthread_join(th_bridge, NULL);
    printf("\n================ telemetry_genai_client summary ================\n");
    printf("verified records received: sensor=%ld actuator-status=%ld  sequence gaps=%ld  PM2.5 max=%.1f PM10 max=%.1f  anomaly-flagged samples=%ld\n",
           A.n_sensor, A.n_act, A.seq_gaps, A.pm25_max, A.pm10_max, A.anomalies_flagged);
    printf("planner: spray commands accepted=%ld refused=%ld   event wake-ups=%ld\n", planner_sent, planner_refused, A.polls);
    printf("RESULT client rx_sensor=%ld rx_act=%ld seq_gaps=%ld pm25_max=%.1f planner_ok=%ld planner_refused=%ld\n", A.n_sensor, A.n_act, A.seq_gaps, A.pm25_max, planner_sent, planner_refused);
    return exit_rc;
}
