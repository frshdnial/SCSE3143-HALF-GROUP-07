/* local_aggregator.h - Member 4: low-priority worker thread INSIDE Process 1.
 * It is the "slow consumer" of the shared sensor state: it reads the latest sample (and the ring-buffer history)
 * through sensor_read_latest(), which holds the sensor mutex for race_window_us.  That long critical section is
 * what creates the two concurrency problems of the report:
 *   Problem A (race condition)    : use_lock = 0  -> reader sees a half-updated ("torn") sample
 *   Problem B (priority inversion): use_lock = 1, use_pi = 0, plus a prio-30 CPU hog -> sensor/actuator blocked
 */
#ifndef LOCAL_AGGREGATOR_H
#define LOCAL_AGGREGATOR_H
#include <stdio.h>
int  local_aggregator_start(void);
void local_aggregator_stop(void);
void local_aggregator_stats(long *reads, long *torn, double *max_read_us);
void local_aggregator_print(FILE *f);
#endif
