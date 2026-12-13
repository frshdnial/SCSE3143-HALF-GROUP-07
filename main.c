/* main.c - role dispatcher for SCSE3143-HALF-GROUP-07 and named process binaries.
 *   sensor_node            [opts]   Process 1: sensor + hydraulics + actuator_ctrl + watchdog (M1, M2, M4 aggregator)
 *   ipc_security_broker    [opts]   Process 2: ipc_security_broker (M3)
 *   telemetry_genai_client [opts]   Process 3: telemetry_genai_client + host bridge + harness (M4)
 *   SCSE3143-HALF-GROUP-07 node|broker|client|sensor-test [opts]   (same roles via argv[1])
 *   SCSE3143-HALF-GROUP-07 all     [opts]   LINUX DESK TEST ONLY: the three processes as threads of one process */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "roles.h"
#include "ispray_util.h"

#ifndef __QNXNTO__
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>
static int g_argc[3]; static char **g_argv[3];
static void *run_node(void *a)   { (void)a; node_main(g_argc[0], g_argv[0]); return NULL; }
static void *run_broker(void *a) { (void)a; broker_main(g_argc[1], g_argv[1]); return NULL; }
static void *run_client(void *a) { (void)a; client_main(g_argc[2], g_argv[2]); return NULL; }
/* all [-t secs] [--mode M] [--scenario S] [-s 0|1] [--selftest-less] : split options between the three roles */
static int all_main(int argc, char **argv) {
    const char *mode = "resolution", *scen = "demo", *sec = "1", *secs = "32", *out = "desk", *hostip = "127.0.0.1";
    int no_host = 0;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = argv[++i];
        else if (!strcmp(argv[i], "--scenario") && i + 1 < argc) scen = argv[++i];
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) sec = argv[++i];
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = argv[++i];
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "-H") && i + 1 < argc) hostip = argv[++i];
        else if (!strcmp(argv[i], "--no-host")) no_host = 1;
    }
    static char *bv[8], *nv[12], *cv[12]; int bn = 0, nn = 0, cn = 0;
    bv[bn++] = "broker"; bv[bn++] = "-s"; bv[bn++] = (char *)sec; bv[bn++] = "-t"; bv[bn++] = (char *)secs;
    nv[nn++] = "node"; nv[nn++] = "--mode"; nv[nn++] = (char *)mode; nv[nn++] = "-t"; nv[nn++] = (char *)secs; nv[nn++] = "--out"; nv[nn++] = (char *)out;
    cv[cn++] = "client"; cv[cn++] = "--scenario"; cv[cn++] = (char *)scen; cv[cn++] = "-t"; cv[cn++] = (char *)secs; cv[cn++] = "-H"; cv[cn++] = (char *)hostip;
    if (no_host) cv[cn++] = "--no-host";
    g_argc[0] = nn; g_argv[0] = nv; g_argc[1] = bn; g_argv[1] = bv; g_argc[2] = cn; g_argv[2] = cv;
    pthread_t b, n, c;
    pthread_create(&b, NULL, run_broker, NULL); usleep(300000);
    pthread_create(&n, NULL, run_node, NULL);   usleep(300000);
    pthread_create(&c, NULL, run_client, NULL);
    pthread_join(c, NULL); pthread_join(n, NULL); broker_request_stop(); pthread_join(b, NULL);
    return 0;
}
#endif

static const char *prog_basename(const char *path) {
    if (!path) return "";
    const char *s = strrchr(path, '/');
    const char *b = strrchr(path, '\\');
    if (b && (!s || b > s)) s = b;
    return s ? s + 1 : path;
}

int main(int argc, char **argv) {
    const char *prog = prog_basename(argc > 0 ? argv[0] : "");
    { const char *m = getenv("ISPRAY_MODE"); (void)m; TRACE_MARKF(0, "START proc=%s ISPRAY_MODE=%s", prog, m ? m : "unset"); }   /* first event of every process in the .kev */
    if (!strcmp(prog, "sensor_node")) {
        if (argc >= 2 && !strcmp(argv[1], "node")) return node_main(argc - 1, argv + 1);
        return node_main(argc, argv);
    }
    if (!strcmp(prog, "ipc_security_broker")) {
        if (argc >= 2 && !strcmp(argv[1], "broker")) return broker_main(argc - 1, argv + 1);
        return broker_main(argc, argv);
    }
    if (!strcmp(prog, "telemetry_genai_client")) {
        if (argc >= 2 && !strcmp(argv[1], "client")) return client_main(argc - 1, argv + 1);
        return client_main(argc, argv);
    }
    if (argc >= 2) {
        if (!strcmp(argv[1], "node"))        return node_main(argc - 1, argv + 1);
        if (!strcmp(argv[1], "broker"))      return broker_main(argc - 1, argv + 1);
        if (!strcmp(argv[1], "client"))      return client_main(argc - 1, argv + 1);
        if (!strcmp(argv[1], "sensor-test")) return member1_test_main(argc - 1, argv + 1);
#ifndef __QNXNTO__
        if (!strcmp(argv[1], "all"))         return all_main(argc - 2, argv + 2);
#endif
    }
    fprintf(stderr, "usage: %s node|broker|client|sensor-test [options]   (or invoke as sensor_node / ipc_security_broker / telemetry_genai_client)\n", argv[0]);
    return 1;
}
