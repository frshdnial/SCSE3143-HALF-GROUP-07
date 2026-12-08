/* qnx_compat.h - on QNX this just pulls in the real headers.
 * On Linux (desk-testing only) it emulates the few QNX calls used by sensor_node:
 * ChannelCreate / ConnectAttach / MsgReceive / MsgSendPulse + pulse timers.
 * The emulation lives in qnx_compat.c and is NOT built on QNX. */
#ifndef QNX_COMPAT_H
#define QNX_COMPAT_H
#ifdef __QNXNTO__
#include <sys/neutrino.h>
#include <sys/siginfo.h>
#else
#include <signal.h>
#include <stdint.h>
#include <time.h>
#define _PULSE_CODE_MINAVAIL 0
#define _PULSE_CODE_DISCONNECT (-1)
#define _NTO_SIDE_CHANNEL 0x40000000
#define SIGEV_PULSE_PRIO_INHERIT (-1)
struct _pulse { int code; union sigval value; };
int  ChannelCreate(unsigned flags);
int  ChannelDestroy(int chid);
int  ConnectAttach(uint32_t nd, int pid, int chid, unsigned index, int flags);
int  ConnectDetach(int coid);
int  MsgReceive(int chid, void *msg, int bytes, void *info);
int  MsgSendPulse(int coid, int priority, int code, int value);
void qnx_compat_timer_cb(union sigval v);
#define SIGEV_PULSE_INIT(ev, coid, prio, code, val) do { \
    (ev)->sigev_notify = SIGEV_THREAD; \
    (ev)->sigev_notify_function = qnx_compat_timer_cb; \
    (ev)->sigev_notify_attributes = NULL; \
    (ev)->sigev_value.sival_int = ((coid) << 8) | ((code) & 0xff); \
    (void)(prio); (void)(val); } while (0)
#endif
#endif
