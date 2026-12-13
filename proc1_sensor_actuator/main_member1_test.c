/* main_member1_test.c - standalone test driver for Member 1 (sensor_node).
 * Role "sensor-test" of the SCSE3143-HALF-GROUP-07 binary.  Usage: SCSE3143-HALF-GROUP-07 sensor-test [-l 0|1] [-p 0|1] [-r window_us] [-t seconds] [-H] [-f fault] [-o csv]
 *   -l 1  protect shared state with a mutex (default 1)
 *   -p 1  PTHREAD_PRIO_INHERIT on that mutex (default 1)
 *   -r N  force an N-microsecond preemption window inside sensor_read_latest() (race test)
 *   -H    start a CPU hog at priority 30 (priority-inversion test)
 *   -f F  inject fault F = dropout|stuck|spike|noise for 20 samples after 3 s
 * Run as root on ONE CPU (on -C 0 ./sensor_test ...). */
#include "sensor_node.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>

int  actuator_stub_start(void);
void actuator_stub_stop(int coid);
void actuator_stub_report(void);

static volatile int run = 1;

static void *consumer(void *a) {          /* models the low-priority aggregator reading shared state */
    (void)a; sensor_sample_t s;
    while (run) { sensor_read_latest(&s); usleep(1000); }
    return NULL;
}
static void *hog(void *a) {               /* medium-priority CPU burst: 60 ms of CPU every 500 ms */
    (void)a;
    while (run) {
        struct timespec s, n; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &s);
        do { clock_gettime(CLOCK_THREAD_CPUTIME_ID, &n); }
        while (((n.tv_sec - s.tv_sec) * 1000000000LL + (n.tv_nsec - s.tv_nsec)) < 60000000LL && run);
        usleep(440000);
    }
    return NULL;
}
static pthread_t spawn(void *(*fn)(void *), int prio) {
    pthread_attr_t at; struct sched_param sp = { .sched_priority = prio }; pthread_t t;
    pthread_attr_init(&at); pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&at, SCHED_FIFO); pthread_attr_setschedparam(&at, &sp);
    if (pthread_create(&t, &at, fn, NULL) != 0) pthread_create(&t, NULL, fn, NULL);
    return t;
}

int member1_test_main(int argc, char **argv) {
    sensor_cfg_t c; memset(&c, 0, sizeof c);
    c.use_lock = 1; c.use_pi = 1; c.seed = 12345;
    int secs = 10, use_hog = 0; fault_t ft = FAULT_NONE; const char *csv = "sensor_timing.csv";
    int o;
    while ((o = getopt(argc, argv, "l:p:r:t:Hf:o:")) != -1) {
        switch (o) {
        case 'l': c.use_lock = atoi(optarg); break;
        case 'p': c.use_pi = atoi(optarg); break;
        case 'r': c.race_window_us = atoi(optarg); break;
        case 't': secs = atoi(optarg); break;
        case 'H': use_hog = 1; break;
        case 'o': csv = optarg; break;
        case 'f': ft = !strcmp(optarg, "dropout") ? FAULT_DROPOUT : !strcmp(optarg, "stuck") ? FAULT_STUCK :
                       !strcmp(optarg, "spike") ? FAULT_SPIKE : !strcmp(optarg, "noise") ? FAULT_NOISE : FAULT_NONE; break;
        default: fprintf(stderr, "usage: %s [-l 0|1] [-p 0|1] [-r us] [-t s] [-H] [-f fault] [-o csv]\n", argv[0]); return 1;
        }
    }
    struct sched_param self = { .sched_priority = 90 };   /* main outranks everything so it can set up */
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &self);

    if (sensor_init(&c) != 0) { fprintf(stderr, "sensor_init failed\n"); return 1; }
    int act = actuator_stub_start();
    sensor_set_anomaly_target(act);
    sensor_start();
    pthread_t tc = spawn(consumer, PRIO_AGGREGATOR), th = 0;
    if (use_hog) th = spawn(hog, PRIO_HOG);

    printf("running %d s: lock=%d pi=%d race_window=%dus hog=%d fault=%d\n", secs, c.use_lock, c.use_pi, c.race_window_us, use_hog, ft);
    for (int i = 0; i < secs; i++) {
        sleep(1);
        if (i == 2 && ft != FAULT_NONE) { sensor_inject_fault(ft, 20); printf("[main] injected fault %d for 20 samples\n", ft); }
    }
    run = 0;
    pthread_join(tc, NULL); if (use_hog) pthread_join(th, NULL);
    sensor_stop(); actuator_stub_stop(act);
    sensor_print_stats(stdout); actuator_stub_report();
    if (sensor_dump_csv(csv) == 0) printf("timing log written to %s\n", csv);
    return 0;
}
