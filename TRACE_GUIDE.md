# TRACE_GUIDE – 3 processes × 3 modes → 3 `.kev` files (VS Code + QNX VM in VirtualBox)

## What runs
Three QNX processes run **at the same time** in every mode (names match the architecture table):

| Process | Executable name | Threads you will see in the profiler |
|---|---|---|
| 1 (Members 1+2) | `sensor_node` | `node_main`, `sensor_node` (50), `hydraulic_sim` (50), `act_dispatch` (61), `actuator_ctrl` (60), `watchdog` (62), `sensor_uplink` (40), `node_link_ctl` (42), `node_link_stat`, `local_agg` (10) |
| 2 (Member 3) | `ipc_security_broker` | `ipc_security_broker` (45) |
| 3 (Member 4) | `telemetry_genai_client` | `telemetry_genai_client`, `telem_monitor` (20), `host_bridge` (15), `cpu_hog` (30, only during the stress windows) |

| Mode | Command line of `sensor_node` | What goes wrong / is fixed |
|---|---|---|
| `baseline-race` | `--mode baseline-race` | shared sample unprotected → `local_agg` reads a half-written sample (**TORN READ**) |
| `baseline-inversion` | `--mode baseline-inversion` | mutex **without** priority inheritance + prio-30 `cpu_hog` → `sensor_node` (50) stuck behind `local_agg` (10) |
| `resolution` | `--mode resolution` | mutex with `PTHREAD_PRIO_INHERIT` → `local_agg` is boosted, no torn reads, no stall |

The same scripted fault timeline (`common/demo_timeline.h`) is used in all three modes, so the three traces are directly comparable.

## One-time setup
1. **VirtualBox VM: give it ONE CPU** (Settings → System → Processor = 1). Your earlier `trace.kev` header says `TRACE_CPU_NUM::2`: with 2 CPUs the `cpu_hog` can run on the other core and the inversion disappears. The script also pins with `on -C 0` and **stops with an error** if it cannot (use `--no-pin` only if you accept that).
2. Edit **`.vscode/settings.json`** (one place) so it matches how you reach the VM:
   * NAT + port forward (host 2222 → guest 22): `"ispray.target": "root@127.0.0.1"`, `"ispray.sshPort": "2222"` (default in the zip)
   * Host-only/bridged: `"ispray.target": "root@192.168.56.101"` (your VM IP), `"ispray.sshPort": "22"`
   * ARM VM: `"ispray.binary": "nto/aarch64/o-le/SCSE3143-HALF-GROUP-07"`
3. `sshd` must be running on the VM and you must be able to log in as **root** (SCHED_FIFO needs it).

## Run it (VS Code: Terminal → Run Task…)
| Task | What it does |
|---|---|
| `iSpray: ALL (build, deploy, run, fetch)` | everything below in sequence |
| `QNX: build` | builds `nto/x86_64/o/SCSE3143-HALF-GROUP-07` |
| `iSpray: 2 DEPLOY to VM` | `scp` binary + `scripts/qnx_trace_modes.sh` to `/tmp/ispray` |
| `iSpray: 3 RUN 3 modes + record .kev (on VM)` | runs the 3 modes one after another (≈ 45 s each), **one `tracelogger` capture per mode** |
| `iSpray: 3x RUN one mode (pick)` | only one mode (pick list) |
| `iSpray: 3c RUN combined single .kev` | one continuous `trace_all_modes.kev` with the three runs back to back |
| `iSpray: 4 FETCH traces from VM` | copies `.kev`, logs, `SUMMARY.md` into `./traces/` |

Result in `./traces/`:
```
trace_baseline-race.kev   trace_baseline-inversion.kev   trace_resolution.kev
node_<mode>.log  broker_<mode>.log  client_<mode>.log  SUMMARY.md  pidin_<mode>_*.txt
```
Open a `.kev` in VS Code with the QNX profiler extension.

Without VS Code tasks (on the VM): `./scripts/qnx_trace_modes.sh -t 32` (all modes) or `./scripts/qnx_trace_modes.sh baseline-inversion`.
If you prefer to start **Kernel Trace from the VS Code QNX Toolkit** yourself: `./scripts/qnx_trace_modes.sh --no-trace`.

## What to look for in each `.kev` (expected pattern – confirm it on your own run)
Filter by **process name**, then by **thread name**. Every process emits `START proc=… ISPRAY_MODE=…` as its first user event, so you can confirm which mode a file is.

User-event codes (QNX profiler → events list, class *User*): `0` process/mode banner · `1` hyd fault pulse · `2` actuator output applied · `3`/`6` watchdog FAIL-SAFE engaged/released · `4` sensor blocked on mutex · `5` TORN READ · `10` demo step label · `11`/`12` cpu_hog start/end · `20` broker REJECT · `21` client disconnect.

| | `baseline-race` | `baseline-inversion` | `resolution` |
|---|---|---|---|
| user events | many `TORN READ header!=footer` | `cpu_hog START`, then `sensor_node blocked on mutex … ms`, `watchdog failsafe engaged` | `cpu_hog START/END`, **no** TORN READ, **no** blocked-on-mutex |
| `sensor_node` thread state | never in MUTEX | long **MUTEX-blocked** bar during each hog window (≈ 2.5–3 s) | at most a ~2 ms MUTEX wait |
| `local_agg` (prio 10) | runs normally | **READY but not running** while `cpu_hog` (30) owns CPU 0 – the inversion | runs at the waiter's priority (boosted to 50) while it holds the mutex |
| `actuator_ctrl` / `watchdog` | on time | the anomaly pulse reaches `actuator_ctrl` seconds late (the sensor was blocked, the actuator itself is not); watchdog trips | on time |
| broker / client | same traffic in all modes | | |

Process 2 (`ipc_security_broker`) is the same in the three modes: `MsgReceive` → `MsgReply` bursts and `MsgDeliverEvent` to the client, plus `broker REJECT …` markers when the harness sends corrupted packets (demo step at +24.5 s). Process 3 shows `telem_monitor` woken by those events, `host_bridge` once per second, and the `cpu_hog` windows at +3.5 s, +18.5 s.

## Honest status (read before the demo)
* The **`.kev` files cannot be produced off-target**: they are recorded by `tracelogger` on your QNX VM. None are included in the zip.
* I built and ran the whole project on **Linux** (QNX emulation in `common/qnx_compat.c`): all three modes behave as described (torn reads only in `baseline-race`; multi-second mutex wait only in `baseline-inversion`; ~2 ms bounded wait in `resolution`). Those are logic checks, not QNX timings.
* The new code is small: user-event markers (`TRACE_MARK`), the mode banner in `main.c`, the run script and the VS Code tasks. The trace-marker path was only syntax-checked against a mock `<sys/trace.h>`, **not compiled with `qcc`**. If `qcc` rejects it, build with `make ISPRAY_TRACE=0` – everything else works and the kernel trace (thread states, scheduling, IPC) is unaffected.
* Real numbers for the report must come from your VM run (`SUMMARY.md`, `node_<mode>.log`).

## Troubleshooting
| Symptom | Fix |
|---|---|
| `ERROR: cannot pin to CPU 0` | set the VM to 1 CPU, or `--no-pin` (inversion may not show) |
| `scp`: *subsystem request failed* / no sftp | add `-O` to the `scp` commands in `.vscode/tasks.json` |
| `tracelogger not found` | use `--no-trace` and capture with VS Code Kernel Trace |
| `.kev` very large | lower the run time: `"ispray.secs": "30"` (timeline ends at 29.5 s) |
| `baseline-inversion` looks like `resolution` | VM still has 2 CPUs / pinning off / not root |
| process names not shown in the profiler | start the capture **before** the processes (the script does this: tracelogger starts 2 s earlier) |
