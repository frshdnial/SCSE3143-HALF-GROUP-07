/* sensor_uplink.c - OPTIONAL: sends telemetry to Member 3's ipc_security_broker.
 * A separate thread (prio 40) so that a slow broker can never block the
 * 100 ms sampling thread (MsgSend blocks until the server replies). */
#include "sensor_node.h"
#include "ispray_util.h"
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static pthread_t th; static volatile int run;
static uint32_t useq;
static volatile long n_sent, n_rejected;

static void *uplink(void *a) {
    (void)a;
    ispray_set_name("sensor_uplink");
    struct sched_param sp = { .sched_priority = PRIO_UPLINK };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    int coid = -1;
    while (run) {
        if (coid < 0) { coid = name_open(BROKER_NAME, 0); if (coid < 0) { sleep(1); continue; } }
        sensor_sample_t s; if (sensor_read_latest_win(&s, 0) || s.seq_hdr == 0) { usleep(1000); continue; }  /* never forward a torn sample */
        telemetry_msg_t m; memset(&m, 0, sizeof m);
        m.type = MSG_TELEMETRY; m.role = ROLE_SENSOR; m.seq = ++useq; m.t_ns = s.t_ns;
        m.pm25 = s.pm25; m.pm10 = s.pm10; m.at = s.at; m.rh = s.rh; m.ap = s.ap; m.ws = s.ws; m.wd = s.wd; m.flags = s.flags;
        m.token = ispray_token(m.role, m.seq);
        m.crc = ispray_crc32(&m, offsetof(telemetry_msg_t, crc));
        reply_t rep; memset(&rep, 0, sizeof rep);
        if (MsgSend(coid, &m, sizeof m, &rep, sizeof rep) < 0) { name_close(coid); coid = -1; }  /* broker gone: reconnect */
        else { n_sent++; if (rep.status != ST_OK) n_rejected++; }
        usleep(SENSOR_PERIOD_MS * 1000);
    }
    if (coid >= 0) name_close(coid);
    return NULL;
}
int  sensor_uplink_start(void) { run = 1; return pthread_create(&th, NULL, uplink, NULL); }
void sensor_uplink_stop(void)  { run = 0; pthread_join(th, NULL); }
void sensor_uplink_stats(long *sent, long *rejected) { *sent = n_sent; *rejected = n_rejected; }
