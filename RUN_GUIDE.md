# SCSE3143 Group 07 – iSpray on QNX (SIL): Run Guide & Demo Script

> **For the 3-mode concurrent run + one `.kev` per mode from VS Code, use `TRACE_GUIDE.md` and `scripts/qnx_trace_modes.sh`.** The older all-in-one `qnx_demo_all.sh` below still works.

Application: **iSpray** (Cheng et al., 2022) – predictive water-spraying to control PM2.5/PM10 (SDG 11 / SDG 3), adapted as a
multi-process, multi-threaded real-time prototype on QNX Neutrino (software-in-the-loop, no hardware).

> **Honest status.** All code was built and run end-to-end on **Linux** with `common/qnx_compat.c`, which emulates the QNX calls
> (`name_attach`, `MsgSend/Receive/Reply`, `MsgDeliverEvent`, pulses, disconnect pulses) inside one process. The results in
> `results/desk/` come from that run and show the **logic** of Baseline vs Resolution. They are **not** QNX timing results and
> must not be reported as such. The QNX build path was syntax-checked against stub QNX headers but **not compiled with `qcc`**.
> Build it on your QNX VM first (section 3) and fix any compile message before recording the video.
> The final numbers for the report (Ci, response times, `.kev` traces) must come from your QNX run.

---
## 1. Architecture and who owns what

```
 P1 "node"                                   P2 "broker"                       P3 "client"
 ┌──────────────────────────────┐  MsgSend   ┌──────────────────────┐  MsgSend ┌──────────────────────────┐
 │ sensor_node  (M1)  prio 50   │──telemetry─▶ ipc_security_broker  ◀─fetch────│ monitor  (M4) prio 20     │
 │ hydraulic_sim(M1)  prio 50   │            │ (M3) name_attach     │──event───▶ bridge/planner (M4) prio 15│──UDP JSON──▶ host
 │  │ MsgSendPulse (anomaly/fault)│          │ CRC · token · replay │ PULSE_TELEM│ harness (M4): corrupt pkts,│  10.0.2.2:5005
 │  ▼                            │◀─event────│ RBAC · policy · range│            │ hog, deadlock, inject     │◀─advisory──
 │ dispatch(61)→actuator_ctrl(60)│PULSE_CMD/  └──────────────────────┘            └──────────────────────────┘
 │ watchdog (M2)      prio 62    │ PULSE_CTRL        ▲ _PULSE_CODE_DISCONNECT handled
 │ local aggregator (M4) prio 10 │
 └──────────────────────────────┘
```

| Member | Role | Files |
|---|---|---|
| 1 Edge Sensor & Context-Awareness | sensor_node, noise/fault injection, context-aware filter, ring buffer, POSIX timers, pulses, hydraulic plant | `proc1_sensor_actuator/sensor_node.*`, `sensor_uplink.c`, `hydraulic_sim.*`, `actuator_stub.c`, `main_member1_test.c` |
| 2 Hard RT Actuator & Safety | actuator_ctrl (SCHED_FIFO 60, `pthread_cond_timedwait`, PI mutex, WCET log), watchdog (62), node↔broker link | `actuator_ctrl.*`, `watchdog.c`, `node_link.*`, `node_main.c` |
| 3 IPC & Security Gateway | broker: `name_attach`, `MsgReceive/Reply`, `MsgDeliverEvent`, `_PULSE_CODE_DISCONNECT`, CRC/token/anti-replay/RBAC | `proc2_ipc_security_broker/broker.c`, `common/broker_client.*` |
| 4 Analytics, GenAI Offloader, Fault-Injection | client workers, UDP/JSON bridge, planner, harness (CPU hog, corrupt packets, deadlock) | `proc3_telemetry_genai/*`, `common/ispray_hog.*`, `host/dashboard_genai.py` |
| shared | protocol, priorities, timing constants, scripted timeline | `common/ispray_common.h`, `common/demo_timeline.h` |

Two concurrency problems (match the report, §2): **A – race condition** (torn read of the shared sample, `use_lock=0`) and
**B – priority inversion** (mutex without priority inheritance + a prio-30 CPU hog). Resolution = mutex with `PTHREAD_PRIO_INHERIT`.
Extras: security baseline (`broker -s 0`) vs enforced, and a lock-order deadlock demo.

One binary, role chosen by the first argument: `node | broker | client | sensor-test`.

| Mode (`node --mode`) | `use_lock` | priority inheritance | what it shows |
|---|---|---|---|
| `baseline-race` | 0 | – | torn reads (data-integrity loss) |
| `baseline-inversion` | 1 | **off** | sensor/actuator blocked behind the hog, deadline misses, watchdog trips |
| `resolution` | 1 | **on** | no torn reads, blocking bounded by one critical section |

---
## 2. Quick start on Linux (desk test, 1 minute + 2 minutes of runs)
```bash
sudo -i  # root is needed so SCHED_FIFO is granted
cd SCSE3143-HALF-GROUP-07
bash scripts/desk_test.sh 32     # builds, runs 3 modes + security on/off + deadlock, writes results/desk and results/SUMMARY.md
```
Manual single run (everything in one process, pinned to one CPU like the VM):
```bash
make -f Makefile.desk
python3 host/dashboard_genai.py --quiet &                       # optional host dashboard
taskset -c 0 ./ispray_desk all --mode baseline-inversion -t 32
```

---
## 3. Build and run on QNX (SDP 8.0 / 7.1)

**3.1 VM settings.** Give the QNX VM **1 CPU** (otherwise the prio-30 hog runs on another core and no inversion occurs; or start
everything with `ON="on -C 0"`). NAT networking: the host is `10.0.2.2`. Log in as **root** (needed for `SCHED_FIFO`).

**3.2 Build.** In Momentics import the project (it already has your `common.mk`, `nto/` folders) → *Build* for `x86_64` (or `aarch64`
to match the VM). Command line: `source ~/qnx800/qnxsdp-env.sh && cd SCSE3143-HALF-GROUP-07 && make`.
Binary: `nto/x86_64/o/SCSE3143-HALF-GROUP-07` (or `nto/aarch64/o-le/...`). If the compiler rejects `TraceEvent`, leave `-DISPRAY_TRACE`
commented out in `common.mk` (it is off by default).

**3.3 Copy to the target.**
```bash
scp nto/x86_64/o/SCSE3143-HALF-GROUP-07 scripts/*.sh root@<vm-ip>:/root/
ssh root@<vm-ip> 'chmod +x /root/*.sh'
```

**3.4 Host dashboard (on your PC, before the run).** `python3 host/dashboard_genai.py` (allow UDP 5005 in the firewall).

**3.5 Run all baselines & resolutions in one script (on the VirtualBox VM).**
```sh
./scripts/qnx_demo_all.sh            # runs all baselines + resolutions concurrently, prints pidin + summary
./scripts/qnx_demo_all.sh --trace    # also captures per-phase .kev traces for VS Code QNX View Profiler
./scripts/qnx_demo_all.sh --trace-one # captures one combined trace_all_baselines.kev across the entire demo
```
Or run individual stages with `./qnx_run.sh <mode>` / `./qnx_security_demo.sh` / `./qnx_deadlock_demo.sh`.
`qnx_demo_all.sh` automatically copies `SCSE3143-HALF-GROUP-07` to the exact process names from the architecture table:
- `sensor_node` (threads: `sensor_node`, `actuator_ctrl`, `watchdog`, `act_dispatch`, `hydraulic_sim`, `local_agg`, `cpu_hog`)
- `ipc_security_broker` (thread: `ipc_security_broker`)
- `telemetry_genai_client` (threads: `telemetry_genai_client`, `telem_monitor`, `host_bridge`, `cpu_hog`)

Copy logs/traces back: `scp -r root@<vm-ip>:/tmp/ispray_demo/results/qnx .`

**3.6 VS Code QNX Toolkit & QNX View Profiler traces (.kev).** Either:
- (a) **Live capture in VS Code**: Leave `--trace` off (`TRACE=0`). Start Kernel Trace in **VS Code QNX Toolkit** against your VirtualBox target, run `./scripts/qnx_demo_all.sh`, then stop capture — QNX View Profiler opens automatically; or
- (b) **Offline `.kev`**: Run `./scripts/qnx_demo_all.sh --trace` (or `--trace-one`) on the VM, copy `results/qnx/*.kev` back to your PC, and open in **VS Code QNX View Profiler**.
Filter in QNX View Profiler by exact process name (`sensor_node`, `ipc_security_broker`, `telemetry_genai_client`) and thread name (`actuator_ctrl`, `watchdog`, `host_bridge`, etc.).
What to point at in the trace: in `baseline-inversion`, the **`sensor_node` thread in the *Mutex* blocked state** while the **`cpu_hog` thread runs**
and `local_agg` (prio 10) never gets the CPU; in `resolution`, `local_agg` is **boosted to the waiter's priority** and `sensor_node` continues. Enable `-DISPRAY_TRACE` for user markers ("actuator output applied", "watchdog failsafe engaged", "hyd fault pulse sent").

---
## 4. Demo video script (6–8 min, all four members on camera)

| Time | Who | Show / say |
|---|---|---|
| 0:00 | M1 | Introduce iSpray + SDG 11/3. Show the architecture picture and `pidin` with three processes. Explain 100 ms = 1 simulated minute. |
| 0:45 | M1 | `./qnx_run.sh baseline-race`. Point to `torn reads` > 0 in the node summary: sensor writes header/footer, un-locked reader sees a half-updated sample. |
| 2:00 | M2 | `./qnx_run.sh baseline-inversion` with the System Profiler open. Show the hog window at t=3.5 s: sensor blocked in Mutex, `[watchdog] ... STALE ... FAIL-SAFE ENGAGED`, anomaly→actuator response of seconds. Explain Ti/Ci/Di/Pi table (`docs/TIMING_TABLE.md`). |
| 3:30 | M2 | `./qnx_run.sh resolution`. Same hog, PI mutex: no stall, response in the millisecond range, WCET log. The overpressure / over-current / tank-low faults: `FAULT ... -> E-STOP`, response in µs. Watchdog trips only for the deliberate 700 ms stall and releases. |
| 4:45 | M3 | Broker log: `[broker] REJECT ...` lines, `_PULSE_CODE_DISCONNECT` message. `./qnx_security_demo.sh`: security off → 7/9 invalid messages accepted (incl. dashboard commanding the sprayers); on → 0/9. Mention name_attach/MsgDeliverEvent. |
| 6:00 | M4 | Host dashboard window with live JSON rows and the advisory arrows; `planner: spray command sent`. Show the harness: CPU hog, corrupt packets, `./qnx_deadlock_demo.sh`. |
| 7:00 | all | Baseline-vs-Resolution table (`SUMMARY.md`), trade-offs vs FreeRTOS/µC-OS-II, close. |

---
## 5. Where each number in the report comes from
* **Table of (Ti, Ci, Di, Pi):** `docs/TIMING_TABLE.md` (design values) + `*_sensor_timing.csv`, `*_actuator_timing.csv` (measured exec/response per event) and the `act_wcet_us`, `sensor_exec_max_us` fields of the `RESULT` lines.
* **Baseline vs Resolution:** `scripts/summarize.py` output (`SUMMARY.md`). Note: every run includes one deliberate 700 ms sensor stall (watchdog test): it explains the 7 sensor misses and 1 watchdog trip that also appear in `resolution`.
* **Security:** `RESULT harness_corrupt` + broker `RESULT broker` lines.
* **Sequence gaps** in the client summary after the corrupt-packet step are caused by the harness's own valid control packet (a second sender with seq 1), not by lost telemetry.

---
## 6. Troubleshooting
| Symptom | Fix |
|---|---|
| `warning: SCHED_FIFO ... not granted` | run as root |
| No inversion in `baseline-inversion` | VM has >1 CPU → set 1 CPU or `ON="on -C 0" ./qnx_run.sh ...` |
| `name_open` keeps failing / clients wait | start the broker first (the script does); only one broker may exist |
| JSON reaches no one | host firewall / dashboard not running; the client still logs `telemetry.jsonl`; use `-H <ip>` |
| Events seem not to arrive (some QNX versions are strict about reusing an rcvid for `MsgDeliverEvent`) | the monitor and control threads also poll the broker once per second, so the system keeps working (slower); tell M3 to check `events_failed` in the broker summary |
| Compile error in QNX-only code | send the first error line to the group; most likely a header (`sys/dispatch.h`, `sys/trace.h`) or a prototype difference |

## 7. Git and AI declaration (needed for the "commit balance" and honesty rules)
Each member should commit **their own** files from their own account so the history reflects who did what:
```bash
git add proc1_sensor_actuator/sensor_node.* proc1_sensor_actuator/hydraulic_sim.* ...   # your files from section 1
git commit -m "M<n>: <what you did>" && git push
```
This package was generated with AI assistance (Claude). Declare it in section 7 of the report ("AI Usage Declaration"), and make sure every
member can explain the code they own before the demo and forum Q&A.
