#!/bin/sh
# qnx_trace_modes.sh - run the 3 iSpray processes CONCURRENTLY in each of the 3 concurrency modes and
# record ONE System-Profiler trace (.kev) per mode, to open in VS Code (QNX System/View Profiler).
#
#   Process 1  sensor_node             sensor_node, actuator_ctrl, act_dispatch, watchdog, hydraulic_sim,
#                                      local_agg, sensor_uplink, node_link_*          (Members 1 + 2)
#   Process 2  ipc_security_broker     ipc_security_broker                             (Member 3)
#   Process 3  telemetry_genai_client  telem_monitor, host_bridge, cpu_hog, harness    (Member 4)
#
#   Mode 1  baseline-race       unprotected shared sample            -> TORN READ markers
#   Mode 2  baseline-inversion  mutex WITHOUT priority inheritance   -> sensor_node blocked in MUTEX while cpu_hog runs
#   Mode 3  resolution          mutex WITH PTHREAD_PRIO_INHERIT      -> local_agg boosted, no stall
#
# Run it ON THE QNX VM (VirtualBox), as root:    ./scripts/qnx_trace_modes.sh [options] [mode ...]
#   -t, --secs N       seconds per mode (default 32; the demo timeline ends at 29.5 s)
#   -H, --host IP      host dashboard IP for the UDP/JSON bridge (default 10.0.2.2 = VirtualBox NAT host)
#   --no-host          do not send UDP to the host
#   --combined         record ONE continuous trace_all_modes.kev (3 runs back to back) INSTEAD of 3 files
#                      (the kernel allows only one trace session at a time)
#   --no-trace         run the processes only (use this when you start Kernel Trace from VS Code yourself)
#   --no-pin           do NOT pin to CPU 0 (priority inversion will usually NOT show on a multi-core VM)
#   mode ...           run only some modes (default: baseline-race baseline-inversion resolution)
#
# Output (results/qnx/):  trace_<mode>.kev  node_/broker_/client_<mode>.log  pidin_<mode>_*.txt  SUMMARY.md
#                         export/  <- flat copy of everything worth fetching to the PC

set -u

SECS=32
HOST=${HOST:-10.0.2.2}
NO_HOST=0
COMBINED=0
DO_TRACE=1
PIN=1
MODES=""

while [ $# -gt 0 ]; do
    case "$1" in
        -t|--secs)   SECS=$2; shift 2 ;;
        -H|--host)   HOST=$2; shift 2 ;;
        --no-host)   NO_HOST=1; shift ;;
        --combined)  COMBINED=1; shift ;;
        --no-trace)  DO_TRACE=0; shift ;;
        --no-pin)    PIN=0; shift ;;
        -h|--help)   sed -n '2,25p' "$0"; exit 0 ;;
        baseline-race|baseline-inversion|resolution) MODES="$MODES $1"; shift ;;
        [0-9]*)      SECS=$1; shift ;;
        *)           echo "Unknown option: $1 (use --help)" >&2; exit 1 ;;
    esac
done
[ -z "$MODES" ] && MODES="baseline-race baseline-inversion resolution"

# ---------------------------------------------------------------- environment checks
if [ "$(uname -s 2>/dev/null)" != "QNX" ]; then
    echo "ERROR: this script must run on the QNX VM (detected: $(uname -s 2>/dev/null))." >&2
    echo "       In VS Code use the task 'iSpray: RUN 3 modes + record .kev (on VM)'." >&2
    exit 1
fi
if [ "$(id -u 2>/dev/null)" != "0" ]; then
    echo "WARNING: not root -> SCHED_FIFO priorities are NOT granted and the modes will not behave as designed." >&2
fi

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PROJ_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)

SRC_BIN=""
for p in "${BIN:-}" "$PROJ_DIR/SCSE3143-HALF-GROUP-07" "$PROJ_DIR/nto/x86_64/o/SCSE3143-HALF-GROUP-07" \
         "$PROJ_DIR/nto/aarch64/o-le/SCSE3143-HALF-GROUP-07" "./SCSE3143-HALF-GROUP-07"; do
    if [ -n "$p" ] && [ -x "$p" ]; then SRC_BIN=$p; break; fi
done
if [ -z "$SRC_BIN" ]; then
    echo "ERROR: binary SCSE3143-HALF-GROUP-07 not found next to the project. Build + deploy first." >&2
    exit 1
fi

OUT_DIR="$PROJ_DIR/results/qnx"
BIN_DIR="$OUT_DIR/bin"
EXP_DIR="$OUT_DIR/export"
mkdir -p "$OUT_DIR" "$BIN_DIR" "$EXP_DIR"
cd "$OUT_DIR" || exit 1                      # telemetry.jsonl is written to the current directory

# Exact process names (pidin / profiler show the executable name)
for proc in ipc_security_broker sensor_node telemetry_genai_client; do
    cp -f "$SRC_BIN" "$BIN_DIR/$proc" && chmod +x "$BIN_DIR/$proc"
done
PATH="$BIN_DIR:$PATH"; export PATH

if [ "$DO_TRACE" = "1" ] && ! command -v tracelogger >/dev/null 2>&1; then
    echo "ERROR: tracelogger not found on the target. Use --no-trace and capture with VS Code Kernel Trace instead." >&2
    exit 1
fi

# ---------------------------------------------------------------- CPU pinning (mandatory for priority inversion)
ON=""
if [ "$PIN" = "1" ]; then
    if command -v on >/dev/null 2>&1 && on -C 0 sh -c ':' >/dev/null 2>&1; then
        ON="on -C 0"
    else
        echo "ERROR: cannot pin to CPU 0 with 'on -C 0'. Without pinning the prio-30 cpu_hog runs on the other core" >&2
        echo "       and priority inversion does not occur. Either give the VM 1 CPU in VirtualBox, or re-run with --no-pin." >&2
        exit 1
    fi
fi
HOST_ARGS="-H $HOST"; [ "$NO_HOST" = "1" ] && HOST_ARGS="--no-host"

BROKER_PID=""; NODE_PID=""; CLIENT_PID=""; TL_PID=""
cleanup() {
    [ -n "$TL_PID" ] && kill -TERM "$TL_PID" 2>/dev/null
    for p in "$CLIENT_PID" "$NODE_PID" "$BROKER_PID"; do [ -n "$p" ] && kill -TERM "$p" 2>/dev/null; done
    wait 2>/dev/null
}
trap cleanup INT TERM

banner() { echo "------------------------------------------------------------------------"; echo "$1"; echo "------------------------------------------------------------------------"; }

snapshot() {   # $1 = mode, $2 = label : proves the three processes + their threads exist at the same time
    f="$OUT_DIR/pidin_$1_$2.txt"
    {
        echo "=== pidin ($1, $2) $(date 2>/dev/null) ==="
        if command -v pidin >/dev/null 2>&1; then
            for n in ipc_security_broker sensor_node telemetry_genai_client; do pidin -p "$n" 2>/dev/null; done
            echo "--- process list ---"
            pidin 2>/dev/null | grep -E "PID|ipc_security_broker|sensor_node|telemetry_genai_client"
        else
            ps -ef 2>/dev/null | grep -E "ipc_security_broker|sensor_node|telemetry_genai_client"
        fi
    } > "$f" 2>&1
    echo "[concurrent] snapshot of all 3 processes saved: $(basename "$f")"
    grep -E "ipc_security_broker|sensor_node|telemetry_genai_client" "$f" | grep -v "^===" | head -3
}

run_mode() {
    MODE=$1
    export ISPRAY_MODE="$MODE"                 # every process emits it as its first trace marker
    banner "MODE: $MODE   (sensor_node + ipc_security_broker + telemetry_genai_client running CONCURRENTLY, ${SECS}s)"

    TL_PID=""
    if [ "$DO_TRACE" = "1" ] && [ "$COMBINED" = "0" ]; then
        rm -f "$OUT_DIR/trace_$MODE.kev"
        tracelogger -s $((SECS + 14)) -f "$OUT_DIR/trace_$MODE.kev" > "$OUT_DIR/tracelogger_$MODE.log" 2>&1 &
        TL_PID=$!
        sleep 2
    fi

    # Process 2 first (name_attach), then Process 1, then Process 3 (name_open + fault-injection harness)
    $ON ipc_security_broker -s 1 -t $((SECS + 5)) > "$OUT_DIR/broker_$MODE.log" 2>&1 &
    BROKER_PID=$!;  sleep 1
    $ON sensor_node --mode "$MODE" -t "$SECS" --out "$OUT_DIR/run" > "$OUT_DIR/node_$MODE.log" 2>&1 &
    NODE_PID=$!;    sleep 1
    $ON telemetry_genai_client --scenario demo $HOST_ARGS -t "$SECS" > "$OUT_DIR/client_$MODE.log" 2>&1 &
    CLIENT_PID=$!

    sleep 3;  snapshot "$MODE" "t3s_before_hog"
    sleep 2;  snapshot "$MODE" "t5s_inside_hog_window"     # demo timeline: cpu_hog window #1 = +3.5 .. +6.5 s after client start

    wait "$CLIENT_PID" 2>/dev/null
    wait "$NODE_PID" 2>/dev/null
    sleep 1
    kill -TERM "$BROKER_PID" 2>/dev/null; wait "$BROKER_PID" 2>/dev/null
    BROKER_PID=""; NODE_PID=""; CLIENT_PID=""

    if [ -n "$TL_PID" ]; then wait "$TL_PID" 2>/dev/null; TL_PID=""; fi   # let tracelogger close the file cleanly
    [ -f telemetry.jsonl ] && mv -f telemetry.jsonl "telemetry_$MODE.jsonl"

    if [ -f "$OUT_DIR/trace_$MODE.kev" ]; then
        echo "[trace] $OUT_DIR/trace_$MODE.kev  ($(ls -l "$OUT_DIR/trace_$MODE.kev" | awk '{print $5}') bytes)"
    fi
    echo "--- RESULT lines ($MODE) ---"
    grep -h "^RESULT" "$OUT_DIR/node_$MODE.log" "$OUT_DIR/broker_$MODE.log" "$OUT_DIR/client_$MODE.log" 2>/dev/null
}

banner "iSpray QNX concurrency demo | binary: $SRC_BIN | CPU pin: ${ON:-NONE} | trace: $([ $DO_TRACE = 1 ] && echo on || echo off) | modes:$MODES"

if [ "$DO_TRACE" = "1" ] && [ "$COMBINED" = "1" ]; then
    n=0; for m in $MODES; do n=$((n + 1)); done
    rm -f "$OUT_DIR/trace_all_modes.kev"
    tracelogger -s $((n * (SECS + 12) + 6)) -f "$OUT_DIR/trace_all_modes.kev" > "$OUT_DIR/tracelogger_all.log" 2>&1 &
    ALL_TL=$!
    sleep 2
    echo "[trace] combined recording -> trace_all_modes.kev (MODE markers separate the three runs)"
fi

for m in $MODES; do
    run_mode "$m"
    sleep 2
done

if [ "${ALL_TL:-}" != "" ]; then wait "$ALL_TL" 2>/dev/null; echo "[trace] combined trace saved: $OUT_DIR/trace_all_modes.kev"; fi

# ---------------------------------------------------------------- comparison table (pure awk, no python on QNX)
SUMMARY="$OUT_DIR/SUMMARY.md"
{
echo "## iSpray on QNX: baseline vs resolution (measured on this VM)"
echo ""
for m in $MODES; do
    awk -v mode="$m" '
    /^RESULT mode=/ { for (i = 1; i <= NF; i++) { p = index($i, "="); if (p) v[substr($i, 1, p - 1)] = substr($i, p + 1) } }
    END {
        printf "### %s\n", mode
        printf "- torn reads: %s of %s (%s%%)\n", v["agg_torn"], v["agg_reads"], v["agg_torn_pct"]
        printf "- sensor mutex wait max: %s us   sensor wake lateness max: %s us   sensor deadline misses: %s\n", v["sensor_lockwait_max_us"], v["sensor_late_max_us"], v["sensor_misses"]
        printf "- anomaly->actuator max: %s us   fault->actuator max: %s us   actuator WCET: %s us   actuator misses: %s\n", v["act_anomaly_resp_max_us"], v["act_fault_resp_max_us"], v["act_wcet_us"], v["act_misses"]
        printf "- watchdog trips: %s   time in FAIL-SAFE: %s ms\n\n", v["wdog_trips"], v["failsafe_ms"]
    }' "$OUT_DIR/node_$m.log" 2>/dev/null
done
} > "$SUMMARY"
cat "$SUMMARY"

# ---------------------------------------------------------------- flat export folder for scp
rm -f "$EXP_DIR"/*
for f in "$OUT_DIR"/*.kev "$OUT_DIR"/*.log "$OUT_DIR"/pidin_*.txt "$OUT_DIR"/telemetry_*.jsonl "$OUT_DIR"/run_*.csv "$SUMMARY"; do
    [ -f "$f" ] && cp -f "$f" "$EXP_DIR/"
done

echo ""
echo "========================================================================"
echo " Done. Files for your PC are in: $EXP_DIR"
echo " In VS Code run task 'iSpray: FETCH traces from VM', then open traces/trace_<mode>.kev"
echo "========================================================================"
