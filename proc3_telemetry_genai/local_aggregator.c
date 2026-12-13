/* local_aggregator.c - Member 4 (see local_aggregator.h) */
#include "local_aggregator.h"
#include "sensor_node.h"
#include "ispray_util.h"
#include <unistd.h>

static pthread_t th; static volatile int run;
static long reads, torn; static double max_read_us, mean25;

static void *agg_thread(void *a) {
    (void)a;
    ispray_set_name("local_agg");
    ispray_set_prio(PRIO_AGGREGATOR);
    sensor_sample_t s, h[64];
    while (run) {
        uint64_t t0 = ispray_now_ns();
        int t = sensor_read_latest(&s);                  /* critical section (+ test-hook window) */
        double us = (double)(ispray_now_ns() - t0) / 1000.0;
        if (us > max_read_us) max_read_us = us;
        reads++; if (t) torn++;
        if (reads % 50 == 0) {                           /* rolling PM2.5 mean over the ring buffer */
            int n = sensor_read_history(h, 64); double sum = 0;
            for (int i = 0; i < n; i++) sum += h[i].pm25;
            if (n) mean25 = sum / n;
        }
        usleep(200);
    }
    return NULL;
}
int  local_aggregator_start(void) { run = 1; reads = torn = 0; max_read_us = 0; return ispray_spawn(&th, agg_thread, NULL, PRIO_AGGREGATOR); }
void local_aggregator_stop(void)  { run = 0; pthread_join(th, NULL); }
void local_aggregator_stats(long *r, long *t, double *m) { *r = reads; *t = torn; *m = max_read_us; }
void local_aggregator_print(FILE *f) {
    fprintf(f, "---- local_aggregator (prio %d) ----\nreads=%ld torn=%ld (%.2f%%)  slowest read=%.1f us  rolling PM2.5 mean=%.1f\n",
            PRIO_AGGREGATOR, reads, torn, reads ? 100.0 * torn / reads : 0.0, max_read_us, mean25);
}
