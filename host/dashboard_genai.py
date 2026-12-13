#!/usr/bin/env python3
"""Host-side dashboard + advisory scheduler for the iSpray QNX guest.
Receives the guest's JSON/UDP telemetry (guest -> 10.0.2.2:5005 under QEMU/VirtualBox NAT, or 127.0.0.1 for the
Linux desk test), prints a live table, appends a CSV, and answers on the SAME UDP flow with an advisory
({"advice":"spray"}) when the smoothed PM2.5 exceeds the iSpray threshold.  The advisory logic is a transparent
rule engine standing in for the "GenAI scheduler": replace advise() with a call to a real model if you wish.
The guest's planner thread turns the advisory into an authorised MSG_SPRAY_CMD (ROLE_PLANNER) through the broker."""
import argparse, csv, json, socket, time

PM25_LIMIT = 35.0

def advise(p, state):
    """Return an advisory dict or None. Rate-limited to one advisory per 6 s."""
    if p.get("estop") or p.get("failsafe"):
        return None                                   # never advise spraying while the plant is in a safe state
    if p.get("pm25_ema", 0) > PM25_LIMIT and time.time() - state["last"] > 6:
        state["last"] = time.time()
        return {"advice": "spray", "sprayers": 1, "duration_ms": 2000, "reason": "PM2.5 EMA %.1f > %.0f" % (p["pm25_ema"], PM25_LIMIT)}
    return None

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=5005); ap.add_argument("--csv", default="host_dashboard.csv")
    ap.add_argument("--quiet", action="store_true"); a = ap.parse_args()
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("0.0.0.0", a.port))
    print("dashboard listening on UDP %d (Ctrl-C to stop)" % a.port, flush=True)
    state = {"last": 0}; n = 0; adv = 0; w = None
    with open(a.csv, "w", newline="") as f:
        try:
            while True:
                data, addr = s.recvfrom(4096)
                try: p = json.loads(data)
                except ValueError: continue
                n += 1
                if w is None: w = csv.DictWriter(f, fieldnames=list(p.keys())); w.writeheader()
                w.writerow(p); f.flush()
                if not a.quiet or n % 10 == 1:
                    print("t=%6.1fs PM2.5=%6.1f ema=%6.1f PM10=%6.1f  p=%5.1f bar tank=%4.1f%% I=%4.1fA estop=%d failsafe=%d  broker ok/rej=%s/%s" % (
                        p["t_ms"] / 1000, p["pm25"], p["pm25_ema"], p["pm10"], p["pressure_bar"], p["tank_pct"], p["current_a"], p["estop"], p["failsafe"], p["broker_accepted"], p["broker_rejected"]), flush=True)
                r = advise(p, state)
                if r:
                    s.sendto(json.dumps(r).encode(), addr); adv += 1
                    print("   -> advisory sent: %s" % r["reason"], flush=True)
        except KeyboardInterrupt:
            pass
    print("packets=%d advisories=%d" % (n, adv))

if __name__ == "__main__":
    main()
