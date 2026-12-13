/* sensor_node.c - Member 1: Edge Sensor & Context-Awareness (Process 1)
 *
 * Simulates the iSpray sensing box (PM2.5, PM10, AT, RH, AP, WS, WD) with injected
 * faults, applies a context-aware filter, publishes into a shared latest-sample slot
 * and a ring buffer, and raises an anomaly pulse (MsgSendPulse) when a PM threshold
 * is exceeded.  Periodic activation = POSIX timer (CLOCK_MONOTONIC) delivering a
 * QNX pulse.  1 simulated minute (iSpray's sampling period) = 100 ms here.
 */
#include "sensor_node.h"
#include "ispray_util.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>

#define RB_SIZE   64
#define MED_N     5
#define LOG_MAX   20000
#define STUCK_N   8        /* identical consecutive readings => stuck sensor */
#define DEBOUNCE  3        /* consecutive samples before raising/clearing anomaly */

typedef struct { float pm25, pm10, at, rh, ap, ws, wd; } raw_t;

static sensor_cfg_t  cfg;
static pthread_mutex_t mtx;
static volatile sensor_sample_t g_latest;      /* shared "latest" slot (Problem A lives here) */
static sensor_sample_t ring[RB_SIZE];
static unsigned ring_head, ring_count;

static pthread_t th;
static int chid = -1, self_coid = -1, act_coid = -1;
static timer_t tid;
static volatile int running;
static pthread_mutex_t rdy_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  rdy_c = PTHREAD_COND_INITIALIZER;
static int ready;

static volatile fault_t cur_fault;
static volatile int fault_left;
static volatile int stall_ms;

static sensor_stats_t st;
static float  log_exec[LOG_MAX], log_late[LOG_MAX];
static long   log_n;

/* ---------- helpers ---------- */
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

static float urand(unsigned *s) { return (float)rand_r(s) / (float)RAND_MAX; }
static float gauss(unsigned *s) { float a = 0; for (int i = 0; i < 12; i++) a += urand(s); return a - 6.0f; }

static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }
static float median_of(const float *w, int n) { float t[MED_N]; memcpy(t, w, n * sizeof(float)); qsort(t, n, sizeof(float), cmpf); return t[n / 2]; }

/* ---------- 1. sensor simulation (one call = one simulated minute) ---------- */
static raw_t simulate(long k, unsigned *rs, int noise_gain) {
    raw_t r; const double TWO_PI = 6.283185307179586;
    double episode = 45.0 * exp(-pow((double)(k % 600 - 80) / 20.0, 2.0));    /* pollution episode centred at k=80, 680, .. (8 s, 68 s) */
    r.pm25 = 15.0f + 8.0f * (float)sin(TWO_PI * k / 360.0) + (float)episode + 2.0f * noise_gain * gauss(rs);
    r.pm10 = 1.4f * r.pm25 + 3.0f * noise_gain * gauss(rs);
    r.at   = 15.0f + 8.0f * (float)sin(TWO_PI * k / 1440.0) + 0.2f * gauss(rs);
    r.rh   = 60.0f + 20.0f * (float)sin(TWO_PI * k / 1440.0 + 1.0) + 0.5f * gauss(rs);
    r.ap   = 1010.0f + 3.0f * (float)sin(TWO_PI * k / 2000.0) + 0.1f * gauss(rs);
    r.ws   = 2.5f + 1.5f * (float)sin(TWO_PI * k / 500.0) + 0.3f * gauss(rs);
    if (r.ws < 0) r.ws = 0;
    r.wd   = (float)fmod(180.0 + 90.0 * sin(k / 200.0) + 360.0, 360.0);
    if (r.pm25 < 0) r.pm25 = 0;
    if (r.pm10 < 0) r.pm10 = 0;
    return r;
}

/* ---------- 2. context-aware filter ---------- */
typedef struct {
    float last_good_pm25, last_good_pm10;
    float w25[MED_N], w10[MED_N]; int wn, widx;
    int rej25, rej10;                 /* consecutive rejections */
    float prev25, prev10; int same;   /* stuck detection */
    int init;
} filt_t;

static uint8_t filter_sample(filt_t *f, raw_t *r, int is_dropout) {
    uint8_t fl = 0;
    /* context: with strong wind a plume can arrive fast, so allow a larger step (iSpray: wind drives propagation) */
    float max_step = (r->ws > 6.0f) ? 80.0f : 40.0f;

    if (!f->init) {                    /* seed filter with the first reading */
        f->last_good_pm25 = r->pm25; f->last_good_pm10 = r->pm10; f->init = 1;
        for (int i = 0; i < MED_N; i++) { f->w25[i] = r->pm25; f->w10[i] = r->pm10; }
        f->wn = MED_N; f->prev25 = r->pm25; f->prev10 = r->pm10;
    }
    if (is_dropout) {                  /* missing reading */
        fl |= SF_DROPOUT; r->pm25 = f->last_good_pm25; r->pm10 = f->last_good_pm10;
    } else {
        /* range check */
        if (r->pm25 < 0 || r->pm25 > 1000 || r->pm10 < 0 || r->pm10 > 1000 || r->rh < 0 || r->rh > 100) {
            fl |= SF_RANGE; r->pm25 = f->last_good_pm25; r->pm10 = f->last_good_pm10;
        } else {
            /* rate-of-change check (accept after 3 consecutive rejections: a real step change) */
            if (fabsf(r->pm25 - f->last_good_pm25) > max_step && f->rej25 < 3) { fl |= SF_SPIKE; f->rej25++; r->pm25 = f->last_good_pm25; }
            else { f->rej25 = 0; f->last_good_pm25 = r->pm25; }
            if (fabsf(r->pm10 - f->last_good_pm10) > max_step * 1.4f && f->rej10 < 3) { fl |= SF_SPIKE; f->rej10++; r->pm10 = f->last_good_pm10; }
            else { f->rej10 = 0; f->last_good_pm10 = r->pm10; }
        }
        /* stuck-at detection on the *raw* sequence */
        if (r->pm25 == f->prev25 && r->pm10 == f->prev10) f->same++; else f->same = 0;
        f->prev25 = r->pm25; f->prev10 = r->pm10;
        if (f->same >= STUCK_N) fl |= SF_STUCK;
    }
    /* median filter over the last MED_N accepted values */
    f->w25[f->widx] = r->pm25; f->w10[f->widx] = r->pm10; f->widx = (f->widx + 1) % MED_N;
    r->pm25 = median_of(f->w25, MED_N); r->pm10 = median_of(f->w10, MED_N);
    return fl;
}

/* ---------- 3. publish (Problem A is here) ---------- */
static void publish(uint32_t seq, uint64_t t, const raw_t *r, uint8_t flags) {
    uint64_t t0 = now_ns();
    if (cfg.use_lock) pthread_mutex_lock(&mtx);
    double w = (now_ns() - t0) / 1000.0;
    if (w > st.lockwait_max_us) st.lockwait_max_us = w;

    g_latest.seq_hdr = seq;                       /* header first ... */
    g_latest.t_ns = t;
    g_latest.pm25 = r->pm25; g_latest.pm10 = r->pm10; g_latest.at = r->at; g_latest.rh = r->rh;
    g_latest.ap = r->ap; g_latest.ws = r->ws; g_latest.wd = r->wd; g_latest.flags = flags;
    g_latest.seq_ftr = seq;                       /* ... footer last */

    sensor_sample_t s = { seq, t, r->pm25, r->pm10, r->at, r->rh, r->ap, r->ws, r->wd, flags, seq };
    ring[ring_head] = s; ring_head = (ring_head + 1) % RB_SIZE; if (ring_count < RB_SIZE) ring_count++;
    if (cfg.use_lock) pthread_mutex_unlock(&mtx);
    if (w > 2000.0) TRACE_MARKF(4, "sensor_node blocked on mutex %.0f ms", w / 1000.0);   /* priority-inversion signature */
}

/* ---------- 4. the periodic thread ---------- */
static void *sensor_thread(void *arg) {
    (void)arg;
    ispray_set_name("sensor_node");
    struct sched_param sp = { .sched_priority = cfg.prio };
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0)
        fprintf(stderr, "sensor_node: warning: SCHED_FIFO %d not granted (run as root)\n", cfg.prio);

    chid = ChannelCreate(0);
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev; memset(&ev, 0, sizeof ev);
    SIGEV_PULSE_INIT(&ev, self_coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_TIMER, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) != 0) { perror("timer_create"); return NULL; }

    long long per_ns = (long long)cfg.period_ms * 1000000LL;
    struct itimerspec its;
    its.it_value.tv_sec = per_ns / 1000000000LL;  its.it_value.tv_nsec = per_ns % 1000000000LL;
    its.it_interval = its.it_value;
    uint64_t t0 = now_ns();
    timer_settime(tid, 0, &its, NULL);

    pthread_mutex_lock(&rdy_m); ready = 1; pthread_cond_signal(&rdy_c); pthread_mutex_unlock(&rdy_m);

    unsigned rs = cfg.seed ? cfg.seed : 12345u;
    filt_t f; memset(&f, 0, sizeof f);
    float prev25 = 0, prev10 = 0; int have_prev = 0;
    int above = 0, below = 0, in_anom = 0;
    uint32_t seq = 0; long k = 0; double exec_sum = 0; st.exec_min_us = 1e9;

    for (;;) {
        struct _pulse p;
        int rc = MsgReceive(chid, &p, sizeof p, NULL);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (rc != 0) continue;                    /* not a pulse */
        if (p.code == PULSE_STOP || !running) break;
        if (p.code != PULSE_TIMER) continue;

        { int sm = stall_ms; if (sm > 0) { stall_ms = 0; usleep((useconds_t)sm * 1000); } }   /* TEST HOOK: hung thread */
        uint64_t tw = now_ns();                   /* wake-up time */
        double late_us = ((double)tw - (double)(t0 + (uint64_t)(k + 1) * (uint64_t)per_ns)) / 1000.0;
        if (late_us < 0) late_us = 0;

        /* --- generate raw reading and apply any injected fault --- */
        int noise_gain = 1, dropout = 0;
        raw_t r;
        if (fault_left > 0) {
            switch (cur_fault) { case FAULT_NOISE: noise_gain = 8; break; default: break; }
        }
        r = simulate(k, &rs, noise_gain);
        if (fault_left > 0) {
            switch (cur_fault) {
            case FAULT_DROPOUT: dropout = 1; break;
            case FAULT_STUCK:   if (have_prev) { r.pm25 = prev25; r.pm10 = prev10; } break;
            case FAULT_SPIKE:   r.pm25 += 300.0f; break;
            case FAULT_PLUME:   r.pm25 += 34.0f; r.pm10 += 48.0f; break;
            default: break;
            }
            if (--fault_left == 0) cur_fault = FAULT_NONE;
        }
        prev25 = r.pm25; prev10 = r.pm10; have_prev = 1;

        /* --- context-aware filtering --- */
        uint8_t fl = filter_sample(&f, &r, dropout);
        if (fl & SF_DROPOUT) st.dropouts++;
        if (fl & SF_SPIKE)   st.spikes++;
        if (fl & SF_STUCK)   st.stuck++;
        if (fl & SF_RANGE)   st.range_rej++;

        /* --- debounced threshold detection (only when PM data is trusted) --- */
        int trusted = !(fl & (SF_DROPOUT | SF_STUCK | SF_RANGE));
        int over  = (r.pm25 > PM25_THRESHOLD) || (r.pm10 > PM10_THRESHOLD);
        int under = (r.pm25 < 0.9f * PM25_THRESHOLD) && (r.pm10 < 0.9f * PM10_THRESHOLD);
        int raise = 0;
        if (trusted) {
            if (over)  { above++; below = 0; } else if (under) { below++; above = 0; }
            if (!in_anom && above >= DEBOUNCE) { in_anom = 1; raise = 1; }
            if (in_anom && below >= DEBOUNCE)  { in_anom = 0; }
        }
        if (in_anom) fl |= SF_ANOMALY;

        seq++;
        publish(seq, tw, &r, fl);

        if (raise && act_coid >= 0) {             /* anomaly "interrupt" to the actuator thread */
            st.last_anomaly_origin_ns = t0 + (uint64_t)(k + 1) * (uint64_t)per_ns;   /* ideal sample instant: lateness counts against the deadline */
            st.last_anomaly_ns = now_ns();
            if (MsgSendPulse(act_coid, PRIO_ACTUATOR, PULSE_ANOMALY, (int)seq) == 0) st.anomalies_sent++;
        }

        /* --- timing bookkeeping --- */
        double exec_us = (double)(now_ns() - tw) / 1000.0;
        st.samples++;
        exec_sum += exec_us; st.exec_mean_us = exec_sum / st.samples;
        if (exec_us > st.exec_max_us) st.exec_max_us = exec_us;
        if (exec_us < st.exec_min_us) st.exec_min_us = exec_us;
        if (late_us > st.late_max_us) st.late_max_us = late_us;
        if ((late_us + exec_us) / 1000.0 > SENSOR_DEADLINE_MS) st.deadline_misses++;
        if (log_n < LOG_MAX) { log_exec[log_n] = (float)exec_us; log_late[log_n] = (float)late_us; log_n++; }
        k++;
    }
    timer_delete(tid);
    ConnectDetach(self_coid);
    ChannelDestroy(chid);
    return NULL;
}

/* ---------- public API ---------- */
int sensor_init(const sensor_cfg_t *c) {
    memset(&st, 0, sizeof st); log_n = 0; ring_head = ring_count = 0; ready = 0; cur_fault = FAULT_NONE; fault_left = 0; stall_ms = 0;
    cfg = *c;
    if (cfg.period_ms <= 0) cfg.period_ms = SENSOR_PERIOD_MS;
    if (cfg.prio <= 0) cfg.prio = PRIO_SENSOR;
    memset((void *)&g_latest, 0, sizeof g_latest);
    pthread_mutexattr_t ma; pthread_mutexattr_init(&ma);
    pthread_mutexattr_setprotocol(&ma, cfg.use_pi ? PTHREAD_PRIO_INHERIT : PTHREAD_PRIO_NONE);
    return pthread_mutex_init(&mtx, &ma);
}
int sensor_set_anomaly_target(int coid) { act_coid = coid; return 0; }

int sensor_start(void) {
    running = 1;
    if (pthread_create(&th, NULL, sensor_thread, NULL) != 0) return -1;
    pthread_mutex_lock(&rdy_m); while (!ready) pthread_cond_wait(&rdy_c, &rdy_m); pthread_mutex_unlock(&rdy_m);
    return 0;
}
void sensor_stop(void) {
    running = 0;
    if (self_coid >= 0) MsgSendPulse(self_coid, PRIO_SENSOR, PULSE_STOP, 0);
    pthread_join(th, NULL);
}

int sensor_read_latest(sensor_sample_t *o) { return sensor_read_latest_win(o, cfg.race_window_us); }
int sensor_read_latest_win(sensor_sample_t *o, int window_us) {
    if (cfg.use_lock) pthread_mutex_lock(&mtx);
    o->seq_hdr = g_latest.seq_hdr;                         /* copy header ... */
    if (window_us > 0) usleep(window_us);                  /* TEST HOOK: forced preemption window */
    o->t_ns = g_latest.t_ns; o->pm25 = g_latest.pm25; o->pm10 = g_latest.pm10; o->at = g_latest.at;
    o->rh = g_latest.rh; o->ap = g_latest.ap; o->ws = g_latest.ws; o->wd = g_latest.wd; o->flags = g_latest.flags;
    o->seq_ftr = g_latest.seq_ftr;                         /* ... footer last */
    if (cfg.use_lock) pthread_mutex_unlock(&mtx);
    int torn = (o->seq_hdr != o->seq_ftr);
    __sync_fetch_and_add(&st.reads, 1);
    if (torn) { __sync_fetch_and_add(&st.torn_reads, 1); TRACE_MARK(5, "TORN READ header!=footer"); }   /* race-condition signature */
    return torn;
}

int sensor_read_history(sensor_sample_t *out, int max) {
    if (cfg.use_lock) pthread_mutex_lock(&mtx);
    int n = (int)ring_count < max ? (int)ring_count : max;
    for (int i = 0; i < n; i++) out[i] = ring[(ring_head + RB_SIZE - n + i) % RB_SIZE];
    if (cfg.use_lock) pthread_mutex_unlock(&mtx);
    return n;
}

void sensor_inject_fault(fault_t f, int n) { cur_fault = f; fault_left = n; }
void sensor_inject_stall(int ms) { stall_ms = ms; }
void sensor_get_stats(sensor_stats_t *o) { *o = st; }

void sensor_print_stats(FILE *f) {
    fprintf(f, "---- sensor_node statistics ----\n");
    fprintf(f, "config      : lock=%d prio_inherit=%d race_window=%d us period=%d ms prio=%d\n",
            cfg.use_lock, cfg.use_pi, cfg.race_window_us, cfg.period_ms, cfg.prio);
    fprintf(f, "samples     : %ld  anomalies sent: %ld\n", st.samples, st.anomalies_sent);
    fprintf(f, "faults seen : dropout=%ld spike=%ld stuck=%ld range=%ld\n", st.dropouts, st.spikes, st.stuck, st.range_rej);
    fprintf(f, "exec time   : min=%.1f mean=%.1f max=%.1f us  (Ci assumed 300 us)\n", st.exec_min_us, st.exec_mean_us, st.exec_max_us);
    fprintf(f, "wake lateness max: %.1f us   deadline misses (D=%d ms): %ld\n", st.late_max_us, SENSOR_DEADLINE_MS, st.deadline_misses);
    fprintf(f, "mutex wait max (sensor thread): %.1f us\n", st.lockwait_max_us);
    fprintf(f, "reads=%ld torn_reads=%ld (%.1f%%)\n", st.reads, st.torn_reads, st.reads ? 100.0 * st.torn_reads / st.reads : 0.0);
}

int sensor_dump_csv(const char *path) {
    FILE *f = fopen(path, "w"); if (!f) return -1;
    fprintf(f, "idx,wake_late_us,exec_us\n");
    for (long i = 0; i < log_n; i++) fprintf(f, "%ld,%.1f,%.1f\n", i, log_late[i], log_exec[i]);
    fclose(f); return 0;
}
