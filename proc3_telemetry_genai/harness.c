/* harness.c - Member 4: Fault-Injection Test Harness (FR6)
 *   harness_corrupt  : forged / corrupted IPC packets  -> shows what the broker's security measures stop
 *   harness_deadlock : lock-order deadlock, baseline (opposite order) vs resolution (global lock order)
 *   harness_demo     : scripted timeline (demo_timeline.h) driven through the broker as ROLE_TESTER:
 *                      PM plumes, hydraulic faults, sensor stall/faults, CPU hog (priority-inversion trigger) */
#include "client.h"
#include "sensor_node.h"
#include "demo_timeline.h"
#include "ispray_hog.h"
#include "ispray_util.h"
#include <math.h>
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>

/* ---------------- corrupted / forged packets ---------------- */
static void mk_tel(telemetry_msg_t *m, bc_t *b, float pm25) {
    memset(m, 0, sizeof *m);
    m->type = MSG_TELEMETRY; m->role = ROLE_SENSOR; m->seq = bc_next_seq(b); m->t_ns = ispray_now_ns();
    m->pm25 = pm25; m->pm10 = pm25 * 1.4f; m->at = 25; m->rh = 60; m->ap = 1010; m->ws = 2; m->wd = 180;
    m->token = ispray_token(m->role, m->seq); m->crc = ispray_crc32(m, offsetof(telemetry_msg_t, crc));
}
static int run_case(const char *name, int expect, int actual, int *bad_accepted) {
    int pass = expect == actual;
    int leaked = expect != ST_OK && actual == ST_OK;
    if (leaked) (*bad_accepted)++;
    printf("  %-44s expected %-13s got %-13s %s\n", name, bc_status_str(expect), bc_status_str(actual), pass ? "PASS" : (leaked ? "** INVALID MESSAGE ACCEPTED **" : "differs"));
    return pass;
}
int harness_corrupt(void) {
    bc_t sen, dash; bc_init(&sen, ROLE_SENSOR); bc_init(&dash, ROLE_DASHBOARD);
    if (bc_connect(&sen, 10, 200) < 0 || bc_connect(&dash, 10, 200) < 0) { printf("[harness] broker not reachable\n"); return -1; }
    int bad = 0, pass = 0, total = 0; reply_t r; telemetry_msg_t m;
    printf("[harness] ---- corrupted / forged packet test ----\n");
#define CASE(nm, exp, act) do { total++; pass += run_case(nm, exp, act, &bad); } while (0)
    mk_tel(&m, &sen, 20.0f); bc_send_raw(&sen, &m, sizeof m, &r);               CASE("valid telemetry (control)", ST_OK, r.status);
    mk_tel(&m, &sen, 20.0f); ((uint8_t *)&m)[offsetof(telemetry_msg_t, pm25)] ^= 0x40;
    bc_send_raw(&sen, &m, sizeof m, &r);                                         CASE("payload bit-flip (bad CRC)", ST_ERR_CRC, r.status);
    mk_tel(&m, &sen, 20.0f); m.token ^= 0x1; m.crc = ispray_crc32(&m, offsetof(telemetry_msg_t, crc));
    bc_send_raw(&sen, &m, sizeof m, &r);                                         CASE("forged token (valid CRC)", ST_ERR_TOKEN, r.status);
    mk_tel(&m, &sen, 20.0f); bc_send_raw(&sen, &m, sizeof m, &r);
    bc_send_raw(&sen, &m, sizeof m, &r);                                         CASE("replayed packet", ST_ERR_REPLAY, r.status);
    mk_tel(&m, &sen, 9999.0f); bc_send_raw(&sen, &m, sizeof m, &r);              CASE("PM2.5 = 9999 (valid signature, implausible)", ST_ERR_RANGE, r.status);
    mk_tel(&m, &sen, NAN);     bc_send_raw(&sen, &m, sizeof m, &r);              CASE("PM2.5 = NaN", ST_ERR_RANGE, r.status);
    mk_tel(&m, &sen, 20.0f);   bc_send_raw(&sen, &m, (int)sizeof m - 10, &r);    CASE("truncated packet", ST_ERR_LEN, r.status);
    { ctl_msg_t c; memset(&c, 0, sizeof c); c.type = 0x2999; c.role = ROLE_SENSOR; c.seq = bc_next_seq(&sen); bc_sign(&c);
      bc_send_raw(&sen, &c, sizeof c, &r);                                       CASE("unknown message type", ST_ERR_BADTYPE, r.status); }
    { ctl_msg_t c; memset(&c, 0, sizeof c); c.type = MSG_SPRAY_CMD; c.role = ROLE_PLANNER; c.seq = bc_next_seq(&dash); c.a = CMD_SPRAY_ON; c.b = 1; c.c = 1000;
      bc_post(&dash, MSG_QUERY, 0, 0, 0, NULL, &r);                              /* bind dashboard role first */
      bc_sign(&c); bc_send_raw(&dash, &c, sizeof c, &r);                         CASE("role escalation (dashboard claims planner)", ST_ERR_ROLE, r.status); }
    bc_post(&dash, MSG_SPRAY_CMD, CMD_SPRAY_ON, 1, 1000, NULL, &r);              CASE("dashboard role commands the sprayers (RBAC)", ST_ERR_RBAC, r.status);
    printf("[harness] %d/%d behaved as expected; INVALID MESSAGES ACCEPTED BY BROKER: %d\n", pass, total, bad);
    printf("RESULT harness_corrupt cases=%d expected=%d invalid_accepted=%d\n", total, pass, bad);
    bc_close(&sen); bc_close(&dash);
    return bad;
}

/* ---------------- deadlock ---------------- */
static pthread_mutex_t LA = PTHREAD_MUTEX_INITIALIZER, LB = PTHREAD_MUTEX_INITIALIZER;
static int dl_fix; static volatile int dl_count;
static void *dl_thread(void *arg) {
    int ab = (int)(intptr_t)arg;
    ispray_set_name(ab ? "deadlock_tA" : "deadlock_tB");
    pthread_mutex_t *f = ab ? &LA : &LB, *s = ab ? &LB : &LA;
    if (dl_fix) { f = &LA; s = &LB; }                      /* resolution: one global lock order (A before B) */
    pthread_mutex_lock(f);
    ispray_sleep_ms(100);                                  /* widen the window so both threads hold their first lock */
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 1;
    if (pthread_mutex_timedlock(s, &ts) == ETIMEDOUT) { __atomic_add_fetch(&dl_count, 1, __ATOMIC_SEQ_CST); pthread_mutex_unlock(f); return NULL; }
    pthread_mutex_unlock(s); pthread_mutex_unlock(f);
    return NULL;
}
int harness_deadlock(int use_fix) {
    pthread_t a, b; dl_fix = use_fix; dl_count = 0;
    uint64_t t0 = ispray_now_ns();
    ispray_spawn(&a, dl_thread, (void *)1, PRIO_PLANNER); ispray_spawn(&b, dl_thread, (void *)0, PRIO_PLANNER);
    pthread_join(a, NULL); pthread_join(b, NULL);
    double ms = (double)(ispray_now_ns() - t0) / 1e6;
    printf("[harness] deadlock test (%s): %s after %.0f ms\n", use_fix ? "global lock order" : "opposite lock order",
           dl_count ? "DEADLOCK detected (timed lock expired)" : "completed, no deadlock", ms);
    printf("RESULT harness_deadlock fix=%d deadlocks=%d ms=%.0f\n", use_fix, dl_count, ms);
    return dl_count;
}

/* ---------------- scripted demo through the broker ---------------- */
void harness_demo(volatile int *stop) {
    bc_t tester, dash, planner;
    bc_init(&tester, ROLE_TESTER); bc_init(&dash, ROLE_DASHBOARD); bc_init(&planner, ROLE_PLANNER);
    bc_connect(&tester, 20, 250); bc_connect(&dash, 20, 250); bc_connect(&planner, 20, 250);
    printf("[harness] demo timeline started (%d steps)\n", DEMO_N);
    uint64_t t0 = ispray_now_ns(); reply_t r;
    for (int i = 0; i < DEMO_N && !*stop; i++) {
        const demo_step_t *s = &DEMO[i];
        while (!*stop && (ispray_now_ns() - t0) / 1000000ull < (uint64_t)s->t_ms) ispray_sleep_ms(5);
        if (*stop) break;
        printf("[harness] t=+%5d ms  %s\n", s->t_ms, s->label);
        TRACE_MARKF(10, "demo +%dms %s", s->t_ms, s->label);
        switch (s->act) {
        case DA_PLUME:  bc_post(&tester, MSG_CTRL_CMD, CTRL_SENSOR_FAULT, FAULT_PLUME, s->a, NULL, &r); break;
        case DA_HOG:    hog_run_async(s->a); break;
        case DA_HYD:    bc_post(&tester, MSG_CTRL_CMD, CTRL_HYD_FAULT, s->a, s->b, NULL, &r); break;
        case DA_STALL:  bc_post(&tester, MSG_CTRL_CMD, CTRL_SENSOR_STALL, s->a, 0, NULL, &r); break;
        case DA_SFAULT: bc_post(&tester, MSG_CTRL_CMD, CTRL_SENSOR_FAULT, s->a, s->b, NULL, &r); break;
        case DA_CORRUPT: harness_corrupt(); break;
        case DA_UNAUTH: bc_post(&dash, MSG_SPRAY_CMD, CMD_SPRAY_ON, 1, 2000, NULL, &r);
                        printf("[harness]   dashboard spray command -> broker says %s\n", bc_status_str(r.status)); break;
        case DA_PLANNER: bc_post(&planner, MSG_SPRAY_CMD, CMD_SPRAY_ON, 1, 2000, NULL, &r);
                        printf("[harness]   planner spray command   -> broker says %s\n", bc_status_str(r.status)); break;
        case DA_END: *stop = 1; break;
        }
    }
    hog_wait_all();
    bc_close(&tester); bc_close(&dash); bc_close(&planner);
}
