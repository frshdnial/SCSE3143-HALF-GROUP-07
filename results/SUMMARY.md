## Concurrency runs (Problem A = race condition, Problem B = priority inversion)

| metric | baseline-race | baseline-inversion | resolution |
|---|---|---|---|
| torn reads % | 2.02 | 0.00 | 0.00 |
| torn reads | 235 | 0 | 0 |
| sensor mutex wait max (us) | 1 | 2901438 | 1898 |
| sensor wake lateness max (us) | 700247 | 2801672 | 700258 |
| sensor deadline misses (D=100 ms) | 7 | 60 | 7 |
| anomaly->actuator max (us) | 245 | 1903297 | 786 |
| fault->actuator max (us) | 14 | 52 | 28 |
| actuator WCET (us) | 1 | 1 | 1 |
| actuator deadline misses (D=50 ms) | 0 | 1 | 0 |
| watchdog trips | 1 | 3 | 1 |
| time in FAIL-SAFE (ms) | 800 | 6300 | 800 |

Note: every run also contains one deliberate 700 ms sensor stall (watchdog test), which accounts for the 7 sensor misses and 1 watchdog trip in the resolution run.

- Forged/corrupted packets, security OFF (baseline): 7 of 9 invalid messages ACCEPTED

- Forged/corrupted packets, security ON (resolution): 0 of 9 invalid messages ACCEPTED
