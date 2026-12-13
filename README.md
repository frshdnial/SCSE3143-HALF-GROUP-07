# SCSE3143 Group 07 – iSpray real-time system on QNX (SIL)
**New: TRACE_GUIDE.md** – run the 3 processes concurrently in the 3 modes and record one `.kev` per mode from VS Code (`scripts/qnx_trace_modes.sh`, tasks `iSpray: …`).
Then **RUN_GUIDE.md** (build, run, demo script, trace capture, report mapping).
* `common/`  shared protocol, QNX emulation (Linux desk test only), broker client, helpers
* `proc1_sensor_actuator/`  Process 1 – Member 1 (sensor, hydraulics) + Member 2 (actuator, watchdog)
* `proc2_ipc_security_broker/`  Process 2 – Member 3
* `proc3_telemetry_genai/`  Process 3 – Member 4 (+ aggregator thread that runs inside P1)
* `host/dashboard_genai.py`  host dashboard + advisory scheduler
* `scripts/`  QNX run scripts, Linux desk test, results summarizer
* `results/desk/`  logs/CSVs from the Linux desk test (NOT QNX timings), `results/SUMMARY.md`
* `docs/TIMING_TABLE.md`  (Ti, Ci, Di, Pi) table
Build: QNX `make` (common.mk) · Linux desk test `make -f Makefile.desk` or `bash scripts/desk_test.sh`.
