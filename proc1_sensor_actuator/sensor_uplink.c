/* sensor_uplink.c - OPTIONAL: sends telemetry to Member 3's ipc_security_broker.
 * QNX only. A separate thread (prio 40) so that a slow broker can never block the
 * 100 ms sampling thread (MsgSend blocks until the server replies). */
#include "sensor_node.h"
#ifdef __QNXNTO__
#include <sys/dispatch.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static pthread_t th; static volatile int run;
static uint32_t useq;

static void *uplink(void *a) {
    (void)a;
    struct sched_param sp = { .sched_priority = PRIO_UPLINK };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    int coid = -1;
    while (run) {
        if (coid < 0) { coid = name_open(BROKER_NAME, 0); if (coid < 0) { sleep(1); continue; } }
        sensor_sample_t s; sensor_read_latest(&s);
        telemetry_msg_t m; memset(&m, 0, sizeof m);
        m.type = MSG_TELEMETRY; m.role = ROLE_SENSOR; m.seq = ++useq; m.t_ns = s.t_ns;
        m.pm25 = s.pm25; m.pm10 = s.pm10; m.at = s.at; m.rh = s.rh; m.ap = s.ap; m.ws = s.ws; m.wd = s.wd; m.flags = s.flags;
        m.token = ispray_token(m.role, m.seq);
        m.crc = ispray_crc32(&m, offsetof(telemetry_msg_t, crc));
        int reply = 0;
        if (MsgSend(coid, &m, sizeof m, &reply, sizeof reply) < 0) { name_close(coid); coid = -1; }  /* broker gone: reconnect */
        usleep(SENSOR_PERIOD_MS * 1000);
    }
    if (coid >= 0) name_close(coid);
    return NULL;
}
int  sensor_uplink_start(void) { run = 1; return pthread_create(&th, NULL, uplink, NULL); }
void sensor_uplink_stop(void)  { run = 0; pthread_join(th, NULL); }
#else
int  sensor_uplink_start(void) { return -1; }   /* not available off QNX */
void sensor_uplink_stop(void)  { }
#endif
