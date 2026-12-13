/* sensor_node.h - Member 1: Edge Sensor & Context-Awareness (Process 1) */
#ifndef SENSOR_NODE_H
#define SENSOR_NODE_H
#include <stdint.h>
#include <stdio.h>
#include "ispray_common.h"

/* quality flags attached to every published sample */
#define SF_DROPOUT 0x01   /* raw value missing, last good value substituted */
#define SF_SPIKE   0x02   /* implausible jump rejected */
#define SF_STUCK   0x04   /* value frozen for too long: PM data not trusted */
#define SF_RANGE   0x08   /* out-of-range value rejected */
#define SF_ANOMALY 0x10   /* PM threshold exceeded (debounced) */

typedef enum { FAULT_NONE = 0, FAULT_DROPOUT, FAULT_STUCK, FAULT_SPIKE, FAULT_NOISE,
               FAULT_PLUME   /* +PM plume (below the spike limit): re-triggers anomalies on demand */ } fault_t;

typedef struct {
    uint32_t seq_hdr;                 /* written first ... */
    uint64_t t_ns;
    float pm25, pm10, at, rh, ap, ws, wd;
    uint8_t flags;
    uint32_t seq_ftr;                 /* ... and last: hdr != ftr means a torn read */
} sensor_sample_t;

typedef struct {
    int use_lock;          /* 1 = mutex (QNX resolution), 0 = unprotected (Baseline A) */
    int use_pi;            /* 1 = PTHREAD_PRIO_INHERIT, 0 = PTHREAD_PRIO_NONE */
    int race_window_us;    /* TEST HOOK: delay inside sensor_read_latest() to force the race */
    int period_ms;         /* sampling period, default SENSOR_PERIOD_MS */
    int prio;              /* SCHED_FIFO priority, default PRIO_SENSOR */
    unsigned seed;         /* RNG seed for repeatable runs */
} sensor_cfg_t;

typedef struct {
    long samples, anomalies_sent, dropouts, spikes, stuck, range_rej;
    long reads, torn_reads;
    long deadline_misses;                 /* wake-up lateness + execution > SENSOR_DEADLINE_MS */
    double exec_min_us, exec_max_us, exec_mean_us;
    double late_max_us;                   /* worst wake-up lateness vs ideal schedule */
    double lockwait_max_us;               /* worst time the sensor thread waited for the mutex */
    uint64_t last_anomaly_ns;             /* when the last anomaly pulse was sent */
    uint64_t last_anomaly_origin_ns;      /* wake-up time of the sample that raised it (end-to-end deadline origin) */
} sensor_stats_t;

int  sensor_init(const sensor_cfg_t *cfg);          /* 0 on success */
int  sensor_set_anomaly_target(int coid);           /* connection to Member 2's channel */
int  sensor_start(void);
void sensor_stop(void);
int  sensor_read_latest(sensor_sample_t *out);      /* returns 1 if the copy was torn (applies cfg.race_window_us test hook) */
int  sensor_read_latest_win(sensor_sample_t *out, int window_us); /* same, explicit hook window (0 = fast path for RT threads) */
int  sensor_read_history(sensor_sample_t *out, int max); /* newest last; returns count */
void sensor_inject_fault(fault_t f, int n_samples);
void sensor_inject_stall(int ms);                   /* simulate a hung sensor thread (watchdog test) */
void sensor_get_stats(sensor_stats_t *out);
void sensor_print_stats(FILE *f);
int  sensor_dump_csv(const char *path);             /* per-sample timing for Table 5 */

/* optional: send telemetry to Member 3's broker (QNX only, see sensor_uplink.c) */
int  sensor_uplink_start(void);
void sensor_uplink_stop(void);
void sensor_uplink_stats(long *sent, long *rejected);   /* messages accepted by / rejected by the broker */
#endif
