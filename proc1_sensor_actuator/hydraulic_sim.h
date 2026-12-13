/* hydraulic_sim.h - Member 1: simulated sprayer hydraulics (pressure, tank level, motor current).
 * A 50 ms periodic plant model that REACTS to the actuator's outputs (g_act_out) and raises
 * PULSE_FAULT (MsgSendPulse) when FR2 limits are breached: pressure > 90 bar, tank < 10 %,
 * motor current > 15 A. */
#ifndef HYDRAULIC_SIM_H
#define HYDRAULIC_SIM_H
#include <stdint.h>
#include <stdio.h>
#include "ispray_common.h"

typedef struct { uint64_t t_ns; float pressure_bar, tank_pct, current_a; uint8_t motor, relief, spraying; } hyd_sample_t;
typedef struct {
    long samples, faults_sent, deadline_misses;
    double exec_max_us, late_max_us;
    uint64_t last_fault_ns;             /* when the last PULSE_FAULT was sent (deadline origin) */
    int last_fault_code;
} hyd_stats_t;

int  hyd_init(unsigned seed);
int  hyd_set_fault_target(int coid);    /* connection to the actuator's channel */
int  hyd_start(void);
void hyd_stop(void);
void hyd_get_latest(hyd_sample_t *out);
void hyd_inject_fault(int code, int n_samples);   /* HYD_OVERPRESSURE / HYD_TANK_LOW / HYD_OVERCURRENT */
void hyd_get_stats(hyd_stats_t *out);
void hyd_print_stats(FILE *f);
#endif
