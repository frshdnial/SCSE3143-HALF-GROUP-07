#!/bin/sh
# Security baseline vs resolution (forged / corrupted IPC packets).  usage: ./qnx_security_demo.sh
BIN=${BIN:-./SCSE3143-HALF-GROUP-07}
for SEC in 0 1; do
  echo "=== broker security=$SEC ==="
  $BIN broker -s $SEC -t 12 -q > broker_sec$SEC.log 2>&1 &
  sleep 1
  $BIN client --scenario corrupt --no-host | grep -E "expected|behaved|RESULT"
  wait
  grep "^RESULT" broker_sec$SEC.log
done
