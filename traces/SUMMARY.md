## iSpray on QNX: baseline vs resolution (measured on this VM)

### baseline-race
- torn reads: 123 of 1533 (8.02%)
- sensor mutex wait max: 2 us   sensor wake lateness max: 2922246 us   sensor deadline misses: 53
- anomaly->actuator max: 1722312 us   fault->actuator max: 0 us   actuator WCET: 0 us   actuator misses: 1
- watchdog trips: 4   time in FAIL-SAFE: 5801 ms

### baseline-inversion
- torn reads: 0 of 1522 (0.00%)
- sensor mutex wait max: 42275 us   sensor wake lateness max: 2941277 us   sensor deadline misses: 53
- anomaly->actuator max: 1743324 us   fault->actuator max: 0 us   actuator WCET: 1 us   actuator misses: 1
- watchdog trips: 4   time in FAIL-SAFE: 5703 ms

### resolution
- torn reads: 0 of 1458 (0.00%)
- sensor mutex wait max: 44723 us   sensor wake lateness max: 2964189 us   sensor deadline misses: 53
- anomaly->actuator max: 1764251 us   fault->actuator max: 0 us   actuator WCET: 0 us   actuator misses: 1
- watchdog trips: 4   time in FAIL-SAFE: 5728 ms

