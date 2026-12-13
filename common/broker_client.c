/* broker_client.c - see broker_client.h */
#include "broker_client.h"
#include "ispray_util.h"
#include <string.h>
#include <unistd.h>
#ifdef __QNXNTO__
#include <sys/dispatch.h>
#endif

void bc_init(bc_t *b, uint16_t role) { memset(b, 0, sizeof *b); b->coid = -1; b->role = role; pthread_mutex_init(&b->m, NULL); }

static int connect_locked(bc_t *b, int retries, int delay_ms) {
    for (int i = 0; b->coid < 0 && (retries < 0 || i <= retries); i++) {
        b->coid = name_open(BROKER_NAME, 0);
        if (b->coid < 0 && (retries < 0 || i < retries)) ispray_sleep_ms(delay_ms);
    }
    return b->coid >= 0 ? 0 : -1;
}
int bc_connect(bc_t *b, int retries, int delay_ms) {
    pthread_mutex_lock(&b->m); int rc = connect_locked(b, retries, delay_ms); pthread_mutex_unlock(&b->m); return rc;
}
void bc_close(bc_t *b) {
    pthread_mutex_lock(&b->m); if (b->coid >= 0) { name_close(b->coid); b->coid = -1; } pthread_mutex_unlock(&b->m);
}
uint32_t bc_next_seq(bc_t *b) { pthread_mutex_lock(&b->m); uint32_t s = ++b->seq; pthread_mutex_unlock(&b->m); return s; }

void bc_sign(ctl_msg_t *m) {
    m->token = ispray_token(m->role, m->seq);
    m->crc = ispray_crc32(m, offsetof(ctl_msg_t, crc));
}

static int send_locked(bc_t *b, const void *msg, int len, reply_t *r) {
    if (b->coid < 0 && connect_locked(b, 0, 0) < 0) return -1;
    reply_t tmp; if (!r) r = &tmp;
    memset(r, 0, sizeof *r);
    if (MsgSend(b->coid, msg, len, r, sizeof *r) < 0) {      /* broker gone: drop the connection, caller may retry */
        name_close(b->coid); b->coid = -1; return -1;
    }
    return 0;
}
int bc_send_raw(bc_t *b, const void *msg, int len, reply_t *r) {
    pthread_mutex_lock(&b->m); int rc = send_locked(b, msg, len, r); pthread_mutex_unlock(&b->m); return rc;
}
int bc_call(bc_t *b, ctl_msg_t *m, reply_t *r) {
    pthread_mutex_lock(&b->m);
    m->role = b->role; m->seq = ++b->seq; m->t_ns = ispray_now_ns();
    bc_sign(m);
    int rc = send_locked(b, m, (int)sizeof *m, r);
    pthread_mutex_unlock(&b->m);
    return rc;
}
int bc_post(bc_t *b, int type, int a, int bb, int c, const float *f, reply_t *r) {
    ctl_msg_t m; memset(&m, 0, sizeof m);
    m.type = (uint16_t)type; m.a = a; m.b = bb; m.c = c;
    if (f) memcpy(m.f, f, sizeof m.f);
    return bc_call(b, &m, r);
}
int bc_subscribe(bc_t *b, int topic, const struct sigevent *ev, reply_t *r) {
    ctl_msg_t m; memset(&m, 0, sizeof m);
    m.type = MSG_SUBSCRIBE; m.a = topic; m.ev = *ev;
    return bc_call(b, &m, r);
}
int bc_fetch(bc_t *b, int topic, reply_t *r) { return bc_post(b, MSG_FETCH, topic, 0, 0, NULL, r); }
int bc_query(bc_t *b, reply_t *r)            { return bc_post(b, MSG_QUERY, 0, 0, 0, NULL, r); }

const char *bc_status_str(int st) {
    static const char *s[] = { "OK", "BAD_LENGTH", "BAD_CRC", "BAD_TOKEN", "REPLAY", "ROLE_MISMATCH", "RBAC_DENIED",
                               "OUT_OF_RANGE", "POLICY_DENIED", "BAD_TYPE", "EMPTY", "BAD_ARG" };
    return (st >= 0 && st <= ST_ERR_ARG) ? s[st] : "?";
}
