/* Linux-only emulation of QNX pulses (desk-testing). Do not build on QNX. */
#ifndef __QNXNTO__
#include "qnx_compat.h"
#include <pthread.h>
#include <errno.h>
#include <string.h>
#define MAXCH 16
#define QN 512
typedef struct { pthread_mutex_t m; pthread_cond_t c; struct _pulse q[QN]; int h, t, used; } chan_t;
static chan_t ch[MAXCH];
static pthread_mutex_t gm = PTHREAD_MUTEX_INITIALIZER;

int ChannelCreate(unsigned flags) {
    (void)flags;
    pthread_mutex_lock(&gm);
    for (int i = 0; i < MAXCH; i++) if (!ch[i].used) {
        ch[i].used = 1; ch[i].h = ch[i].t = 0;
        pthread_mutex_init(&ch[i].m, NULL); pthread_cond_init(&ch[i].c, NULL);
        pthread_mutex_unlock(&gm); return i + 1;
    }
    pthread_mutex_unlock(&gm); return -1;
}
int ChannelDestroy(int chid) { if (chid > 0) ch[chid - 1].used = 0; return 0; }
int ConnectAttach(uint32_t nd, int pid, int chid, unsigned index, int flags) {
    (void)nd; (void)pid; (void)index; (void)flags; return chid; }
int ConnectDetach(int coid) { (void)coid; return 0; }
int MsgSendPulse(int coid, int priority, int code, int value) {
    (void)priority;
    if (coid <= 0 || coid > MAXCH || !ch[coid - 1].used) { errno = EBADF; return -1; }
    chan_t *c = &ch[coid - 1];
    pthread_mutex_lock(&c->m);
    int n = (c->t + 1) % QN;
    if (n != c->h) { c->q[c->t].code = code; c->q[c->t].value.sival_int = value; c->t = n; }
    pthread_cond_signal(&c->c);
    pthread_mutex_unlock(&c->m);
    return 0;
}
int MsgReceive(int chid, void *msg, int bytes, void *info) {
    (void)info; (void)bytes;
    chan_t *c = &ch[chid - 1];
    pthread_mutex_lock(&c->m);
    while (c->h == c->t) pthread_cond_wait(&c->c, &c->m);
    memcpy(msg, &c->q[c->h], sizeof(struct _pulse));
    c->h = (c->h + 1) % QN;
    pthread_mutex_unlock(&c->m);
    return 0;                       /* 0 = pulse, as on QNX */
}
void qnx_compat_timer_cb(union sigval v) { MsgSendPulse(v.sival_int >> 8, 0, v.sival_int & 0xff, 0); }
#endif
