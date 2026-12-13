#!/bin/sh
# Optional 3rd concurrency problem (deadlock): opposite lock order vs one global lock order.
BIN=${BIN:-./SCSE3143-HALF-GROUP-07}
$BIN client --scenario deadlock; $BIN client --scenario deadlock-fix
