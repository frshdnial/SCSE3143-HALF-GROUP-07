#!/bin/bash
# LINUX desk test of the whole system (threads + QNX emulation), pinned to ONE CPU like the QNX VM.
# Needs: gcc, python3.  Run as root so SCHED_FIFO is granted.   usage: scripts/desk_test.sh [seconds]
set -e
cd "$(dirname "$0")/.."
SECS=${1:-32}
make -f Makefile.desk >/dev/null
mkdir -p results/desk; cd results/desk
BIN=../../ispray_desk
python3 ../../host/dashboard_genai.py --port 5005 --quiet --csv host_dashboard.csv > host.log 2>&1 &
HP=$!; sleep 1
for m in baseline-race baseline-inversion resolution; do
  echo ">>> $m"; taskset -c 0 $BIN all --mode $m -t $SECS --out run > $m.log 2>&1 || true
done
taskset -c 0 $BIN all --mode resolution --scenario corrupt -s 0 -t 4 --no-host --out sec0 > security_off.log 2>&1 || true
taskset -c 0 $BIN all --mode resolution --scenario corrupt -s 1 -t 4 --no-host --out sec1 > security_on.log 2>&1 || true
($BIN client --scenario deadlock; $BIN client --scenario deadlock-fix) > deadlock.log || true
kill $HP 2>/dev/null || true; sleep 0.5
python3 ../../scripts/summarize.py . > ../SUMMARY.md; cat ../SUMMARY.md
