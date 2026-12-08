/* actuator_stub.c - STAND-IN for Member 2's actuator_ctrl thread, so Member 1 can test alone.
 * Receives PULSE_ANOMALY, measures pulse-to-wake latency, reads the latest sample.
 * Replace by Member 2's real actuator_ctrl (it must expose a channel and call
 * ConnectAttach so that sensor_set_anomaly_target(coid) can be wired in main). */
#include "sensor_node.h"
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <errno.h>
#include <time.h>

static pthread_t th;
static int chid = -1;
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t c = PTHREAD_COND_INITIALIZER;
static int ready;
static long pulses; static double lat_max_us, lat_sum_us;

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

static void *act_thread(void *a) {
    (void)a;
    struct sched_param sp = { .sched_priority = PRIO_ACTUATOR };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    chid = ChannelCreate(0);
    pthread_mutex_lock(&m); ready = 1; pthread_cond_signal(&c); pthread_mutex_unlock(&m);
    for (;;) {
        struct _pulse p;
        int rc = MsgReceive(chid, &p, sizeof p, NULL);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (rc != 0) continue;
        if (p.code == PULSE_STOP) break;
        if (p.code == PULSE_ANOMALY) {
            sensor_stats_t s; sensor_get_stats(&s);
            double lat = (double)(now_ns() - s.last_anomaly_ns) / 1000.0;
            sensor_sample_t smp; int torn = sensor_read_latest(&smp);
            pulses++; lat_sum_us += lat; if (lat > lat_max_us) lat_max_us = lat;
            if (pulses <= 10)
                printf("[actuator_stub] ANOMALY pulse: seq=%d pm25=%.1f pm10=%.1f rh=%.0f flags=0x%02x latency=%.0f us%s\n",
                       p.value.sival_int, smp.pm25, smp.pm10, smp.rh, smp.flags, lat, torn ? " TORN" : "");
        }
    }
    return NULL;
}

int actuator_stub_start(void) {      /* returns a connection id for sensor_set_anomaly_target() */
    pthread_create(&th, NULL, act_thread, NULL);
    pthread_mutex_lock(&m); while (!ready) pthread_cond_wait(&c, &m); pthread_mutex_unlock(&m);
    return ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
}
void actuator_stub_stop(int coid) {
    MsgSendPulse(coid, PRIO_ACTUATOR, PULSE_STOP, 0); pthread_join(th, NULL);
}
void actuator_stub_report(void) {
    printf("[actuator_stub] anomaly pulses received=%ld  pulse->wake latency mean=%.1f us max=%.1f us (deadline %d ms)\n",
           pulses, pulses ? lat_sum_us / pulses : 0.0, lat_max_us, ACTUATOR_DEADLINE_MS);
}
