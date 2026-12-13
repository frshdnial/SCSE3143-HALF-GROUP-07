/* broker_client.h - client library for talking to ipc_security_broker (Member 3).
 * Every process (node, client) uses it so tokens / CRCs / sequence numbers are made in ONE place.
 * QNX: name_open() + MsgSend(). Thread-safe per bc_t (a mutex serialises seq + MsgSend). */
#ifndef BROKER_CLIENT_H
#define BROKER_CLIENT_H
#include <pthread.h>
#include "ispray_common.h"

typedef struct {
    int coid;                 /* name_open() connection, -1 when closed */
    uint16_t role;            /* ROLE_* this connection will bind to */
    uint32_t seq;
    pthread_mutex_t m;
} bc_t;

void bc_init(bc_t *b, uint16_t role);
int  bc_connect(bc_t *b, int retries, int delay_ms);          /* name_open with retry; 0 ok, -1 fail */
void bc_close(bc_t *b);
int  bc_call(bc_t *b, ctl_msg_t *m, reply_t *r);              /* signs m (role/seq/t/token/crc) and sends; 0 = transport ok */
int  bc_post(bc_t *b, int type, int a, int bb, int c, const float *f, reply_t *r);   /* convenience wrapper over bc_call */
int  bc_subscribe(bc_t *b, int topic, const struct sigevent *ev, reply_t *r);
int  bc_fetch(bc_t *b, int topic, reply_t *r);
int  bc_query(bc_t *b, reply_t *r);
int  bc_send_raw(bc_t *b, const void *msg, int len, reply_t *r);   /* fault-injection harness: send arbitrary bytes */
uint32_t bc_next_seq(bc_t *b);
void bc_sign(ctl_msg_t *m);                                   /* fill token+crc from m->role/m->seq */
const char *bc_status_str(int st);
#endif
