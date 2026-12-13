/* qnx_compat.h - on QNX this just pulls in the real headers.
 * On Linux (DESK-TESTING ONLY) it emulates, inside ONE process (threads instead of
 * processes), the QNX calls used by this project:
 *   ChannelCreate / ConnectAttach / ConnectDetach / MsgReceive / MsgSend / MsgReply /
 *   MsgError / MsgSendPulse / MsgDeliverEvent / name_attach / name_open / name_close /
 *   SIGEV_PULSE_INIT (+ POSIX timers delivering pulses) and _PULSE_CODE_DISCONNECT.
 * The emulation lives in qnx_compat.c and is NOT built on QNX. Linux has no priority
 * inheritance through message passing, so only the logic (not the QNX timing) is exercised. */
#ifndef QNX_COMPAT_H
#define QNX_COMPAT_H
#ifdef __QNXNTO__
#include <sys/neutrino.h>
#include <sys/siginfo.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <errno.h>
#else
#include <signal.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>
#include <sys/types.h>
#ifndef EOK
#define EOK 0
#endif
#define _PULSE_CODE_MINAVAIL 0
#define _PULSE_CODE_DISCONNECT (-1)
#define _NTO_SIDE_CHANNEL 0x40000000
#define _NTO_CHF_DISCONNECT 0x00000008
#define SIGEV_PULSE_PRIO_INHERIT (-1)
#define _IO_BASE    0x100
#define _IO_CONNECT 0x100
#define _IO_MAX     0x1FF
struct _pulse { uint16_t type; uint16_t subtype; int8_t code; uint8_t zero[3]; union sigval value; int32_t scoid; };
struct _msg_info { int32_t nd, srcnd; pid_t pid; int32_t tid, chid, scoid, coid, msglen, srcmsglen; int16_t dstmsglen; uint8_t priority; int8_t flags; };
typedef struct { void *dpp; int chid; int mntid; int zero[1]; } name_attach_t;

int  ChannelCreate(unsigned flags);
int  ChannelDestroy(int chid);
int  ConnectAttach(uint32_t nd, int pid, int chid, unsigned index, int flags);
int  ConnectDetach(int coid);
int  MsgReceive(int chid, void *msg, int bytes, struct _msg_info *info);
int  MsgSend(int coid, const void *smsg, int sbytes, void *rmsg, int rbytes);
int  MsgReply(int rcvid, long status, const void *msg, int size);
int  MsgError(int rcvid, int error);
int  MsgSendPulse(int coid, int priority, int code, int value);
int  MsgDeliverEvent(int rcvid, const struct sigevent *event);
name_attach_t *name_attach(void *dpp, const char *path, unsigned flags);
int  name_detach(name_attach_t *attach, unsigned flags);
int  name_open(const char *name, int flags);
int  name_close(int coid);
void qnx_compat_timer_cb(union sigval v);
void qnx_compat_ev_init(struct sigevent *ev, int coid, int prio, int code, int value);
#define SIGEV_PULSE_INIT(ev, coid, prio, code, val) qnx_compat_ev_init((ev), (coid), (prio), (code), (val))
#endif
#endif
