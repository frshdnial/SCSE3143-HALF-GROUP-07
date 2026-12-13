/* Linux-only emulation of QNX message passing (desk-testing). Do not build on QNX.
 * Single global lock: simple and obviously correct, speed is irrelevant here. */
#ifndef __QNXNTO__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "qnx_compat.h"
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAXCH   64
#define MAXCO   8192
#define MAXNAME 16
#define RCVN    4096
#define PULSEQ_MAX 4096

typedef struct msgrec {
    struct msgrec *next;
    int is_pulse; struct _pulse pulse;
    const void *smsg; int sbytes; void *rmsg; int rbytes;
    int status, err, done, rcvid, scoid;
    pthread_cond_t dc;
} msgrec_t;
typedef struct { int used; unsigned flags; pthread_cond_t c; msgrec_t *head, *tail; int npulse; } chan_t;
typedef struct { int open; int chid; int used_msg; } conn_t;
typedef struct { char *name; int chid; } name_t;
typedef struct { int coid, prio, code, value; } qev_t;

static pthread_mutex_t G = PTHREAD_MUTEX_INITIALIZER;
static chan_t  ch[MAXCH];
static conn_t  co[MAXCO];
static int     next_coid;
static name_t  names[MAXNAME];
static msgrec_t *rcv[RCVN];
static int     next_rcvid = 1;
static pthread_attr_t timer_attr; static int timer_attr_ok; static pthread_once_t once = PTHREAD_ONCE_INIT;

static void *noop(void *a) { return a; }
static void init_once(void) {
    /* timer callbacks run in their own thread: give it a real-time priority if we may,
     * otherwise a CPU hog would delay the *emulated timer* and distort every result */
    struct sched_param sp = { .sched_priority = 80 };
    pthread_attr_init(&timer_attr);
    pthread_attr_setinheritsched(&timer_attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&timer_attr, SCHED_FIFO); pthread_attr_setschedparam(&timer_attr, &sp);
    pthread_attr_setdetachstate(&timer_attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    if (pthread_create(&t, &timer_attr, noop, NULL) == 0) timer_attr_ok = 1;
}

/* ---- channels / connections ---- */
static int chan_alloc(unsigned flags) {              /* G held */
    for (int i = 1; i < MAXCH; i++) if (!ch[i].used) {
        memset(&ch[i], 0, sizeof ch[i]); ch[i].used = 1; ch[i].flags = flags; pthread_cond_init(&ch[i].c, NULL); return i; }
    return -1;
}
int ChannelCreate(unsigned flags) { pthread_mutex_lock(&G); int r = chan_alloc(flags); pthread_mutex_unlock(&G); return r; }
int ChannelDestroy(int chid) { pthread_mutex_lock(&G); if (chid > 0 && chid < MAXCH) ch[chid].used = 0; pthread_mutex_unlock(&G); return 0; }

static int conn_alloc(int chid) {                    /* G held; ids are never reused */
    if (next_coid + 1 >= MAXCO) return -1;
    int id = ++next_coid; co[id].open = 1; co[id].chid = chid; co[id].used_msg = 0; return id;
}
static void enqueue(chan_t *c, msgrec_t *r) { r->next = NULL; if (c->tail) c->tail->next = r; else c->head = r; c->tail = r; pthread_cond_signal(&c->c); }

int ConnectAttach(uint32_t nd, int pid, int chid, unsigned index, int flags) {
    (void)nd; (void)pid; (void)index; (void)flags;
    pthread_mutex_lock(&G);
    int id = (chid > 0 && chid < MAXCH && ch[chid].used) ? conn_alloc(chid) : -1;
    pthread_mutex_unlock(&G);
    if (id < 0) errno = EBADF;
    return id;
}
int ConnectDetach(int coid) {
    pthread_mutex_lock(&G);
    if (coid <= 0 || coid >= MAXCO || !co[coid].open) { pthread_mutex_unlock(&G); return 0; }
    co[coid].open = 0;
    chan_t *c = &ch[co[coid].chid];
    if (c->used && (c->flags & _NTO_CHF_DISCONNECT) && co[coid].used_msg) {   /* server gets _PULSE_CODE_DISCONNECT */
        msgrec_t *r = calloc(1, sizeof *r); r->is_pulse = 1; r->pulse.code = _PULSE_CODE_DISCONNECT; r->pulse.scoid = coid;
        enqueue(c, r);
    }
    pthread_mutex_unlock(&G);
    return 0;
}

/* ---- pulses ---- */
int MsgSendPulse(int coid, int priority, int code, int value) {
    (void)priority;
    pthread_mutex_lock(&G);
    if (coid <= 0 || coid >= MAXCO || !co[coid].open || !ch[co[coid].chid].used) { pthread_mutex_unlock(&G); errno = EBADF; return -1; }
    chan_t *c = &ch[co[coid].chid];
    if (c->npulse < PULSEQ_MAX) {
        msgrec_t *r = calloc(1, sizeof *r); r->is_pulse = 1; r->pulse.code = (int8_t)code; r->pulse.value.sival_int = value; r->pulse.scoid = coid;
        c->npulse++; enqueue(c, r);
    }
    pthread_mutex_unlock(&G);
    return 0;
}

/* ---- messages ---- */
int MsgSend(int coid, const void *smsg, int sbytes, void *rmsg, int rbytes) {
    msgrec_t r; memset(&r, 0, sizeof r);
    r.smsg = smsg; r.sbytes = sbytes; r.rmsg = rmsg; r.rbytes = rbytes; r.scoid = coid; pthread_cond_init(&r.dc, NULL);
    pthread_mutex_lock(&G);
    if (coid <= 0 || coid >= MAXCO || !co[coid].open || !ch[co[coid].chid].used) { pthread_mutex_unlock(&G); errno = EBADF; return -1; }
    co[coid].used_msg = 1;
    enqueue(&ch[co[coid].chid], &r);
    while (!r.done) pthread_cond_wait(&r.dc, &G);
    pthread_mutex_unlock(&G);
    pthread_cond_destroy(&r.dc);
    if (r.err) { errno = r.err; return -1; }
    return r.status;
}
int MsgReceive(int chid, void *msg, int bytes, struct _msg_info *info) {
    if (chid <= 0 || chid >= MAXCH) { errno = EBADF; return -1; }
    chan_t *c = &ch[chid];
    pthread_mutex_lock(&G);
    while (!c->head) pthread_cond_wait(&c->c, &G);
    msgrec_t *r = c->head; c->head = r->next; if (!c->head) c->tail = NULL;
    if (r->is_pulse) {
        c->npulse--;
        memcpy(msg, &r->pulse, bytes < (int)sizeof r->pulse ? (size_t)bytes : sizeof r->pulse);
        free(r); pthread_mutex_unlock(&G); return 0;
    }
    int id = next_rcvid++; if (next_rcvid <= 0) next_rcvid = 1;
    r->rcvid = id; rcv[id % RCVN] = r;
    int n = r->sbytes < bytes ? r->sbytes : bytes;
    memcpy(msg, r->smsg, (size_t)n);
    if (info) { memset(info, 0, sizeof *info); info->scoid = r->scoid; info->coid = r->scoid; info->chid = chid; info->pid = getpid();
                info->msglen = n; info->srcmsglen = r->sbytes; info->priority = 0; }
    pthread_mutex_unlock(&G);
    return id;
}
static int finish(int rcvid, long status, int err, const void *msg, int size) {
    pthread_mutex_lock(&G);
    msgrec_t *r = rcv[rcvid % RCVN];
    if (rcvid <= 0 || !r || r->rcvid != rcvid) { pthread_mutex_unlock(&G); errno = ESRCH; return -1; }
    rcv[rcvid % RCVN] = NULL;
    if (msg && size > 0 && !err) memcpy(r->rmsg, msg, (size_t)(size < r->rbytes ? size : r->rbytes));
    r->status = (int)status; r->err = err; r->done = 1; pthread_cond_signal(&r->dc);
    pthread_mutex_unlock(&G);
    return 0;
}
int MsgReply(int rcvid, long status, const void *msg, int size) { return finish(rcvid, status, 0, msg, size); }
int MsgError(int rcvid, int error) { return finish(rcvid, -1, error, NULL, 0); }

/* ---- events ---- */
void qnx_compat_ev_init(struct sigevent *ev, int coid, int prio, int code, int value) {
    pthread_once(&once, init_once);
    qev_t *q = malloc(sizeof *q); q->coid = coid; q->prio = prio; q->code = code; q->value = value;
    memset(ev, 0, sizeof *ev);
    ev->sigev_notify = SIGEV_THREAD;
    ev->sigev_notify_function = qnx_compat_timer_cb;
    ev->sigev_notify_attributes = timer_attr_ok ? &timer_attr : NULL;
    ev->sigev_value.sival_ptr = q;
}
void qnx_compat_timer_cb(union sigval v) { qev_t *q = v.sival_ptr; MsgSendPulse(q->coid, q->prio, q->code, q->value); }
int MsgDeliverEvent(int rcvid, const struct sigevent *ev) {
    (void)rcvid;
    qev_t *q = ev ? ev->sigev_value.sival_ptr : NULL;
    if (!q) { errno = EINVAL; return -1; }
    return MsgSendPulse(q->coid, q->prio, q->code, q->value);
}

/* ---- name service ---- */
name_attach_t *name_attach(void *dpp, const char *path, unsigned flags) {
    (void)dpp; (void)flags;
    pthread_mutex_lock(&G);
    int slot = -1;
    for (int i = 0; i < MAXNAME; i++) { if (names[i].name && !strcmp(names[i].name, path)) { pthread_mutex_unlock(&G); errno = EEXIST; return NULL; }
                                        if (!names[i].name && slot < 0) slot = i; }
    int chid = slot >= 0 ? chan_alloc(_NTO_CHF_DISCONNECT) : -1;
    if (chid < 0) { pthread_mutex_unlock(&G); errno = ENOMEM; return NULL; }
    names[slot].name = strdup(path); names[slot].chid = chid;
    pthread_mutex_unlock(&G);
    name_attach_t *a = calloc(1, sizeof *a); a->chid = chid; return a;
}
int name_detach(name_attach_t *a, unsigned flags) {
    (void)flags;
    pthread_mutex_lock(&G);
    for (int i = 0; i < MAXNAME; i++) if (names[i].name && names[i].chid == a->chid) { free(names[i].name); names[i].name = NULL; }
    ch[a->chid].used = 0;
    pthread_mutex_unlock(&G);
    free(a); return 0;
}
int name_open(const char *name, int flags) {
    (void)flags;
    int chid = -1;
    pthread_mutex_lock(&G);
    for (int i = 0; i < MAXNAME; i++) if (names[i].name && !strcmp(names[i].name, name)) chid = names[i].chid;
    pthread_mutex_unlock(&G);
    if (chid < 0) { errno = ENOENT; return -1; }
    int coid = ConnectAttach(0, 0, chid, 0, 0);
    if (coid < 0) return -1;
    struct { uint16_t type; uint8_t pad[14]; } c; memset(&c, 0, sizeof c); c.type = _IO_CONNECT;   /* real name_open also handshakes with the server */
    int rep = 0;
    if (MsgSend(coid, &c, sizeof c, &rep, sizeof rep) < 0) { ConnectDetach(coid); return -1; }
    return coid;
}
int name_close(int coid) { return ConnectDetach(coid); }
#endif
