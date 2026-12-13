/* broker.c - Member 3: ipc_security_broker (Process 2)
 *
 * A QNX native-IPC server (name_attach / MsgReceive / MsgReply / MsgDeliverEvent) that sits between the
 * sensor/actuator node (P1) and the analytics client (P3) and enforces the iSpray security measures:
 *
 *   data integrity  : CRC-32 over every message (SIL grade; production would use HMAC-SHA-256)
 *   authentication  : per-message token derived from role+seq and a shared key; per-connection role binding
 *   anti-replay     : 64-entry sliding window per connection (keyed by the client's scoid)
 *   access control  : RBAC matrix (who may send / subscribe / fetch / command what) + safety policy
 *                     (no spray command while E-STOP / FAIL-SAFE is active)
 *   plausibility    : range / NaN checks on telemetry (a faulty or compromised sensor cannot poison the store)
 *
 * Routing: verified telemetry -> ring buffer -> MsgDeliverEvent(PULSE_TELEM) to the dashboard subscriber;
 *          spray commands     -> TOPIC_CMD queue  -> MsgDeliverEvent(PULSE_CMD)  to the actuator node;
 *          test-control cmds  -> TOPIC_CTRL queue -> MsgDeliverEvent(PULSE_CTRL) to the node.
 * Client death: _PULSE_CODE_DISCONNECT frees its connection state and subscriptions, then ConnectDetach().
 *
 *   broker [-s 0|1] [-T 0|1] [-t secs] [-q] [-v]
 *     -s 0  DISABLE all validation (baseline run for the security demo)   -s 1 enforce (default)
 *     -T 0  refuse ROLE_TESTER control commands                            -T 1 allow (default, SIL)
 */
#include "roles.h"
#include "ispray_common.h"
#include "ispray_util.h"
#include "broker_client.h"
#include <stdlib.h>
#include <math.h>
#include <errno.h>
#include <unistd.h>
#ifdef __QNXNTO__
#include <sys/dispatch.h>
#endif

#define MAXCONN 32
#define RING 256
#define CQ 16

typedef struct { int used, scoid; uint16_t role; uint32_t hi; uint64_t bm; long nmsg; } conn_t;
typedef struct { int used, scoid, rcvid; struct sigevent ev; uint64_t cursor; } sub_t;
typedef struct { uint32_t id, kind; int32_t p1, p2; } cmd_t;
typedef struct { cmd_t q[CQ]; int h, t; } cmdq_t;
typedef struct { uint32_t kind, seq; uint64_t t_ns; float v[8]; uint32_t flags; } rec_t;

static struct {
    long msgs, accepted, rej[ST_ERR_ARG + 1], events, events_failed, disconnects, role_msgs[ROLE_MAX + 1];
    double proc_max_us, proc_sum; long proc_n;
} S;
static conn_t conns[MAXCONN];
static sub_t  subs[TOPIC_MAX + 1];
static cmdq_t cmdq[TOPIC_MAX + 1];
static rec_t  ring[RING]; static uint64_t rtotal;
static uint32_t cmd_id, last_act_flags;
static int opt_sec = 1, opt_test = 1, opt_quiet, opt_verbose;
static volatile int g_stop; static int stop_coid = -1;
static int printed_rej;

void broker_request_stop(void) { g_stop = 1; if (stop_coid >= 0) MsgSendPulse(stop_coid, PRIO_BROKER, PULSE_STOP, 0); }
static void on_sig(int s) { (void)s; g_stop = 1; }

/* ---------- connection table ---------- */
static conn_t *conn_get(int scoid) {
    conn_t *free_slot = NULL;
    for (int i = 0; i < MAXCONN; i++) { if (conns[i].used && conns[i].scoid == scoid) return &conns[i]; if (!conns[i].used && !free_slot) free_slot = &conns[i]; }
    if (free_slot) { memset(free_slot, 0, sizeof *free_slot); free_slot->used = 1; free_slot->scoid = scoid; }
    return free_slot;
}
static void conn_drop(int scoid) {
    for (int i = 0; i < MAXCONN; i++) if (conns[i].used && conns[i].scoid == scoid) conns[i].used = 0;
    for (int t = 1; t <= TOPIC_MAX; t++) if (subs[t].used && subs[t].scoid == scoid) subs[t].used = 0;
}

/* ---------- security ---------- */
static int replay_check(conn_t *c, uint32_t seq) {          /* IPsec-style sliding window, 64 entries */
    if (seq == 0) return 0;
    if (seq > c->hi) { uint32_t d = seq - c->hi; c->bm = d >= 64 ? 1ull : ((c->bm << d) | 1ull); c->hi = seq; return 1; }
    uint32_t off = c->hi - seq;
    if (off >= 64 || (c->bm >> off) & 1ull) return 0;
    c->bm |= 1ull << off; return 1;
}
static int authenticate(conn_t *c, uint16_t role, uint32_t seq, uint32_t token, uint32_t crc, const void *msg, size_t crc_len) {
    if (!opt_sec) { if (!c->role && role >= 1 && role <= ROLE_MAX) c->role = role; return ST_OK; }
    if (crc != ispray_crc32(msg, crc_len)) return ST_ERR_CRC;
    if (token != ispray_token(role, seq)) return ST_ERR_TOKEN;
    if (role < 1 || role > ROLE_MAX) return ST_ERR_ROLE;
    if (c->role && c->role != role) return ST_ERR_ROLE;          /* role is bound to the connection: no escalation */
    if (!replay_check(c, seq)) return ST_ERR_REPLAY;
    c->role = role;
    return ST_OK;
}
static int rbac(int role, int type, int topic) {
    if (!opt_sec) return 1;
    switch (type) {
    case MSG_TELEMETRY:  return role == ROLE_SENSOR;
    case MSG_ACT_STATUS: return role == ROLE_ACTUATOR;
    case MSG_SUBSCRIBE: case MSG_FETCH:
        if (topic == TOPIC_CMD || topic == TOPIC_CTRL) return role == ROLE_ACTUATOR;
        return role == ROLE_DASHBOARD || role == ROLE_PLANNER;
    case MSG_SPRAY_CMD:  return role == ROLE_PLANNER;                       /* monitoring roles can NOT change spraying */
    case MSG_CTRL_CMD:   return role == ROLE_TESTER && opt_test;
    case MSG_QUERY:      return role == ROLE_DASHBOARD || role == ROLE_PLANNER || role == ROLE_TESTER;
    }
    return 0;
}
static int plausible(const telemetry_msg_t *m) {
    const float v[7] = { m->pm25, m->pm10, m->at, m->rh, m->ap, m->ws, m->wd };
    for (int i = 0; i < 7; i++) if (!isfinite(v[i])) return 0;
    return m->pm25 >= 0 && m->pm25 <= 1000 && m->pm10 >= 0 && m->pm10 <= 1000 && m->at > -40 && m->at < 70 &&
           m->rh >= 0 && m->rh <= 100 && m->ap > 800 && m->ap < 1100 && m->ws >= 0 && m->ws <= 60 && m->wd >= 0 && m->wd <= 360;
}

/* ---------- routing helpers ---------- */
static void notify(int topic) {
    sub_t *s = &subs[topic];
    if (!s->used) return;
    if (MsgDeliverEvent(s->rcvid, &s->ev) < 0) { S.events_failed++; s->used = 0; }   /* client gone: drop subscription */
    else S.events++;
}
static void push_rec(const rec_t *r) { ring[rtotal % RING] = *r; rtotal++; notify(TOPIC_TELEM); }
static uint32_t push_cmd(int topic, int kind, int p1, int p2) {
    cmdq_t *q = &cmdq[topic]; int n = (q->t + 1) % CQ;
    if (n == q->h) q->h = (q->h + 1) % CQ;                         /* full: drop oldest */
    q->q[q->t].id = ++cmd_id; q->q[q->t].kind = (uint32_t)kind; q->q[q->t].p1 = p1; q->q[q->t].p2 = p2; q->t = n;
    notify(topic);
    return cmd_id;
}
static void send_reply(int rcvid, reply_t *r) { MsgReply(rcvid, EOK, r, sizeof *r); }
static void reject(int rcvid, int st, const conn_t *c, const char *why) {
    reply_t r; memset(&r, 0, sizeof r); r.status = st; S.rej[st]++;
    TRACE_MARKF(20, "broker REJECT %s", bc_status_str(st));
    if (!opt_quiet && printed_rej < 40) { printed_rej++; printf("[broker] REJECT %-13s scoid=%d role=%d  (%s)\n", bc_status_str(st), c ? c->scoid : -1, c ? c->role : -1, why); }
    send_reply(rcvid, &r);
}

/* ---------- message handlers ---------- */
static void on_message(int rcvid, const struct _msg_info *info, const void *buf) {
    uint64_t t0 = ispray_now_ns();
    const uint16_t type = *(const uint16_t *)buf;
    S.msgs++;
    conn_t *c = conn_get(info->scoid);
    if (!c) { MsgError(rcvid, ENOMEM); return; }
    if (type < MSG_TELEMETRY || type > MSG_QUERY) { reject(rcvid, ST_ERR_BADTYPE, c, "unknown message type"); return; }
    size_t expect = type == MSG_TELEMETRY ? sizeof(telemetry_msg_t) : sizeof(ctl_msg_t);
    if ((size_t)info->srcmsglen != expect) { reject(rcvid, ST_ERR_LEN, c, "wrong message length"); return; }

    reply_t r; memset(&r, 0, sizeof r);
    int role, st;
    const telemetry_msg_t *tm = (const telemetry_msg_t *)buf; const ctl_msg_t *cm = (const ctl_msg_t *)buf;
    if (type == MSG_TELEMETRY) { role = tm->role; st = authenticate(c, tm->role, tm->seq, tm->token, tm->crc, tm, offsetof(telemetry_msg_t, crc)); }
    else                       { role = cm->role; st = authenticate(c, cm->role, cm->seq, cm->token, cm->crc, cm, offsetof(ctl_msg_t, crc)); }
    if (st != ST_OK) { reject(rcvid, st, c, "authentication/integrity check failed"); return; }
    int topic = (type == MSG_SUBSCRIBE || type == MSG_FETCH) ? cm->a : 0;
    if ((type == MSG_SUBSCRIBE || type == MSG_FETCH) && (topic < 1 || topic > TOPIC_MAX)) { reject(rcvid, ST_ERR_ARG, c, "bad topic"); return; }
    if (!rbac(role, type, topic)) { reject(rcvid, ST_ERR_RBAC, c, "role not allowed to do this"); return; }
    c->nmsg++; if (role >= 1 && role <= ROLE_MAX) S.role_msgs[role]++;

    switch (type) {
    case MSG_TELEMETRY: {
        if (opt_sec && !plausible(tm)) { reject(rcvid, ST_ERR_RANGE, c, "implausible sensor values"); return; }
        rec_t rec; memset(&rec, 0, sizeof rec);
        rec.kind = REC_SENSOR; rec.seq = tm->seq; rec.t_ns = tm->t_ns; rec.flags = tm->flags;
        rec.v[0] = tm->pm25; rec.v[1] = tm->pm10; rec.v[2] = tm->at; rec.v[3] = tm->rh; rec.v[4] = tm->ap; rec.v[5] = tm->ws; rec.v[6] = tm->wd;
        push_rec(&rec); break; }
    case MSG_ACT_STATUS: {
        rec_t rec; memset(&rec, 0, sizeof rec);
        rec.kind = REC_ACT; rec.seq = cm->seq; rec.t_ns = cm->t_ns; rec.flags = (uint32_t)cm->a;
        rec.v[0] = cm->f[0]; rec.v[1] = cm->f[1]; rec.v[2] = cm->f[2]; rec.v[3] = cm->f[3]; rec.v[4] = (float)cm->b; rec.v[5] = (float)cm->c;
        last_act_flags = (uint32_t)cm->a;
        push_rec(&rec); break; }
    case MSG_SUBSCRIBE: {
        sub_t *s = &subs[topic];
        s->used = 1; s->scoid = info->scoid; s->rcvid = rcvid; s->ev = cm->ev; s->cursor = rtotal;
        break; }
    case MSG_FETCH:
        if (topic == TOPIC_TELEM) {
            sub_t *s = &subs[TOPIC_TELEM];
            uint64_t cur = (s->used && s->scoid == info->scoid) ? s->cursor : rtotal;
            if (rtotal > RING && cur < rtotal - RING) cur = rtotal - RING;          /* slow reader lost the oldest records */
            if (cur >= rtotal) { r.status = ST_ERR_EMPTY; break; }
            const rec_t *x = &ring[cur % RING];
            r.kind = x->kind; r.id = x->seq; r.t_ns = x->t_ns; r.flags = x->flags; memcpy(r.f, x->v, sizeof r.f);
            cur++; r.more = (uint32_t)(rtotal - cur);
            if (s->used && s->scoid == info->scoid) s->cursor = cur;
        } else {
            cmdq_t *q = &cmdq[topic];
            if (q->h == q->t) { r.status = ST_ERR_EMPTY; break; }
            cmd_t *x = &q->q[q->h]; q->h = (q->h + 1) % CQ;
            r.kind = x->kind; r.id = x->id; r.a = x->p1; r.b = x->p2; r.more = (uint32_t)((q->t - q->h + CQ) % CQ);
        }
        break;
    case MSG_SPRAY_CMD: {
        int kind = cm->a, mask = cm->b, dur = cm->c;
        if (opt_sec && (kind < CMD_SPRAY_ON || kind > CMD_RESET_ESTOP || mask < 0 || mask > 0xFFFF || dur < 0 || dur > 60000)) { reject(rcvid, ST_ERR_ARG, c, "bad command argument"); return; }
        if (opt_sec && kind == CMD_SPRAY_ON && (last_act_flags & (4u | 8u))) { reject(rcvid, ST_ERR_POLICY, c, "spray refused: E-STOP / FAIL-SAFE active"); return; }
        r.id = push_cmd(TOPIC_CMD, kind, mask, dur); break; }
    case MSG_CTRL_CMD: {
        if (opt_sec && (cm->a < CTRL_SENSOR_FAULT || cm->a > CTRL_SENSOR_STALL)) { reject(rcvid, ST_ERR_ARG, c, "bad control code"); return; }
        r.id = push_cmd(TOPIC_CTRL, cm->a, cm->b, cm->c); break; }
    case MSG_QUERY:
        r.n[0] = (int32_t)S.accepted; r.n[1] = (int32_t)S.rej[ST_ERR_CRC]; r.n[2] = (int32_t)S.rej[ST_ERR_TOKEN]; r.n[3] = (int32_t)S.rej[ST_ERR_REPLAY];
        r.n[4] = (int32_t)(S.rej[ST_ERR_RBAC] + S.rej[ST_ERR_ROLE]); r.n[5] = (int32_t)S.rej[ST_ERR_RANGE];
        r.n[6] = (int32_t)(S.rej[ST_ERR_LEN] + S.rej[ST_ERR_BADTYPE] + S.rej[ST_ERR_ARG] + S.rej[ST_ERR_POLICY]); r.n[7] = (int32_t)S.events;
        r.f[0] = (float)S.proc_max_us; r.f[1] = S.proc_n ? (float)(S.proc_sum / S.proc_n) : 0; r.f[2] = (float)S.disconnects;
        break;
    }
    S.accepted++;
    send_reply(rcvid, &r);
    double us = (double)(ispray_now_ns() - t0) / 1000.0;
    S.proc_sum += us; S.proc_n++; if (us > S.proc_max_us) S.proc_max_us = us;
}

static void print_summary(void) {
    long rej = 0; for (int i = 1; i <= ST_ERR_ARG; i++) rej += S.rej[i];
    printf("\n================ ipc_security_broker summary (security %s) ================\n", opt_sec ? "ENFORCED" : "DISABLED");
    printf("messages=%ld accepted=%ld rejected=%ld  events delivered=%ld (failed %ld)  client disconnects=%ld\n", S.msgs, S.accepted, rej, S.events, S.events_failed, S.disconnects);
    printf("rejected by reason: crc=%ld token=%ld replay=%ld role=%ld rbac=%ld range=%ld policy=%ld length=%ld type=%ld arg=%ld\n",
           S.rej[ST_ERR_CRC], S.rej[ST_ERR_TOKEN], S.rej[ST_ERR_REPLAY], S.rej[ST_ERR_ROLE], S.rej[ST_ERR_RBAC], S.rej[ST_ERR_RANGE],
           S.rej[ST_ERR_POLICY], S.rej[ST_ERR_LEN], S.rej[ST_ERR_BADTYPE], S.rej[ST_ERR_ARG]);
    printf("per-role accepted: sensor=%ld actuator=%ld dashboard=%ld planner=%ld tester=%ld\n", S.role_msgs[ROLE_SENSOR], S.role_msgs[ROLE_ACTUATOR], S.role_msgs[ROLE_DASHBOARD], S.role_msgs[ROLE_PLANNER], S.role_msgs[ROLE_TESTER]);
    printf("processing time per message: mean=%.1f us max=%.1f us\n", S.proc_n ? S.proc_sum / S.proc_n : 0.0, S.proc_max_us);
    printf("RESULT broker security=%d accepted=%ld rejected=%ld crc=%ld token=%ld replay=%ld rbac=%ld range=%ld proc_max_us=%.0f\n",
           opt_sec, S.accepted, rej, S.rej[ST_ERR_CRC], S.rej[ST_ERR_TOKEN], S.rej[ST_ERR_REPLAY], S.rej[ST_ERR_RBAC] + S.rej[ST_ERR_ROLE], S.rej[ST_ERR_RANGE], S.proc_max_us);
}

int broker_main(int argc, char **argv) {
    int secs = 0;
    opt_sec = 1; opt_test = 1; opt_quiet = opt_verbose = 0; g_stop = 0; printed_rej = 0; memset(&S, 0, sizeof S);
    memset(conns, 0, sizeof conns); memset(subs, 0, sizeof subs); memset(cmdq, 0, sizeof cmdq); rtotal = 0; cmd_id = 0; last_act_flags = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) opt_sec = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-T") && i + 1 < argc) opt_test = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-q")) opt_quiet = 1;
        else if (!strcmp(argv[i], "-v")) opt_verbose = 1;
        else { fprintf(stderr, "usage: broker [-s 0|1] [-T 0|1] [-t secs] [-q] [-v]\n"); return 1; }
    }
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
    ispray_set_name("ipc_security_broker");
    name_attach_t *att = name_attach(NULL, BROKER_NAME, 0);
    if (!att) { perror("broker: name_attach"); return 1; }
    ispray_set_prio(PRIO_BROKER);
    stop_coid = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    timer_t tid; struct sigevent tev; memset(&tev, 0, sizeof tev);
    SIGEV_PULSE_INIT(&tev, stop_coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_TICK, 0);
    timer_create(CLOCK_MONOTONIC, &tev, &tid);
    struct itimerspec its = { { 1, 0 }, { 1, 0 } }; timer_settime(tid, 0, &its, NULL);
    TRACE_MARKF(0, "ipc_security_broker security=%s", opt_sec ? "ENFORCED" : "DISABLED");
    printf("[broker] up as '%s' (chid %d)  security=%s  tester control=%s\n", BROKER_NAME, att->chid, opt_sec ? "ENFORCED" : "DISABLED (baseline)", opt_test ? "allowed" : "refused");

    uint64_t t_start = ispray_now_ns(); long ticks = 0;
    union { uint16_t type; struct _pulse pulse; uint8_t raw[512]; } msg;
    while (!g_stop) {
        struct _msg_info info;
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);
        if (rcvid < 0) { if (errno == EINTR) continue; perror("broker: MsgReceive"); break; }
        if (rcvid == 0) {                                          /* ---- pulse ---- */
            switch (msg.pulse.code) {
            case _PULSE_CODE_DISCONNECT:                           /* client closed its connection (or died) */
                conn_drop(msg.pulse.scoid); ConnectDetach(msg.pulse.scoid); S.disconnects++;
                TRACE_MARKF(21, "broker: client scoid=%d disconnected", msg.pulse.scoid);
                if (!opt_quiet) printf("[broker] client scoid=%d disconnected: state and subscriptions released\n", msg.pulse.scoid);
                break;
            case PULSE_STOP: g_stop = 1; break;
            case PULSE_TICK:
                ticks++;
                if (secs && (ispray_now_ns() - t_start) / 1000000000ull >= (uint64_t)secs) g_stop = 1;
                if (!opt_quiet && ticks % 5 == 0) {
                    long rej = 0; for (int i = 1; i <= ST_ERR_ARG; i++) rej += S.rej[i];
                    printf("[broker] t=%lds accepted=%ld rejected=%ld events=%ld proc_max=%.0f us\n", ticks, S.accepted, rej, S.events, S.proc_max_us);
                }
                break;
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }        /* name_open() handshake */
        if (msg.type > _IO_BASE && msg.type <= _IO_MAX) { MsgError(rcvid, ENOSYS); continue; }
        on_message(rcvid, &info, &msg);
    }
    timer_delete(tid);
    print_summary();
    name_detach(att, 0);
    return 0;
}
