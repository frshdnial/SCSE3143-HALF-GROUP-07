/* ispray_common.h - shared by all members. AGREE ON CHANGES WITH THE GROUP.
 * Project: SCSE3143 iSpray edge controller on QNX Neutrino (SIL)
 *
 * Process map (see RUN_GUIDE.md):
 *   P1 "node"   : sensor_node (M1) + hydraulic plant (M1) + actuator_ctrl & watchdog (M2)
 *                 + local aggregator (M4) + node_link to broker (M2/M3)
 *   P2 "broker" : ipc_security_broker (M3)
 *   P3 "client" : telemetry_genai_client + host bridge + fault-injection harness (M4)
 */
#ifndef ISPRAY_COMMON_H
#define ISPRAY_COMMON_H
#include <stdint.h>
#include <stddef.h>
#include <signal.h>
#include "qnx_compat.h"

/* ---- names ---- */
#define BROKER_NAME        "ispray_broker"      /* name_attach() by Member 3 */

/* ---- SCHED_FIFO priorities (Table 3 in the report) ---- */
#define PRIO_WATCHDOG      62
#define PRIO_DISPATCH      61   /* pulse -> event hand-off ("ISR" thread) in actuator_ctrl */
#define PRIO_ACTUATOR      60
#define PRIO_SENSOR        50
#define PRIO_HYDRAULIC     50
#define PRIO_BROKER        45
#define PRIO_CTLRX         42   /* node_link: command / control receiver */
#define PRIO_UPLINK        40
#define PRIO_HOG           30
#define PRIO_MONITOR       20   /* P3 telemetry monitor */
#define PRIO_BRIDGE        15   /* P3 host bridge / planner */
#define PRIO_PLANNER       12
#define PRIO_AGGREGATOR    10

/* ---- timing (1 simulated minute = 100 ms) ---- */
#define SENSOR_PERIOD_MS   100
#define SENSOR_DEADLINE_MS 100
#define ACTUATOR_DEADLINE_MS 50      /* end-to-end: sample wake-up -> actuator output applied */
#define HYD_PERIOD_MS      50
#define HYD_DEADLINE_MS    50
#define WDOG_PERIOD_MS     100
#define WDOG_SENSOR_TIMEOUT_MS 300
#define WDOG_ACT_TIMEOUT_MS    250
#define WDOG_HYD_TIMEOUT_MS    250
#define BRIDGE_PERIOD_MS   1000

/* ---- iSpray thresholds (Cheng et al. 2022, Sec. 7.1) ---- */
#define PM25_THRESHOLD     35.0f   /* ug/m3 */
#define PM10_THRESHOLD     40.0f   /* ug/m3 */

/* ---- hydraulic / electromechanical limits (FR2) ---- */
#define HYD_PRESSURE_MAX_BAR 90.0f
#define HYD_TANK_MIN_PCT     10.0f
#define HYD_CURRENT_MAX_A    15.0f
enum { HYD_OK = 0, HYD_OVERPRESSURE = 1, HYD_TANK_LOW = 2, HYD_OVERCURRENT = 3 };

/* ---- host bridge (QEMU/VirtualBox NAT: host loopback seen from guest = 10.0.2.2) ---- */
#define HOST_IP_DEFAULT    "10.0.2.2"
#define HOST_PORT          5005

/* ---- pulse codes (range _PULSE_CODE_MINAVAIL .. 127) ---- */
#define PULSE_TIMER        (_PULSE_CODE_MINAVAIL + 1)
#define PULSE_ANOMALY      (_PULSE_CODE_MINAVAIL + 2)  /* value = sample seq */
#define PULSE_STOP         (_PULSE_CODE_MINAVAIL + 3)
#define PULSE_FAULT        (_PULSE_CODE_MINAVAIL + 4)  /* value = HYD_* code */
#define PULSE_CMD          (_PULSE_CODE_MINAVAIL + 5)  /* broker event: a spray command is waiting */
#define PULSE_TELEM        (_PULSE_CODE_MINAVAIL + 6)  /* broker event: new verified telemetry */
#define PULSE_CTRL         (_PULSE_CODE_MINAVAIL + 7)  /* broker event: a test-control command is waiting */
#define PULSE_TICK         (_PULSE_CODE_MINAVAIL + 8)  /* 1 s housekeeping timer */

/* ---- roles for the broker's access policy (RBAC) ---- */
enum { ROLE_NONE = 0, ROLE_SENSOR = 1, ROLE_ACTUATOR = 2, ROLE_DASHBOARD = 3,
       ROLE_PLANNER = 4, ROLE_TESTER = 5, ROLE_MAX = 5 };

/* ---- message types (> _IO_MAX so they never clash with QNX io messages) ---- */
#define MSG_TELEMETRY      0x2001   /* telemetry_msg_t  (sensor)            */
#define MSG_ACT_STATUS     0x2002   /* ctl_msg_t        (actuator status)   */
#define MSG_SUBSCRIBE      0x2003   /* ctl_msg_t a=topic, ev=event to deliver */
#define MSG_FETCH          0x2004   /* ctl_msg_t a=topic                    */
#define MSG_SPRAY_CMD      0x2005   /* ctl_msg_t a=CMD_*, b=sprayer mask, c=duration ms */
#define MSG_CTRL_CMD       0x2006   /* ctl_msg_t a=CTRL_*, b, c  (fault-injection, tester only) */
#define MSG_QUERY          0x2007   /* ctl_msg_t -> broker statistics        */

enum { TOPIC_NONE = 0, TOPIC_CMD = 1, TOPIC_CTRL = 2, TOPIC_TELEM = 3, TOPIC_MAX = 3 };
enum { CMD_SPRAY_ON = 1, CMD_SPRAY_OFF = 2, CMD_RESET_ESTOP = 3 };
enum { CTRL_SENSOR_FAULT = 1,   /* b = fault_t, c = n samples                 */
       CTRL_HYD_FAULT    = 2,   /* b = HYD_* code, c = n samples              */
       CTRL_SENSOR_STALL = 3 }; /* b = stall milliseconds (simulated hang)    */
enum { REC_SENSOR = 1, REC_ACT = 2 };

/* ---- broker reply status codes ---- */
enum { ST_OK = 0, ST_ERR_LEN = 1, ST_ERR_CRC = 2, ST_ERR_TOKEN = 3, ST_ERR_REPLAY = 4,
       ST_ERR_ROLE = 5, ST_ERR_RBAC = 6, ST_ERR_RANGE = 7, ST_ERR_POLICY = 8,
       ST_ERR_BADTYPE = 9, ST_ERR_EMPTY = 10, ST_ERR_ARG = 11 };

/* ---- telemetry message (sensor -> broker). Member 3 validates it. ---- */
typedef struct {
    uint16_t type;          /* MSG_TELEMETRY */
    uint16_t role;          /* ROLE_* */
    uint32_t seq;           /* per-connection sliding anti-replay window */
    uint64_t t_ns;          /* CLOCK_MONOTONIC timestamp */
    float    pm25, pm10, at, rh, ap, ws, wd;
    uint8_t  flags;         /* SF_* bits */
    uint8_t  pad[3];
    uint32_t token;         /* ispray_token(role, seq) */
    uint32_t crc;           /* CRC-32 of all bytes before this field */
} telemetry_msg_t;

/* ---- generic signed control message (all other requests) ---- */
typedef struct {
    uint16_t type;          /* MSG_* */
    uint16_t role;
    uint32_t seq;
    uint64_t t_ns;
    int32_t  a, b, c;
    float    f[4];
    struct sigevent ev;     /* MSG_SUBSCRIBE only */
    uint32_t token;
    uint32_t crc;           /* CRC-32 of all bytes before this field */
} ctl_msg_t;

/* ---- generic broker reply ---- */
typedef struct {
    int32_t  status;        /* ST_* */
    uint32_t kind;          /* REC_* for telemetry fetch, CMD_* or CTRL_* for command fetch */
    uint32_t id;            /* record / command id */
    uint32_t flags;
    uint32_t more;          /* records still queued after this one */
    int32_t  a, b, c;
    uint64_t t_ns;
    int32_t  n[8];          /* MSG_QUERY: broker counters (see broker.c) */
    float    f[8];          /* REC_SENSOR: pm25 pm10 at rh ap ws wd 0
                               REC_ACT   : pressure tank current resp_us wcet_us 0 0 0 */
} reply_t;

/* ---- tiny integrity/auth helpers (SIL grade; use HMAC-SHA256 + TLS in production) ---- */
static inline uint32_t ispray_crc32(const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data; uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (-(int32_t)(c & 1))); }
    return ~c;
}
static inline uint32_t ispray_token(uint16_t role, uint32_t seq) {
    static const char key[] = "ISPRAY-SIL-KEY-G07";       /* shared secret (change per group) */
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof key - 1; i++) { h ^= (uint8_t)key[i]; h *= 16777619u; }
    h ^= role; h *= 16777619u;
    for (int i = 0; i < 4; i++) { h ^= (seq >> (8 * i)) & 0xFF; h *= 16777619u; }
    return h;
}
#endif
