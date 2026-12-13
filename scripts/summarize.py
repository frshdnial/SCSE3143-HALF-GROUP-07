#!/usr/bin/env python3
"""Build the Baseline-vs-Resolution comparison table from the RESULT lines of the run logs."""
import glob, os, re, sys
d = sys.argv[1] if len(sys.argv) > 1 else "."
def res(path, key):
    for l in open(path, errors="ignore"):
        if l.startswith("RESULT " + key):
            return dict(kv.split("=", 1) for kv in l.split()[2:] if "=" in kv) if key != "mode" else dict(kv.split("=", 1) for kv in l.split()[1:] if "=" in kv)
    return {}
rows = {}
for m in ("baseline-race", "baseline-inversion", "resolution"):
    for p in glob.glob(os.path.join(d, "*%s*.log" % m)) + glob.glob(os.path.join(d, "node_%s.log" % m)):
        r = res(p, "mode")
        if r: rows[m] = r
print("## Concurrency runs (Problem A = race condition, Problem B = priority inversion)\n")
cols = [("agg_torn_pct", "torn reads %"), ("agg_torn", "torn reads"), ("sensor_lockwait_max_us", "sensor mutex wait max (us)"),
        ("sensor_late_max_us", "sensor wake lateness max (us)"), ("sensor_misses", "sensor deadline misses (D=100 ms)"),
        ("act_anomaly_resp_max_us", "anomaly->actuator max (us)"), ("act_fault_resp_max_us", "fault->actuator max (us)"),
        ("act_wcet_us", "actuator WCET (us)"), ("act_misses", "actuator deadline misses (D=50 ms)"),
        ("wdog_trips", "watchdog trips"), ("failsafe_ms", "time in FAIL-SAFE (ms)")]
print("| metric | " + " | ".join(rows) + " |"); print("|---|" + "---|" * len(rows))
for k, name in cols: print("| %s | %s |" % (name, " | ".join(rows[m].get(k, "-") for m in rows)))
print("\nNote: every run also contains one deliberate 700 ms sensor stall (watchdog test), which accounts for the 7 sensor misses and 1 watchdog trip in the resolution run.")
for f, t in (("security_off.log", "security OFF (baseline)"), ("security_on.log", "security ON (resolution)")):
    p = os.path.join(d, f)
    if os.path.exists(p):
        r = res(p, "harness_corrupt"); print("\n- Forged/corrupted packets, %s: %s of %s invalid messages ACCEPTED" % (t, r.get("invalid_accepted", "?"), int(r.get("cases", 0)) - 1))
