#!/bin/sh
# Run the 3-process iSpray system on the QNX target.
#   usage: ./qnx_run.sh <baseline-race|baseline-inversion|resolution> [seconds]   (default: resolution, 32 s)
#   env  : BIN=./SCSE3143-HALF-GROUP-07   HOST=10.0.2.2 (host dashboard)   SEC=1 (broker security; 0 = baseline)
#          ON="on -C 0"  (pin everything to CPU 0 if the VM has several CPUs)
#          TRACE=1       (also record a System Profiler trace trace_<mode>.kev with tracelogger)
BIN=${BIN:-./SCSE3143-HALF-GROUP-07}
MODE=${1:-resolution}; SECS=${2:-32}; HOST=${HOST:-10.0.2.2}; SEC=${SEC:-1}
case "$MODE" in baseline-race|baseline-inversion|resolution) ;; *) echo "bad mode $MODE"; exit 1;; esac
echo "=== iSpray run: mode=$MODE security=$SEC duration=${SECS}s host=$HOST ==="
if [ "$TRACE" = "1" ]; then
  tracelogger -s $((SECS+4)) -f trace_$MODE.kev > tracelogger_$MODE.log 2>&1 &
  sleep 1
fi
$ON $BIN broker -s $SEC -t $((SECS+8)) > broker_$MODE.log 2>&1 &
sleep 1
$ON $BIN node --mode $MODE -t $SECS --out run > node_$MODE.log 2>&1 &
sleep 1
$ON $BIN client --scenario demo -H $HOST -t $SECS > client_$MODE.log 2>&1
wait
echo "--- result lines ---"; grep -h "^RESULT" node_$MODE.log broker_$MODE.log client_$MODE.log
echo "logs: node_$MODE.log broker_$MODE.log client_$MODE.log   csv: run_${MODE}_*.csv   json: telemetry.jsonl"
