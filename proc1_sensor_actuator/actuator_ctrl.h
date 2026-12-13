/* actuator_ctrl.h - Member 2: Hard Real-Time Actuator & Safety (Process 1)
 *
 *   pulse (sensor / hydraulic)          pthread_cond_signal            outputs (lock-free)
 *  ---------------------------> dispatch thread (prio 61) ---------> actuator_ctrl thread (prio 60) ---> g_act_out
 *                                (timestamps, queues event)  PI mutex + cond var   |  WCET / response logging
 *   watchdog thread (prio 62) monitors sensor / hydraulic / actuator heartbeats and forces FAIL-SAFE directly
 */
#ifndef ACTUATOR_CTRL_H
#define ACTUATOR_CTRL_H
#include <stdint.h>
#include <stdio.h>
#include "ispray_common.h"

/* Output registers of the sprayer controller. Written with atomics only (no lock on the safety path),
 * read by the hydraulic plant model. */
typedef struct {
    volatile int motor_on, relief_open, estop, failsafe;
    volatile unsigned sprayer_mask;
} actuator_out_t;
extern actuator_out_t g_act_out;

typedef struct {
    int use_pi;          /* 1 = PTHREAD_PRIO_INHERIT on the event-queue mutex (QNX resolution) */
    int prio, dispatch_prio;
    int spray_ms;        /* spray hold time after an anomaly (default 2000) */
    int recover_ms;      /* hydraulic limits must stay clear this long before E-STOP auto-clears (default 1000) */
} actuator_cfg_t;

typedef struct {
    long events, anomalies, faults, cmds, cmd_rejected, estops, recoveries, torn_ctx, dropped;
    long deadline_misses;                          /* anomaly/fault end-to-end response > ACTUATOR_DEADLINE_MS */
    long heartbeat;
    double exec_max_us, exec_mean_us;              /* handler execution time  = measured WCET (Ci) */
    double wake_max_us;                            /* dispatcher post -> actuator thread running */
    double anomaly_resp_max_us, fault_resp_max_us; /* end-to-end: origin -> output applied */
    double resp_mean_us;
    double ctx_wait_max_us;                        /* time spent in sensor_read_latest() */
    int last_fault;
} actuator_stats_t;

int  actuator_init(const actuator_cfg_t *cfg);
int  actuator_start(void);                         /* returns a connection id for MsgSendPulse(), <0 on error */
void actuator_stop(void);
void actuator_post_cmd(int cmd, int mask, int duration_ms);   /* from node_link (authorised broker command) */
long actuator_get_heartbeat(void);
void actuator_get_stats(actuator_stats_t *out);
void actuator_print_stats(FILE *f);
int  actuator_dump_csv(const char *path);

int  watchdog_start(int prio);
void watchdog_stop(void);
void watchdog_print(FILE *f);
void watchdog_get(long *trips_sensor, long *trips_act, long *trips_hyd, double *failsafe_ms);
#endif
