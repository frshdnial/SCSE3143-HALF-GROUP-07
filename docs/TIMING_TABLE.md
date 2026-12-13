# Real-time timing parameters (Ti, Ci, Di, Pi) – Table 1 of the report

Design values (1 simulated minute = 100 ms). **Ci = budget**; replace the "measured on QNX" column with your own results
(`RESULT ...` lines and the `*_timing.csv` files). Priority = SCHED_FIFO, larger = more urgent.

| Task | Module (owner) | Ti (period / min inter-arrival) | Ci budget | Di | Pi | Ci measured on QNX |
|---|---|---|---|---|---|---|
| watchdog | `watchdog.c` (M2) | 100 ms | 0.1 ms | 100 ms | 62 | |
| dispatch ("ISR") | `actuator_ctrl.c` (M2) | sporadic, ≥ 50 ms | 0.05 ms | 1 ms | 61 | |
| actuator_ctrl | `actuator_ctrl.c` (M2) | sporadic (anomaly ≥ 0.3 s, fault ≥ 0.1 s); heartbeat 50 ms | 0.2 ms | **50 ms end-to-end** (sample instant → output) | 60 | `act_wcet_us`, `act_wake_max_us` |
| sensor_node | `sensor_node.c` (M1) | 100 ms | 0.3 ms | 100 ms | 50 | `sensor_exec_max_us` |
| hydraulic_sim | `hydraulic_sim.c` (M1) | 50 ms | 0.1 ms | 50 ms | 50 | `hyd` stats |
| ipc_security_broker | `broker.c` (M3) | 100 ms (telemetry) + 200 ms (status) | 0.2 ms | 50 ms | 45 (inherits sender's) | `proc_max_us` |
| node_link ctl-rx | `node_link.c` (M2) | sporadic | 0.2 ms | 100 ms | 42 | |
| sensor uplink / status | `sensor_uplink.c`, `node_link.c` | 100 ms / 200 ms | 0.2 ms | 100 ms / 200 ms | 40 | |
| *cpu hog (stress)* | `ispray_hog.c` (M4) | injected | – | – | 30 | |
| client monitor | `client_main.c` (M4) | event-driven (100 ms) | 0.3 ms | 200 ms | 20 | |
| bridge / planner | `client_main.c` (M4) | 1000 ms | 1 ms | 1000 ms | 15 | |
| local aggregator | `local_aggregator.c` (M4) | ~1 ms loop (test hook holds lock 2 ms) | 2 ms | – | 10 | |

CPU utilisation of the hard tasks (design): U = 0.3/100 + 0.1/50 + 0.2/100 + 0.1/100 ≈ 0.8 % → schedulable with large margin; the
inversion experiment therefore tests *blocking* (B_i), not load. Response-time check with blocking:
R_actuator = C + B, where B ≤ one critical section of the aggregator (≈ 2 ms test hook) with PI, and unbounded (≥ hog length)
without PI.
