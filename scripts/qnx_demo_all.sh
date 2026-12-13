#!/bin/sh
# qnx_demo_all.sh - Single script to demo ALL baselines & QNX resolutions concurrently
# with exact process names matching the architecture diagram for VS Code QNX View Profiler:
#   Process 1: sensor_node            (threads: sensor_node, actuator_ctrl, watchdog,
#                                               act_dispatch, hydraulic_sim, sensor_uplink,
#                                               node_link_ctl, node_link_stat, local_agg)
#   Process 2: ipc_security_broker    (thread : ipc_security_broker)
#   Process 3: telemetry_genai_client (threads: telemetry_genai_client, telem_monitor, host_bridge)
#
# Usage (on QNX VM in VirtualBox, or from VS Code terminal with --deploy):
#   ./scripts/qnx_demo_all.sh [options]
#
# Options:
#   -t, --secs N        Duration in seconds for main concurrency runs (default: 32)
#   -H, --host IP       Host dashboard IP for UDP/JSON bridge (default: 10.0.2.2)
#   --no-host           Disable UDP forwarding to host dashboard
#   --baselines-only    Run only baseline problem demos (skip resolution runs)
#   --trace             Record per-phase .kev trace files via tracelogger
#   --trace-one         Record a single combined trace_all_baselines.kev via tracelogger
#   --no-pin            Do not pin processes to CPU 0 (default pins with 'on -C 0')
#   --deploy USER@IP    Host-side helper: scp binaries + this script to QNX VM and run it
#   -h, --help          Show this help message
#
# Note on VS Code + QNX View Profiler:
#   Option A (Live capture in VS Code): Leave --trace off (default). Start Kernel Trace in
#     VS Code QNX Toolkit against your VirtualBox target, run this script, then stop capture.
#   Option B (Offline .kev): Run with --trace (or --trace-one), copy results/qnx/*.kev back
#     to your PC, and open in VS Code QNX View Profiler.
#   Filter by process name: sensor_node, ipc_security_broker, telemetry_genai_client

set -u

SECS=32
HOST=${HOST:-10.0.2.2}
NO_HOST=0
BASELINES_ONLY=0
TRACE_MODE=${TRACE:-0}   # 0=off, 1=per-phase .kev, one=single combined .kev
PIN_CPU=${PIN_CPU:-1}
DEPLOY_TARGET=""

while [ $# -gt 0 ]; do
    case "$1" in
        -t|--secs)
            SECS=$2; shift 2 ;;
        -H|--host)
            HOST=$2; shift 2 ;;
        --no-host)
            NO_HOST=1; shift ;;
        --baselines-only)
            BASELINES_ONLY=1; shift ;;
        --trace)
            TRACE_MODE=1; shift ;;
        --trace-one)
            TRACE_MODE=one; shift ;;
        --no-pin)
            PIN_CPU=0; shift ;;
        --deploy)
            DEPLOY_TARGET=$2; shift 2 ;;
        -h|--help)
            sed -n '2,28p' "$0"
            exit 0 ;;
        [0-9]*)
            SECS=$1; shift ;;
        *)
            echo "Unknown option: $1 (use --help)" >&2
            exit 1 ;;
    esac
done

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ -f "$SCRIPT_DIR/../common.mk" ] || [ -d "$SCRIPT_DIR/../nto" ]; then
    PROJ_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
else
    PROJ_DIR=$(pwd)
fi

find_bin() {
    if [ -n "${BIN:-}" ] && [ -x "$BIN" ]; then echo "$BIN"; return 0; fi
    for p in \
        "$PROJ_DIR/SCSE3143-HALF-GROUP-07" \
        "$PROJ_DIR/nto/x86_64/o/SCSE3143-HALF-GROUP-07" \
        "$PROJ_DIR/nto/aarch64/o-le/SCSE3143-HALF-GROUP-07" \
        "./SCSE3143-HALF-GROUP-07" \
        "$SCRIPT_DIR/SCSE3143-HALF-GROUP-07"
    do
        if [ -x "$p" ]; then echo "$p"; return 0; fi
    done
    return 1
}

# ---- Optional host-side deploy & run on VirtualBox QNX VM ----
if [ -n "$DEPLOY_TARGET" ]; then
    SRC_BIN=$(find_bin) || {
        echo "ERROR: Built QNX binary SCSE3143-HALF-GROUP-07 not found. Build in VS Code (QNX: build) first." >&2
        exit 1
    }
    echo "=== Deploying to QNX VirtualBox target $DEPLOY_TARGET ==="
    REMOTE_DIR=$(ssh "$DEPLOY_TARGET" 'for d in "$HOME/ispray_demo" /data/ispray_demo /var/tmp/ispray_demo /tmp/ispray_demo; do case "$d" in /ispray_demo) continue;; esac; mkdir -p "$d/scripts" 2>/dev/null && touch "$d/.w" 2>/dev/null && rm -f "$d/.w" && { echo "$d"; break; }; done')
    if [ -z "$REMOTE_DIR" ]; then
        echo "ERROR: No writable directory found on $DEPLOY_TARGET (tried \$HOME, /data, /var/tmp, /tmp)." >&2
        exit 1
    fi
    echo "Remote target dir: $REMOTE_DIR"
    scp "$SRC_BIN" "$DEPLOY_TARGET:$REMOTE_DIR/SCSE3143-HALF-GROUP-07" || exit 1
    scp "$0" "$DEPLOY_TARGET:$REMOTE_DIR/scripts/qnx_demo_all.sh" || exit 1
    FORWARD_ARGS="-t $SECS -H $HOST"
    [ "$NO_HOST" = "1" ] && FORWARD_ARGS="$FORWARD_ARGS --no-host"
    [ "$BASELINES_ONLY" = "1" ] && FORWARD_ARGS="$FORWARD_ARGS --baselines-only"
    [ "$TRACE_MODE" = "1" ] && FORWARD_ARGS="$FORWARD_ARGS --trace"
    [ "$TRACE_MODE" = "one" ] && FORWARD_ARGS="$FORWARD_ARGS --trace-one"
    [ "$PIN_CPU" = "0" ] && FORWARD_ARGS="$FORWARD_ARGS --no-pin"
    exec ssh -t "$DEPLOY_TARGET" "chmod +x $REMOTE_DIR/SCSE3143-HALF-GROUP-07 $REMOTE_DIR/scripts/qnx_demo_all.sh && cd $REMOTE_DIR && ./scripts/qnx_demo_all.sh $FORWARD_ARGS"
fi

OS_NAME=$(uname -s 2>/dev/null || echo unknown)
if [ "$OS_NAME" != "QNX" ]; then
    echo "ERROR: This script executes native QNX processes (detected OS: $OS_NAME)." >&2
    echo "Run it inside your VirtualBox QNX VM, or pass --deploy root@<qnx-vm-ip> from the host." >&2
    exit 1
fi

SRC_BIN=$(find_bin) || {
    echo "ERROR: Cannot find SCSE3143-HALF-GROUP-07 binary." >&2
    echo "Build in VS Code (QNX: build) and upload SCSE3143-HALF-GROUP-07 + scripts/qnx_demo_all.sh to the VM." >&2
    exit 1
}

OUT_DIR="$PROJ_DIR/results/qnx"
BIN_DIR="$OUT_DIR/bin"
mkdir -p "$OUT_DIR" "$BIN_DIR"

# Create the 3 exact process executables matching the architecture image so
# QNX procnto, pidin, and VS Code QNX View Profiler show exact process names.
for proc in ipc_security_broker sensor_node telemetry_genai_client; do
    cp -f "$SRC_BIN" "$BIN_DIR/$proc"
    chmod +x "$BIN_DIR/$proc"
done
PATH="$BIN_DIR:$PATH"
export PATH

ON=""
if [ "$PIN_CPU" = "1" ] && command -v on >/dev/null 2>&1; then
    if on -C 0 true >/dev/null 2>&1; then
        ON="on -C 0"
    fi
fi

HOST_ARGS="-H $HOST"
[ "$NO_HOST" = "1" ] && HOST_ARGS="--no-host"

BROKER_PID=""
NODE_PID=""
CLIENT_PID=""
TRACE_PID=""

cleanup() {
    for p in "$CLIENT_PID" "$NODE_PID" "$BROKER_PID"; do
        [ -n "$p" ] && kill -TERM "$p" 2>/dev/null || true
    done
    [ -n "$TRACE_PID" ] && kill -INT "$TRACE_PID" 2>/dev/null || true
    wait 2>/dev/null || true
}
trap cleanup INT TERM

show_concurrent_processes() {
    PHASE_TAG=$1
    SNAP_FILE="$OUT_DIR/pidin_${PHASE_TAG}.txt"
    echo "--- Concurrent process & thread verification ($PHASE_TAG) ---"
    echo "[concurrent] PIDs: ipc_security_broker=$BROKER_PID | sensor_node=$NODE_PID | telemetry_genai_client=$CLIENT_PID"
    if command -v pidin >/dev/null 2>&1; then
        {
            echo "=== pidin snapshot ($PHASE_TAG) ==="
            for p in "$BROKER_PID" "$NODE_PID" "$CLIENT_PID"; do
                if kill -0 "$p" 2>/dev/null; then
                    pidin -p "$p" 2>/dev/null || true
                fi
            done
        } | tee "$SNAP_FILE"
    else
        ps -ef 2>/dev/null | grep -E "PID|ipc_security_broker|sensor_node|telemetry_genai_client" | tee "$SNAP_FILE" || true
    fi
}

run_concurrent_stage() {
    TAG=$1
    TITLE=$2
    BROKER_ARGS=$3
    NODE_ARGS=$4
    CLIENT_ARGS=$5
    STAGE_SECS=$6
    PIDIN_DELAY=$7

    echo ""
    echo "========================================================================"
    echo "STAGE: $TITLE"
    echo "  Processes running concurrently: ipc_security_broker + sensor_node + telemetry_genai_client"
    echo "========================================================================"

    PHASE_TRACE_PID=""
    if [ "$TRACE_MODE" = "1" ] && command -v tracelogger >/dev/null 2>&1; then
        rm -f "$OUT_DIR/trace_${TAG}.kev"
        tracelogger -s $((STAGE_SECS + 6)) -f "$OUT_DIR/trace_${TAG}.kev" > "$OUT_DIR/tracelogger_${TAG}.log" 2>&1 &
        PHASE_TRACE_PID=$!
        TRACE_PID=$PHASE_TRACE_PID
        sleep 1
    fi

    # 1. Process 2: ipc_security_broker
    $ON ipc_security_broker $BROKER_ARGS > "$OUT_DIR/broker_${TAG}.log" 2>&1 &
    BROKER_PID=$!
    sleep 1

    # 2. Process 1: sensor_node (contains sensor_node, hydraulic_sim, actuator_ctrl, watchdog, local_agg)
    $ON sensor_node $NODE_ARGS > "$OUT_DIR/node_${TAG}.log" 2>&1 &
    NODE_PID=$!
    sleep 1

    # 3. Process 3: telemetry_genai_client (contains telem_monitor, host_bridge, harness)
    $ON telemetry_genai_client $CLIENT_ARGS > "$OUT_DIR/client_${TAG}.log" 2>&1 &
    CLIENT_PID=$!

    # Wait until cpu_hog / worker threads are active, then prove all 3 processes run concurrently
    sleep "$PIDIN_DELAY"
    show_concurrent_processes "$TAG"

    # Wait for client and node to finish
    wait "$CLIENT_PID" 2>/dev/null || true
    wait "$NODE_PID" 2>/dev/null || true

    # Let broker flush summary and exit cleanly
    sleep 1
    if kill -0 "$BROKER_PID" 2>/dev/null; then
        kill -TERM "$BROKER_PID" 2>/dev/null || true
    fi
    wait "$BROKER_PID" 2>/dev/null || true

    BROKER_PID=""
    NODE_PID=""
    CLIENT_PID=""

    if [ -n "$PHASE_TRACE_PID" ]; then
        kill -INT "$PHASE_TRACE_PID" 2>/dev/null || true
        wait "$PHASE_TRACE_PID" 2>/dev/null || true
        TRACE_PID=""
        echo "[trace] saved $OUT_DIR/trace_${TAG}.kev"
    fi

    if [ -f "telemetry.jsonl" ]; then
        mv -f "telemetry.jsonl" "$OUT_DIR/telemetry_${TAG}.jsonl"
    fi

    echo "--- RESULT lines ($TAG) ---"
    grep -h "^RESULT" "$OUT_DIR/node_${TAG}.log" "$OUT_DIR/broker_${TAG}.log" "$OUT_DIR/client_${TAG}.log" 2>/dev/null || true
}

echo "========================================================================"
echo " SCSE3143 Group 07 - iSpray QNX SIL Unified Concurrent Demo"
echo " Source binary : $SRC_BIN"
echo " Named binaries: $BIN_DIR/{ipc_security_broker,sensor_node,telemetry_genai_client}"
echo " CPU pinning   : ${ON:-none}"
echo " Duration/run  : ${SECS}s   Host bridge: $([ "$NO_HOST" = "1" ] && echo disabled || echo "$HOST:5005")"
echo " Trace mode    : $TRACE_MODE   Output dir: $OUT_DIR"
echo "========================================================================"

if [ "$TRACE_MODE" = "one" ] && command -v tracelogger >/dev/null 2>&1; then
    TOTAL_EST=$((SECS * 3 + 55))
    rm -f "$OUT_DIR/trace_all_baselines.kev"
    tracelogger -s "$TOTAL_EST" -f "$OUT_DIR/trace_all_baselines.kev" > "$OUT_DIR/tracelogger_all.log" 2>&1 &
    TRACE_PID=$!
    sleep 1
    echo "[trace] combined trace recording -> $OUT_DIR/trace_all_baselines.kev"
fi

# 1. Baseline A: Race Condition (use_lock=0)
run_concurrent_stage \
    "baseline-race" \
    "Baseline A - Race Condition (unprotected shared sample, torn reads)" \
    "-s 1 -t $((SECS + 5))" \
    "--mode baseline-race -t $SECS --out $OUT_DIR/run" \
    "--scenario demo $HOST_ARGS -t $SECS" \
    "$SECS" \
    2

# 2. Baseline B: Priority Inversion (use_lock=1, PTHREAD_PRIO_NONE + prio-30 cpu_hog)
#    Sleep 4s before pidin so t=+3.5s cpu_hog window is captured inside pidin!
run_concurrent_stage \
    "baseline-inversion" \
    "Baseline B - Priority Inversion (no PI mutex + prio-30 cpu_hog)" \
    "-s 1 -t $((SECS + 5))" \
    "--mode baseline-inversion -t $SECS --out $OUT_DIR/run" \
    "--scenario demo $HOST_ARGS -t $SECS" \
    "$SECS" \
    4

# 3. QNX Resolution: Mutex with PTHREAD_PRIO_INHERIT + Full Broker Security
if [ "$BASELINES_ONLY" != "1" ]; then
    run_concurrent_stage \
        "resolution" \
        "QNX Resolution - PTHREAD_PRIO_INHERIT + Full Security" \
        "-s 1 -t $((SECS + 5))" \
        "--mode resolution -t $SECS --out $OUT_DIR/run" \
        "--scenario demo $HOST_ARGS -t $SECS" \
        "$SECS" \
        4
fi

# 4. Baseline C: Security Disabled (-s 0) vs Enforced (-s 1), all 3 processes concurrent
run_concurrent_stage \
    "security_off" \
    "Baseline C - Security DISABLED (ipc_security_broker -s 0)" \
    "-s 0 -t 10" \
    "--mode resolution -t 6 --out $OUT_DIR/sec0" \
    "--scenario corrupt $HOST_ARGS -t 6" \
    6 \
    2

if [ "$BASELINES_ONLY" != "1" ]; then
    run_concurrent_stage \
        "security_on" \
        "Security Resolution - Security ENFORCED (ipc_security_broker -s 1)" \
        "-s 1 -t 10" \
        "--mode resolution -t 6 --out $OUT_DIR/sec1" \
        "--scenario corrupt $HOST_ARGS -t 6" \
        6 \
        2
fi

# 5. Baseline D: Lock-Order Deadlock vs Global Lock Order, all 3 processes concurrent
run_concurrent_stage \
    "deadlock" \
    "Baseline D - Opposite Lock-Order Deadlock" \
    "-s 1 -t 8" \
    "--mode resolution -t 4 --out $OUT_DIR/dl0" \
    "--scenario deadlock $HOST_ARGS -t 4" \
    4 \
    1

if [ "$BASELINES_ONLY" != "1" ]; then
    run_concurrent_stage \
        "deadlock_fix" \
        "Deadlock Resolution - Global Lock Ordering" \
        "-s 1 -t 8" \
        "--mode resolution -t 4 --out $OUT_DIR/dl1" \
        "--scenario deadlock-fix $HOST_ARGS -t 4" \
        4 \
        1
fi

if [ "$TRACE_MODE" = "one" ] && [ -n "$TRACE_PID" ]; then
    kill -INT "$TRACE_PID" 2>/dev/null || true
    wait "$TRACE_PID" 2>/dev/null || true
    TRACE_PID=""
    echo "[trace] combined trace saved -> $OUT_DIR/trace_all_baselines.kev"
fi

# ---- Generate comparison summary (pure awk so it works on QNX without Python) ----
SUMMARY_FILE="$OUT_DIR/SUMMARY.md"
set --
for f in \
    "$OUT_DIR/node_baseline-race.log" \
    "$OUT_DIR/node_baseline-inversion.log" \
    "$OUT_DIR/node_resolution.log" \
    "$OUT_DIR/client_security_off.log" \
    "$OUT_DIR/client_security_on.log" \
    "$OUT_DIR/client_deadlock.log" \
    "$OUT_DIR/client_deadlock_fix.log"
do
    [ -f "$f" ] && set -- "$@" "$f"
done

if [ $# -gt 0 ]; then
awk '
function parse_line(line, arr,   n, i, k, v, p, f) {
    n = split(line, f, /[ \t]+/)
    for (i = 1; i <= n; i++) {
        p = index(f[i], "=")
        if (p > 0) {
            k = substr(f[i], 1, p - 1)
            v = substr(f[i], p + 1)
            arr[k] = v
        }
    }
}
/^RESULT mode=baseline-race /      { parse_line($0, race) }
/^RESULT mode=baseline-inversion / { parse_line($0, inv) }
/^RESULT mode=resolution /         { if (!( "agg_torn" in res )) parse_line($0, res) }
/^RESULT harness_corrupt / {
    if (FILENAME ~ /security_off/) parse_line($0, sec0)
    else if (FILENAME ~ /security_on/) parse_line($0, sec1)
}
/^RESULT harness_deadlock / {
    if ($0 ~ /fix=0/) parse_line($0, dl0)
    else if ($0 ~ /fix=1/) parse_line($0, dl1)
}
END {
    print "## QNX Concurrency & Security Baseline vs Resolution Summary\n"
    printf "| Metric | baseline-race | baseline-inversion | resolution |\n"
    printf "|---|---|---|---|\n"
    printf "| torn reads %% | %s | %s | %s |\n", race["agg_torn_pct"]?race["agg_torn_pct"]:"-", inv["agg_torn_pct"]?inv["agg_torn_pct"]:"-", res["agg_torn_pct"]?res["agg_torn_pct"]:"-"
    printf "| torn reads | %s | %s | %s |\n", race["agg_torn"]?race["agg_torn"]:"-", inv["agg_torn"]?inv["agg_torn"]:"-", res["agg_torn"]?res["agg_torn"]:"-"
    printf "| sensor mutex wait max (us) | %s | %s | %s |\n", race["sensor_lockwait_max_us"]?race["sensor_lockwait_max_us"]:"-", inv["sensor_lockwait_max_us"]?inv["sensor_lockwait_max_us"]:"-", res["sensor_lockwait_max_us"]?res["sensor_lockwait_max_us"]:"-"
    printf "| sensor wake lateness max (us) | %s | %s | %s |\n", race["sensor_late_max_us"]?race["sensor_late_max_us"]:"-", inv["sensor_late_max_us"]?inv["sensor_late_max_us"]:"-", res["sensor_late_max_us"]?res["sensor_late_max_us"]:"-"
    printf "| sensor deadline misses (D=100 ms) | %s | %s | %s |\n", race["sensor_misses"]?race["sensor_misses"]:"-", inv["sensor_misses"]?inv["sensor_misses"]:"-", res["sensor_misses"]?res["sensor_misses"]:"-"
    printf "| anomaly->actuator max (us) | %s | %s | %s |\n", race["act_anomaly_resp_max_us"]?race["act_anomaly_resp_max_us"]:"-", inv["act_anomaly_resp_max_us"]?inv["act_anomaly_resp_max_us"]:"-", res["act_anomaly_resp_max_us"]?res["act_anomaly_resp_max_us"]:"-"
    printf "| fault->actuator max (us) | %s | %s | %s |\n", race["act_fault_resp_max_us"]?race["act_fault_resp_max_us"]:"-", inv["act_fault_resp_max_us"]?inv["act_fault_resp_max_us"]:"-", res["act_fault_resp_max_us"]?res["act_fault_resp_max_us"]:"-"
    printf "| actuator WCET (us) | %s | %s | %s |\n", race["act_wcet_us"]?race["act_wcet_us"]:"-", inv["act_wcet_us"]?inv["act_wcet_us"]:"-", res["act_wcet_us"]?res["act_wcet_us"]:"-"
    printf "| actuator deadline misses (D=50 ms) | %s | %s | %s |\n", race["act_misses"]?race["act_misses"]:"-", inv["act_misses"]?inv["act_misses"]:"-", res["act_misses"]?res["act_misses"]:"-"
    printf "| watchdog trips | %s | %s | %s |\n", race["wdog_trips"]?race["wdog_trips"]:"-", inv["wdog_trips"]?inv["wdog_trips"]:"-", res["wdog_trips"]?res["wdog_trips"]:"-"
    printf "| time in FAIL-SAFE (ms) | %s | %s | %s |\n", race["failsafe_ms"]?race["failsafe_ms"]:"-", inv["failsafe_ms"]?inv["failsafe_ms"]:"-", res["failsafe_ms"]?res["failsafe_ms"]:"-"
    print ""
    if ("invalid_accepted" in sec0)
        printf "- Security OFF (baseline): %s of %d invalid/forged IPC messages ACCEPTED\n", sec0["invalid_accepted"], (sec0["cases"] - 1)
    if ("invalid_accepted" in sec1)
        printf "- Security ON (resolution): %s of %d invalid/forged IPC messages ACCEPTED\n", sec1["invalid_accepted"], (sec1["cases"] - 1)
    if ("deadlocks" in dl0)
        printf "- Deadlock baseline (opposite lock order): deadlocks=%s (%s ms)\n", dl0["deadlocks"], dl0["ms"]
    if ("deadlocks" in dl1)
        printf "- Deadlock resolution (global lock order): deadlocks=%s (%s ms)\n", dl1["deadlocks"], dl1["ms"]
}
' "$@" > "$SUMMARY_FILE" 2>/dev/null || true
fi

echo ""
cat "$SUMMARY_FILE"
echo ""
echo "========================================================================"
echo " VS Code QNX View Profiler Filtering Guide:"
echo "   Processes : sensor_node | ipc_security_broker | telemetry_genai_client"
echo "   Threads in sensor_node            : sensor_node, actuator_ctrl, watchdog,"
echo "                                       act_dispatch, hydraulic_sim, local_agg, cpu_hog"
echo "   Threads in telemetry_genai_client : telem_monitor, host_bridge, cpu_hog"
echo " Logs, CSVs, pidin snapshots & traces saved in: $OUT_DIR"
echo "========================================================================"
